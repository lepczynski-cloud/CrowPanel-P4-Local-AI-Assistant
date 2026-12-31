#include "app.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_netif_sntp.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <sys/time.h>
#include <stdatomic.h>
static SemaphoreHandle_t visual_mutex;
static visual_t visual;
static uint8_t *picture_buf;
static atomic_uint timer_end;
void visual_init(void){visual_mutex=xSemaphoreCreateMutex();picture_buf=heap_caps_malloc(PIC_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);}
static void publish(view_kind_t kind,const char *title,const card_t *cards,unsigned count,const uint8_t *bytes){
 if (!visual_mutex) { return; }
 xSemaphoreTake(visual_mutex,portMAX_DELAY);visual.kind=kind;visual.revision++;visual.count=count>6?6:count;snprintf(visual.title,sizeof visual.title,"%s",title?title:"");if(cards)memcpy(visual.cards,cards,visual.count*sizeof(card_t));if(bytes&&picture_buf)memcpy(picture_buf,bytes,PIC_BYTES);xSemaphoreGive(visual_mutex);
}
void visual_clear(void){publish(VIEW_CHAT,"",NULL,0,NULL);}
void visual_cards(const char *title,const card_t *cards,unsigned count){publish(VIEW_CARDS,title,cards,count,NULL);}
void visual_gallery(const char *title,const card_t *cards,unsigned count){publish(VIEW_GALLERY,title,cards,count,NULL);}
void visual_clock(void){publish(VIEW_CLOCK,"Local time",NULL,0,NULL);}
void visual_weather(const weather_t *w){if(!visual_mutex)return;xSemaphoreTake(visual_mutex,portMAX_DELAY);visual.kind=VIEW_WEATHER;visual.revision++;visual.weather=*w;snprintf(visual.title,sizeof visual.title,"Weather");xSemaphoreGive(visual_mutex);}
bool visual_weather_active(void){if(!visual_mutex)return false;xSemaphoreTake(visual_mutex,portMAX_DELAY);bool active=visual.kind==VIEW_WEATHER;xSemaphoreGive(visual_mutex);return active;}
void visual_picture(const char *title,const uint8_t *bytes){if(picture_buf)publish(VIEW_PICTURE,title,NULL,0,bytes);}
void visual_read(visual_t*out,uint8_t*image,unsigned last){if(!visual_mutex){memset(out,0,sizeof *out);return;}xSemaphoreTake(visual_mutex,portMAX_DELAY);*out=visual;if(image&&picture_buf&&visual.kind==VIEW_PICTURE&&visual.revision!=last)memcpy(image,picture_buf,PIC_BYTES);xSemaphoreGive(visual_mutex);}
void clock_text(char*out,size_t cap){time_t now=time(NULL);if(now<1700000000){snprintf(out,cap,"--:--");return;}struct tm t;if(localtime_r(&now,&t))strftime(out,cap,"%H:%M",&t);else snprintf(out,cap,"--:--");}
bool timer_set(unsigned seconds){if(!seconds||seconds>86400)return false;atomic_store(&timer_end,(unsigned)(esp_timer_get_time()/1000000)+seconds);return true;}
void timer_cancel(void){atomic_store(&timer_end,0);}
bool timer_due(void){unsigned end=atomic_load(&timer_end);return end&&(unsigned)(esp_timer_get_time()/1000000)>=end&&atomic_compare_exchange_strong(&timer_end,&end,0);}
void timer_text(char*out,size_t cap){int64_t end=atomic_load(&timer_end);if(!end){snprintf(out,cap,"No timer");return;}int64_t n=end-esp_timer_get_time()/1000000;if(n<0)n=0;snprintf(out,cap,"Timer %02lld:%02lld",(long long)n/60,(long long)n%60);}
void url_encode(const char*src,char*out,size_t cap){size_t n=0;if(!cap)return;for(;*src;src++){unsigned char c=*src;if((isalnum(c)&&c<128)||c=='-'||c=='_'||c=='.'||c=='~'){if(n+1>=cap)break;out[n++]=c;}else{if(n+3>=cap)break;snprintf(out+n,cap-n,"%%%02X",c);n+=3;}}out[n]=0;}
static uint8_t *get_url(const char *url,const char *token,const char *user,const char *password,size_t limit,size_t*n){
 *n=0;if(!wifi_ready())return NULL;char auth[160];
 esp_http_client_config_t cfg={.url=url,.timeout_ms=6000,.disable_auto_redirect=true,.buffer_size=4096};
 if(!strncmp(url,"https://",8))cfg.crt_bundle_attach=esp_crt_bundle_attach;
 if(user&&*user&&(!token||!*token)){cfg.username=user;cfg.password=password;cfg.auth_type=HTTP_AUTH_TYPE_BASIC;}
 esp_http_client_handle_t c=esp_http_client_init(&cfg);if(!c)return NULL;uint8_t *r=NULL;bool ok=false;if(token&&*token){snprintf(auth,sizeof auth,"Bearer %s",token);esp_http_client_set_header(c,"Authorization",auth);}
 if (esp_http_client_open(c, 0) != ESP_OK) { goto done; }
 int64_t len = esp_http_client_fetch_headers(c);
 if (esp_http_client_get_status_code(c) != 200 || len > (int64_t)limit) { goto done; }
 r=heap_caps_malloc(limit+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!r)goto done;while(*n<limit){int count=esp_http_client_read(c,(char*)r+*n,limit-*n);if(count<0)goto done;if(!count)break;*n+=count;}if(!esp_http_client_is_complete_data_received(c))goto done;r[*n]=0;ok=true;
 done:esp_http_client_close(c);esp_http_client_cleanup(c);if(!ok){free(r);r=NULL;*n=0;}return r;
}
static uint8_t *get(const char *host,unsigned port,const char *path,const char *token,const char *user,const char *password,size_t limit,size_t*n){
 *n=0;if(!local_ip(host)||!wifi_ready()||!path||path[0]!='/')return NULL;char url[1536];if(snprintf(url,sizeof url,"http://%s:%u%s",host,port,path)>=(int)sizeof url)return NULL;
 return get_url(url,token,user,password,limit,n);
}
uint8_t *companion_get(const settings_t*s,const char*path,size_t limit,size_t*n)
{
 *n=0;const char *host=s->companion_host[0]?s->companion_host:s->host;
 if(strlen(s->companion_token)<16||!local_ip(host)||!wifi_ready()||!path||path[0]!='/')return NULL;
 char url[1536],auth[160];if(snprintf(url,sizeof url,"http://%s:8090%s",host,path)>=(int)sizeof url)return NULL;
 esp_http_client_config_t cfg={.url=url,.timeout_ms=7000,.disable_auto_redirect=true,.buffer_size=4096};
 esp_http_client_handle_t c=esp_http_client_init(&cfg);if(!c)return NULL;
 snprintf(auth,sizeof auth,"Bearer %s",s->companion_token);esp_http_client_set_header(c,"Authorization",auth);
 if(s->nas_host[0]){
  esp_http_client_set_header(c,"X-Hector-NAS-Host",s->nas_host);
  esp_http_client_set_header(c,"X-Hector-NAS-Share",s->nas_share);
  esp_http_client_set_header(c,"X-Hector-NAS-User",s->nas_user);
  esp_http_client_set_header(c,"X-Hector-NAS-Password",s->nas_password);
  esp_http_client_set_header(c,"X-Hector-NAS-Folders",s->nas_folders);
 }
 uint8_t*r=NULL;bool ok=false;
 if(esp_http_client_open(c,0)!=ESP_OK)goto done;
 int64_t len=esp_http_client_fetch_headers(c);if(esp_http_client_get_status_code(c)!=200||len>(int64_t)limit)goto done;
 r=heap_caps_malloc(limit+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!r)goto done;
 while(*n<limit){int count=esp_http_client_read(c,(char*)r+*n,limit-*n);if(count<0)goto done;if(!count)break;*n+=(size_t)count;}
 if(!esp_http_client_is_complete_data_received(c))goto done;
 r[*n]=0;
 ok=true;
done:
 esp_http_client_close(c);esp_http_client_cleanup(c);if(!ok){free(r);r=NULL;*n=0;}return r;
}
static cJSON *companion_json(const settings_t*s,const char*path){size_t n;uint8_t*r=companion_get(s,path,32768,&n);if(!r)return NULL;cJSON*j=cJSON_ParseWithLength((char*)r,n);free(r);return j;}
bool companion_clock(const settings_t*s){cJSON*j=companion_json(s,"/v1/time");const cJSON*e=cJSON_GetObjectItemCaseSensitive(j,"epoch");bool ok=cJSON_IsNumber(e)&&e->valuedouble>1700000000&&e->valuedouble<4102444800.0;if(ok){struct timeval t={.tv_sec=(time_t)e->valuedouble};settimeofday(&t,NULL);}cJSON_Delete(j);return ok;}
bool companion_picture(const settings_t*s,const char*q,char*out,size_t cap){char encoded[ASK_MAX*3],path[ASK_MAX*3+80];url_encode(q,encoded,sizeof encoded);snprintf(path,sizeof path,"/v1/catalog?kind=pictures&q=%s",encoded);cJSON*j=companion_json(s,path);cJSON*item=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j,"items"),0);const char*id=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item,"id")),*title=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item,"title"));bool ok=false;size_t n;uint8_t*r=NULL;
 if(id&&strlen(id)==24&&title){snprintf(path,sizeof path,"/v1/picture?id=%s",id);r=companion_get(s,path,PIC_BYTES,&n);if(r&&n==PIC_BYTES&&picture_buf){visual_picture(title,r);snprintf(out,cap,"Showing %s.",title);ok=true;}}
 if (!ok) {
     snprintf(out, cap, "Picture not found or companion unavailable.");
 }
 free(r);
 cJSON_Delete(j);
 return ok;
}
static void card(card_t*c,const char*l,const char*v,int percent){snprintf(c->label,sizeof c->label,"%s",l);snprintf(c->value,sizeof c->value,"%s",v);c->percent=percent;}
bool companion_dashboard(const settings_t*s,char*out,size_t cap)
{
 cJSON*j=companion_json(s,"/v1/dashboard");
 if(!j){snprintf(out,cap,"Companion dashboard is unavailable. Rebuild and restart the companion, then check its address and token.");return false;}
 cJSON*a=cJSON_GetObjectItemCaseSensitive(j,"cards"),*it,*source=cJSON_GetObjectItemCaseSensitive(j,"source");
 card_t cards[6];unsigned n=0;
 cJSON_ArrayForEach(it,a){
  const char*l=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"label")),*v=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"value"));
  cJSON*p=cJSON_GetObjectItemCaseSensitive(it,"percent");
  if(l&&v&&n<6)card(&cards[n++],l,v,cJSON_IsNumber(p)&&p->valueint>=0&&p->valueint<=100?p->valueint:-1);
 }
 cJSON*stamp=cJSON_GetObjectItemCaseSensitive(j,"updated_at");
 bool old=cJSON_IsNumber(stamp)&&time(NULL)>1700000000&&time(NULL)-(time_t)stamp->valuedouble>60;
 const char *source_name=cJSON_GetStringValue(source);
 const bool automatic=source_name&&!strcmp(source_name,"automatic");
 cJSON_Delete(j);
 if(!n){snprintf(out,cap,"Companion is reachable but returned no dashboard cards. Rebuild companion 0.4.7 or provide config/dashboard.json.");return false;}
 const char *title=automatic?"LocalAI and companion":"Local server dashboard";
 char stale_title[96];snprintf(stale_title,sizeof stale_title,"%s | stale",title);
 visual_cards(old?stale_title:title,cards,n);
 snprintf(out,cap,old?"Dashboard has %u values, but the data is older than one minute.":"Dashboard ready. %u values displayed.",n);
 return true;
}

// Called by the assistant worker only. Never send local station credentials to the public provider.
#define WEATHER_REFRESH_US (15LL*60*1000000)
#define WEATHER_RETRY_US (2LL*60*1000000)
static weather_t weather_cache;
static settings_t weather_cache_cfg;
static bool weather_cached=false;
static int64_t weather_attempt=0,weather_success=0;
static char geo_query[64],geo_country[3],geo_city[WEATHER_CITY_MAX];
static double geo_lat,geo_lon;
static bool geo_valid=false;

bool weather_time_sync(void){
 if(time(NULL)>=1700000000)return true;
 if(!wifi_ready())return false;
 esp_sntp_config_t config=ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
 if(esp_netif_sntp_init(&config)!=ESP_OK)return false;
 esp_netif_sntp_sync_wait(pdMS_TO_TICKS(4500));
 esp_netif_sntp_deinit();
 return time(NULL)>=1700000000;
}
static bool same_location(const settings_t*a,const settings_t*b){
 return !strcmp(a->weather_city,b->weather_city)&&!strcmp(a->weather_country,b->weather_country)&&!strcmp(a->weather_host,b->weather_host);
}
static bool read_station(const settings_t*s,weather_t*w){
 size_t n;uint8_t*r=get(s->weather_host,80,"/api/status",NULL,NULL,NULL,32768,&n);
 if (!r) { return false; }
 bool ok = weather_parse_station((const char*)r, n, (long long)time(NULL), w);
 free(r);
 return ok;
}
static bool read_internet(const settings_t*s,weather_t*w){
 if(!weather_time_sync())return false;
 size_t n;uint8_t*r;
 if(!geo_valid||strcmp(geo_query,s->weather_city)||strcmp(geo_country,s->weather_country)){
  char encoded[sizeof s->weather_city*3],url[512],cc[3]={0};url_encode(s->weather_city,encoded,sizeof encoded);
  for(int i=0;i<2&&s->weather_country[i];i++)cc[i]=(char)toupper((unsigned char)s->weather_country[i]);
  snprintf(url,sizeof url,"https://geocoding-api.open-meteo.com/v1/search?name=%s&count=1&language=en&format=json%s%s",encoded,*cc?"&countryCode=":"",cc);
  r=get_url(url,NULL,NULL,NULL,16384,&n);if(!r)return false;
  bool ok=weather_parse_place((const char*)r,n,&geo_lat,&geo_lon,geo_city,sizeof geo_city);free(r);if(!ok)return false;
  snprintf(geo_query,sizeof geo_query,"%s",s->weather_city);snprintf(geo_country,sizeof geo_country,"%s",s->weather_country);geo_valid=true;
 }
 char url[1024];snprintf(url,sizeof url,"https://api.open-meteo.com/v1/forecast?latitude=%.5f&longitude=%.5f&current=temperature_2m,apparent_temperature,relative_humidity_2m,pressure_msl,weather_code,is_day,wind_speed_10m&hourly=temperature_2m,precipitation_probability&forecast_hours=24&timezone=auto",geo_lat,geo_lon);
 r=get_url(url,NULL,NULL,NULL,32768,&n);if(!r)return false;bool ok=weather_parse_forecast((const char*)r,n,geo_city,w);free(r);return ok;
}
static bool forecast_available(const weather_t*w){for(unsigned i=0;i<WEATHER_POINTS;i++)if(w->points[i].valid)return true;return false;}
static void explain_weather(const weather_t*w,char*out,size_t cap){
 if(w->icon==WX_UNKNOWN)snprintf(out,cap,"%s: %.1f degrees Celsius.%s",w->city,w->temperature,w->stale?" Last available reading; may be out of date.":"");
 else snprintf(out,cap,"%s: %.1f degrees Celsius, %s.%s%s",w->city,w->temperature,weather_condition(w->icon),w->fallback?" Using online weather because the station is unavailable or outdated.":"",w->stale?" Last available reading; may be out of date.":"");
}
static bool refresh_weather(const settings_t*s,char*out,size_t cap,bool manual){
 int64_t now=esp_timer_get_time();bool same=weather_cached&&same_location(s,&weather_cache_cfg);
 if(same&&!manual&&wifi_ready()&&now-weather_success<WEATHER_REFRESH_US)return true;
 if(same&&manual&&wifi_ready()&&now-weather_success<60LL*1000000){visual_weather(&weather_cache);explain_weather(&weather_cache,out,cap);return true;}
 weather_attempt=now;weather_t w={0},station={0};bool station_ok=false,ok=false;
 if(wifi_ready()){
  if(s->weather_host[0]){station_ok=read_station(s,&station);if(station_ok&&!station.stale&&forecast_available(&station)){w=station;ok=true;}}
  if(!ok){ok=read_internet(s,&w);if(ok)w.fallback=s->weather_host[0]!=0;}
 }
 if(ok){weather_cache=w;weather_cache_cfg=*s;weather_cached=true;weather_success=esp_timer_get_time();}
 else if(station_ok){w=station;w.stale=true;}
 else if(same){w=weather_cache;w.stale=true;}
 else{if(manual){snprintf(w.city,sizeof w.city,"%s",s->weather_city);snprintf(w.stamp,sizeof w.stamp,"No current weather data");visual_weather(&w);snprintf(out,cap,"Weather unavailable. Check Wi-Fi, Internet time and city/country in Settings, or the station IP.");}return false;}
 // If the user opened another view while a background request ran, do not replace it.
 if(manual||visual_weather_active())visual_weather(&w);
 explain_weather(&w,out,cap);return true;
}
bool weather_show(const settings_t*s,char*out,size_t cap){return refresh_weather(s,out,cap,true);}
void weather_auto_refresh(const settings_t*s){
 int64_t now=esp_timer_get_time();if(now-weather_attempt<WEATHER_RETRY_US)return;
 // Never overwrite a manually selected city with the default in the background.
 if(weather_cached&&!same_location(s,&weather_cache_cfg))return;
 if(weather_cached&&wifi_ready()&&now-weather_success<WEATHER_REFRESH_US)return;
 char unused[256];refresh_weather(s,unused,sizeof unused,false);
}
