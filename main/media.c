#include "app.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_http_client.h"
#include "esp_vfs_fat.h"
#include "esp_random.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "driver/gpio.h"
#include "cJSON.h"

static SemaphoreHandle_t lock;
static track_t browse[MEDIA_MAX], queue[MEDIA_MAX];
static unsigned count,total,offset,qcount,qindex,revision,position,level;
static library_kind_t kind,queue_kind;
static atomic_bool active,stop;
static bool paused,sd_ready,shuffle_enabled;
static char title[96],error[120];
static settings_t player_cfg;
static sdmmc_card_t *sdcard;

static void take(void){if(lock)xSemaphoreTake(lock,portMAX_DELAY);}
static void give(void){if(lock)xSemaphoreGive(lock);}
void media_init(void){lock=xSemaphoreCreateMutex();}
bool media_active(void){return atomic_load(&active);}
void media_set_shuffle(bool enabled){if(!lock){shuffle_enabled=enabled;return;}take();shuffle_enabled=enabled;revision++;give();}
bool media_shuffle_enabled(void){if(!lock)return shuffle_enabled;take();bool enabled=shuffle_enabled;give();return enabled;}

void media_read(media_view_t *out)
{
    memset(out,0,sizeof *out);if(!lock)return;take();
    out->revision=revision;out->count=count;out->total=total;out->offset=offset;
    out->position=position;out->level=level;out->active=media_active();out->paused=paused;
    out->sd_ready=sd_ready;out->shuffle=shuffle_enabled;out->kind=kind;
    snprintf(out->title,sizeof out->title,"%s",title);snprintf(out->error,sizeof out->error,"%s",error);
    for(unsigned i=0;i<count;i++)snprintf(out->items[i],sizeof out->items[i],"%s",browse[i].title);
    give();
}

bool media_folder_at(unsigned index,char *out,size_t cap)
{
    if(!out||!cap||!lock)return false;take();bool ok=kind==LIB_NAS_FOLDERS&&index<count;
    if(ok)snprintf(out,cap,"%s",browse[index].path[0]?browse[index].path:browse[index].title);give();return ok;
}

bool media_sd_mount(void)
{
    if(!lock)return false;take();bool ready=sd_ready;give();if(ready)return true;
    // Elecrow V1.x lesson 08: SDMMC 1-bit, CLK43/CMD44/D0=39, separate from C6 SDIO slot1.
    sdmmc_host_t host=SDMMC_HOST_DEFAULT();host.slot=SDMMC_HOST_SLOT_0;host.max_freq_khz=10000;
    sdmmc_slot_config_t slot=SDMMC_SLOT_CONFIG_DEFAULT();slot.width=1;slot.clk=GPIO_NUM_43;slot.cmd=GPIO_NUM_44;slot.d0=GPIO_NUM_39;slot.flags=SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t cfg={.format_if_mount_failed=false,.max_files=5,.allocation_unit_size=16*1024};
    esp_err_t e=esp_vfs_fat_sdmmc_mount("/sdcard",&host,&slot,&cfg,&sdcard);
    take();sd_ready=e==ESP_OK;revision++;give();return e==ESP_OK;
}

static bool query_match(const char*s,const char*q){if(!q||!*q)return true;size_t n=strlen(q);for(;*s;s++)if(!strncasecmp(s,q,n))return true;return false;}
static int cmp(const void*a,const void*b){return strcasecmp(((const track_t*)a)->title,((const track_t*)b)->title);}
static void scan_sd(const char*dir,const char*q,track_t*items,unsigned*n,unsigned depth)
{
    if(depth>4||*n>=MEDIA_MAX)return;DIR*d=opendir(dir);if(!d)return;struct dirent*e;
    while(*n<MEDIA_MAX&&(e=readdir(d))){
        if(e->d_name[0]=='.')continue;char p[256];if(snprintf(p,sizeof p,"%s/%s",dir,e->d_name)>=(int)sizeof p)continue;
        struct stat st;if(stat(p,&st)!=0)continue;if(S_ISDIR(st.st_mode)){scan_sd(p,q,items,n,depth+1);continue;}
        const char*ext=strrchr(e->d_name,'.');if(!S_ISREG(st.st_mode)||!ext||strcasecmp(ext,".wav")||!query_match(e->d_name,q))continue;
        track_t*t=&items[(*n)++];snprintf(t->path,sizeof t->path,"%s",p);snprintf(t->title,sizeof t->title,"%.*s",(int)(ext-e->d_name),e->d_name);
    }
    closedir(d);
}
static bool safe_id(const char*s){if(!s||strlen(s)!=24)return false;for(;*s;s++)if(!((*s>='0'&&*s<='9')||(*s>='a'&&*s<='f')))return false;return true;}
static unsigned parse_tracks(cJSON*j,track_t*list)
{
    cJSON*it,*a=cJSON_GetObjectItemCaseSensitive(j,"items");unsigned n=0;
    cJSON_ArrayForEach(it,a){
        const char*id=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"id"));
        const char*name=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"title"));
        const char*path=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(it,"path"));
        if(n==MEDIA_MAX)break;
        if(safe_id(id)&&name&&*name){
            snprintf(list[n].id,sizeof list[n].id,"%s",id);
            snprintf(list[n].title,sizeof list[n].title,"%s",name);
            if(path)snprintf(list[n].path,sizeof list[n].path,"%s",path);
            n++;
        }
    }
    return n;
}

bool media_load(const settings_t*s,library_kind_t k,const char*q,unsigned off)
{
    track_t*list=calloc(MEDIA_MAX,sizeof(track_t));if(!list)return false;unsigned n=0,t=0;bool ok=false;
    if(k==LIB_SD){
        off=0;if(media_sd_mount()){scan_sd("/sdcard/music",q,list,&n,0);qsort(list,n,sizeof(track_t),cmp);t=n;ok=true;}
    }else{
        char encoded[ASK_MAX*3],path[ASK_MAX*3+120];url_encode(q?q:"",encoded,sizeof encoded);
        if(k==LIB_NAS_FOLDERS)snprintf(path,sizeof path,"/v1/folders?offset=%u",off);
        else snprintf(path,sizeof path,"/v1/catalog?kind=%s&offset=%u&q=%s",k==LIB_PLAYLISTS?"playlists":"music",off,encoded);
        size_t bytes;uint8_t*r=companion_get(s,path,32768,&bytes);
        if(r){
            cJSON*j=cJSON_ParseWithLength((char*)r,bytes);free(r);
            if(cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(j,"items"))){
                n=parse_tracks(j,list);cJSON*x=cJSON_GetObjectItemCaseSensitive(j,"total");t=cJSON_IsNumber(x)&&x->valueint>=0?(unsigned)x->valueint:n;ok=true;
            }
            cJSON_Delete(j);
        }
    }
    take();kind=k;count=n;total=t;offset=off;memcpy(browse,list,n*sizeof(track_t));error[0]=0;revision++;give();free(list);return ok;
}

bool media_first(char*out,size_t cap){take();bool found=count>0;if(found)snprintf(out,cap,"%s",browse[0].title);give();return found;}
static void progress(const int16_t *samples,size_t n,unsigned frames){uint32_t sum=0;for(size_t i=0;i<n;i++){int v=samples[i];sum+=(unsigned)(v<0?-v:v);}take();position=frames/RATE;level=n?(sum/n)*100/8000:0;if(level>100)level=100;give();}
static bool send_pcm(const int16_t*b,size_t n,unsigned*frames){if(atomic_load(&stop))return false;if(!board_stream_write(b,n))return false;*frames+=n;progress(b,n,*frames);return true;}

static void nas_headers(esp_http_client_handle_t c,const settings_t *s)
{
    if(!s->nas_host[0])return;
    esp_http_client_set_header(c,"X-Hector-NAS-Host",s->nas_host);
    esp_http_client_set_header(c,"X-Hector-NAS-Share",s->nas_share);
    esp_http_client_set_header(c,"X-Hector-NAS-User",s->nas_user);
    esp_http_client_set_header(c,"X-Hector-NAS-Password",s->nas_password);
    esp_http_client_set_header(c,"X-Hector-NAS-Folders",s->nas_folders);
}
static bool net_play(const track_t*t,unsigned start,unsigned*frames)
{
    char url[180],auth[160];const char*host=player_cfg.companion_host[0]?player_cfg.companion_host:player_cfg.host;
    if(!local_ip(host)||strlen(player_cfg.companion_token)<16||!safe_id(t->id)||!wifi_ready())return false;
    snprintf(url,sizeof url,"http://%s:8090/v1/pcm?id=%s&start=%u",host,t->id,start);snprintf(auth,sizeof auth,"Bearer %s",player_cfg.companion_token);
    esp_http_client_config_t cfg={.url=url,.timeout_ms=3500,.disable_auto_redirect=true,.buffer_size=4096};
    esp_http_client_handle_t c=esp_http_client_init(&cfg);if(!c)return false;
    esp_http_client_set_header(c,"Authorization",auth);nas_headers(c,&player_cfg);
    bool ok=false,opened=false;int16_t data[1024];size_t used=0;*frames=start*RATE;
    if(esp_http_client_open(c,0)!=ESP_OK)goto done;
    esp_http_client_fetch_headers(c);
    if(esp_http_client_get_status_code(c)!=200||atomic_load(&stop))goto done;
    if(!board_stream_begin())goto done;opened=true;
    while(!atomic_load(&stop)){
        int n=esp_http_client_read(c,(char*)data+used,sizeof(data)-used);if(n<0)break;
        if(n==0){ok=used==0&&*frames>start*RATE&&esp_http_client_is_complete_data_received(c);break;}
        used+=(size_t)n;size_t even=used&~(size_t)1;
        if(even&&!send_pcm(data,even/2,frames))break;
        unsigned char extra=((unsigned char*)data)[used-1];used-=even;if(used)((unsigned char*)data)[0]=extra;
    }
done:
    if(opened)board_stream_end();esp_http_client_close(c);esp_http_client_cleanup(c);return ok;
}

static unsigned le16(const uint8_t*p){return p[0]|((unsigned)p[1]<<8);}
static uint32_t le32(const uint8_t*p){return le16(p)|((uint32_t)le16(p+2)<<16);}
static bool sd_play(const track_t*t,unsigned start,unsigned*frames)
{
    FILE*f=fopen(t->path,"rb");if(!f)return false;uint8_t h[16];unsigned ch=0,rate=0;uint32_t bytes=0;long data=0;bool opened=false,ok=false;
    if(fread(h,1,12,f)!=12||memcmp(h,"RIFF",4)||memcmp(h+8,"WAVE",4))goto done;
    for(int chunks=0;chunks<128&&fread(h,1,8,f)==8;chunks++){
        uint32_t n=le32(h+4);long p=ftell(f);if(p<0||n>0x7ffffff0u||p>0x7fffffffL-(long)n-1)goto done;
        if(!memcmp(h,"fmt ",4)){if(n<16||fread(h,1,16,f)!=16||le16(h)!=1||le16(h+14)!=16)goto done;ch=le16(h+2);rate=le32(h+4);}
        else if(!memcmp(h,"data",4)){bytes=n;data=p;break;}
        if(fseek(f,p+n+(n&1),SEEK_SET)!=0)goto done;
    }
    if((ch!=1&&ch!=2)||rate<8000||rate>48000||!bytes||bytes%(2*ch))goto done;
    uint64_t skip=(uint64_t)start*rate*ch*2;if(skip>=bytes)goto done;
    if(fseek(f,data+(long)skip,SEEK_SET)!=0||atomic_load(&stop)||!board_stream_begin())goto done;
    opened=true;uint32_t left=bytes-(uint32_t)skip;*frames=start*RATE;unsigned phase=0;int16_t out[512];size_t n=0;
    while(left&&!atomic_load(&stop)){
        if(fread(h,1,2*ch,f)!=2*ch)break;left-=2*ch;int32_t v=(int16_t)le16(h);if(ch==2)v=(v+(int16_t)le16(h+2))/2;
        phase+=RATE;while(phase>=rate){out[n++]=(int16_t)v;phase-=rate;if(n==512){if(!send_pcm(out,n,frames))goto done;n=0;}}
    }
    if(n&&!atomic_load(&stop)&&!send_pcm(out,n,frames))goto done;ok=left==0;
done:
    if(opened)board_stream_end();fclose(f);return ok;
}

static void shuffle_tracks(track_t *items,unsigned n,unsigned start)
{
    if(n<=start+1)return;
    for(unsigned i=n-1;i>start;i--){unsigned j=start+(esp_random()%(i-start+1));track_t tmp=items[i];items[i]=items[j];items[j]=tmp;}
}
static void playback(void*unused)
{
    (void)unused;
    for(;;){
        take();if(qindex>=qcount||atomic_load(&stop)){give();break;}
        track_t t=queue[qindex];unsigned start=position;library_kind_t k=queue_kind;snprintf(title,sizeof title,"%s",t.title);error[0]=0;revision++;give();
        unsigned frames=start*RATE;bool ok=k==LIB_SD?sd_play(&t,start,&frames):net_play(&t,start,&frames);
        take();position=frames/RATE;level=0;
        if(atomic_load(&stop)){paused=true;give();break;}
        if(!ok){snprintf(error,sizeof error,"Playback failed. Check source, format, QNAP access and audio.");paused=true;give();break;}
        if(qindex+1>=qcount){position=0;paused=false;qindex=0;give();break;}
        qindex++;position=0;give();
    }
    take();level=0;atomic_store(&active,false);revision++;give();vTaskDelete(NULL);
}

bool media_pause(void){if(!media_active())return true;atomic_store(&stop,true);for(unsigned i=0;i<80&&media_active();i++)vTaskDelay(pdMS_TO_TICKS(100));return !media_active();}
bool media_resume(const settings_t*s)
{
    if(media_active())return true;if(!board_audio_ready())return false;take();
    if(!qcount||qindex>=qcount){give();return false;}player_cfg=*s;paused=false;atomic_store(&stop,false);atomic_store(&active,true);
    snprintf(title,sizeof title,"%s",queue[qindex].title);error[0]=0;revision++;give();
    if(xTaskCreate(playback,"music",8192,NULL,4,NULL)!=pdPASS){take();atomic_store(&active,false);paused=true;give();return false;}return true;
}
bool media_step(const settings_t*s,int direction){if(!media_pause())return false;take();if(!qcount){give();return false;}qindex=direction<0?(qindex+qcount-1)%qcount:(qindex+1)%qcount;position=0;give();return media_resume(s);}

bool media_select(const settings_t*s,unsigned i)
{
    if(!media_pause())return false;take();if(i>=count||kind==LIB_NAS_FOLDERS){give();return false;}
    track_t selected=browse[i];library_kind_t k=kind;bool shuffle=shuffle_enabled;give();
    if(k==LIB_PLAYLISTS){
        char path[80];snprintf(path,sizeof path,"/v1/playlist?id=%s",selected.id);size_t n;uint8_t*r=companion_get(s,path,32768,&n);if(!r)return false;
        track_t*list=calloc(MEDIA_MAX,sizeof(track_t));if(!list){free(r);return false;}cJSON*j=cJSON_ParseWithLength((char*)r,n);free(r);unsigned num=parse_tracks(j,list);cJSON_Delete(j);if(!num){free(list);return false;}
        if(shuffle)shuffle_tracks(list,num,0);take();memcpy(queue,list,num*sizeof(track_t));qcount=num;qindex=0;queue_kind=LIB_TRACKS;position=0;give();free(list);
    }else{
        take();
        if(shuffle){queue[0]=selected;unsigned n=1;for(unsigned x=0;x<count&&n<MEDIA_MAX;x++)if(x!=i)queue[n++]=browse[x];qcount=n;qindex=0;shuffle_tracks(queue,qcount,1);}
        else{memcpy(queue,browse,count*sizeof(track_t));qcount=count;qindex=i;}
        queue_kind=k;position=0;give();
    }
    return media_resume(s);
}
