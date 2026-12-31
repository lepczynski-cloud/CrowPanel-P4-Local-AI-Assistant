#include "music_eq.h"
#include <stdatomic.h>
#include "nvs.h"

// Packed profile is independent of settings_v5 and only updated atomically.
#define FLAT_PROFILE ((6U<<8)|(6U<<4)|6U)
static atomic_uint profile=FLAT_PROFILE;
static int clamp(int x){return x<-6?-6:x>6?6:x;}
void music_eq_get(int *bass,int *mid,int *treble){unsigned x=atomic_load(&profile);*bass=(int)((x>>8)&15U)-6;*mid=(int)((x>>4)&15U)-6;*treble=(int)(x&15U)-6;}
void music_eq_set(int bass,int mid,int treble){atomic_store(&profile,((unsigned)(clamp(bass)+6)<<8)|((unsigned)(clamp(mid)+6)<<4)|(unsigned)(clamp(treble)+6));}
void music_eq_load(void){nvs_handle_t n;uint16_t v;if(nvs_open("desk_ai",NVS_READONLY,&n)!=ESP_OK)return;if(nvs_get_u16(n,"music_eq",&v)==ESP_OK&&v<=0xfffU&&((v>>8)&15U)<=12&&((v>>4)&15U)<=12&&(v&15U)<=12)atomic_store(&profile,v);nvs_close(n);}
bool music_eq_save(void){nvs_handle_t n;if(nvs_open("desk_ai",NVS_READWRITE,&n)!=ESP_OK)return false;uint16_t v=(uint16_t)atomic_load(&profile),old=0xffffU;bool ok=(nvs_get_u16(n,"music_eq",&old)==ESP_OK&&old==v)||(nvs_set_u16(n,"music_eq",v)==ESP_OK&&nvs_commit(n)==ESP_OK);nvs_close(n);return ok;}

// Fixed-point three-band tone shaping at the existing 16 kHz PCM rate.
// Two one-pole crossovers near 250 Hz and 2.5 kHz. A conservative headroom
// factor prevents positive EQ settings from overdriving the small speakers.
void music_eq_apply(music_eq_state_t *state,const int16_t *input,int16_t *output,size_t count,int bass,int mid,int treble)
{
    static const int gain[13]={2053,2304,2584,2899,3254,3651,4096,4596,5157,5786,6492,7284,8173};
    int lo=gain[clamp(bass)+6],mi=gain[clamp(mid)+6],hi=gain[clamp(treble)+6];
    int head=4096;if(lo>head)head=lo;if(mi>head)head=mi;if(hi>head)head=hi;
    for(size_t i=0;i<count;i++){
        int32_t x=(int32_t)input[i]*16;
        state->low+=(x-state->low)*24/256;
        state->wide+=(x-state->wide)*160/256;
        int32_t l=state->low/16,w=state->wide/16;
        int32_t y=(l*lo+(w-l)*mi+((int32_t)input[i]-w)*hi)/head;
        if(y>32767)y=32767;
        if(y<-32768)y=-32768;
        output[i]=(int16_t)y;
    }
}
