#include "dashboard_data.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static const cJSON *get(const cJSON *j,const char *k){return cJSON_GetObjectItemCaseSensitive(j,k);}
static const char *str(const cJSON *j,const char *k){return cJSON_GetStringValue(get(j,k));}
static int number(const cJSON *j,const char *k,double *v){const cJSON *x=get(j,k);if(!cJSON_IsNumber(x)||!isfinite(x->valuedouble)||x->valuedouble<0||x->valuedouble>1e16)return 0;*v=x->valuedouble;return 1;}
static unsigned tenth(double x){return (unsigned)(x>100000000.0?1000000000U:x*10.0+0.5);}
static int percent(double x){return x<0?-1:x>100?100:(int)(x+0.5);}
static void add(dashboard_card_t *cards,unsigned *n,const char *label,const char *value,int bar){
    if(*n>=6)return;
    dashboard_card_t *c=&cards[(*n)++];
    snprintf(c->label,sizeof c->label,"%s",label);snprintf(c->value,sizeof c->value,"%s",value);c->percent=bar;
}
unsigned dashboard_parse(const cJSON *r,const cJSON *s,const cJSON *v,const char *chat,dashboard_card_t cards[6],char *title,size_t cap)
{
    const cJSON *models=get(s,"loaded_models"), *ram=get(r,"ram"), *cpu=get(r,"cpu"), *disk=get(r,"disk"), *gpus=get(r,"gpus");
    const cJSON *telemetry=get(get(r,"telemetry"),"live"), *model=NULL,*item;
    int loaded=cJSON_IsArray(models)?cJSON_GetArraySize(models):-1;
    cJSON_ArrayForEach(item,models){const char *id=str(item,"id");if(id&&chat&&!strcmp(id,chat)){model=item;break;}}
    const char *version=str(v,"version");char ver[32]="";
    if(version){size_t len=strcspn(version," (");if(len>=sizeof ver)len=sizeof ver-1;memcpy(ver,version,len);ver[len]=0;}
    if(loaded>=0)snprintf(title,cap,"LocalAI%s%s | %d loaded",ver[0]?" ":"",ver,loaded);
    else snprintf(title,cap,"LocalAI%s%s | direct API",ver[0]?" ":"",ver);
    unsigned n=0;char value[64];double p,total,used,free_space,cores;
    if(number(cpu,"usage_percent",&p)&&p<=100){
        unsigned t=tenth(p);
        if(number(cpu,"logical_cores",&cores)&&cores<=1024)snprintf(value,sizeof value,"%u.%u%% / %u cores",t/10,t%10,(unsigned)cores);
        else snprintf(value,sizeof value,"%u.%u%%",t/10,t%10);
        add(cards,&n,"CPU",value,percent(p));
    }
    if(!cJSON_IsObject(ram))ram=get(r,"aggregate");
    if((number(ram,"total",&total)||number(ram,"total_memory",&total))&&total>0&&
       (number(ram,"used",&used)||number(ram,"used_memory",&used))&&used<=total){
        unsigned a=tenth(used/1073741824.0),b=tenth(total/1073741824.0);
        snprintf(value,sizeof value,"%u.%u / %u.%u GiB",a/10,a%10,b/10,b%10);
        add(cards,&n,"RAM (SERVER)",value,percent(100*used/total));
    }
    double gpu_count=0,gpu_layers=-1;
    int gpu_known=number(get(r,"aggregate"),"gpu_count",&gpu_count);
    number(get(model,"memory_fit"),"gpu_layers",&gpu_layers);
    if(cJSON_IsArray(gpus)&&cJSON_GetArraySize(gpus)>0){
        const cJSON *gpu=cJSON_GetArrayItem(gpus,0),*mem=get(gpu,"memory");
        if(!cJSON_IsObject(mem))mem=gpu;
        if((number(mem,"total",&total)||number(mem,"total_memory",&total)||number(mem,"memory_total",&total))&&total>0&&
           (number(mem,"used",&used)||number(mem,"used_memory",&used)||number(mem,"memory_used",&used))&&used<=total){
            unsigned a=tenth(used/1073741824.0),b=tenth(total/1073741824.0);
        snprintf(value,sizeof value,"%u.%u / %u.%u GiB",a/10,a%10,b/10,b%10);add(cards,&n,"GPU 1 VRAM",value,percent(100*used/total));
        }else{const char *name=str(gpu,"name");snprintf(value,sizeof value,"%.60s",name?name:"Detected");add(cards,&n,"GPU 1",value,-1);}
    }else if(gpu_known||gpu_layers>=0){
        add(cards,&n,"GPU / CHAT OFFLOAD",gpu_layers==0?"CPU only":gpu_known&&gpu_count==0?"Not detected":"Not reported",-1);
    }
    if(model){const char *id=str(model,"id");add(cards,&n,"CHAT MODEL (LOADED)",id?id:"Loaded",-1);}
    else if(loaded>=0){add(cards,&n,"CHAT MODEL",chat&&*chat?"Not loaded":"Not configured",-1);}
    if(!cJSON_IsObject(telemetry)&&model)telemetry=get(model,"live");
    if(number(telemetry,"output_tps",&p)){
        double generating=0;number(telemetry,"generating",&generating);
        if(p==0&&generating==0)snprintf(value,sizeof value,"Idle (0 tok/s)");else{unsigned t=tenth(p);snprintf(value,sizeof value,"%u.%u tok/s",t/10,t%10);}
        add(cards,&n,"LIVE INFERENCE",value,-1);
    }
    if(number(disk,"available",&free_space)&&number(disk,"total",&total)&&total>0&&free_space<=total){
        snprintf(value,sizeof value,"%u GiB free",(unsigned)(free_space/1073741824.0+0.5));add(cards,&n,"SERVER DISK",value,percent(100*(total-free_space)/total));
    }
    if(n<6&&model&&number(get(model,"process"),"rss_bytes",&used)){
        unsigned a=tenth(used/1073741824.0);snprintf(value,sizeof value,"%u.%u GiB",a/10,a%10);add(cards,&n,"CHAT PROCESS RSS",value,-1);
    }
    return n;
}
