#include "app.h"
#include "esp_http_client.h"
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
 if(!visual_mutex)return;xSemaphoreTake(visual_mutex,portMAX_DELAY);visual.kind=kind;visual.revision++;visual.count=count>6?6:count;snprintf(visual.title,sizeof visual.title,"%s",title?title:"");if(cards)memcpy(visual.cards,cards,visual.count*sizeof(card_t));if(bytes&&picture_buf)memcpy(picture_buf,bytes,PIC_BYTES);xSemaphoreGive(visual_mutex);
}
void visual_clear(void){publish(VIEW_CHAT,"",NULL,0,NULL);}
void visual_cards(const char *title,const card_t *cards,unsigned count){publish(VIEW_CARDS,title,cards,count,NULL);}
void visual_clock(void){publish(VIEW_CLOCK,"Local time",NULL,0,NULL);}
void visual_picture(const char *title,const uint8_t *bytes){if(picture_buf)publish(VIEW_PICTURE,title,NULL,0,bytes);}
void visual_read(visual_t*out,uint8_t*image,unsigned last){if(!visual_mutex){memset(out,0,sizeof *out);return;}xSemaphoreTake(visual_mutex,portMAX_DELAY);*out=visual;if(image&&picture_buf&&visual.kind==VIEW_PICTURE&&visual.revision!=last)memcpy(image,picture_buf,PIC_BYTES);xSemaphoreGive(visual_mutex);}
void clock_text(char*out,size_t cap){time_t now=time(NULL);if(now<1700000000){snprintf(out,cap,"--:--");return;}struct tm t;if(localtime_r(&now,&t))strftime(out,cap,"%H:%M",&t);else snprintf(out,cap,"--:--");}
bool timer_set(unsigned seconds){if(!seconds||seconds>86400)return false;atomic_store(&timer_end,(unsigned)(esp_timer_get_time()/1000000)+seconds);return true;}
void timer_cancel(void){atomic_store(&timer_end,0);}
bool timer_due(void){unsigned end=atomic_load(&timer_end);return end&&(unsigned)(esp_timer_get_time()/1000000)>=end&&atomic_compare_exchange_strong(&timer_end,&end,0);}
void timer_text(char*out,size_t cap){int64_t end=atomic_load(&timer_end);if(!end){snprintf(out,cap,"No timer");return;}int64_t n=end-esp_timer_get_time()/1000000;if(n<0)n=0;snprintf(out,cap,"Timer %02lld:%02lld",(long long)n/60,(long long)n%60);}
void url_encode(const char*src,char*out,size_t cap){size_t n=0;if(!cap)return;for(;*src;src++){unsigned char c=*src;if((isalnum(c)&&c<128)||c=='-'||c=='_'||c=='.'||c=='~'){if(n+1>=cap)break;out[n++]=c;}else{if(n+3>=cap)break;snprintf(out+n,cap-n,"%%%02X",c);n+=3;}}out[n]=0;}
static uint8_t *get(const char *host,unsigned port,const char *path,const char *token,const char *user,const char *password,size_t limit,size_t*n){
 *n=0;if(!local_ip(host)||!wifi_ready()||!path||path[0]!='/')return NULL;char url[1536],auth[160];if(snprintf(url,sizeof url,"http://%s:%u%s",host,port,path)>=(int)sizeof url)return NULL;
 esp_http_client_config_t cfg={.url=url,.timeout_ms=6000,.disable_auto_redirect=true,.buffer_size=4096};if(user&&*user&&(!token||!*token)){cfg.username=user;cfg.password=password;cfg.auth_type=HTTP_AUTH_TYPE_BASIC;}
 esp_http_client_handle_t c=esp_http_client_init(&cfg);if(!c)return NULL;uint8_t *r=NULL;bool ok=false;if(token&&*token){snprintf(auth,sizeof auth,"Bearer %s",token);esp_http_client_set_header(c,"Authorization",auth);}
 if(esp_http_client_open(c,0)!=ESP_OK)goto done;int64_t len=esp_http_client_fetch_headers(c);if(esp_http_client_get_status_code(c)!=200||len>(int64_t)limit)goto done;
 r=heap_caps_malloc(limit+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!r)goto done;while(*n<limit){int count=esp_http_client_read(c,(char*)r+*n,limit-*n);if(count<0)goto done;if(!count)break;*n+=count;}if(!esp_http_client_is_complete_data_received(c))goto done;r[*n]=0;ok=true;
 done:esp_http_client_close(c);esp_http_client_cleanup(c);if(!ok){free(r);r=NULL;*n=0;}return r;
}
uint8_t *companion_get(const settings_t*s,const char*path,size_t limit,size_t*n){*n=0;if(strlen(s->companion_token)<16)return NULL;return get(s->companion_host[0]?s->companion_host:s->host,8090,path,s->companion_token,NULL,NULL,limit,n);}
static cJSON *companion_json(const settings_t*s,const char*path){size_t n;uint8_t*r=companion_get(s,path,32768,&n);if(!r)return NULL;cJSON*j=cJSON_ParseWithLength((char*)r,n);free(r);return j;}
bool companion_clock(const settings_t*s){cJSON*j=companion_json(s,"/v1/time");const cJSON*e=cJSON_GetObjectItemCaseSensitive(j,"epoch");bool ok=cJSON_IsNumber(e)&&e->valuedouble>1700000000&&e->valuedouble<4102444800.0;if(ok){struct timeval t={.tv_sec=(time_t)e->valuedouble};settimeofday(&t,NULL);}cJSON_Delete(j);return ok;}
bool companion_picture(const settings_t*s,const char*q,char*out,size_t cap){char encoded[ASK_MAX*3],path[ASK_MAX*3+80];url_encode(q,encoded,sizeof encoded);snprintf(path,sizeof path,"/v1/catalog?kind=pictures&q=%s",encoded);cJSON*j=companion_json(s,path);cJSON*item=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(j,"items"),0);const char*id=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item,"id")),*title=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(item,"title"));bool ok=false;size_t n;uint8_t*r=NULL;
 if(id&&strlen(id)==24&&title){snprintf(path,sizeof path,"/v1/picture?id=%s",id);r=companion_get(s,path,PIC_BYTES,&n);if(r&&n==PIC_BYTES&&picture_buf){visual_picture(title,r);snprintf(out,cap,"Showing %s.",title);ok=true;}}
 if(!ok)snprintf(out,cap,"Picture not found or companion unavailable.");free(r);cJSON_Delete(j);return ok;}
static void card(card_t*c,const char*l,const char*v,int percent){snprintf(c->label,sizeof c->label,"%s",l);snprintf(c->value,sizeof c->value,"%s",v);c->percent=percent;}
bool companion_dashboard(const settings_t*s,char*out,size_t cap){cJSON*j=companion_json(s,"/v1/dashboard"),*a=cJSON_GetObjectItemCaseSensitive(j,"cards"),*it;card_t cards[6];unsigned n=0;cJSON_ArrayForEach(it,a){const char*l=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"label")),*v=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"value"));cJSON*p=cJSON_GetObjectItemCaseSensitive(it,"percent");if(l&&v&&n<6){card(&cards[n++],l,v,cJSON_IsNumber(p)&&p->valueint>=0&&p->valueint<=100?p->valueint:-1);}}cJSON*stamp=cJSON_GetObjectItemCaseSensitive(j,"updated_at");bool old=cJSON_IsNumber(stamp)&&time(NULL)>1700000000&&time(NULL)-(time_t)stamp->valuedouble>60;cJSON_Delete(j);if(!n){snprintf(out,cap,"No dashboard data. Configure the companion's dashboard JSON.");return false;}visual_cards(old?"Local server dashboard | stale":"Local server dashboard",cards,n);snprintf(out,cap,old?"Dashboard has %u values, but the data is older than one minute.":"Dashboard ready. %u values displayed.",n);return true;}
static bool temperature(const cJSON*j,char*out,size_t cap){cJSON*t=cJSON_GetObjectItemCaseSensitive(j,"temperatureC");if(!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"valid"))||!cJSON_IsNumber(t)||t->valuedouble<-100||t->valuedouble>100)return false;snprintf(out,cap,"%.1f C",t->valuedouble);return true;}
bool station_weather(const settings_t*s,char*out,size_t cap){size_t n;uint8_t*r=get(s->weather_host,80,"/api/status",s->weather_token,s->weather_user,s->weather_password,32768,&n);if(!r){snprintf(out,cap,"Weather station unavailable. Check its address and network.");return false;}cJSON*j=cJSON_ParseWithLength((char*)r,n);free(r);if(!j){snprintf(out,cap,"Invalid weather station response.");return false;}card_t cards[6];unsigned count=0;char value[64];cJSON*w=cJSON_GetObjectItemCaseSensitive(j,"weather"),*l=cJSON_GetObjectItemCaseSensitive(j,"local"),*remote=cJSON_GetObjectItemCaseSensitive(j,"remote"),*it;size_t used=0;out[0]=0;
 if(temperature(w,value,sizeof value)){const char*city=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(w,"city"));card(&cards[count++],city?city:"Outside (weather)",value,-1);}
 if(temperature(l,value,sizeof value)){card(&cards[count++],"Local sensor",value,-1);cJSON*h=cJSON_GetObjectItemCaseSensitive(l,"humidityPercent");if(cJSON_IsNumber(h)&&h->valuedouble>=0&&h->valuedouble<=100){snprintf(value,sizeof value,"%.0f %%",h->valuedouble);card(&cards[count++],"Local humidity",value,h->valueint);}}
 cJSON_ArrayForEach(it,remote){if(count>=6)break;const char*name=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"name"));cJSON*age=cJSON_GetObjectItemCaseSensitive(it,"ageSeconds");if(temperature(it,value,sizeof value)){if(cJSON_IsNumber(age)&&age->valueint>900)strncat(value," (old)",sizeof value-strlen(value)-1);card(&cards[count++],name?name:"Remote sensor",value,-1);}}
 cJSON_Delete(j);if(!count){snprintf(out,cap,"No valid temperature readings from the station.");return false;}for(unsigned i=0;i<count&&used<cap-1;i++){int k=snprintf(out+used,cap-used,"%s: %s. ",cards[i].label,cards[i].value);if(k<0||(size_t)k>=cap-used)break;used+=k;}visual_cards("Weather station | reported readings",cards,count);return true;}
