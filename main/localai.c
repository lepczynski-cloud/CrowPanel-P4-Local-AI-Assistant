#include "app.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "esp_random.h"
#define JSON_LIMIT (128*1024)
#define WAV_LIMIT (8*1024*1024)
#define HISTORY 3
static bool wake_request=false;
static char history_q[HISTORY][ASK_MAX],history_a[HISTORY][ANSWER_MAX];static unsigned history_count;
void ai_clear_history(void){history_count=0;memset(history_q,0,sizeof history_q);memset(history_a,0,sizeof history_a);}
static void keep(const char*q,const char*a){if(history_count==HISTORY){memmove(history_q,history_q+1,sizeof history_q[0]*(HISTORY-1));memmove(history_a,history_a+1,sizeof history_a[0]*(HISTORY-1));history_count--;}snprintf(history_q[history_count],ASK_MAX,"%s",q);snprintf(history_a[history_count],ANSWER_MAX,"%s",a);history_count++;}
static uint8_t *request(const settings_t*s,const char*path,const char*type,const void*body,size_t len,size_t limit,size_t*out,int*status){
 *out=0;*status=0;if(!local_ip(s->host)||!settings_valid(s)||!wifi_ready())return NULL;char url[160],auth[160];snprintf(url,sizeof url,"http://%s:%s%s",s->host,s->port,path);esp_http_client_config_t cfg={.url=url,.timeout_ms=wake_request?8000:90000,.disable_auto_redirect=true,.buffer_size=4096,.buffer_size_tx=4096};esp_http_client_handle_t c=esp_http_client_init(&cfg);if(!c)return NULL;uint8_t*r=NULL;bool ok=false;esp_http_client_set_method(c,body?HTTP_METHOD_POST:HTTP_METHOD_GET);if(type)esp_http_client_set_header(c,"Content-Type",type);if(s->token[0]){snprintf(auth,sizeof auth,"Bearer %s",s->token);esp_http_client_set_header(c,"Authorization",auth);}
 if (esp_http_client_open(c, len) != ESP_OK) {
     goto done;
 }
 for (size_t p = 0; p < len;) {
     size_t n = len - p;
     if (n > 4096) { n = 4096; }
     int sent = esp_http_client_write(c, (const char *)body + p, n);
     if (sent <= 0) { goto done; }
     p += sent;
 }
 int64_t content = esp_http_client_fetch_headers(c);
 *status = esp_http_client_get_status_code(c);
 if (content > (int64_t)limit) { goto done; }
 size_t cap = content > 0 ? (size_t)content : 8192;
 if (cap > limit) { cap = limit; }
 if (!cap) { cap = 1; }
 r = heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
 if (!r) { goto done; }
 for(;;){if(*out==cap){if(esp_http_client_is_complete_data_received(c))break;if(cap==limit)goto done;size_t next=cap*2;if(next>limit)next=limit;uint8_t*t=heap_caps_realloc(r,next+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!t)goto done;r=t;cap=next;}int n=esp_http_client_read(c,(char*)r+*out,cap-*out);if(n<0)goto done;if(n==0){if(!esp_http_client_is_complete_data_received(c))goto done;break;}*out+=n;}r[*out]=0;ok=(*status>=200&&*status<300);
 done:esp_http_client_close(c);esp_http_client_cleanup(c);if(!ok){free(r);r=NULL;*out=0;}return r;
}
static bool has_model(const cJSON*list,const char*id){if(!id[0])return false;const cJSON*e;cJSON_ArrayForEach(e,list){const cJSON*v=cJSON_GetObjectItemCaseSensitive(e,"id");if(cJSON_IsString(v)&&!strcmp(v->valuestring,id))return true;}return false;}
bool ai_health(const settings_t*s,char*out,size_t cap){size_t n;int status;uint8_t*r=request(s,"/v1/models",NULL,NULL,0,JSON_LIMIT,&n,&status);if(!r){snprintf(out,cap,"LocalAI unreachable (HTTP %d). Check address, firewall and API key.",status);return false;}cJSON*j=cJSON_Parse((char*)r);free(r);const cJSON*d=cJSON_GetObjectItemCaseSensitive(j,"data");bool chat=has_model(d,s->chat);snprintf(out,cap,"LocalAI connected.\nChat: %s\nVision: %s\nSTT: %s\nTTS: %s\nAudio hardware: %s\nModel listing is not an inference test.",chat?"listed":"missing",has_model(d,s->vision)?"listed":"missing",has_model(d,s->stt)?"listed":"missing",has_model(d,s->tts)?"listed":"missing",board_audio_ready()?"ready":"unavailable");cJSON_Delete(j);return chat;}
static cJSON* msg(cJSON*a,const char*role){cJSON*m=cJSON_CreateObject();if(m){cJSON_AddStringToObject(m,"role",role);cJSON_AddItemToArray(a,m);}return m;}
bool ai_chat(const settings_t*s,const char*q,const uint8_t*jpg,size_t jlen,char*out,size_t cap){
 cJSON*j=cJSON_CreateObject();if(!j)return false;bool ok=false;char*body=NULL,*uri=NULL;uint8_t*r=NULL;cJSON*res=NULL;cJSON_AddStringToObject(j,"model",jpg?s->vision:s->chat);cJSON_AddBoolToObject(j,"stream",false);cJSON_AddNumberToObject(j,"temperature",0.55);cJSON_AddNumberToObject(j,"max_tokens",512);cJSON*meta=cJSON_AddObjectToObject(j,"metadata");if(meta)cJSON_AddStringToObject(meta,"enable_thinking","false");cJSON*a=cJSON_AddArrayToObject(j,"messages");if(!a)goto done;
 const char*sys=s->polish?"Odpowiadaj po polsku, krotko i naturalnie. Jestes Hector, profesjonalnym lokalnym asystentem biurkowym, spokojnym, precyzyjnym, z subtelnym suchym humorem. Nie udawaj wykonania czynnosci. Obraz opisuj tylko na podstawie tego, co widzisz. Zaznacz niepewnosc.":"You are Hector, a professional local desk assistant. Be calm, precise and concise, with occasional understated dry wit. Default to English. Never claim you performed an action you cannot perform. Describe only visible evidence in images and state uncertainty. Avoid flirtation and sexual jokes. Device controls are handled by firmware. Never pretend to start music, change settings, read local sensors or execute commands.";
 cJSON_AddStringToObject(msg(a,"system"),"content",sys);if(!jpg){for(unsigned i=0;i<history_count;i++){cJSON_AddStringToObject(msg(a,"user"),"content",history_q[i]);cJSON_AddStringToObject(msg(a,"assistant"),"content",history_a[i]);}}
 cJSON*m=msg(a,"user");if(!m)goto done;if(jpg){if(!jlen||jlen>2*1024*1024)goto done;size_t b64=4*((jlen+2)/3)+1,actual=0;const char*prefix="data:image/jpeg;base64,";size_t pre=strlen(prefix);uri=heap_caps_malloc(pre+b64,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!uri)goto done;memcpy(uri,prefix,pre);if(mbedtls_base64_encode((uint8_t*)uri+pre,b64,&actual,jpg,jlen))goto done;uri[pre+actual]=0;cJSON*content=cJSON_AddArrayToObject(m,"content");if(!content)goto done;cJSON*t=cJSON_CreateObject();cJSON_AddItemToArray(content,t);cJSON_AddStringToObject(t,"type","text");cJSON_AddStringToObject(t,"text",q);cJSON*v=cJSON_CreateObject();cJSON_AddItemToArray(content,v);cJSON_AddStringToObject(v,"type","image_url");cJSON*u=cJSON_AddObjectToObject(v,"image_url");cJSON_AddStringToObject(u,"url",uri);free(uri);uri=NULL;}else cJSON_AddStringToObject(m,"content",q);
 body=cJSON_PrintUnformatted(j);if(!body)goto done;size_t n;int status;r=request(s,"/v1/chat/completions","application/json",body,strlen(body),JSON_LIMIT,&n,&status);if(!r){snprintf(out,cap,"Model request failed (HTTP %d). Verify %s model ID and availability.",status,jpg?"vision":"chat");goto done;}res=cJSON_Parse((char*)r);cJSON*choice=cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(res,"choices"),0);cJSON*text=cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(choice,"message"),"content");if(!cJSON_IsString(text)||!text->valuestring[0]){snprintf(out,cap,"Model returned no text.");goto done;}snprintf(out,cap,"%s",text->valuestring);if(!jpg)keep(q,out);ok=true;
 done:free(uri);free(r);cJSON_free(body);cJSON_Delete(j);cJSON_Delete(res);return ok;
}
bool ai_transcribe(const settings_t*s,const uint8_t*w,size_t len,char*out,size_t cap){char boundary[40],type[100],head[512],tail[64];snprintf(boundary,sizeof boundary,"p4-%08lx%08lx",(unsigned long)esp_random(),(unsigned long)esp_random());snprintf(type,sizeof type,"multipart/form-data; boundary=%s",boundary);int h=snprintf(head,sizeof head,"--%s\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n%s\r\n--%s\r\nContent-Disposition: form-data; name=\"language\"\r\n\r\n%s\r\n--%s\r\nContent-Disposition: form-data; name=\"file\"; filename=\"speech.wav\"\r\nContent-Type: audio/wav\r\n\r\n",boundary,s->stt,boundary,s->polish?"pl":"en",boundary);int t=snprintf(tail,sizeof tail,"\r\n--%s--\r\n",boundary);if(h<0||h>=sizeof head||t<0||t>=sizeof tail)return false;size_t total=h+len+t;uint8_t*b=heap_caps_malloc(total,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!b)return false;memcpy(b,head,h);memcpy(b+h,w,len);memcpy(b+h+len,tail,t);size_t n;int status;uint8_t*r=request(s,"/v1/audio/transcriptions",type,b,total,JSON_LIMIT,&n,&status);free(b);if(!r)return false;cJSON*j=cJSON_Parse((char*)r);free(r);cJSON*v=cJSON_GetObjectItemCaseSensitive(j,"text");bool ok=cJSON_IsString(v)&&v->valuestring[0];if(ok)snprintf(out,cap,"%s",v->valuestring);cJSON_Delete(j);return ok;}
bool ai_speak(const settings_t*s,const char*text){cJSON*j=cJSON_CreateObject();if(!j)return false;cJSON_AddStringToObject(j,"model",s->tts);cJSON_AddStringToObject(j,"voice",s->voice);cJSON_AddStringToObject(j,"input",text);cJSON_AddStringToObject(j,"response_format","wav");cJSON_AddStringToObject(j,"language",s->polish?"pl":"en");char*b=cJSON_PrintUnformatted(j);cJSON_Delete(j);if(!b)return false;size_t n;int status;uint8_t*r=request(s,"/v1/audio/speech","application/json",b,strlen(b),WAV_LIMIT,&n,&status);cJSON_free(b);if(!r)return false;bool ok=board_play(r,n);free(r);return ok;}

bool ai_transcribe_wake(const settings_t*s,const uint8_t*w,size_t n,char*out,size_t cap){wake_request=true;settings_t copy=*s;copy.polish=false;bool ok=ai_transcribe(&copy,w,n,out,cap);wake_request=false;return ok;}
