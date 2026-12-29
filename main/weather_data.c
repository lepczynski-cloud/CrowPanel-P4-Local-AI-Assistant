#include "weather_data.h"
#include "cJSON.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static cJSON *item(const cJSON *obj, const char *key) { return cJSON_GetObjectItemCaseSensitive(obj,key); }
static bool number(const cJSON *v, double lo, double hi, float *out) {
    if (!cJSON_IsNumber(v) || !isfinite(v->valuedouble) || v->valuedouble < lo || v->valuedouble > hi) return false;
    *out = (float)v->valuedouble; return true;
}
static bool field(const cJSON *obj,const char *key,double lo,double hi,float *out) {return number(item(obj,key),lo,hi,out);}
static const char *str(const cJSON *obj,const char *key) { const char *s=cJSON_GetStringValue(item(obj,key));return s?s:""; }
static weather_icon_t wmo(int code, bool night) {
    if(code==0)return night?WX_NIGHT:WX_SUN;
    if(code==1||code==2)return WX_PARTLY;
    if(code==3)return WX_CLOUD;
    if(code==45||code==48)return WX_FOG;
    if(code==71||code==73||code==75||code==77||code==85||code==86)return WX_SNOW;
    if(code==95||code==96||code==99)return WX_STORM;
    if((code>=51&&code<=67)||(code>=80&&code<=82))return WX_RAIN;
    return WX_UNKNOWN;
}
const char *weather_condition(weather_icon_t i){switch(i){case WX_SUN:return "Clear sky";case WX_NIGHT:return "Clear night";case WX_PARTLY:return "Partly cloudy";case WX_CLOUD:return "Cloudy";case WX_FOG:return "Fog / mist";case WX_RAIN:return "Rain";case WX_SNOW:return "Snow";case WX_STORM:return "Thunderstorm";default:return "Conditions unavailable";}}
static weather_icon_t station_kind(const char *s){if(!strcmp(s,"clear"))return WX_SUN;if(!strcmp(s,"clouds"))return WX_CLOUD;if(!strcmp(s,"mist"))return WX_FOG;if(!strcmp(s,"rain"))return WX_RAIN;if(!strcmp(s,"snow"))return WX_SNOW;if(!strcmp(s,"thunderstorm"))return WX_STORM;return WX_UNKNOWN;}

bool weather_parse_station(const char *json,size_t len,long long now,weather_t *out){
    cJSON *root=cJSON_ParseWithLength(json,len);if(!root)return false;
    weather_t w={.available=true,.station=true};const cJSON *j=item(root,"weather");
    bool ok=cJSON_IsTrue(item(j,"valid"))&&field(j,"temperatureC",-100,100,&w.temperature);
    if(ok){
        snprintf(w.city,sizeof w.city,"%s",str(j,"city"));if(!w.city[0])snprintf(w.city,sizeof w.city,"Weather station");
        w.icon=station_kind(str(j,"kind"));w.pressure_valid=field(j,"pressureHpa",800,1200,&w.pressure);
        float aqi;w.aqi_valid=cJSON_IsTrue(item(j,"aqiValid"))&&field(j,"aqi",0,255,&aqi);if(w.aqi_valid)w.aqi=(int)aqi;
        cJSON *stamp=item(j,"updatedAt");
        if(cJSON_IsNumber(stamp)&&stamp->valuedouble>=1700000000&&stamp->valuedouble<=4102444800.0){
            long long epoch=(long long)stamp->valuedouble;w.stale=now>=1700000000&&(epoch>now+300||now-epoch>7200);
            snprintf(w.stamp,sizeof w.stamp,"Station report%s",w.stale?" (old)":"");
        }else{w.stale=true;snprintf(w.stamp,sizeof w.stamp,"Station time unknown");}
        cJSON *p;unsigned n=0;cJSON_ArrayForEach(p,item(j,"forecast")){
            if(n>=WEATHER_POINTS)break;
            weather_point_t *f=&w.points[n++];float hour,prob;
            f->valid=cJSON_IsTrue(item(p,"valid"))&&field(p,"temperatureC",-100,100,&f->temperature)&&field(p,"hour",0,23,&hour);
            if(f->valid)f->hour=(unsigned)hour;
            f->rain_valid=f->valid&&cJSON_IsTrue(item(p,"precipitationValid"))&&field(p,"precipitation",0,100,&prob);if(f->rain_valid)f->rain=(unsigned)prob;
        }
        *out=w;
    }
    cJSON_Delete(root);return ok;
}

bool weather_parse_forecast(const char *json,size_t len,const char *city,weather_t *out){
    cJSON *root=cJSON_ParseWithLength(json,len);if(!root)return false;
    weather_t w={.available=true};cJSON *cur=item(root,"current"),*hours=item(root,"hourly");float code,day;
    bool ok=field(cur,"temperature_2m",-100,100,&w.temperature)&&field(cur,"weather_code",0,99,&code);
    if(ok){
        snprintf(w.city,sizeof w.city,"%s",city);w.icon=wmo((int)code,field(cur,"is_day",0,1,&day)&&day==0);
        w.pressure_valid=field(cur,"pressure_msl",800,1200,&w.pressure);w.humidity_valid=field(cur,"relative_humidity_2m",0,100,&w.humidity);
        w.wind_valid=field(cur,"wind_speed_10m",0,500,&w.wind);w.feels_valid=field(cur,"apparent_temperature",-100,100,&w.feels);
        const char *stamp=str(cur,"time");snprintf(w.stamp,sizeof w.stamp,"%.16s",stamp);if(strlen(w.stamp)>10&&w.stamp[10]=='T')w.stamp[10]=' ';
        const cJSON *times=item(hours,"time"),*temps=item(hours,"temperature_2m"),*rain=item(hours,"precipitation_probability");
        int start=0,count=cJSON_GetArraySize(times); // The API returns timestamps in the requested location's timezone.
        for(;start<count;start++){const char *t=cJSON_GetStringValue(cJSON_GetArrayItem(times,start));if(t&&strlen(t)>=16&&strcmp(t,stamp)>=0)break;}
        // forecast_hours starts at the current hour; retain it if the current time falls inside it.
        if(start>0&&strlen(stamp)>=13){const char *p=cJSON_GetStringValue(cJSON_GetArrayItem(times,start-1));if(p&&strlen(p)>=13&&!strncmp(p,stamp,13))start--;}
        for(unsigned i=0;i<WEATHER_POINTS;i++){
            int k=start+(int)i*3;weather_point_t *f=&w.points[i];const char *t=cJSON_GetStringValue(cJSON_GetArrayItem(times,k));float prob;unsigned hour;
            if(!t||strlen(t)<16||sscanf(t+11,"%2u",&hour)!=1||hour>23||!number(cJSON_GetArrayItem(temps,k),-100,100,&f->temperature))continue;
            f->valid=true;f->hour=hour;f->rain_valid=number(cJSON_GetArrayItem(rain,k),0,100,&prob);if(f->rain_valid)f->rain=(unsigned)(prob+0.5f);
        }
        *out=w;
    }
    cJSON_Delete(root);return ok;
}

bool weather_parse_place(const char *json,size_t len,double *lat,double *lon,char *city,size_t cap){
    cJSON *root=cJSON_ParseWithLength(json,len);if(!root)return false;
    cJSON *p=cJSON_GetArrayItem(item(root,"results"),0);float a,b;
    bool ok=field(p,"latitude",-90,90,&a)&&field(p,"longitude",-180,180,&b)&&str(p,"name")[0];
    if(ok){*lat=a;*lon=b;const char *cc=str(p,"country_code");snprintf(city,cap,"%s%s%s",str(p,"name"),*cc?", ":"",cc);}
    cJSON_Delete(root);return ok;
}
