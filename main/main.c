#include "app.h"
#include "commands.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <stdatomic.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_random.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_system.h"
settings_t settings;
static QueueHandle_t jobs;
static SemaphoreHandle_t state_mutex,config_mutex;
static char current_state[64]="BOOT",current_text[ANSWER_MAX]="Initializing Hector.";
static bool busy=false,wifi_initialized=false;
static atomic_bool connected,wake_suspended,pending;
static int64_t confirmation_deadline;
static bool waiting_for_selection;
static library_kind_t requested_kind;
static const char*TAG="hector";
static unsigned last_greeting=99;
static const char*greetings[]={"Hector online. How may I assist?","All systems ready. Your move.","Good to see you. Ready when you are."};
static const char*greetings_pl[]={"Hector gotowy. W czym moge pomoc?","Wszystkie systemy gotowe. Czekam na polecenia.","Dobrze cie widziec. Jestem do dyspozycji."};
void report(const char*s,const char*t,bool b){xSemaphoreTake(state_mutex,portMAX_DELAY);snprintf(current_state,sizeof current_state,"%s",s);if(t)snprintf(current_text,sizeof current_text,"%s",t);busy=b;xSemaphoreGive(state_mutex);}
void state_read(char*s,char*t,bool*b){xSemaphoreTake(state_mutex,portMAX_DELAY);strcpy(s,current_state);strcpy(t,current_text);*b=busy;xSemaphoreGive(state_mutex);}
void wake_suspend(bool s){atomic_store(&wake_suspended,s);}
bool confirmation_pending(void){return atomic_load(&pending);}
// Only canonical dotted-decimal IPv4 in the three RFC1918 ranges.
// Independent of the socket headers and lwIP compatibility macros.
bool local_ip(const char *s)
{
    if (!s) {
        return false;
    }

    unsigned octets[4] = {0};
    const char *p = s;
    for (unsigned i = 0; i < 4; ++i) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        // Reject leading zeroes, just like inet_pton for IPv4.
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') {
            return false;
        }
        unsigned value = 0;
        unsigned digits = 0;
        while (*p >= '0' && *p <= '9') {
            if (++digits > 3) {
                return false;
            }
            value = value * 10U + (unsigned)(*p - '0');
            if (value > 255U) {
                return false;
            }
            ++p;
        }
        octets[i] = value;
        if (i < 3) {
            if (*p != '.') {
                return false;
            }
            ++p;
        }
    }
    if (*p != '\0') {
        return false;
    }
    return octets[0] == 10U ||
           (octets[0] == 172U && octets[1] >= 16U && octets[1] <= 31U) ||
           (octets[0] == 192U && octets[1] == 168U);
}
static bool ascii_letter(char c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z');}
bool settings_valid(const settings_t*c){
 if((c->host[0]&&!local_ip(c->host))||!c->port[0]||(c->companion_host[0]&&!local_ip(c->companion_host))||(c->weather_host[0]&&!local_ip(c->weather_host)))return false;
 for(const char*p=c->port;*p;p++)if(*p<'0'||*p>'9')return false;
 if(strlen(c->weather_city)<2)return false;
 for(const unsigned char*p=(const unsigned char*)c->weather_city;*p;p++)if(*p<32||*p==127)return false;
 if(c->weather_country[0]&&(strlen(c->weather_country)!=2||!ascii_letter(c->weather_country[0])||!ascii_letter(c->weather_country[1])))return false;
 long p=strtol(c->port,NULL,10);char phrase[96];normalize(c->wake_phrase,phrase,sizeof phrase);
 return p>0&&p<=65535&&c->ssid[0]&&(!c->host[0]||c->chat[0])&&c->volume>=0&&c->volume<=100&&c->brightness>=10&&c->brightness<=100&&(!c->wake_enabled||phrase[0])&&c->timezone[0];
}
// Preserve both legacy blobs. The v2 length can include up to three bytes of trailing padding.
typedef struct {char ssid[33],password[65],host[16],port[6],token[128];char chat[96],vision[96],stt[96],tts[96],voice[64];bool speak,polish;int volume,brightness;} old_settings_t;
void settings_load(void){
 settings=(settings_t){.port="8080",.chat="gemma-4-e2b-it-qat-q4_0",.vision="moondream2-20250414",.stt="whisper-1",.tts="pocket-tts",.voice="alba",.speak=true,.volume=55,.brightness=80,.wake_phrase="Hey Hector",.timezone="CET-1CEST,M3.5.0,M10.5.0/3",.wake_enabled=false,.weather_city="Poznan",.weather_country="PL"};
 nvs_handle_t n;if(nvs_open("desk_ai",NVS_READONLY,&n)==ESP_OK){
  settings_t tmp={0};size_t z=sizeof tmp;bool loaded=false;
  if(nvs_get_blob(n,"settings_v3",&tmp,&z)==ESP_OK&&z==sizeof tmp&&settings_valid(&tmp)){settings=tmp;loaded=true;}
  if(!loaded){z=sizeof tmp;const size_t prefix=offsetof(settings_t,weather_city);
   if(nvs_get_blob(n,"settings_v2",&tmp,&z)==ESP_OK&&z>=prefix&&z<=prefix+3){settings_t migrated=settings;memcpy(&migrated,&tmp,prefix);if(settings_valid(&migrated)){settings=migrated;loaded=true;}}
  }
  if(!loaded){old_settings_t old={0};z=sizeof old;if(nvs_get_blob(n,"settings_v1",&old,&z)==ESP_OK&&z==sizeof old){settings_t migrated=settings;memcpy(&migrated,&old,sizeof old);if(settings_valid(&migrated))settings=migrated;}}
  nvs_close(n);
 }
 setenv("TZ",settings.timezone,1);tzset();
}
bool settings_save(const settings_t*c){if(!settings_valid(c))return false;nvs_handle_t n;if(nvs_open("desk_ai",NVS_READWRITE,&n)!=ESP_OK)return false;bool ok=nvs_set_blob(n,"settings_v3",c,sizeof *c)==ESP_OK&&nvs_commit(n)==ESP_OK;nvs_close(n);if(ok){xSemaphoreTake(config_mutex,portMAX_DELAY);settings=*c;setenv("TZ",settings.timezone,1);tzset();xSemaphoreGive(config_mutex);}return ok;}
void settings_get(settings_t*out){xSemaphoreTake(config_mutex,portMAX_DELAY);*out=settings;xSemaphoreGive(config_mutex);}
static settings_t config_copy(void){xSemaphoreTake(config_mutex,portMAX_DELAY);settings_t s=settings;xSemaphoreGive(config_mutex);return s;}
static void wifi_event(void*a,esp_event_base_t base,int32_t id,void*d){if(base==IP_EVENT&&id==IP_EVENT_STA_GOT_IP)atomic_store(&connected,true);else if(base==WIFI_EVENT&&id==WIFI_EVENT_STA_DISCONNECTED)atomic_store(&connected,false);}
bool wifi_ready(void){return atomic_load(&connected);}
bool wifi_start(const settings_t*c){if(!settings_valid(c))return false;if(!wifi_initialized){esp_err_t e=esp_netif_init();if(e!=ESP_OK&&e!=ESP_ERR_INVALID_STATE)return false;e=esp_event_loop_create_default();if(e!=ESP_OK&&e!=ESP_ERR_INVALID_STATE)return false;esp_netif_create_default_wifi_sta();wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();if(esp_wifi_init(&init)!=ESP_OK)return false;esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL);esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,wifi_event,NULL);esp_wifi_set_storage(WIFI_STORAGE_RAM);if(esp_wifi_set_mode(WIFI_MODE_STA)!=ESP_OK||esp_wifi_start()!=ESP_OK)return false;wifi_initialized=true;}else esp_wifi_disconnect();atomic_store(&connected,false);wifi_config_t wc={0};memcpy(wc.sta.ssid,c->ssid,strlen(c->ssid));memcpy(wc.sta.password,c->password,strlen(c->password));wc.sta.threshold.authmode=WIFI_AUTH_OPEN;if(esp_wifi_set_config(WIFI_IF_STA,&wc)!=ESP_OK||esp_wifi_connect()!=ESP_OK)return false;for(int k=0;k<100&&!wifi_ready();k++)vTaskDelay(pdMS_TO_TICKS(200));return wifi_ready();}
bool submit(job_kind_t kind,const char*prompt){if(!jobs)return false;job_t j={.kind=kind,.cfg=config_copy()};snprintf(j.prompt,sizeof j.prompt,"%s",prompt?prompt:"");xSemaphoreTake(state_mutex,portMAX_DELAY);if(busy){xSemaphoreGive(state_mutex);return false;}busy=true;strcpy(current_state,"QUEUED");xSemaphoreGive(state_mutex);if(xQueueSend(jobs,&j,0)!=pdTRUE){report("READY","Unable to queue task.",false);return false;}return true;}
static void reply(const settings_t*s,const char*text,bool speak){if(speak&&s->speak&&board_audio_ready()&&!media_active()&&wifi_ready()&&local_ip(s->host)){report("SPEAKING",text,true);ai_speak(s,text);}report(confirmation_pending()?"CONFIRM":waiting_for_selection?"CHOOSE MUSIC":"READY",text,false);}
static void greet(const settings_t*s){unsigned x=esp_random()%3;if(x==last_greeting)x=(x+1)%3;last_greeting=x;reply(s,s->polish?greetings_pl[x]:greetings[x],true);}
static void cancel_confirmation(void){atomic_store(&pending,false);confirmation_deadline=0;}
static bool confirm(const settings_t*s,bool yes,char*out,size_t cap){if(!confirmation_pending()||esp_timer_get_time()>confirmation_deadline){cancel_confirmation();snprintf(out,cap,"No pending action.");return false;}cancel_confirmation();if(!yes){snprintf(out,cap,"Cancelled. Nothing was started.");return true;}bool ok=media_select(s,0);snprintf(out,cap,ok?"Starting music.":"Unable to start music. Check the selected source.");return ok;}
static bool ensure_network(const settings_t*s){return wifi_ready()||wifi_start(s);}
static bool prepare_music(const settings_t*s,library_kind_t k,const char*q,char*out,size_t cap){if(!*q){waiting_for_selection=true;requested_kind=k;snprintf(out,cap,k==LIB_PLAYLISTS?"Which playlist would you like? Say its name or use the library.":"Which song or artist would you like? Say its name or use the library.");return true;}waiting_for_selection=false;if(!media_load(s,k,q,0)){snprintf(out,cap,"Music source unavailable. Check SD card or companion settings.");return false;}char first[96];if(!media_first(first,sizeof first)){snprintf(out,cap,"No matching music. Try another title.");return false;}atomic_store(&pending,true);confirmation_deadline=esp_timer_get_time()+60*1000000LL;snprintf(out,cap,"Play %s? Choose Yes or No, or select a different item in the music library.",first);return true;}
static bool command(const settings_t*s,const command_t*c,char*out,size_t cap,bool *vision){settings_t next=*s;bool changed=false;switch(c->kind){
 case CMD_NONE:return false;
 case CMD_VOLUME:case CMD_MUTE:next.volume=c->kind==CMD_MUTE?0:c->value==101?s->volume+10:c->value==-1?s->volume-10:c->value; if(next.volume>100)next.volume=100;if(next.volume<0)next.volume=0;changed=true;snprintf(out,cap,"Volume: %d percent.",next.volume);break;
 case CMD_BRIGHTNESS:next.brightness=c->value==101?s->brightness+10:c->value==-1?s->brightness-10:c->value;if(next.brightness>100)next.brightness=100;if(next.brightness<10)next.brightness=10;changed=true;snprintf(out,cap,"Brightness: %d percent.",next.brightness);break;
 case CMD_WAKE_ON:case CMD_WAKE_OFF:next.wake_enabled=c->kind==CMD_WAKE_ON;changed=true;snprintf(out,cap,"Wake phrase %s.",next.wake_enabled?"enabled":"disabled");break;
 case CMD_CLOCK:{visual_clear();char clock[20];if(wifi_ready()&&!companion_clock(s))weather_time_sync();clock_text(clock,sizeof clock);if(!strcmp(clock,"--:--")){snprintf(out,cap,"Clock not synchronized. Check Internet time or configure the local companion.");break;}visual_clock();snprintf(out,cap,"It is %s.",clock);break;}
 case CMD_WEATHER:weather_show(s,out,cap);break;
 case CMD_DASHBOARD:visual_clear();companion_dashboard(s,out,cap);break;
 case CMD_PICTURE:visual_clear();if(c->argument[0])companion_picture(s,c->argument,out,cap);else snprintf(out,cap,"Which picture? Say show picture followed by its name.");break;
 case CMD_VISION:*vision=true;return true;
 case CMD_PLAY:case CMD_PLAYLIST:case CMD_SD:prepare_music(s,c->kind==CMD_SD?LIB_SD:c->kind==CMD_PLAYLIST?LIB_PLAYLISTS:LIB_TRACKS,c->argument,out,cap);break;
 case CMD_PAUSE:snprintf(out,cap,media_pause()?"Music paused.":"Music could not stop yet.");break;
 case CMD_RESUME:snprintf(out,cap,media_resume(s)?"Resuming music.":"No playable track selected.");break;
 case CMD_NEXT:case CMD_PREVIOUS:snprintf(out,cap,media_step(s,c->kind==CMD_NEXT?1:-1)?"Changing track.":"No playable track selected.");break;
 case CMD_TIMER:snprintf(out,cap,timer_set((unsigned)c->value)?"Timer set for %d seconds.":"Invalid timer.",c->value);break;
 case CMD_CANCEL_TIMER:timer_cancel();snprintf(out,cap,"Timer cancelled.");break;
 case CMD_YES:case CMD_NO:confirm(s,c->kind==CMD_YES,out,cap);break;
 default:return false;}
 if(changed){if(settings_save(&next)){board_brightness(next.brightness);board_volume(next.volume);}else snprintf(out,cap,"Settings could not be saved.");}return true;}
static void handle(job_t*j,char*answer){settings_t*s=&j->cfg;char question[ASK_MAX];snprintf(question,sizeof question,"%s",j->prompt);answer[0]=0;bool vision=j->kind==JOB_VISION;
 // A click on Talk or Vision always stops the music first. No automatic resume.
 if(j->kind==JOB_VOICE||vision||j->kind==JOB_CONNECT){if(!media_pause()){report("ERROR","Audio is still stopping. Please try again.",false);return;}}
 if(j->kind==JOB_CONNECT){cancel_confirmation();waiting_for_selection=false;report("CONNECTING","Connecting to your local network.",true);board_volume(s->volume);board_brightness(s->brightness);ai_clear_history();if(wifi_start(s)){companion_clock(s);report("CONNECTING","Loading weather for your location.",true);weather_show(s,answer,ANSWER_MAX);if(s->host[0])greet(s);else reply(s,answer[0]?answer:"Wi-Fi connected. LocalAI is optional for weather.",false);}else report("OFFLINE","Wi-Fi unavailable. Check network settings and C6 firmware.",false);return;}
 if(j->kind==JOB_PAUSE){reply(s,media_pause()?"Music paused.":"Unable to stop playback.",false);return;}
 if(j->kind==JOB_RESUME||j->kind==JOB_NEXT||j->kind==JOB_PREVIOUS){cancel_confirmation();waiting_for_selection=false;bool ok=j->kind==JOB_RESUME?media_resume(s):media_step(s,j->kind==JOB_NEXT?1:-1);reply(s,ok?"Music playback started.":"No playable track selected.",false);return;}
 if(j->kind==JOB_SD||j->kind==JOB_LIBRARY){cancel_confirmation();waiting_for_selection=false;library_kind_t k=j->kind==JOB_SD?LIB_SD:!strncmp(j->prompt,"playlists",9)?LIB_PLAYLISTS:LIB_TRACKS;const char*p=strchr(j->prompt,':');unsigned off=p?(unsigned)strtoul(p+1,NULL,10):0;bool ok=media_load(s,k,"",off);reply(s,ok?"Library refreshed. Select a track or playlist.":"Music library unavailable.",false);return;}
 if(j->kind==JOB_SELECT){cancel_confirmation();waiting_for_selection=false;reply(s,media_select(s,(unsigned)strtoul(j->prompt,NULL,10))?"Starting playback.":"Unable to play that item.",false);return;}
 if(j->kind==JOB_YES||j->kind==JOB_NO){confirm(s,j->kind==JOB_YES,answer,ANSWER_MAX);reply(s,answer,true);return;}
 if(j->kind==JOB_CLEAR){cancel_confirmation();waiting_for_selection=false;ai_clear_history();visual_clear();reply(s,"Conversation cleared.",false);return;}
 if(j->kind==JOB_CLOCK||j->kind==JOB_WEATHER||j->kind==JOB_DASHBOARD){if(j->kind!=JOB_WEATHER)visual_clear();if(j->kind==JOB_DASHBOARD&&!wifi_ready()){reply(s,"Connect Wi-Fi to read local services.",false);return;}command_t c={.kind=j->kind==JOB_CLOCK?CMD_CLOCK:j->kind==JOB_WEATHER?CMD_WEATHER:CMD_DASHBOARD};command(s,&c,answer,ANSWER_MAX,&vision);reply(s,answer,false);return;}
 if(!s->host[0]){report("SETUP","Configure LocalAI in Settings to use voice or vision.",false);return;}
 if(!ensure_network(s)){report("OFFLINE","No local Wi-Fi connection. Open Settings.",false);return;}
 if(j->kind==JOB_HEALTH){report("CHECKING","Checking LocalAI model list.",true);bool ok=ai_health(s,answer,ANSWER_MAX);report(ok?"READY":"ERROR",answer,false);return;}
 if(j->kind==JOB_VOICE){visual_clear();report("LISTENING","Speak now. Microphone active for five seconds.",true);size_t n=0;uint8_t*w=board_record(&n);if(!w){report("ERROR","Microphone unavailable.",false);return;}report("TRANSCRIBING","Recognizing speech on your local server.",true);bool ok=ai_transcribe(s,w,n,question,sizeof question);free(w);if(!ok||!question[0]){report("ERROR","No transcription. Check the speech model.",false);return;}}
 if(!vision&&question[0]){command_t c=parse_command(question);if(confirmation_pending()&&c.kind!=CMD_YES&&c.kind!=CMD_NO){cancel_confirmation();}if(waiting_for_selection&&c.kind==CMD_NONE){prepare_music(s,requested_kind,question,answer,ANSWER_MAX);reply(s,answer,true);return;}waiting_for_selection=false;if(command(s,&c,answer,ANSWER_MAX,&vision)&&!vision){settings_t updated=config_copy();reply(&updated,answer,true);return;}}
 uint8_t*image=NULL;size_t image_len=0;if(vision){report("CAMERA ACTIVE","Capturing one frame. No continuous stream.",true);image=board_snapshot(&image_len);if(!image){report("ERROR","Camera capture failed. Check hardware revision and sensor.",false);return;}if(!question[0])snprintf(question,sizeof question,"%s",s->polish?"Co widzisz? Opisz przedmioty.":"What do you see? Describe the visible objects.");}
 if(!question[0]){free(image);reply(s,"No question recognized.",false);return;}
 report("THINKING",question,true);visual_clear();bool ok=ai_chat(s,question,image,image_len,answer,ANSWER_MAX);free(image);if(!ok){report("ERROR",answer[0]?answer:"Local model request failed.",false);return;}reply(s,answer,true);
}
static bool queued(void){return uxQueueMessagesWaiting(jobs)>0;}
static void worker(void*a){(void)a;job_t j;char*answer=malloc(ANSWER_MAX);if(!answer){report("ERROR","Insufficient memory.",false);vTaskDelete(NULL);return;}int64_t last_wake=0,last_sync=0;for(;;){if(xQueueReceive(jobs,&j,pdMS_TO_TICKS(150))==pdTRUE){handle(&j,answer);continue;}
 settings_t s=config_copy();int64_t now=esp_timer_get_time();if(confirmation_pending()&&now>confirmation_deadline){cancel_confirmation();if(!queued())report("READY","Confirmation expired.",false);}
 if(!queued()&&timer_due()){report("TIMER","Your timer has expired.",false);/* Visual alert only; never interrupt music. */}
 if(wifi_ready()&&s.companion_token[0]&&!media_active()&&!atomic_load(&wake_suspended)&&now-last_sync>900000000LL){last_sync=now;if(!queued())companion_clock(&s);}
 if(!queued()&&!atomic_load(&wake_suspended)&&!confirmation_pending()&&!waiting_for_selection&&visual_weather_active())weather_auto_refresh(&s);
 if(!s.host[0]||!s.wake_enabled||!wifi_ready()||!board_audio_ready()||media_active()||atomic_load(&wake_suspended)||confirmation_pending()||queued())continue;
 // Privacy: only enabled in settings; short chunks with energy gate. No wake capture during music, TTS, or settings.
 if (now - last_wake < 200000LL) {
     continue;
 }
 last_wake = now;
 size_t n=0;unsigned energy=0;uint8_t*w=board_record_seconds(&n,2,&energy);if(!w)continue;if(energy<120||queued()||media_active()||atomic_load(&wake_suspended)){free(w);continue;}char phrase[ASK_MAX]={0};bool found=ai_transcribe_wake(&s,w,n,phrase,sizeof phrase)&&wake_match(phrase,s.wake_phrase);free(w);if(found&&!queued()&&!atomic_load(&wake_suspended)&&!media_active()){if(submit(JOB_VOICE,NULL))continue;}
 }}
static void log_boot_heap(const char *stage)
{
    const uint32_t dma_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    ESP_LOGI(TAG, "%s: internal DMA free=%u largest=%u, PSRAM free=%u",
             stage, (unsigned)heap_caps_get_free_size(dma_caps),
             (unsigned)heap_caps_get_largest_free_block(dma_caps),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

// Retained across a software panic/watchdog reset, not written to flash.
// A manual reset or power cycle retries normal boot.
#define UI_STARTING_MAGIC UINT32_C(0x48454330)
RTC_NOINIT_ATTR static volatile uint32_t ui_starting_marker;
static bool ui_startup_recovery(esp_reset_reason_t reason, uint32_t marker)
{
    return marker == UI_STARTING_MAGIC &&
           (reason == ESP_RST_PANIC || reason == ESP_RST_TASK_WDT ||
            reason == ESP_RST_INT_WDT || reason == ESP_RST_WDT);
}

void app_main(void)
{
    const esp_reset_reason_t reset_reason = esp_reset_reason();
    const bool recover_ui = ui_startup_recovery(reset_reason, ui_starting_marker);
    ui_starting_marker = 0;
    ESP_LOGI(TAG, "Reset reason=%d; UI recovery=%s", (int)reset_reason, recover_ui ? "yes" : "no");
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "============================================================");
    ESP_LOGI(TAG, "Hector %s boot: DHE04107D PCB V1.1, ESP32-P4 pre-v3 silicon", app->version);
    log_boot_heap("app_main reached after early Hosted initialization");
    ESP_LOGI(TAG, "Stage 1/7: initialize the display before optional peripherals");

    esp_err_t e = board_display_init();
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "FATAL stage 1/7: display initialization failed: %s", esp_err_to_name(e));
        ESP_LOGE(TAG, "The panel cannot show diagnostics. Capture this UART log after RESET.");
        return;
    }

    // Follow Elecrow's proven P4 order: initialize the panel, enable the
    // backlight independently, then build the LVGL interface. A UI or touch
    // failure must never leave the backlight permanently disabled.
    board_brightness(25);
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_LOGI(TAG, "Stage 2/7: backlight enabled at recovery brightness");

    if (!ui_boot_splash("Display online. Preparing local storage...")) {
        board_brightness(100);
        ESP_LOGE(TAG, "FATAL stage 2/7: first LVGL screen could not be created");
        ESP_LOGE(TAG, "Backlight remains enabled so a panel-power fault is visible.");
        return;
    }
    // The LVGL port owns the flush task. Give it enough time to render the
    // lightweight splash before increasing the brightness.
    vTaskDelay(pdMS_TO_TICKS(400));
    board_brightness(80);
    ESP_LOGI(TAG, "Stage 2/7: startup screen queued and backlight raised to 80 percent");

    if (recover_ui) {
        ui_boot_status("Previous UI startup failed. See UART0. Reset to retry.");
        ESP_LOGE(TAG, "UI recovery mode: skipping the full interface and optional services after a startup panic");
        return;
    }

    ui_boot_status("Loading local settings...");
    ESP_LOGI(TAG, "Stage 3/7: initialize NVS and application resources");
    e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs recovery: %s", esp_err_to_name(e));
        e = nvs_flash_erase();
        if (e == ESP_OK) e = nvs_flash_init();
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "NVS unavailable: %s. Continuing with safe defaults.", esp_err_to_name(e));
    }

    state_mutex = xSemaphoreCreateMutex();
    config_mutex = xSemaphoreCreateMutex();
    jobs = xQueueCreate(1, sizeof(job_t));
    if (!state_mutex || !config_mutex || !jobs) {
        ui_boot_status("Startup memory allocation failed. See UART log.");
        ESP_LOGE(TAG, "FATAL stage 3/7: unable to allocate startup resources");
        return;
    }

    settings_load();
    visual_init();
    media_init();

    ui_boot_status("Building the Hector interface...");
    ESP_LOGI(TAG, "Stage 4/7: create the full user interface");
    ui_starting_marker = UI_STARTING_MAGIC;
    if (!ui_init()) {
        ui_starting_marker = 0;
        ui_boot_status("UI could not be created. See UART0.");
        ESP_LOGE(TAG, "FATAL stage 4/7: UI creation failed");
        return;
    }
    // Wait for an actual LVGL render event, not just successful object creation.
    for (unsigned attempt = 0; attempt < 100 && !ui_home_rendered(); ++attempt) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!ui_home_rendered()) {
        ESP_LOGE(TAG, "FATAL stage 4/7: no home render-ready event within 5 seconds; optional services not started");
        return;
    }
    // Keep the marker armed briefly while the first refresh and timers finish.
    vTaskDelay(pdMS_TO_TICKS(500));
    ui_starting_marker = 0;
    board_brightness(settings.brightness);
    ESP_LOGI(TAG, "Stage 4/7 complete: home initialized at brightness %d", settings.brightness);

    ESP_LOGI(TAG, "Stage 5/7: initialize GT911 touch independently");
    e = board_touch_init();
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "Touch unavailable: %s. Display remains active.", esp_err_to_name(e));
        report("TOUCH OFFLINE", "The screen is running, but GT911 touch did not initialize. See UART log.", false);
    }

    ESP_LOGI(TAG, "Stage 6/7: initialize optional audio and microSD");
    e = board_audio_init();
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "Audio unavailable: %s. Continuing with the graphical interface.", esp_err_to_name(e));
    }
    board_volume(settings.volume);
    if (!media_sd_mount()) {
        ESP_LOGI(TAG, "microSD not mounted; continuing without local SD media");
    }

    log_boot_heap("peripherals initialized");
    ESP_LOGI(TAG, "Stage 7/7: start assistant worker and optional network connection");
    if (xTaskCreate(worker, "hector", 20480, NULL, 5, NULL) != pdPASS) {
        report("ERROR", "Could not create assistant worker.", false);
        ESP_LOGE(TAG, "FATAL stage 7/7: could not create assistant worker");
        return;
    }

    ESP_LOGI(TAG, "Hector UI ready. Display, touch, audio and network failures are now isolated.");
    ESP_LOGI(TAG, "============================================================");
    if (settings_valid(&settings)) {
        submit(JOB_CONNECT, NULL);
    } else {
        report("SETUP", "Open Settings to connect to Wi-Fi. LocalAI is optional for weather; SD playback can work offline.", false);
    }
}
