#include "wav.h"
#include <string.h>
static uint16_t le16(const uint8_t *p){return (uint16_t)p[0]|((uint16_t)p[1]<<8);}
static uint32_t le32(const uint8_t *p){return (uint32_t)le16(p)|((uint32_t)le16(p+2)<<16);}
static void put16(uint8_t*p,uint16_t v){p[0]=v;p[1]=v>>8;}
static void put32(uint8_t*p,uint32_t v){put16(p,v);put16(p+2,v>>16);}
void wav_header(uint8_t h[44],uint32_t samples,uint32_t rate){
 memset(h,0,44);memcpy(h,"RIFF",4);put32(h+4,36+samples*2);memcpy(h+8,"WAVEfmt ",8);put32(h+16,16);put16(h+20,1);put16(h+22,1);put32(h+24,rate);put32(h+28,rate*2);put16(h+32,2);put16(h+34,16);memcpy(h+36,"data",4);put32(h+40,samples*2);
}
bool wav_parse(const uint8_t*d,size_t n,wav_info_t*i){
 if(!d||!i||n<44||memcmp(d,"RIFF",4)||memcmp(d+8,"WAVE",4))return false;
 memset(i,0,sizeof(*i));bool fmt=false;size_t bytes=0;
 for(size_t p=12;p+8<=n;){uint32_t z=le32(d+p+4);size_t start=p+8;if(z>n-start)return false;
  if(!memcmp(d+p,"fmt ",4)){if(z<16||le16(d+start)!=1||le16(d+start+14)!=16)return false;i->channels=le16(d+start+2);i->rate=le32(d+start+4);fmt=true;}
  if(!memcmp(d+p,"data",4)){i->samples=d+start;bytes=z;}
  size_t end=start+z;if(end==n)break;if((z&1)&&end==n)return false;p=end+(z&1);
 }
 if(!fmt||!i->samples||i->rate<8000||i->rate>48000||(i->channels!=1&&i->channels!=2)||bytes%(2*i->channels))return false;
 i->frames=bytes/(2*i->channels);return i->frames>0;
}
int16_t wav_sample(const wav_info_t*i,size_t f){if(f>=i->frames)return 0;const uint8_t*p=i->samples+f*i->channels*2;int32_t a=(int16_t)le16(p);if(i->channels==2)a=(a+(int16_t)le16(p+2))/2;return (int16_t)a;}
