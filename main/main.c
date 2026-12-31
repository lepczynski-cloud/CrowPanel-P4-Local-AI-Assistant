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
#include "esp_http_server.h"
#include "esp_mac.h"
settings_t settings;
static QueueHandle_t jobs,urgent_jobs;
static SemaphoreHandle_t state_mutex,config_mutex;
static char current_state[64]="BOOT",current_text[ANSWER_MAX]="Initializing Hector.";
static bool busy=false,wifi_initialized=false;
static atomic_bool connected,wake_suspended,setup_ap_on;
typedef enum { CONFIRM_NONE=0, CONFIRM_RESUME_MUSIC, CONFIRM_PHOTO, CONFIRM_WEATHER_DEFAULT } confirm_action_t;
static atomic_int pending_action;
static uint8_t *pending_photo;
static size_t pending_photo_size;
static bool waiting_weather_city, resume_after_photo;
static int64_t weather_city_deadline;
static esp_netif_t *wifi_sta_netif,*wifi_ap_netif;
static httpd_handle_t setup_httpd;
static char setup_ap_ssid[33]="Hector-Setup";
static const char setup_ap_password[]="hector1234";
static int64_t confirmation_deadline;
static atomic_bool camera_preview_requested, camera_preview_running;
static const char*TAG="hector";
static unsigned last_greeting=99;
static const char*greetings[]={"Hector online. How may I assist?","All systems ready. Your move.","Good to see you. Ready when you are."};
static const char*greetings_pl[]={"Hector gotowy. W czym moge pomoc?","Wszystkie systemy gotowe. Czekam na polecenia.","Dobrze cie widziec. Jestem do dyspozycji."};
static void copy_text(char *dst,size_t cap,const char *src)
{
    if(!dst||cap==0)return;
    if(!src)src="";
    size_t n=0;
    while(n+1<cap&&src[n]){dst[n]=src[n];n++;}
    dst[n]=0;
}
static bool text_fits(const char *src,size_t cap)
{
    if(!src||cap==0)return false;
    size_t n=0;
    while(n<cap&&src[n])n++;
    return n<cap;
}
void report(const char*s,const char*t,bool b){xSemaphoreTake(state_mutex,portMAX_DELAY);copy_text(current_state,sizeof current_state,s);if(t)copy_text(current_text,sizeof current_text,t);busy=b;xSemaphoreGive(state_mutex);}
void state_read(char*s,char*t,bool*b){xSemaphoreTake(state_mutex,portMAX_DELAY);strcpy(s,current_state);strcpy(t,current_text);*b=busy;xSemaphoreGive(state_mutex);}
void wake_suspend(bool s){atomic_store(&wake_suspended,s);}
bool confirmation_pending(void){return atomic_load(&pending_action)!=CONFIRM_NONE;}
bool photo_confirmation_pending(void){return atomic_load(&pending_action)==CONFIRM_PHOTO;}
bool resume_confirmation_pending(void){return atomic_load(&pending_action)==CONFIRM_RESUME_MUSIC;}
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
static bool printable_string(const char *s, size_t max_len)
{
    if (!s || strlen(s) >= max_len) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        if (*p < 32U || *p == 127U) return false;
    }
    return true;
}
static bool safe_share_name(const char *s)
{
    if (!s || !*s || strlen(s) >= sizeof(settings.nas_share) || !strcmp(s,".") || !strcmp(s,"..")) return false;
    for (const unsigned char *p=(const unsigned char*)s; *p; ++p) {
        if (*p<32U || *p==127U || *p=='/' || *p=='\\' || *p==':') return false;
    }
    return true;
}
static bool safe_folder_list(const char *s)
{
    if (!s || strlen(s) >= sizeof(settings.nas_folders) || strstr(s,"..")) return false;
    for (const unsigned char *p=(const unsigned char*)s; *p; ++p) {
        if (*p<32U || *p==127U || *p=='\\') return false;
    }
    return true;
}
bool settings_valid(const settings_t*c){
 if(!c||!printable_string(c->ssid,sizeof c->ssid)||!printable_string(c->password,sizeof c->password)||
    !printable_string(c->token,sizeof c->token)||!printable_string(c->companion_token,sizeof c->companion_token)||
    !printable_string(c->nas_user,sizeof c->nas_user)||!printable_string(c->nas_password,sizeof c->nas_password))return false;
 if((c->host[0]&&!local_ip(c->host))||!c->port[0]||(c->companion_host[0]&&!local_ip(c->companion_host))||
    (c->weather_host[0]&&!local_ip(c->weather_host))||(c->nas_host[0]&&!local_ip(c->nas_host)))return false;
 for(const char*p=c->port;*p;p++)if(*p<'0'||*p>'9')return false;
 if(strlen(c->weather_city)<2||!printable_string(c->weather_city,sizeof c->weather_city))return false;
 if(c->weather_country[0]&&(strlen(c->weather_country)!=2||!ascii_letter(c->weather_country[0])||!ascii_letter(c->weather_country[1])))return false;
 if(c->nas_host[0]&&!safe_share_name(c->nas_share))return false;
 if(!safe_folder_list(c->nas_folders))return false;
 if(c->camera_brightness<0||c->camera_brightness>100||c->camera_contrast<0||c->camera_contrast>100||c->camera_saturation<0||c->camera_saturation>100)return false;
 long p=strtol(c->port,NULL,10);char phrase[96];normalize(c->wake_phrase,phrase,sizeof phrase);
 return p>0&&p<=65535&&c->ssid[0]&&(!c->host[0]||c->chat[0])&&c->volume>=0&&c->volume<=100&&
        c->brightness>=10&&c->brightness<=100&&(!c->wake_enabled||phrase[0])&&c->timezone[0];
}
// Exact binary layout used by v0.3.2 before camera and QNAP settings were added.
typedef struct {
    char ssid[33], password[65], host[16], port[6], token[128];
    char chat[96], vision[96], stt[96], tts[96], voice[64];
    bool speak, polish;
    int volume, brightness;
    char wake_phrase[48], companion_host[16], companion_token[128];
    char weather_host[16];
    char timezone[80];
    bool wake_enabled;
    char weather_city[64], weather_country[3];
} settings_v4_t;
// Migrate settings written by releases which still stored obsolete weather
// credentials. Those credentials are deliberately discarded.
typedef struct {
    char ssid[33], password[65], host[16], port[6], token[128];
    char chat[96], vision[96], stt[96], tts[96], voice[64];
    bool speak, polish;
    int volume, brightness;
    char wake_phrase[48], companion_host[16], companion_token[128];
    char weather_host[16];
    char weather_token[128], weather_user[33], weather_password[65];
    char timezone[80];
    bool wake_enabled;
    char weather_city[64], weather_country[3];
} legacy_settings_v3_t;
typedef struct {char ssid[33],password[65],host[16],port[6],token[128];char chat[96],vision[96],stt[96],tts[96],voice[64];bool speak,polish;int volume,brightness;} old_settings_t;
static void settings_defaults(settings_t *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
    copy_text(s->port, sizeof s->port, "8080");
    copy_text(s->chat, sizeof s->chat, "gemma-4-e2b-it-qat-q4_0");
    copy_text(s->vision, sizeof s->vision, "moondream2-20250414");
    copy_text(s->stt, sizeof s->stt, "whisper-1");
    copy_text(s->tts, sizeof s->tts, "pocket-tts");
    copy_text(s->voice, sizeof s->voice, "alba");
    s->speak = true;
    s->volume = 55;
    s->brightness = 80;
    copy_text(s->wake_phrase, sizeof s->wake_phrase, "Hey Hector");
    copy_text(s->timezone, sizeof s->timezone, "CET-1CEST,M3.5.0,M10.5.0/3");
    s->wake_enabled = false;
    copy_text(s->weather_city, sizeof s->weather_city, "Poznan");
    copy_text(s->weather_country, sizeof s->weather_country, "PL");
    s->camera_brightness = 50;
    s->camera_contrast = 50;
    s->camera_saturation = 50;
    s->camera_hflip = false;
    s->camera_vflip = false;
    s->music_network_default = true;
    s->music_shuffle = false;
}

static void migrate_v4(settings_t *dst, const settings_v4_t *old)
{
    settings_defaults(dst);
#define CPY(field) copy_text(dst->field, sizeof dst->field, old->field)
    CPY(ssid); CPY(password); CPY(host); CPY(port); CPY(token);
    CPY(chat); CPY(vision); CPY(stt); CPY(tts); CPY(voice);
    CPY(wake_phrase); CPY(companion_host); CPY(companion_token);
    CPY(weather_host); CPY(timezone); CPY(weather_city); CPY(weather_country);
#undef CPY
    dst->speak = old->speak;
    dst->polish = old->polish;
    dst->volume = old->volume;
    dst->brightness = old->brightness;
    dst->wake_enabled = old->wake_enabled;
}

static void migrate_legacy(settings_t *dst, const legacy_settings_v3_t *old, bool has_location)
{
    settings_defaults(dst);
#define CPY(field) copy_text(dst->field, sizeof dst->field, old->field)
    CPY(ssid); CPY(password); CPY(host); CPY(port); CPY(token);
    CPY(chat); CPY(vision); CPY(stt); CPY(tts); CPY(voice);
    CPY(wake_phrase); CPY(companion_host); CPY(companion_token);
    CPY(weather_host); CPY(timezone);
#undef CPY
    if (has_location) {
        copy_text(dst->weather_city, sizeof dst->weather_city, old->weather_city);
        copy_text(dst->weather_country, sizeof dst->weather_country, old->weather_country);
    }
    dst->speak = old->speak;
    dst->polish = old->polish;
    dst->volume = old->volume;
    dst->brightness = old->brightness;
    dst->wake_enabled = old->wake_enabled;
}

static void persist_migrated_settings(void)
{
    nvs_handle_t handle;
    if (nvs_open("desk_ai", NVS_READWRITE, &handle) != ESP_OK) return;
    if (nvs_set_blob(handle, "settings_v5", &settings, sizeof settings) == ESP_OK) {
        (void)nvs_commit(handle);
    }
    nvs_close(handle);
}

// Separate key: preserve settings_v5 layout and avoid another NVS migration.
static atomic_uint voice_shape = (100U << 8) | 0U;
int voice_pitch_get(void){return (int)(atomic_load(&voice_shape)>>8);}
int voice_warmth_get(void){return (int)(atomic_load(&voice_shape)&255U);}
static void voice_profile_load(void)
{
    nvs_handle_t n;uint16_t v=0;
    if(nvs_open("desk_ai",NVS_READONLY,&n)!=ESP_OK)return;
    if(nvs_get_u16(n,"voice_shape",&v)==ESP_OK&&(v>>8)>=80&&(v>>8)<=110&&(v&255U)<=100)atomic_store(&voice_shape,v);
    nvs_close(n);
}
bool voice_profile_save(int pitch,int warmth)
{
    if(pitch<80||pitch>110||warmth<0||warmth>100)return false;
    uint16_t v=(uint16_t)((unsigned)pitch<<8)|(uint16_t)warmth;
    if(v==atomic_load(&voice_shape))return true;
    nvs_handle_t n;if(nvs_open("desk_ai",NVS_READWRITE,&n)!=ESP_OK)return false;
    bool ok=nvs_set_u16(n,"voice_shape",v)==ESP_OK&&nvs_commit(n)==ESP_OK;
    nvs_close(n);if(ok)atomic_store(&voice_shape,v);return ok;
}

void settings_load(void)
{
    settings_defaults(&settings);

    /*
     * settings_t grew to more than 1.5 KiB after camera, microSD and QNAP
     * support was added. The old implementation placed the current structure,
     * several legacy structures and migration return values on the 8 KiB main
     * task stack at the same time. Updating a device with an existing v4/v3
     * NVS blob could therefore overflow the stack immediately after the boot
     * animation. Keep all migration scratch data in PSRAM instead.
     */
    settings_t *candidate = heap_caps_calloc(1, sizeof(*candidate),
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    void *blob = heap_caps_calloc(1, sizeof(settings_t),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!candidate || !blob) {
        heap_caps_free(candidate);
        heap_caps_free(blob);
        ESP_LOGW(TAG, "Settings migration scratch allocation failed; using safe defaults");
        setenv("TZ", settings.timezone, 1);
        tzset();
        return;
    }

    bool loaded = false;
    bool migrated = false;
    nvs_handle_t handle;
    if (nvs_open("desk_ai", NVS_READONLY, &handle) == ESP_OK) {
        size_t size = sizeof(*candidate);
        memset(candidate, 0, sizeof(*candidate));
        if (nvs_get_blob(handle, "settings_v5", candidate, &size) == ESP_OK &&
            size == sizeof(*candidate) && settings_valid(candidate)) {
            settings = *candidate;
            loaded = true;
            ESP_LOGI(TAG, "Loaded settings_v5 from NVS");
        }

        if (!loaded) {
            settings_v4_t *old = (settings_v4_t *)blob;
            memset(blob, 0, sizeof(settings_t));
            size = sizeof(*old);
            if (nvs_get_blob(handle, "settings_v4", old, &size) == ESP_OK && size == sizeof(*old)) {
                migrate_v4(candidate, old);
                if (settings_valid(candidate)) {
                    settings = *candidate;
                    loaded = true;
                    migrated = true;
                    ESP_LOGI(TAG, "Migrated settings_v4 to settings_v5");
                }
            }
        }

        if (!loaded) {
            legacy_settings_v3_t *old = (legacy_settings_v3_t *)blob;
            memset(blob, 0, sizeof(settings_t));
            size = sizeof(*old);
            if (nvs_get_blob(handle, "settings_v3", old, &size) == ESP_OK && size == sizeof(*old)) {
                migrate_legacy(candidate, old, true);
                if (settings_valid(candidate)) {
                    settings = *candidate;
                    loaded = true;
                    migrated = true;
                    ESP_LOGI(TAG, "Migrated settings_v3 to settings_v5");
                }
            }
        }

        if (!loaded) {
            legacy_settings_v3_t *old = (legacy_settings_v3_t *)blob;
            memset(blob, 0, sizeof(settings_t));
            size = sizeof(*old);
            const size_t prefix = offsetof(legacy_settings_v3_t, weather_city);
            if (nvs_get_blob(handle, "settings_v2", old, &size) == ESP_OK &&
                size >= prefix && size <= prefix + 3U) {
                migrate_legacy(candidate, old, false);
                if (settings_valid(candidate)) {
                    settings = *candidate;
                    loaded = true;
                    migrated = true;
                    ESP_LOGI(TAG, "Migrated settings_v2 to settings_v5");
                }
            }
        }

        if (!loaded) {
            old_settings_t *old = (old_settings_t *)blob;
            memset(blob, 0, sizeof(settings_t));
            size = sizeof(*old);
            if (nvs_get_blob(handle, "settings_v1", old, &size) == ESP_OK && size == sizeof(*old)) {
                settings_defaults(candidate);
                memcpy(candidate, old, sizeof(*old));
                if (settings_valid(candidate)) {
                    settings = *candidate;
                    loaded = true;
                    migrated = true;
                    ESP_LOGI(TAG, "Migrated settings_v1 to settings_v5");
                }
            }
        }
        nvs_close(handle);
    }

    heap_caps_free(candidate);
    heap_caps_free(blob);
    if (migrated) persist_migrated_settings();
    if (!loaded) ESP_LOGI(TAG, "No valid saved settings; using safe defaults");
    setenv("TZ", settings.timezone, 1);
    tzset();
}
bool settings_save(const settings_t*c){
 if(!settings_valid(c))return false;
 nvs_handle_t n;if(nvs_open("desk_ai",NVS_READWRITE,&n)!=ESP_OK)return false;
 bool ok=nvs_set_blob(n,"settings_v5",c,sizeof *c)==ESP_OK&&nvs_commit(n)==ESP_OK;nvs_close(n);
 if(ok){xSemaphoreTake(config_mutex,portMAX_DELAY);settings=*c;setenv("TZ",settings.timezone,1);tzset();xSemaphoreGive(config_mutex);}return ok;
}
void settings_get(settings_t*out){xSemaphoreTake(config_mutex,portMAX_DELAY);*out=settings;xSemaphoreGive(config_mutex);}
static settings_t config_copy(void){xSemaphoreTake(config_mutex,portMAX_DELAY);settings_t s=settings;xSemaphoreGive(config_mutex);return s;}
static void wifi_event(void*a,esp_event_base_t base,int32_t id,void*d){(void)a;(void)d;if(base==IP_EVENT&&id==IP_EVENT_STA_GOT_IP)atomic_store(&connected,true);else if(base==WIFI_EVENT&&id==WIFI_EVENT_STA_DISCONNECTED)atomic_store(&connected,false);}
bool wifi_ready(void){return atomic_load(&connected);}

static bool wifi_stack_init(void)
{
 if(wifi_initialized)return true;
 esp_err_t e=esp_netif_init();if(e!=ESP_OK&&e!=ESP_ERR_INVALID_STATE)return false;
 e=esp_event_loop_create_default();if(e!=ESP_OK&&e!=ESP_ERR_INVALID_STATE)return false;
 wifi_sta_netif=esp_netif_create_default_wifi_sta();
 wifi_ap_netif=esp_netif_create_default_wifi_ap();
 if(!wifi_sta_netif||!wifi_ap_netif)return false;
 wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();if(esp_wifi_init(&init)!=ESP_OK)return false;
 esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,wifi_event,NULL);
 esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,wifi_event,NULL);
 esp_wifi_set_storage(WIFI_STORAGE_RAM);
 if(esp_wifi_set_mode(WIFI_MODE_STA)!=ESP_OK||esp_wifi_start()!=ESP_OK)return false;
 wifi_initialized=true;return true;
}

typedef enum { FORM_FIELD_INVALID=-1, FORM_FIELD_MISSING=0, FORM_FIELD_OK=1 } form_field_result_t;
static bool url_decode_form(const char *src,char *dst,size_t cap)
{
 if(!src||!dst||cap==0)return false;
 size_t n=0;
 while(*src){
  unsigned char decoded;
  if(*src=='+'){decoded=' ';src++;}
  else if(*src=='%'){
   if(!src[1]||!src[2]||!isxdigit((unsigned char)src[1])||!isxdigit((unsigned char)src[2])){dst[0]=0;return false;}
   char h[3]={src[1],src[2],0};decoded=(unsigned char)strtoul(h,NULL,16);src+=3;
   if(decoded==0){dst[0]=0;return false;}
  }else decoded=(unsigned char)*src++;
  if(n+1>=cap){dst[0]=0;return false;}
  dst[n++]=(char)decoded;
 }
 dst[n]=0;
 return true;
}
static form_field_result_t form_value(const char *body,const char *key,char *out,size_t cap)
{
 char encoded[1024];
 esp_err_t err=httpd_query_key_value(body,key,encoded,sizeof encoded);
 if(err==ESP_ERR_NOT_FOUND){if(cap)out[0]=0;return FORM_FIELD_MISSING;}
 if(err!=ESP_OK||!url_decode_form(encoded,out,cap)){if(cap)out[0]=0;return FORM_FIELD_INVALID;}
 return FORM_FIELD_OK;
}
static bool form_assign_text(const char *body,const char *key,char *dst,size_t cap,bool preserve_on_empty)
{
 char value[512];
 form_field_result_t result=form_value(body,key,value,sizeof value);
 if(result==FORM_FIELD_MISSING)return true;
 if(result!=FORM_FIELD_OK||!text_fits(value,cap))return false;
 if(preserve_on_empty&&!value[0])return true;
 copy_text(dst,cap,value);
 return true;
}
static void html_escape(const char *src,char *dst,size_t cap)
{
 size_t n=0;if(!cap)return;
 for(;*src&&n+1<cap;src++){
  const char *r=NULL;switch(*src){case '&':r="&amp;";break;case '<':r="&lt;";break;case '>':r="&gt;";break;case '"':r="&quot;";break;case '\'':r="&#39;";break;default:dst[n++]=*src;continue;}
  size_t z=strlen(r);if(n+z>=cap)break;memcpy(dst+n,r,z);n+=z;
 }
 dst[n]=0;
}
static esp_err_t setup_get(httpd_req_t *req)
{
 settings_t c=config_copy();
 char ssid[96],host[64],port[32],city[160],country[16],station[64],companion[64];
 char nas_host[64],nas_share[160],nas_user[160],nas_folders[600];
 html_escape(c.ssid,ssid,sizeof ssid);html_escape(c.host,host,sizeof host);html_escape(c.port,port,sizeof port);
 html_escape(c.weather_city,city,sizeof city);html_escape(c.weather_country,country,sizeof country);html_escape(c.weather_host,station,sizeof station);
 html_escape(c.companion_host,companion,sizeof companion);
 html_escape(c.nas_host,nas_host,sizeof nas_host);html_escape(c.nas_share,nas_share,sizeof nas_share);html_escape(c.nas_user,nas_user,sizeof nas_user);html_escape(c.nas_folders,nas_folders,sizeof nas_folders);
 char *page=malloc(16384);if(!page)return ESP_ERR_NO_MEM;
 int n=snprintf(page,16384,
 "<!doctype html><html><head><meta name=viewport content='width=device-width,initial-scale=1'><title>Hector setup</title>"
 "<style>body{margin:0;background:#091322;color:#eef8ff;font:16px system-ui}main{max-width:720px;margin:auto;padding:28px}h1{color:#66e4ee}section{background:#122238;border:1px solid #2b405b;border-radius:20px;padding:22px;margin:18px 0}label{display:block;margin:14px 0 6px;color:#a0b9d1}input{width:100%%;box-sizing:border-box;padding:13px;border-radius:10px;border:1px solid #345975;background:#07111e;color:white;font-size:16px}.check{display:flex;gap:10px;align-items:center}.check input{width:auto}button{width:100%%;padding:15px;margin-top:22px;border:0;border-radius:12px;background:#1f7180;color:white;font-size:18px;font-weight:700}.note{color:#a0b9d1;line-height:1.5}</style></head><body><main>"
 "<h1>Hector setup</h1><p class=note>Configure Wi-Fi, local AI, weather and optional QNAP music. Weather uses Open-Meteo without API keys, logins or tokens.</p>"
 "<form method=post action=/save><section><h2>Wi-Fi</h2><label>Network name</label><input name=ssid maxlength=32 required value=\"%s\"><label>Password</label><input name=password type=password maxlength=64 placeholder='Leave unchanged if already saved'></section>"
 "<section><h2>Local AI</h2><label>LocalAI private IPv4</label><input name=host maxlength=15 value=\"%s\"><label>Port</label><input name=port inputmode=numeric maxlength=5 value=\"%s\"><label>Hector companion IPv4 (blank = LocalAI host)</label><input name=companion maxlength=15 value=\"%s\"><label>Companion access token</label><input name=ctoken type=password maxlength=127 placeholder='Leave unchanged if already saved'></section>"
 "<section><h2>Weather</h2><label>City or postal code</label><input name=city maxlength=63 required value=\"%s\"><label>Country code</label><input name=country maxlength=2 value=\"%s\"><label>Local station IPv4 (optional)</label><input name=station maxlength=15 value=\"%s\"><p class=note>The local station is read anonymously from /api/status. When unavailable, Hector automatically uses Open-Meteo.</p></section>"
 "<section><h2>QNAP / network music</h2><label>QNAP private IPv4</label><input name=nas_host maxlength=15 value=\"%s\"><label>Shared folder name</label><input name=nas_share maxlength=63 value=\"%s\"><label>User</label><input name=nas_user maxlength=63 value=\"%s\"><label>Password</label><input name=nas_password type=password maxlength=64 placeholder='Leave unchanged if already saved'><label>Music folders, separated by semicolons</label><input name=nas_folders maxlength=255 value=\"%s\"><label class=check><input type=checkbox name=network_default %s>Use network music as the default source</label><label class=check><input type=checkbox name=shuffle %s>Shuffle playback by default</label><p class=note>Credentials are sent only to your local Hector companion over the trusted LAN. They are never sent to LocalAI or weather services.</p></section>"
 "<button type=submit>Save and connect</button></form><p class=note>Setup AP: %s<br>Address: http://192.168.4.1</p></main></body></html>",
 ssid,host,port,companion,city,country,station,nas_host,nas_share,nas_user,nas_folders,
 c.music_network_default?"checked":"",c.music_shuffle?"checked":"",setup_ap_ssid);
 if(n<0||n>=16384){free(page);return ESP_FAIL;}
 httpd_resp_set_type(req,"text/html");esp_err_t e=httpd_resp_send(req,page,n);free(page);return e;
}
static esp_err_t setup_save_post(httpd_req_t *req)
{
 if(req->content_len<=0||req->content_len>4096){httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid form");return ESP_FAIL;}
 char *body=calloc(1,(size_t)req->content_len+1);if(!body)return ESP_ERR_NO_MEM;
 int got=0;while(got<req->content_len){int r=httpd_req_recv(req,body+got,req->content_len-got);if(r<=0){free(body);return ESP_FAIL;}got+=r;}
 settings_t c=config_copy();
 bool fields_ok=
  form_assign_text(body,"ssid",c.ssid,sizeof c.ssid,false)&&
  form_assign_text(body,"password",c.password,sizeof c.password,true)&&
  form_assign_text(body,"host",c.host,sizeof c.host,false)&&
  form_assign_text(body,"port",c.port,sizeof c.port,false)&&
  form_assign_text(body,"companion",c.companion_host,sizeof c.companion_host,false)&&
  form_assign_text(body,"ctoken",c.companion_token,sizeof c.companion_token,true)&&
  form_assign_text(body,"city",c.weather_city,sizeof c.weather_city,false)&&
  form_assign_text(body,"country",c.weather_country,sizeof c.weather_country,false)&&
  form_assign_text(body,"station",c.weather_host,sizeof c.weather_host,false)&&
  form_assign_text(body,"nas_host",c.nas_host,sizeof c.nas_host,false)&&
  form_assign_text(body,"nas_share",c.nas_share,sizeof c.nas_share,false)&&
  form_assign_text(body,"nas_user",c.nas_user,sizeof c.nas_user,false)&&
  form_assign_text(body,"nas_password",c.nas_password,sizeof c.nas_password,true)&&
  form_assign_text(body,"nas_folders",c.nas_folders,sizeof c.nas_folders,false);
 if(!fields_ok){free(body);httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"A form field is malformed or longer than the allowed limit.");return ESP_FAIL;}
 for(size_t i=0;c.weather_country[i];i++)c.weather_country[i]=(char)toupper((unsigned char)c.weather_country[i]);
 c.music_network_default=strstr(body,"network_default=on")!=NULL;
 c.music_shuffle=strstr(body,"shuffle=on")!=NULL;
 free(body);
 if(!settings_save(&c)){httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Check Wi-Fi, private IPv4 addresses, port, QNAP share and weather location.");return ESP_FAIL;}
 board_camera_configure(c.camera_brightness,c.camera_contrast,c.camera_saturation,c.camera_hflip,c.camera_vflip);
 media_set_shuffle(c.music_shuffle);
 const char *ok="<!doctype html><meta name=viewport content='width=device-width'><body style='font:18px system-ui;background:#091322;color:#eef8ff;padding:30px'><h1 style='color:#66e4ee'>Saved</h1><p>Hector is reconnecting. The setup access point remains available until you stop it on the panel or restart.</p></body>";
 httpd_resp_set_type(req,"text/html");httpd_resp_sendstr(req,ok);submit(JOB_CONNECT,NULL);return ESP_OK;
}
static esp_err_t setup_redirect(httpd_req_t *req){httpd_resp_set_status(req,"302 Found");httpd_resp_set_hdr(req,"Location","/");return httpd_resp_send(req,NULL,0);}
static bool setup_server_start(void)
{
 if(setup_httpd)return true;
 httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();
 cfg.max_uri_handlers=8;
 cfg.stack_size=6144;
 if(httpd_start(&setup_httpd,&cfg)!=ESP_OK)return false;
 const httpd_uri_t root={.uri="/",.method=HTTP_GET,.handler=setup_get};
 const httpd_uri_t save={.uri="/save",.method=HTTP_POST,.handler=setup_save_post};
 const httpd_uri_t generate={.uri="/generate_204",.method=HTTP_GET,.handler=setup_redirect};
 const httpd_uri_t apple={.uri="/hotspot-detect.html",.method=HTTP_GET,.handler=setup_redirect};
 const httpd_uri_t ms={.uri="/connecttest.txt",.method=HTTP_GET,.handler=setup_redirect};
 if(httpd_register_uri_handler(setup_httpd,&root)!=ESP_OK||
    httpd_register_uri_handler(setup_httpd,&save)!=ESP_OK||
    httpd_register_uri_handler(setup_httpd,&generate)!=ESP_OK||
    httpd_register_uri_handler(setup_httpd,&apple)!=ESP_OK||
    httpd_register_uri_handler(setup_httpd,&ms)!=ESP_OK){
  httpd_stop(setup_httpd);
  setup_httpd=NULL;
  return false;
 }
 return true;
}
bool setup_ap_start(void)
{
 if(atomic_load(&setup_ap_on))return true;
 if(!wifi_stack_init())return false;
 uint8_t mac[6]={0};
 if(esp_read_mac(mac,ESP_MAC_WIFI_SOFTAP)!=ESP_OK)return false;
 snprintf(setup_ap_ssid,sizeof setup_ap_ssid,"Hector-Setup-%02X%02X",mac[4],mac[5]);
 wifi_config_t ap={0};
 size_t ap_ssid_len=strlen(setup_ap_ssid);
 size_t ap_password_len=strlen(setup_ap_password);
 if(ap_ssid_len==0||ap_ssid_len>sizeof ap.ap.ssid||ap_password_len>=sizeof ap.ap.password)return false;
 memcpy(ap.ap.ssid,setup_ap_ssid,ap_ssid_len);
 memcpy(ap.ap.password,setup_ap_password,ap_password_len+1);
 ap.ap.ssid_len=(uint8_t)ap_ssid_len;
 ap.ap.channel=6;
 ap.ap.max_connection=4;
 ap.ap.authmode=WIFI_AUTH_WPA2_PSK;
 ap.ap.pmf_cfg.required=false;
 wifi_mode_t mode=settings.ssid[0]?WIFI_MODE_APSTA:WIFI_MODE_AP;
 if(esp_wifi_set_mode(mode)!=ESP_OK||esp_wifi_set_config(WIFI_IF_AP,&ap)!=ESP_OK)return false;
 if(!setup_server_start())return false;
 atomic_store(&setup_ap_on,true);
 ESP_LOGI(TAG,"Setup AP ready: SSID=%s IP=192.168.4.1",setup_ap_ssid);
 return true;
}
void setup_ap_stop(void)
{
 if(setup_httpd){httpd_stop(setup_httpd);setup_httpd=NULL;}if(wifi_initialized)esp_wifi_set_mode(WIFI_MODE_STA);atomic_store(&setup_ap_on,false);ESP_LOGI(TAG,"Setup AP stopped");
}
bool setup_ap_active(void){return atomic_load(&setup_ap_on);}
void setup_ap_describe(char *out,size_t cap)
{
 if(!out||!cap)return;
 if(setup_ap_active())snprintf(out,cap,"Setup AP: %s / password %s / http://192.168.4.1",setup_ap_ssid,setup_ap_password);
 else snprintf(out,cap,"Setup AP is off");
}
bool wifi_start(const settings_t*c)
{
 if(!settings_valid(c)||!wifi_stack_init())return false;
 esp_wifi_disconnect();
 atomic_store(&connected,false);
 if(esp_wifi_set_mode(setup_ap_active()?WIFI_MODE_APSTA:WIFI_MODE_STA)!=ESP_OK)return false;
 wifi_config_t wc={0};
 memcpy(wc.sta.ssid,c->ssid,strlen(c->ssid));
 memcpy(wc.sta.password,c->password,strlen(c->password));
 wc.sta.threshold.authmode=WIFI_AUTH_OPEN;
 if(esp_wifi_set_config(WIFI_IF_STA,&wc)!=ESP_OK||esp_wifi_connect()!=ESP_OK)return false;
 for(int k=0;k<100&&!wifi_ready();k++){
  vTaskDelay(pdMS_TO_TICKS(200));
 }
 return wifi_ready();
}
static bool interrupt_job(job_kind_t kind)
{
    return kind==JOB_VOICE||kind==JOB_YES||kind==JOB_NO||kind==JOB_CLEAR||kind==JOB_CAMERA_STOP;
}
bool submit(job_kind_t kind,const char*prompt)
{
    if(!jobs)return false;
    job_t j={.kind=kind,.cfg=config_copy()};
    if(prompt&&!text_fits(prompt,sizeof j.prompt))return false;
    copy_text(j.prompt,sizeof j.prompt,prompt);
    xSemaphoreTake(state_mutex,portMAX_DELAY);
    if(busy){
        const bool interrupt=urgent_jobs&&board_voice_active()&&interrupt_job(kind);
        if(interrupt){
            board_voice_stop();
            copy_text(current_state,sizeof current_state,"INTERRUPTING");
            copy_text(current_text,sizeof current_text,"Stopping speech and accepting the new request.");
            xSemaphoreGive(state_mutex);
            return xQueueOverwrite(urgent_jobs,&j)==pdPASS;
        }
        xSemaphoreGive(state_mutex);
        return false;
    }
    busy=true;
    copy_text(current_state,sizeof current_state,"QUEUED");
    xSemaphoreGive(state_mutex);
    if(xQueueSend(jobs,&j,0)!=pdTRUE){report("READY","Unable to queue task.",false);return false;}
    return true;
}
static void reply(const settings_t*s,const char*text,bool speak)
{
    const char *state=confirmation_pending()?"CONFIRM":"READY";
    if(speak&&s->speak&&board_audio_ready()&&!media_active()&&wifi_ready()&&local_ip(s->host)){
        report("SPEAKING",text,true);
        if(!ai_speak(s,text)){
            char detail[ANSWER_MAX];
            snprintf(detail,sizeof detail,"%s\n\nVoice unavailable: %.160s",text,ai_last_error());
            ESP_LOGW(TAG,"TTS failed: %s",ai_last_error());
            report("VOICE OFFLINE",detail,false);
            return;
        }
    }
    report(state,text,false);
}
static void greet(const settings_t*s){unsigned x=esp_random()%3;if(x==last_greeting)x=(x+1)%3;last_greeting=x;reply(s,s->polish?greetings_pl[x]:greetings[x],false);}
static void cancel_confirmation(void){
    atomic_store(&pending_action,CONFIRM_NONE);confirmation_deadline=0;
    free(pending_photo);pending_photo=NULL;pending_photo_size=0;resume_after_photo=false;
}
static void set_confirmation(confirm_action_t action)
{
    atomic_store(&pending_action, action);
    confirmation_deadline = esp_timer_get_time() + 60 * 1000000LL;
}
static void camera_preview_task(void *unused)
{
    (void)unused;
    uint8_t *frame=heap_caps_malloc(PIC_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    const int64_t deadline=esp_timer_get_time()+60LL*1000000LL;
    bool failed=false;
    if(!frame){
        board_camera_stream_stop();
        atomic_store(&camera_preview_requested,false);
        atomic_store(&camera_preview_running,false);
        ESP_LOGE(TAG,"Live camera preview: insufficient PSRAM");
        vTaskDelete(NULL);
        return;
    }
    while(atomic_load(&camera_preview_requested)&&esp_timer_get_time()<deadline){
        if(!board_camera_stream_frame(frame,PIC_BYTES)){failed=true;break;}
        visual_picture("Live camera",frame);
        // The panel remains responsive while delivering a visibly fluid local
        // preview. The model receives a separate still frame only on request.
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    board_camera_stream_stop();
    free(frame);
    atomic_store(&camera_preview_requested,false);
    atomic_store(&camera_preview_running,false);
    if(failed)ESP_LOGW(TAG,"Live camera stopped after capture failure: %s",board_camera_last_error());
    else ESP_LOGI(TAG,"Live camera preview stopped");
    vTaskDelete(NULL);
}

static void camera_preview_stop(bool clear_view)
{
    atomic_store(&camera_preview_requested,false);
    for(unsigned i=0;i<35&&atomic_load(&camera_preview_running);++i)vTaskDelay(pdMS_TO_TICKS(50));
    if(board_camera_stream_active())board_camera_stream_stop();
    if(clear_view)visual_clear();
}

static bool capture_preview(char *out,size_t cap)
{
    if(atomic_load(&camera_preview_running)||board_camera_stream_active()){
        snprintf(out,cap,"Live camera is already running. Use Stop camera when finished.");
        return true;
    }
    if(!board_camera_stream_start(out,cap))return false;
    atomic_store(&camera_preview_requested,true);
    atomic_store(&camera_preview_running,true);
    if(xTaskCreate(camera_preview_task,"camera_live",8192,NULL,4,NULL)!=pdPASS){
        atomic_store(&camera_preview_requested,false);
        atomic_store(&camera_preview_running,false);
        board_camera_stream_stop();
        snprintf(out,cap,"Unable to start the live camera task.");
        return false;
    }
    snprintf(out,cap,"Live camera started. It will stop automatically after one minute.");
    return true;
}
static bool capture_photo(char *out,size_t cap)
{
    camera_preview_stop(false);
    free(pending_photo);pending_photo=NULL;pending_photo_size=0;
    report("CAMERA ACTIVE","Capturing a photo for review.",true);
    uint8_t *jpeg=board_snapshot(&pending_photo_size);
    if(!jpeg){snprintf(out,cap,"%s",board_camera_last_error());return false;}
    if(!storage_preview_jpeg(jpeg,pending_photo_size,"Review photo",out,cap)){free(jpeg);pending_photo_size=0;return false;}
    pending_photo=jpeg;set_confirmation(CONFIRM_PHOTO);
    snprintf(out,cap,"How does this look? Save this photo to microSD, or retake it?");return true;
}
static bool confirm(const settings_t*s,bool yes,char*out,size_t cap)
{
    const confirm_action_t action=(confirm_action_t)atomic_load(&pending_action);
    if(action==CONFIRM_NONE||esp_timer_get_time()>confirmation_deadline){
        cancel_confirmation();
        snprintf(out,cap,"No pending action.");
        return false;
    }
    if(action==CONFIRM_PHOTO){
        bool resume=resume_after_photo;
        if(!yes){
            if(capture_photo(out,cap))return true;
            cancel_confirmation();
            if(resume)set_confirmation(CONFIRM_RESUME_MUSIC);
            return false;
        }
        bool ok=storage_save_jpeg(pending_photo,pending_photo_size,out,cap);
        if(!ok){set_confirmation(CONFIRM_PHOTO);return false;}
        cancel_confirmation();
        if(resume){set_confirmation(CONFIRM_RESUME_MUSIC);size_t n=strlen(out);if(n<cap)snprintf(out+n,cap-n," Resume music?");}
        return true;
    }
    if(action==CONFIRM_WEATHER_DEFAULT){
        cancel_confirmation();waiting_weather_city=!yes;weather_city_deadline=esp_timer_get_time()+60*1000000LL;
        if(yes)return weather_show(s,out,cap);
        snprintf(out,cap,"Which city should I use?");return true;
    }
    cancel_confirmation();
    if(!yes){
        snprintf(out,cap,action==CONFIRM_RESUME_MUSIC?"Music will remain paused.":"Cancelled. Nothing was started.");
        return true;
    }
    const bool ok=action==CONFIRM_RESUME_MUSIC&&media_resume(s);
    snprintf(out,cap,ok?"Resuming music.":"Music could not be resumed.");
    return ok;
}
static void reply_with_resume(const settings_t *s,const char *text,bool speak)
{
    char combined[ANSWER_MAX];
    set_confirmation(CONFIRM_RESUME_MUSIC);
    if(text&&*text)snprintf(combined,sizeof combined,"%s\n\nResume music? Choose Yes or No.",text);
    else snprintf(combined,sizeof combined,"Resume music? Choose Yes or No.");
    reply(s,combined,speak);
}
static bool command_controls_playback(command_kind_t kind)
{
    return kind==CMD_PLAY||kind==CMD_PLAYLIST||kind==CMD_SD||kind==CMD_NETWORK||kind==CMD_PAUSE||
           kind==CMD_RESUME||kind==CMD_NEXT||kind==CMD_PREVIOUS||kind==CMD_YES||kind==CMD_NO;
}
static bool ensure_network(const settings_t*s){return wifi_ready()||wifi_start(s);}
static bool prepare_music(const settings_t*s,library_kind_t k,const char*q,char*out,size_t cap)
{
    return media_start(s,k,q,false,out,cap);
}
static bool append_folder(char *list,size_t cap,const char *folder)
{
    if(!list||cap==0||!folder||!*folder)return false;
    size_t used=strlen(list);
    size_t len=strlen(folder);
    size_t separator=used?1U:0U;
    if(used+separator+len>=cap)return false;
    if(separator)list[used++]=';';
    memcpy(list+used,folder,len+1);
    return true;
}
static bool toggle_folder(char *list,size_t cap,const char *folder,bool *enabled)
{
    if(!list||cap==0||!folder||!*folder||!text_fits(list,256))return false;
    char copy[256],next[256]={0};
    copy_text(copy,sizeof copy,list);
    bool found=false;
    char *save=NULL;
    for(char *p=strtok_r(copy,";",&save);p;p=strtok_r(NULL,";",&save)){
        while(*p==' ')p++;
        char *e=p+strlen(p);
        while(e>p&&e[-1]==' ')*--e=0;
        if(!*p)continue;
        if(!strcmp(p,folder)){found=true;continue;}
        if(!append_folder(next,sizeof next,p))return false;
    }
    if(!found&&!append_folder(next,sizeof next,folder))return false;
    if(!text_fits(next,cap))return false;
    copy_text(list,cap,next);
    if(enabled)*enabled=!found;
    return true;
}
static bool command(const settings_t*s,const command_t*c,char*out,size_t cap,bool *vision)
{
 settings_t next=*s;bool changed=false;
 switch(c->kind){
 case CMD_NONE:return false;
 case CMD_IDENTITY:snprintf(out,cap,"%s",s->polish?"Jestem Hector, twoj lokalny wirtualny asystent. Pomagam w codziennych pytaniach, pogodzie, muzyce, kamerze i obsludze tego panelu.":"I'm Hector, your local virtual assistant. I help with everyday questions, weather, music, camera vision and this panel's controls.");break;
 case CMD_GREETING:{unsigned x=esp_random()%3;if(x==last_greeting)x=(x+1)%3;last_greeting=x;snprintf(out,cap,"%s",s->polish?greetings_pl[x]:greetings[x]);break;}
 case CMD_THANKS:snprintf(out,cap,"%s",s->polish?"Zawsze do uslug. Staram sie nie robic z tego wielkiego wydarzenia.":"Always at your service. I try not to make a ceremony out of it.");break;
 case CMD_VOLUME:case CMD_MUTE:next.volume=c->kind==CMD_MUTE?0:c->value==101?s->volume+10:c->value==-1?s->volume-10:c->value;if(next.volume>100)next.volume=100;if(next.volume<0)next.volume=0;changed=true;snprintf(out,cap,"Volume: %d percent.",next.volume);break;
 case CMD_BRIGHTNESS:next.brightness=c->value==101?s->brightness+10:c->value==-1?s->brightness-10:c->value;if(next.brightness>100)next.brightness=100;if(next.brightness<10)next.brightness=10;changed=true;snprintf(out,cap,"Brightness: %d percent.",next.brightness);break;
 case CMD_CAMERA_BRIGHTNESS:next.camera_brightness=c->value==101?s->camera_brightness+10:c->value==-1?s->camera_brightness-10:c->value;if(next.camera_brightness>100)next.camera_brightness=100;if(next.camera_brightness<0)next.camera_brightness=0;changed=true;snprintf(out,cap,"Camera brightness: %d percent.",next.camera_brightness);break;
 case CMD_CAMERA_CONTRAST:next.camera_contrast=c->value==101?s->camera_contrast+10:c->value==-1?s->camera_contrast-10:c->value;if(next.camera_contrast>100)next.camera_contrast=100;if(next.camera_contrast<0)next.camera_contrast=0;changed=true;snprintf(out,cap,"Camera contrast: %d percent.",next.camera_contrast);break;
 case CMD_CAMERA_SATURATION:next.camera_saturation=c->value==101?s->camera_saturation+10:c->value==-1?s->camera_saturation-10:c->value;if(next.camera_saturation>100)next.camera_saturation=100;if(next.camera_saturation<0)next.camera_saturation=0;changed=true;snprintf(out,cap,"Camera saturation: %d percent.",next.camera_saturation);break;
 case CMD_CAMERA_HFLIP:next.camera_hflip=c->value!=0;changed=true;snprintf(out,cap,"Camera mirror %s.",next.camera_hflip?"enabled":"disabled");break;
 case CMD_CAMERA_VFLIP:next.camera_vflip=c->value!=0;changed=true;snprintf(out,cap,"Camera vertical flip %s.",next.camera_vflip?"enabled":"disabled");break;
 case CMD_SHUFFLE_ON:case CMD_SHUFFLE_OFF:next.music_shuffle=c->kind==CMD_SHUFFLE_ON;changed=true;snprintf(out,cap,"Shuffle %s.",next.music_shuffle?"enabled":"disabled");break;
 case CMD_WAKE_ON:case CMD_WAKE_OFF:next.wake_enabled=c->kind==CMD_WAKE_ON;changed=true;snprintf(out,cap,"Wake phrase %s.",next.wake_enabled?"enabled":"disabled");break;
 case CMD_CLOCK:{visual_clear();char clock[20];clock_text(clock,sizeof clock);if(!strcmp(clock,"--:--")&&wifi_ready()){if(!companion_clock(s))weather_time_sync();clock_text(clock,sizeof clock);}if(!strcmp(clock,"--:--")){snprintf(out,cap,"Clock not synchronized. Check Internet time or configure the local companion.");break;}visual_clock();snprintf(out,cap,"It is %s.",clock);break;}
 case CMD_WEATHER:
   if(c->argument[0]){
      if(!text_fits(c->argument,sizeof next.weather_city)){snprintf(out,cap,"That city name is too long. Which city should I use?");waiting_weather_city=true;weather_city_deadline=esp_timer_get_time()+60*1000000LL;break;}
      copy_text(next.weather_city,sizeof next.weather_city,c->argument);next.weather_country[0]=0;next.weather_host[0]=0;
      if(!weather_show(&next,out,cap)){set_confirmation(CONFIRM_WEATHER_DEFAULT);waiting_weather_city=true;snprintf(out,cap,"I could not find weather for %.63s. Use your default location, %.63s, or tell me another city?",next.weather_city,s->weather_city);}
   }else if(!weather_show(s,out,cap)){
      // Cached/stale weather is still displayed when available. Ask naturally
      // rather than forwarding a device action to the chat model.
      waiting_weather_city=true;set_confirmation(CONFIRM_WEATHER_DEFAULT);
      snprintf(out,cap,"I could not refresh the weather. Retry your default location, %.63s, or tell me another city?",s->weather_city);
   }
   break;
 case CMD_WEATHER_CHOOSE:waiting_weather_city=true;set_confirmation(CONFIRM_WEATHER_DEFAULT);snprintf(out,cap,"Use your default location, %.63s, or tell me another city?",s->weather_city);break;
 case CMD_DASHBOARD:visual_clear();if(!ai_dashboard(s,out,cap)&&strlen(s->companion_token)>=16)companion_dashboard(s,out,cap);break;
 case CMD_SD_STATUS:visual_clear();storage_status_cards(out,cap);break;
 case CMD_SD_PICTURES:camera_preview_stop(false);visual_clear();storage_list_pictures(c->argument,out,cap);break;
 case CMD_SAVE_PHOTO:storage_save_camera_photo(out,cap);break;
 case CMD_CAMERA_PREVIEW:capture_preview(out,cap);break;
 case CMD_CAMERA_STOP:camera_preview_stop(true);snprintf(out,cap,"Camera preview stopped.");break;
 case CMD_CAPTURE_PHOTO:if(!capture_photo(out,cap))cancel_confirmation();break;
 case CMD_PICTURE:
   camera_preview_stop(false);visual_clear();
   if(c->argument[0]){
     if(!storage_show_picture(c->argument,out,cap)&&strstr(out,"No matching JPEG")&&strlen(s->companion_token)>=16)companion_picture(s,c->argument,out,cap);
   }else storage_list_pictures(NULL,out,cap);
   break;
 case CMD_VISION:*vision=true;return true;
 case CMD_PLAY:{if(!c->argument[0])media_play_default(s,out,cap);else media_start(s,s->music_network_default?LIB_TRACKS:LIB_SD,c->argument,true,out,cap);break;}
 case CMD_NETWORK:prepare_music(s,LIB_TRACKS,c->argument,out,cap);break;
 case CMD_PLAYLIST:prepare_music(s,LIB_PLAYLISTS,c->argument,out,cap);break;
 case CMD_SD:prepare_music(s,LIB_SD,c->argument,out,cap);break;
 case CMD_PAUSE:snprintf(out,cap,media_pause()?"Music paused.":"Music could not stop yet.");break;
 case CMD_RESUME:media_play_default(s,out,cap);break;
 case CMD_NEXT:case CMD_PREVIOUS:snprintf(out,cap,media_step(s,c->kind==CMD_NEXT?1:-1)?"Changing track.":"No playable track selected.");break;
 case CMD_TIMER:snprintf(out,cap,timer_set((unsigned)c->value)?"Timer set for %d seconds.":"Invalid timer.",c->value);break;
 case CMD_CANCEL_TIMER:timer_cancel();snprintf(out,cap,"Timer cancelled.");break;
 case CMD_YES:case CMD_NO:confirm(s,c->kind==CMD_YES,out,cap);break;
 default:return false;
 }
 if(changed){
   if(settings_save(&next)){
     board_brightness(next.brightness);board_volume(next.volume);
     board_camera_configure(next.camera_brightness,next.camera_contrast,next.camera_saturation,next.camera_hflip,next.camera_vflip);
     media_set_shuffle(next.music_shuffle);
   }else snprintf(out,cap,"Settings could not be saved.");
 }
 return true;
}
static void handle(job_t*j,char*answer)
{
 settings_t*s=&j->cfg;char question[ASK_MAX];snprintf(question,sizeof question,"%s",j->prompt);answer[0]=0;bool vision=j->kind==JOB_VISION;
 if((j->kind==JOB_VOICE||vision)&&atomic_load(&camera_preview_running))camera_preview_stop(false);
 const bool interrupted_music=(j->kind==JOB_VOICE||vision)&&media_active();
 if(j->kind==JOB_VOICE||vision||j->kind==JOB_CONNECT||j->kind==JOB_TEST_SPEAKER||j->kind==JOB_TEST_MIC||j->kind==JOB_TEST_VOICE){if(!media_pause()){report("ERROR","Audio is still stopping. Please try again.",false);return;}}
 if(j->kind==JOB_SETUP_AP){char info[180];if(setup_ap_active())setup_ap_stop();else setup_ap_start();setup_ap_describe(info,sizeof info);report(setup_ap_active()?"SETUP AP":"READY",info,false);return;}
 if(j->kind==JOB_TEST_SPEAKER){report("AUDIO TEST","Playing three test tones.",true);board_volume(s->volume);board_speaker_test(answer,ANSWER_MAX);reply(s,answer,false);return;}
 if(j->kind==JOB_TEST_MIC){report("MIC TEST","Speak for two seconds. Hector will play the recording back.",true);board_microphone_test(answer,ANSWER_MAX,true);reply(s,answer,false);return;}
 if(j->kind==JOB_TEST_CAMERA){visual_clear();report("CAMERA LIVE","Starting the SC2336 live preview.",true);capture_preview(answer,ANSWER_MAX);reply(s,answer,false);return;}
 if(j->kind==JOB_CAMERA_STOP){camera_preview_stop(true);reply(s,"Camera preview stopped.",false);return;}
 if(j->kind==JOB_CAPTURE_PHOTO){cancel_confirmation();camera_preview_stop(false);visual_clear();if(!capture_photo(answer,ANSWER_MAX))cancel_confirmation();reply(s,answer,false);return;}
 if(j->kind==JOB_SD_PICTURE_PAGE){storage_picture_page(atoi(j->prompt),answer,ANSWER_MAX);reply(s,answer,false);return;}
 if(j->kind==JOB_SEEK_BACK||j->kind==JOB_SEEK_FORWARD){bool ok=media_seek(s,j->kind==JOB_SEEK_BACK?-15:15);reply(s,ok?"Playback position changed.":"Select a playable track first.",false);return;}
 if(j->kind==JOB_SD_PICTURE_SELECT){camera_preview_stop(false);if(!storage_select_picture((unsigned)strtoul(j->prompt,NULL,10),answer,ANSWER_MAX))visual_clear();reply(s,answer,false);return;}
 if(j->kind==JOB_SD_REFRESH){bool ok=storage_refresh();storage_status_t sd;storage_status(&sd);if(ok)snprintf(answer,ANSWER_MAX,"Card refreshed: %u songs, %u pictures.",sd.music_count,sd.picture_count);else snprintf(answer,ANSWER_MAX,"Card not readable. Power off before reseating the card.");reply(s,answer,false);return;}
 if(j->kind==JOB_TEST_VOICE){if(!s->host[0]||!ensure_network(s)){reply(s,"Configure LocalAI and Wi-Fi before testing Hector's voice.",false);return;}const char *phrase=s->polish?"Hector gotowy. System glosowy dziala prawidlowo.":"Hector online. Voice system operational.";report("VOICE TEST",phrase,true);if(ai_speak(s,phrase))reply(s,"Voice test completed.",false);else{snprintf(answer,ANSWER_MAX,"Voice test failed: %.180s",ai_last_error());reply(s,answer,false);}return;}
 if(j->kind==JOB_SD_STATUS){visual_clear();storage_status_cards(answer,ANSWER_MAX);reply(s,answer,false);return;}
 if(j->kind==JOB_SD_PICTURES){camera_preview_stop(false);visual_clear();storage_list_pictures(j->prompt,answer,ANSWER_MAX);reply(s,answer,false);return;}
 if(j->kind==JOB_SAVE_PHOTO){storage_save_camera_photo(answer,ANSWER_MAX);reply(s,answer,false);return;}
 if(j->kind==JOB_SHUFFLE){bool enabled=j->prompt[0]?atoi(j->prompt)!=0:!media_shuffle_enabled();settings_t next=*s;next.music_shuffle=enabled;if(settings_save(&next)){media_set_shuffle(enabled);snprintf(answer,ANSWER_MAX,"Shuffle %s.",enabled?"enabled":"disabled");}else snprintf(answer,ANSWER_MAX,"Shuffle setting could not be saved.");reply(&next,answer,false);return;}
 if(j->kind==JOB_CONNECT){cancel_confirmation();waiting_weather_city=false;report("CONNECTING","Connecting to your local network.",true);board_volume(s->volume);board_brightness(s->brightness);board_camera_configure(s->camera_brightness,s->camera_contrast,s->camera_saturation,s->camera_hflip,s->camera_vflip);media_set_shuffle(s->music_shuffle);ai_clear_history();if(wifi_start(s)){companion_clock(s);report("CONNECTING","Loading weather for your location.",true);weather_show(s,answer,ANSWER_MAX);if(s->host[0])greet(s);else reply(s,answer[0]?answer:"Wi-Fi connected. LocalAI is optional for weather.",false);}else{setup_ap_start();char info[180];setup_ap_describe(info,sizeof info);report("OFFLINE",info,false);}return;}
 if(j->kind==JOB_PAUSE){reply(s,media_pause()?"Music paused.":"Unable to stop playback.",false);return;}
 if(j->kind==JOB_RESUME||j->kind==JOB_NEXT||j->kind==JOB_PREVIOUS){cancel_confirmation();if(j->kind==JOB_RESUME)media_play_default(s,answer,ANSWER_MAX);else snprintf(answer,ANSWER_MAX,media_step(s,j->kind==JOB_NEXT?1:-1)?"Changing track.":"No playable track selected.");reply(s,answer,false);return;}
 if(j->kind==JOB_NAS_DISCOVER){cancel_confirmation();bool ok=media_load(s,LIB_NAS_FOLDERS,"",0);reply(s,ok?"QNAP folders loaded. Select folders to include in the music library.":"QNAP folders unavailable. Check companion, address, share and credentials.",false);return;}
 if(j->kind==JOB_SD||j->kind==JOB_LIBRARY){cancel_confirmation();waiting_weather_city=false;library_kind_t k=LIB_TRACKS;if(j->kind==JOB_SD)k=LIB_SD;else if(!strncmp(j->prompt,"playlists",9))k=LIB_PLAYLISTS;else if(!strncmp(j->prompt,"folders",7))k=LIB_NAS_FOLDERS;const char*p=strchr(j->prompt,':');unsigned off=p?(unsigned)strtoul(p+1,NULL,10):0;bool ok=media_load(s,k,"",off);reply(s,ok?"Library refreshed. Select an item.":"Music library unavailable.",false);return;}
 if(j->kind==JOB_SELECT){cancel_confirmation();media_view_t view;media_read(&view);unsigned index=(unsigned)strtoul(j->prompt,NULL,10);if(view.kind==LIB_NAS_FOLDERS){char folder[256];if(!media_folder_at(index,folder,sizeof folder)){reply(s,"That folder is no longer available.",false);return;}settings_t next=*s;bool enabled=false;if(!toggle_folder(next.nas_folders,sizeof next.nas_folders,folder,&enabled)||!settings_save(&next)){reply(s,"Folder selection could not be saved.",false);return;}media_load(&next,LIB_NAS_FOLDERS,"",0);snprintf(answer,ANSWER_MAX,"Folder %s: %s.",enabled?"selected":"removed",folder);reply(&next,answer,false);return;}reply(s,media_select(s,index)?"Starting playback.":"Unable to play that item.",false);return;}
 if(j->kind==JOB_YES||j->kind==JOB_NO){bool photo=photo_confirmation_pending();confirm(s,j->kind==JOB_YES,answer,ANSWER_MAX);reply(s,answer,!photo);return;}
 if(j->kind==JOB_CLEAR){cancel_confirmation();waiting_weather_city=false;ai_clear_history();visual_clear();reply(s,"Conversation cleared.",false);return;}
 if(j->kind==JOB_CLOCK||j->kind==JOB_WEATHER||j->kind==JOB_DASHBOARD){if(j->kind!=JOB_WEATHER)visual_clear();if(j->kind==JOB_DASHBOARD&&!wifi_ready()){reply(s,"Connect Wi-Fi to read local services.",false);return;}command_t c={.kind=j->kind==JOB_CLOCK?CMD_CLOCK:j->kind==JOB_WEATHER?CMD_WEATHER:CMD_DASHBOARD};command(s,&c,answer,ANSWER_MAX,&vision);reply(s,answer,false);return;}
 if(!s->host[0]){report("SETUP","Configure LocalAI in Settings to use voice or vision.",false);return;}
 if(!ensure_network(s)){report("OFFLINE","No local Wi-Fi connection. Open Settings.",false);return;}
 if(j->kind==JOB_HEALTH){report("CHECKING","Checking LocalAI chat, vision, speech and transcription models.",true);bool ok=ai_health(s,answer,ANSWER_MAX);report(ok?"READY":"ERROR",answer,false);return;}
 if(j->kind==JOB_VOICE){
   if(!photo_confirmation_pending())visual_clear();
   report("LISTENING","Speak now. I will stop listening after a short silence.",true);
   size_t n=0;bool no_speech=false;uint8_t*w=board_record_utterance(&n,&no_speech);
   if(!w){const char *msg=no_speech?(s->polish?"Nic nie uslyszalem. Sprobuj ponownie.":"I didn't hear anything. Try again when ready."):"Microphone unavailable.";if(interrupted_music)reply_with_resume(s,msg,false);else report(no_speech?"READY":"ERROR",msg,false);return;}
   report("TRANSCRIBING","Recognizing speech on your local server.",true);
   bool ok=ai_transcribe(s,w,n,question,sizeof question);free(w);
   if(!ok||!question[0]){
     if(interrupted_music)reply_with_resume(s,ok?"I didn't catch that.":"I couldn't transcribe that.",true);
     else{ESP_LOGW(TAG,"Speech recognition: %s",ai_last_error());report("READY",s->polish?"Nie zrozumialem. Mozesz powtorzyc?":"I did not catch that. Could you repeat it?",false);}
     return;
   }
 }
 if(!vision&&question[0]){
   command_t c=parse_command(question);
   if(photo_confirmation_pending()&&c.kind==CMD_SAVE_PHOTO)c.kind=CMD_YES;
   if(waiting_weather_city&&c.kind==CMD_NONE){
       if(confirmation_pending())cancel_confirmation();
       waiting_weather_city=false;
       c.kind=CMD_WEATHER;copy_text(c.argument,sizeof c.argument,question);
   }else if(c.kind!=CMD_YES&&c.kind!=CMD_NO){waiting_weather_city=false;if(confirmation_pending())cancel_confirmation();}
   if(c.kind==CMD_YES||c.kind==CMD_NO)waiting_weather_city=false;
   
   if(command(s,&c,answer,ANSWER_MAX,&vision)&&!vision){
     settings_t updated=config_copy();
     if(interrupted_music&&photo_confirmation_pending()){resume_after_photo=true;reply(&updated,answer,true);}
     else if(interrupted_music&&!command_controls_playback(c.kind)&&!confirmation_pending())reply_with_resume(&updated,answer,true);
     else reply(&updated,answer,true);
     return;
   }
 }
 uint8_t*image=NULL;size_t image_len=0;
 if(vision){
   camera_preview_stop(false);
   report("CAMERA ACTIVE","Capturing one frame for local vision analysis.",true);
   image=board_snapshot(&image_len);
   if(!image){if(interrupted_music)reply_with_resume(s,board_camera_last_error(),false);else report("ERROR",board_camera_last_error(),false);return;}
   if(!question[0])snprintf(question,sizeof question,"%s",s->polish?"Co widzisz? Opisz przedmioty i najwazniejsze szczegoly.":"What do you see? Describe the visible objects and important details.");
 }
 if(!question[0]){free(image);if(interrupted_music)reply_with_resume(s,"No question recognized.",false);else reply(s,"No question recognized.",false);return;}
 report("THINKING",question,true);visual_clear();
 bool ok=ai_chat(s,question,image,image_len,answer,ANSWER_MAX);free(image);
 if(!ok){if(interrupted_music)reply_with_resume(s,answer[0]?answer:"Local model request failed.",false);else report("ERROR",answer[0]?answer:"Local model request failed.",false);return;}
 if(interrupted_music)reply_with_resume(s,answer,true);else reply(s,answer,true);
}
static bool queued(void){return uxQueueMessagesWaiting(jobs)>0||(urgent_jobs&&uxQueueMessagesWaiting(urgent_jobs)>0);}
static void worker(void*a)
{
 (void)a;job_t j;char*answer=malloc(ANSWER_MAX);
 if(!answer){report("ERROR","Insufficient memory.",false);vTaskDelete(NULL);return;}
 int64_t last_wake=0,last_sync=0,last_sd_refresh=0;
 for(;;){
  bool urgent=urgent_jobs&&xQueueReceive(urgent_jobs,&j,0)==pdTRUE;
  if(urgent||xQueueReceive(jobs,&j,pdMS_TO_TICKS(150))==pdTRUE){
   if(urgent)report("QUEUED","Speech stopped. Processing the new request.",true);
   handle(&j,answer);continue;
  }
 settings_t s=config_copy();int64_t now=esp_timer_get_time();if(!queued()&&!media_active()&&!confirmation_pending()&&now-last_sd_refresh>10000000LL){storage_status_t sd;storage_status(&sd);if(sd.mounted)storage_refresh();last_sd_refresh=now+50000000LL;}if(confirmation_pending()&&now>confirmation_deadline){waiting_weather_city=false;cancel_confirmation();if(!queued())report("READY","Confirmation expired.",false);}
 if(waiting_weather_city&&!confirmation_pending()&&now>weather_city_deadline)waiting_weather_city=false;
 if(!queued()&&timer_due()){report("TIMER","Your timer has expired.",false);/* Visual alert only; never interrupt music. */}
 if(wifi_ready()&&s.companion_token[0]&&!media_active()&&!atomic_load(&wake_suspended)&&now-last_sync>900000000LL){last_sync=now;if(!queued())companion_clock(&s);}
 if(!queued()&&!atomic_load(&wake_suspended)&&!confirmation_pending()&&visual_weather_active())weather_auto_refresh(&s);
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
#define UI_STARTING_MAGIC UINT32_C(0x48454344)
RTC_NOINIT_ATTR static volatile uint32_t ui_starting_marker;
static bool ui_startup_recovery(esp_reset_reason_t reason, uint32_t marker)
{
    return marker == UI_STARTING_MAGIC &&
           (reason == ESP_RST_PANIC || reason == ESP_RST_TASK_WDT ||
            reason == ESP_RST_INT_WDT || reason == ESP_RST_WDT ||
            reason == ESP_RST_SW);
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
        ui_boot_status("Safe mode: the previous startup failed. Press RESET once to retry.");
        ESP_LOGE(TAG, "Startup recovery mode: keeping the splash alive instead of entering a reset loop");
        return;
    }

    // Arm recovery before settings migration. It remains armed until the full
    // home screen and optional peripherals have completed startup.
    ui_starting_marker = UI_STARTING_MAGIC;
    ui_boot_status("Loading saved configuration safely...");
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
    urgent_jobs = xQueueCreate(1, sizeof(job_t));
    if (!state_mutex || !config_mutex || !jobs || !urgent_jobs) {
        ui_boot_status("Startup memory allocation failed. See UART log.");
        ESP_LOGE(TAG, "FATAL stage 3/7: unable to allocate startup resources");
        return;
    }

    settings_load();
    voice_profile_load();
    music_eq_load();
    ESP_LOGI(TAG, "Settings loaded; main task stack high-water mark=%u bytes",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    board_camera_configure(settings.camera_brightness,settings.camera_contrast,settings.camera_saturation,
                           settings.camera_hflip,settings.camera_vflip);

    ui_boot_status("Building the Hector interface...");
    ESP_LOGI(TAG, "Stage 4/7: create the full user interface");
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
    // Keep the marker armed while the first refresh and timers finish.
    vTaskDelay(pdMS_TO_TICKS(500));
    board_brightness(settings.brightness);
    ESP_LOGI(TAG, "Stage 4/7 complete: home initialized at brightness %d", settings.brightness);

    // Optional state providers are intentionally initialized only after the
    // home screen is visible. A decoder or picture-buffer problem must not
    // prevent the panel from reaching a usable graphical interface.
    visual_init();
    media_init();
    media_set_shuffle(settings.music_shuffle);
    ESP_LOGI(TAG, "Optional visual/media state initialized after home render");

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

    ui_starting_marker = 0;
    ESP_LOGI(TAG, "Hector UI ready. Display, touch, audio and network failures are now isolated.");
    ESP_LOGI(TAG, "Final main task stack high-water mark=%u bytes",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    ESP_LOGI(TAG, "============================================================");
    if (settings_valid(&settings)) {
        submit(JOB_CONNECT, NULL);
    } else {
        if (setup_ap_start()) {
            char info[180];setup_ap_describe(info,sizeof info);report("SETUP AP",info,false);
        } else {
            report("SETUP", "Open Settings to connect to Wi-Fi. LocalAI is optional for weather; SD playback can work offline.", false);
        }
    }
}
