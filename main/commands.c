#include "commands.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <limits.h>
// Explicit intent matching, based on the camera project's local command handling.
// Never execute arbitrary LLM output; only allow bounded device operations.
void normalize(const char *in,char*out,size_t cap){size_t n=0;if(!cap)return;bool space=true;const char*pl[]={"\xc4\x85","\xc4\x87","\xc4\x99","\xc5\x82","\xc5\x84","\xc3\xb3","\xc5\x9b","\xc5\xba","\xc5\xbc","\xc4\x84","\xc4\x86","\xc4\x98","\xc5\x81","\xc5\x83","\xc3\x93","\xc5\x9a","\xc5\xb9","\xc5\xbb"};const char*ascii="acelnoszzacelnoszz";for(;*in&&n+1<cap;in++){unsigned char c=*in;bool mapped=false;for(int i=0;i<18;i++)if(!strncmp(in,pl[i],2)){out[n++]=ascii[i];in++;space=false;mapped=true;break;}if(mapped)continue;if(c<128&&isalnum(c)){out[n++]=(char)tolower(c);space=false;}else if(!space){out[n++]=' ';space=true;}}if(n&&out[n-1]==' ')n--;out[n]=0;}
static bool prefix(const char*s,const char*p){size_t n=strlen(p);return !strncmp(s,p,n)&&(s[n]==0||s[n]==' ');}
static bool any(const char*s,const char*const*p,unsigned n){for(unsigned i=0;i<n;i++)if(!strcmp(s,p[i]))return true;return false;}
#define IS(...) any(s,(const char*const[]){__VA_ARGS__},sizeof((const char*const[]){__VA_ARGS__})/sizeof(char*))
static bool word(const char*s,const char*p){for(;*s;){if(prefix(s,p))return true;const char*t=strchr(s,' ');if(!t)break;s=t+1;}return false;}
// Wake phrase must be exact, after punctuation and case normalization; no substring wake.
bool wake_match(const char *text,const char *phrase){char a[384],b[96];normalize(text,a,sizeof a);normalize(phrase,b,sizeof b);return b[0]&&!strcmp(a,b);}
static int number(const char*s){for(;*s;s++)if(isdigit((unsigned char)*s)){char*e;long n=strtol(s,&e,10);return n<=INT_MAX?(int)n:-1;}return -1;}
static bool arg(command_t*c,const char*s,const char*p,command_kind_t k){if(!prefix(s,p))return false;s+=strlen(p);while(*s==' ')s++;c->kind=k;size_t n=strlen(s);if(n>=sizeof c->argument)n=sizeof c->argument-1;memcpy(c->argument,s,n);c->argument[n]=0;return true;}
// Source names are syntax, not part of a track search. Require an imperative
// or a polite request at the start; never dispatch an arbitrary sentence.
static bool music_request(command_t *c,const char *s)
{
    static const char *actions[]={"play","start playing","start","turn on","put on","wlacz","wlaczyc","odtworz","odtworzyc","pusc","puscic","zagraj","zagrac","uruchom","uruchomic"};
    const char *q=NULL;
    for(size_t i=0;i<sizeof actions/sizeof actions[0];i++)if(prefix(s,actions[i])){
        q=s+strlen(actions[i]);while(*q==' ')q++;break;
    }
    if(!q||!*q)return false;
    char text[384];size_t n=strlen(q);if(n>=sizeof text)return false;memcpy(text,q,n+1);
    // Reject unrelated imperative requests previously passed to chat.
    if(prefix(text,"a game")||prefix(text,"games")||prefix(text,"a video")||prefix(text,"video")||prefix(text,"chess")||prefix(text,"a movie")||prefix(text,"camera")||prefix(text,"the camera")||prefix(text,"kamere")||prefix(text,"weather")||prefix(text,"wake word"))return false;
    if(prefix(text,"playlist"))return arg(c,text,"playlist",CMD_PLAYLIST);
    if(prefix(text,"playliste"))return arg(c,text,"playliste",CMD_PLAYLIST);
    static const char *sd[]={"micro sd card","micro sd","microsd card","microsd","sd card","sdcard","sd","memory card","card","karty micro sd","karty microsd","karty sd","karty pamieci","karty","karta micro sd","karta microsd","karte micro sd","karte microsd"};
    static const char *net[]={"network music","network","qnap","nas","serwera qnap","serwera","sieci"};
    static const char *join[]={" from my "," from the "," from a "," from "," on my "," on the "," on "," z mojej "," z "," na "};
    command_kind_t k=CMD_PLAY;
    for(int group=0;group<2;group++){
        const char *const *names=group?net:sd;size_t num=group?sizeof net/sizeof net[0]:sizeof sd/sizeof sd[0];
        for(size_t i=0;i<num;i++){
            if(prefix(text,names[i])){
                size_t skip=strlen(names[i]);while(text[skip]==' ')skip++;
                memmove(text,text+skip,strlen(text+skip)+1);k=group?CMD_NETWORK:CMD_SD;goto source_found;
            }
            for(size_t j=0;j<sizeof join/sizeof join[0];j++){
                char *p=strstr(text,join[j]);if(p&&!strcmp(p+strlen(join[j]),names[i])){
                    *p=0;k=group?CMD_NETWORK:CMD_SD;goto source_found;
                }
            }
        }
    }
source_found:
    // "play from SD" and "play music from SD" both mean the whole library.
    if(k==CMD_PLAY){
        for(int group=0;group<2;group++){
            const char *const *names=group?net:sd;size_t num=group?sizeof net/sizeof net[0]:sizeof sd/sizeof sd[0];
            static const char *leads[]={"from my","from the","from a","from","z mojej","z"};
            for(size_t j=0;j<sizeof leads/sizeof leads[0];j++)if(prefix(text,leads[j])){
                const char *rest=text+strlen(leads[j]);while(*rest==' ')rest++;
                for(size_t i=0;i<num;i++)if(!strcmp(rest,names[i])){text[0]=0;k=group?CMD_NETWORK:CMD_SD;goto cleaned;}
            }
        }
    }
cleaned:
    {
        static const char *generic[]={"","music","some music","the music","my music","a song","some songs","songs","something","anything","any music","random music","all music","the songs","mp3","mp3 files","muzyke","muzyka","cos","jakas muzyke","jakis utwor","piosenke","utwory","wszystko","pliki mp3"};
        if(any(text,generic,sizeof generic/sizeof generic[0]))text[0]=0;
        else{
            static const char *prefixes[]={"song","track","music","utwor","piosenke","muzyke"};
            for(size_t i=0;i<sizeof prefixes/sizeof prefixes[0];i++)if(prefix(text,prefixes[i])&&text[strlen(prefixes[i])]==' '){size_t skip=strlen(prefixes[i])+1;memmove(text,text+skip,strlen(text+skip)+1);break;}
        }
    }
    if(k==CMD_PLAY&&!strcmp(text,"music library"))text[0]=0;
    // Do not mistake unrelated 'start a timer' and other broad verbs for music.
    if(k==CMD_PLAY&&strncmp(s,"play ",5)&&strncmp(s,"odtworz ",8)&&strncmp(s,"pusc ",5)&&strncmp(s,"zagraj ",7)&&strncmp(s,"start playing ",14)){
        if(!word(s,"music")&&!word(s,"muzyke")&&!word(s,"song")&&!word(s,"piosenke")&&!word(s,"utwor")&&!word(s,"songs"))return false;
    }
    c->kind=k;n=strlen(text);if(n>=sizeof c->argument)n=sizeof c->argument-1;memcpy(c->argument,text,n);c->argument[n]=0;return true;
}
// A gallery command is a local action, even with polite wording or an SD suffix.
static bool picture_request(command_t *c,const char *s)
{
    static const char *verbs[]={"show me","show","display","open","browse","list","find","let me see","pokaz mi","pokaz","wyswietl mi","wyswietl","otworz","przegladaj","lista"};
    const char *q=NULL;
    for(size_t i=0;i<sizeof verbs/sizeof verbs[0];i++)if(prefix(s,verbs[i])){q=s+strlen(verbs[i]);while(*q==' ')q++;break;}
    if(!q||!*q)return false;
    static const char *determiners[]={"the","my","all","some","a","an","saved","local","list of","moje","wszystkie","jakies","zapisane"};
    for(unsigned i=0;i<4;i++){bool found=false;for(size_t j=0;j<sizeof determiners/sizeof determiners[0];j++)if(prefix(q,determiners[j])&&q[strlen(determiners[j])]==' '){q+=strlen(determiners[j])+1;found=true;break;}if(!found)break;}
    static const char *nouns[]={"pictures","photos","images","picture","photo","image","gallery","zdjecia","zdjecie","obrazki","obrazy","obraz","fotki","fotke","galerie","galeria"};
    const char *rest=NULL;
    for(size_t i=0;i<sizeof nouns/sizeof nouns[0];i++)if(prefix(q,nouns[i])){rest=q+strlen(nouns[i]);while(*rest==' ')rest++;break;}
    if(!rest)return false;
    // Strip source suffixes, including possessive and Polish variants.
    char name[256];size_t n=strlen(rest);if(n>=sizeof name)n=sizeof name-1;memcpy(name,rest,n);name[n]=0;
    static const char *sources[]={"from my micro sd card","from the micro sd card","from micro sd card","from my microsd card","from the microsd card","from microsd card","from my sd card","from the sd card","from sd card","from my micro sd","from the micro sd","from micro sd","from my microsd","from the microsd","from microsd","from my sd","from the sd","from my memory card","from the memory card","from memory card","on my micro sd card","on the micro sd card","on micro sd card","on my sd card","on the sd card","on sd card","on my microsd card","on the microsd card","on microsd card","on my microsd","on the microsd","on microsd","on micro sd","on sd","on my card","on the card","on card","on my sd","on the sd","from my card","from the card","from card","z mojej karty micro sd","z mojej karty microsd","z mojej karty sd","z mojej karty pamieci","z mojej karty","z karty micro sd","z karty microsd","z karty sd","z karty pamieci","z karty","na karcie micro sd","na karcie microsd","na karcie sd","na karcie","from sd"};
    for(size_t i=0;i<sizeof sources/sizeof sources[0];i++){
        size_t len=strlen(name),k=strlen(sources[i]);
        if(len>=k&&!strcmp(name+len-k,sources[i])&&(len==k||name[len-k-1]==' ')){name[len==k?0:len-k-1]=0;break;}
    }
    static const char *leads[]={"named","called","number","numer","of","o nazwie"};
    for(size_t i=0;i<sizeof leads/sizeof leads[0];i++)if(prefix(name,leads[i])&&name[strlen(leads[i])]==' '){size_t skip=strlen(leads[i])+1;memmove(name,name+skip,strlen(name+skip)+1);break;}
    if(!name[0]){c->kind=CMD_SD_PICTURES;return true;}
    static const char *english_numbers[]={"one","two","three","four","five","six","seven","eight","nine"};
    for(unsigned i=0;i<sizeof english_numbers/sizeof english_numbers[0];i++)if(!strcmp(name,english_numbers[i])){name[0]=(char)('1'+i);name[1]=0;break;}
    c->kind=CMD_PICTURE;memcpy(c->argument,name,strlen(name)+1);return true;
}

command_t parse_command(const char*text){char s[384];normalize(text,s,sizeof s);command_t c={0};
 // Strip a conversational address or polite modifier, without matching an
 // arbitrary sentence containing the name. Never execute model-generated text.
 for(unsigned i=0;i<5;i++){
  const char *lead=prefix(s,"hey hector")?"hey hector":prefix(s,"hector")?"hector":prefix(s,"hektor")?"hektor":prefix(s,"please")?"please":prefix(s,"prosze")?"prosze":prefix(s,"can you")?"can you":prefix(s,"could you")?"could you":prefix(s,"would you")?"would you":prefix(s,"will you")?"will you":prefix(s,"czy mozesz")?"czy mozesz":prefix(s,"mozesz")?"mozesz":NULL;
  if(!lead||strlen(s)==strlen(lead))break;
  char *rest=s+strlen(lead);while(*rest==' ')rest++;memmove(s,rest,strlen(rest)+1);
 }
 size_t len=strlen(s);if(len>7&&!strcmp(s+len-7," please"))s[len-7]=0;
 len=strlen(s);if(len>7&&!strcmp(s+len-7," prosze"))s[len-7]=0;
 if(IS("yes","tak","ok","okay","all right","looks good","jest ok","dobrze","confirm","potwierdz","save it","save this photo","zapisz je","zapisz to")){c.kind=CMD_YES;return c;}if(IS("no","nie","cancel","anuluj","retake","retake photo","try again","powtorz","powtorz zdjecie","zrob jeszcze raz","zrob ponownie")){c.kind=CMD_NO;return c;}
 if(IS("who are you","what are you","what is your name","what s your name","tell me your name","identify yourself","kim jestes","jak masz na imie","przedstaw sie")||strstr(s,"who are you")||strstr(s,"your name")||strstr(s,"kim jestes")||strstr(s,"jak masz na imie")){c.kind=CMD_IDENTITY;return c;}
 if(IS("hello","hi","hey","hey hector","hello hector","good morning","good afternoon","good evening","czesc","czesc hector","dzien dobry","witaj")){c.kind=CMD_GREETING;return c;}
 if(IS("thank you","thanks","thank you hector","dziekuje","dzieki")){c.kind=CMD_THANKS;return c;}
 if(IS("shuffle on","enable shuffle","random order","play randomly","wlacz losowanie","odtwarzaj losowo")){c.kind=CMD_SHUFFLE_ON;return c;}
 if(IS("shuffle off","disable shuffle","normal order","wylacz losowanie")){c.kind=CMD_SHUFFLE_OFF;return c;}
 if(IS("mute","mute sound","wycisz","wycisz dzwiek")){c.kind=CMD_MUTE;return c;}
 if(IS("enable wake word","turn on wake word","wlacz wybudzanie")){c.kind=CMD_WAKE_ON;return c;}if(IS("disable wake word","turn off wake word","wylacz wybudzanie")){c.kind=CMD_WAKE_OFF;return c;}
 if(prefix(s,"set")||prefix(s,"ustaw")||prefix(s,"change")||prefix(s,"zmien")){int n=number(s);if(n>=0&&n<=100){
  if((word(s,"camera")||word(s,"kamery")||word(s,"kamera"))&&(word(s,"contrast")||word(s,"kontrast"))){c.kind=CMD_CAMERA_CONTRAST;c.value=n;return c;}
  if((word(s,"camera")||word(s,"kamery")||word(s,"kamera"))&&(word(s,"saturation")||word(s,"nasycenie"))){c.kind=CMD_CAMERA_SATURATION;c.value=n;return c;}
  if((word(s,"camera")||word(s,"kamery")||word(s,"kamera"))&&(word(s,"brightness")||word(s,"jasnosc"))){c.kind=CMD_CAMERA_BRIGHTNESS;c.value=n;return c;}
  if(word(s,"volume")||word(s,"glosnosc")){c.kind=CMD_VOLUME;c.value=n;return c;}
  if(word(s,"brightness")||word(s,"jasnosc")){c.kind=CMD_BRIGHTNESS;c.value=n<10?10:n;return c;}
 }}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"mirror")||word(s,"lustrzane")||word(s,"odbicie"))){c.kind=CMD_CAMERA_HFLIP;c.value=(word(s,"off")||word(s,"wylacz"))?0:1;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"flip")||word(s,"odwroc"))){c.kind=CMD_CAMERA_VFLIP;c.value=(word(s,"off")||word(s,"wylacz"))?0:1;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"brightness")||word(s,"jasnosc"))&&(word(s,"increase")||word(s,"up")||word(s,"zwieksz")||word(s,"jasniej"))){c.kind=CMD_CAMERA_BRIGHTNESS;c.value=101;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"brightness")||word(s,"jasnosc"))&&(word(s,"decrease")||word(s,"down")||word(s,"zmniejsz")||word(s,"ciemniej"))){c.kind=CMD_CAMERA_BRIGHTNESS;c.value=-1;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"contrast")||word(s,"kontrast"))&&(word(s,"increase")||word(s,"up")||word(s,"zwieksz"))){c.kind=CMD_CAMERA_CONTRAST;c.value=101;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"contrast")||word(s,"kontrast"))&&(word(s,"decrease")||word(s,"down")||word(s,"zmniejsz"))){c.kind=CMD_CAMERA_CONTRAST;c.value=-1;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"saturation")||word(s,"nasycenie"))&&(word(s,"increase")||word(s,"up")||word(s,"zwieksz"))){c.kind=CMD_CAMERA_SATURATION;c.value=101;return c;}
 if((word(s,"camera")||word(s,"kamera"))&&(word(s,"saturation")||word(s,"nasycenie"))&&(word(s,"decrease")||word(s,"down")||word(s,"zmniejsz"))){c.kind=CMD_CAMERA_SATURATION;c.value=-1;return c;}
 if(IS("volume up","increase volume","glosniej")){c.kind=CMD_VOLUME;c.value=101;return c;}if(IS("volume down","decrease volume","ciszej")){c.kind=CMD_VOLUME;c.value=-1;return c;}
 if(IS("brightness up","increase brightness","jasniej")){c.kind=CMD_BRIGHTNESS;c.value=101;return c;}if(IS("brightness down","decrease brightness","ciemniej")){c.kind=CMD_BRIGHTNESS;c.value=-1;return c;}
 if(IS("what time is it","show time","show the time","time","ktora godzina","pokaz godzine","jaka jest godzina","show clock","show the clock","show me the time","show me the clock","show me time","what s the time","tell me the time","pokaz czas","pokaz zegar","pokaz mi godzine","pokaz mi zegar","wyswietl zegar","wyswietl godzine","ile jest czasu")){c.kind=CMD_CLOCK;return c;}
 if(IS("show weather","weather","what is the weather","what is the temperature","what is the temperature outside","show temperature","show greenhouse temperature","what is the greenhouse temperature","jaka jest pogoda","pokaz pogode","jaka jest temperatura","temperatura w szklarni","pokaz temperature","show the weather","show me weather","show me the weather","what s the weather","what s the weather like","weather forecast","show forecast","show weather forecast","pokaz mi pogode","wyswietl pogode","pokaz prognoze pogody","jaka pogoda","pogoda")){c.kind=CMD_WEATHER;return c;}
 if(arg(&c,s,"show me the weather in",CMD_WEATHER)||arg(&c,s,"show me weather in",CMD_WEATHER)||arg(&c,s,"show weather for",CMD_WEATHER)||arg(&c,s,"pokaz mi pogode w",CMD_WEATHER)||arg(&c,s,"jaka jest pogoda w",CMD_WEATHER)||arg(&c,s,"show weather in",CMD_WEATHER)||arg(&c,s,"weather in",CMD_WEATHER)||arg(&c,s,"weather for",CMD_WEATHER)||arg(&c,s,"what is the weather in",CMD_WEATHER)||arg(&c,s,"what s the weather in",CMD_WEATHER)||arg(&c,s,"pokaz pogode w",CMD_WEATHER)||arg(&c,s,"pogoda w",CMD_WEATHER)||arg(&c,s,"pogoda dla",CMD_WEATHER))return c;
 if(IS("change weather location","choose weather location","weather somewhere else","zmien lokalizacje pogody","inna miejscowosc","pogoda gdzie indziej")){c.kind=CMD_WEATHER_CHOOSE;return c;}
 if(IS("show dashboard","show me the dashboard","show me the ai server status","show ai server status","show me server status","show server dashboard","server status","show ai server","show localai status","show container metrics","how is the ai server","is localai online","pokaz dashboard","pokaz serwer","pokaz stan serwera","pokaz serwer ai","pokaz status localai","pokaz kontener ai")){c.kind=CMD_DASHBOARD;return c;}
 if(IS("micro sd status","sd card status","show sd card status","show storage","show storage status","how much space is on the sd card","how much free space is on the sd card","stan karty sd","pokaz karte sd","pokaz miejsce na karcie","ile miejsca jest na karcie","ile wolnego miejsca jest na karcie")){c.kind=CMD_SD_STATUS;return c;}
 if((word(s,"sd")||word(s,"card")||word(s,"karta")||word(s,"karcie"))&&(word(s,"space")||word(s,"storage")||word(s,"miejsce")||word(s,"status")||word(s,"stan"))){c.kind=CMD_SD_STATUS;return c;}
 if(IS("show pictures","show photos","list pictures","list photos","show pictures on sd","show photos on sd","show pictures from micro sd","show photos from micro sd","browse pictures","browse photos","browse sd photos","pokaz zdjecia","lista zdjec","pokaz zdjecia na karcie","pokaz zdjecia z karty micro sd","pokaz zdjecia z karty microsd","przegladaj zdjecia","przegladaj zdjecia z karty")){c.kind=CMD_SD_PICTURES;return c;}
 if(IS("save a photo","save photo","take and save a photo","take a photo and save it","capture and save a photo","zapisz zdjecie","zrob i zapisz zdjecie","zrob zdjecie i zapisz","zapisz obraz z kamery")){c.kind=CMD_SAVE_PHOTO;return c;}
 if(IS("turn on camera","turn on the camera","open camera","open the camera","camera preview","show camera","show me the camera","show me how i look","show how i look","wlacz kamere","wlacz mi kamere","otworz kamere","pokaz kamere","pokaz mi jak wygladam","pokaz jak wygladam")){c.kind=CMD_CAMERA_PREVIEW;return c;}
 if(IS("turn off camera","turn off the camera","close camera","close the camera","stop camera","stop camera preview","wylacz kamere","zamknij kamere","zatrzymaj kamere","wylacz podglad kamery")){c.kind=CMD_CAMERA_STOP;return c;}
 if(IS("take a photo","take photo","take a picture","take my picture","capture photo","capture a photo","zrob zdjecie","zrob mi zdjecie","zrob mi fotke","zrob fotografie")){c.kind=CMD_CAPTURE_PHOTO;return c;}
 if(IS("what do you see","what can you see","look at this","analyze the image","describe the image","what is this object","co widzisz","co mozesz zobaczyc","opisz obraz","co to za przedmiot","spojrz na to")){c.kind=CMD_VISION;return c;}
 if(picture_request(&c,s))return c;
 if(IS("pause","pause music","stop music","stop playback","zatrzymaj muzyke","pauza")){c.kind=CMD_PAUSE;return c;}
 if(IS("resume music","resume playback","continue music","wznow muzyke")){c.kind=CMD_RESUME;return c;}
 if(IS("next song","next track","nastepna piosenka","nastepny utwor")){c.kind=CMD_NEXT;return c;}
 if(IS("previous song","previous track","poprzedni utwor")){c.kind=CMD_PREVIOUS;return c;}
 if(music_request(&c,s))return c;
 if(IS("cancel timer","stop timer","anuluj minutnik")){c.kind=CMD_CANCEL_TIMER;return c;}
 if(prefix(s,"set timer")||prefix(s,"set a timer")||prefix(s,"ustaw minutnik")){int n=number(s);if(n>0&&n<=86400){if(word(s,"minutes")||word(s,"minute")||word(s,"minut")||word(s,"minuty")||word(s,"minute")){if(n>1440)return c;n*=60;}else if(word(s,"hours")||word(s,"hour")||word(s,"godzin")||word(s,"godziny")){if(n>24)return c;n*=3600;}c.kind=CMD_TIMER;c.value=n;return c;}}
 return c;
}
