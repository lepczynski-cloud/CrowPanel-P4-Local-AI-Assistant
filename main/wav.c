#include "wav.h"
#include <string.h>
#include <math.h>
static uint16_t le16(const uint8_t *p){return (uint16_t)p[0]|((uint16_t)p[1]<<8);}
static uint32_t le32(const uint8_t *p){return (uint32_t)le16(p)|((uint32_t)le16(p+2)<<16);}
static void put16(uint8_t*p,uint16_t v){p[0]=v;p[1]=v>>8;}
static void put32(uint8_t*p,uint32_t v){put16(p,v);put16(p+2,v>>16);}
void wav_header(uint8_t h[44],uint32_t samples,uint32_t rate){
 memset(h,0,44);memcpy(h,"RIFF",4);put32(h+4,36+samples*2);memcpy(h+8,"WAVEfmt ",8);put32(h+16,16);put16(h+20,1);put16(h+22,1);put32(h+24,rate);put32(h+28,rate*2);put16(h+32,2);put16(h+34,16);memcpy(h+36,"data",4);put32(h+40,samples*2);
}
// Adapted from the camera assistant's bounded WAV parser. Unknown-length data
// is allowed only for a complete, already downloaded response.
bool wav_parse(const uint8_t*d,size_t n,wav_info_t*i){
 if(!d||!i||n<44||memcmp(d,"RIFF",4)||memcmp(d+8,"WAVE",4))return false;
 memset(i,0,sizeof(*i));bool fmt=false;
 for(size_t p=12;p<=n-8;){
  uint32_t z=le32(d+p+4);size_t start=p+8;bool data=!memcmp(d+p,"data",4);
  size_t len=data&&z==UINT32_MAX?n-start:(size_t)z;
  if(len>n-start)return false;
  if(!memcmp(d+p,"fmt ",4)){
   if(len<16||fmt)return false;
   const uint8_t*f=d+start;
   i->format=le16(f);i->channels=le16(f+2);i->rate=le32(f+4);i->align=le16(f+12);i->bits=le16(f+14);
   if(i->format==0xfffe){
    static const uint8_t guid_tail[]={0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
    if(len<40||le16(f+16)<22||le16(f+18)!=i->bits||memcmp(f+26,guid_tail,sizeof guid_tail))return false;
    i->format=le16(f+24);
   }
   if((i->channels!=1&&i->channels!=2)||i->rate<8000||i->rate>48000||
      !((i->format==1&&(i->bits==16||i->bits==24||i->bits==32))||(i->format==3&&i->bits==32))||
      i->align!=i->channels*(i->bits/8)||le32(f+8)!=i->rate*i->align)return false;
   fmt=true;
  }else if(data){
   if(!fmt||!len||len%i->align)return false;
   i->samples=d+start;i->frames=len/i->align;return true;
  }
  if((len&1u)&&len==n-start)return false;
  p=start+len+(len&1u);
 }
 return false;
}
static int16_t pcm16(const uint8_t*p,const wav_info_t*i){
 if(i->format==3){uint32_t raw=le32(p);float f;memcpy(&f,&raw,sizeof f);if(!isfinite(f))return 0;if(f>1.0f)f=1.0f;if(f< -1.0f)f=-1.0f;return (int16_t)(f*(f<0?32768.0f:32767.0f));}
 return (int16_t)le16(p+i->bits/8-2);
}
int16_t wav_sample(const wav_info_t*i,size_t f){
 if(!i||f>=i->frames)return 0;
 const uint8_t*p=i->samples+f*i->align;int32_t a=pcm16(p,i);
 if(i->channels==2)a=(a+pcm16(p+i->bits/8,i))/2;
 return (int16_t)a;
}

size_t wav_output_frames(const wav_info_t *i,unsigned output_rate,unsigned speed)
{
    if(!i||!i->rate||!output_rate||!speed)return 0;
    return (size_t)((uint64_t)i->frames*output_rate*100U/((uint64_t)i->rate*speed));
}
int16_t wav_interpolated(const wav_info_t *i,size_t frame,unsigned output_rate,unsigned speed)
{
    if(!i||!output_rate||!speed)return 0;
    const uint64_t denom=(uint64_t)output_rate*100U;
    const uint64_t pos=(uint64_t)frame*i->rate*speed;
    const size_t idx=(size_t)(pos/denom);
    if(idx>=i->frames)return 0;
    int32_t a=wav_sample(i,idx),b=idx+1<i->frames?wav_sample(i,idx+1):a;
    return (int16_t)(a+(int64_t)(b-a)*(int64_t)(pos%denom)/(int64_t)denom);
}
int16_t wav_warm_sample(int16_t sample,unsigned warmth,int32_t *state)
{
    if(!state||!warmth)return sample;
    if(warmth>100)warmth=100;
    // One-pole low-pass at 16 kHz, blended with dry audio. Fixed point,
    // unity DC gain, no amplification or clipping. State uses Q8 PCM.
    *state+=((int32_t)sample*256-*state)/4;
    int32_t low=*state/256;
    return (int16_t)(((int32_t)sample*(100-(int)warmth)+low*(int)warmth)/100);
}
