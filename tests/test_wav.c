#include "wav.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
int main(void) {
 uint8_t w[48]={0}; wav_info_t i;
 wav_header(w,2,16000); w[44]=0x00;w[45]=0x80;w[46]=0xff;w[47]=0x7f;
 assert(wav_parse(w,sizeof w,&i));assert(i.frames==2&&i.rate==16000&&i.channels==1);
 assert(wav_sample(&i,0)==-32768&&wav_sample(&i,1)==32767&&wav_sample(&i,2)==0);
 assert(!wav_parse(w,47,&i));w[20]=3;assert(!wav_parse(w,sizeof w,&i));w[20]=1;
 w[22]=2;assert(wav_parse(w,sizeof w,&i)&&i.frames==1);assert(wav_sample(&i,0)==0);
 w[40]=0xff;assert(!wav_parse(w,sizeof w,&i));puts("WAV tests passed");return 0;
}
