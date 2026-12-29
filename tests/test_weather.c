/* Host test with cJSON (libcjson-dev), independent of ESP-IDF. */
#include "weather_data.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void){
    weather_t w;
    const char *station="{\"weather\":{\"valid\":true,\"city\":\"Poznan\",\"kind\":\"snow\",\"temperatureC\":-3.1,\"pressureHpa\":1014,\"aqiValid\":true,\"aqi\":30,\"updatedAt\":1798530000,\"forecast\":[{\"valid\":true,\"temperatureC\":-2,\"hour\":9,\"precipitationValid\":true,\"precipitation\":75},{\"valid\":false,\"temperatureC\":null,\"hour\":-1,\"precipitationValid\":false,\"precipitation\":0}]},\"local\":{\"valid\":true,\"temperatureC\":21},\"remote\":[{\"name\":\"Greenhouse\",\"temperatureC\":8}]}";
    assert(weather_parse_station(station,strlen(station),1798530060,&w));
    assert(w.station&&!w.stale&&w.icon==WX_SNOW&&w.temperature<-3&&w.pressure_valid&&w.aqi_valid&&w.aqi==30);
    assert(w.points[0].valid&&w.points[0].hour==9&&w.points[0].rain_valid&&w.points[0].rain==75);
    assert(!w.points[1].valid&&!w.humidity_valid); // local/remote sensor data is ignored
    assert(weather_parse_station(station,strlen(station),1798540000,&w)&&w.stale);
    const char *bad="{\"weather\":{\"valid\":false,\"temperatureC\":1},\"local\":{\"valid\":true,\"temperatureC\":99}}";
    assert(!weather_parse_station(bad,strlen(bad),1798530060,&w));
    const char *invalid="{\"weather\":{\"valid\":true,\"temperatureC\":null}}";
    assert(!weather_parse_station(invalid,strlen(invalid),1798530060,&w));
    const char *missing="{\"weather\":{\"valid\":true,\"temperatureC\":8,\"kind\":\"clear\"}}";
    assert(weather_parse_station(missing,strlen(missing),1798530060,&w)&&w.stale);
    const char *geo="{\"results\":[{\"name\":\"Poznan\",\"country_code\":\"PL\",\"latitude\":52.4064,\"longitude\":16.9252}]}";
    char city[80];double lat,lon;assert(weather_parse_place(geo,strlen(geo),&lat,&lon,city,sizeof city));
    assert(!strcmp(city,"Poznan, PL")&&lat>52.4&&lon>16.9);
    assert(!weather_parse_place("{}",2,&lat,&lon,city,sizeof city));
    const char *fc="{\"current\":{\"time\":\"2026-12-29T09:15\",\"temperature_2m\":2.5,\"weather_code\":2,\"is_day\":1,\"pressure_msl\":1004,\"relative_humidity_2m\":80,\"wind_speed_10m\":12,\"apparent_temperature\":-1},\"hourly\":{\"time\":[\"2026-12-29T08:00\",\"2026-12-29T09:00\",\"2026-12-29T10:00\",\"2026-12-29T11:00\",\"2026-12-29T12:00\",\"2026-12-29T13:00\",\"2026-12-29T14:00\",\"2026-12-29T15:00\"],\"temperature_2m\":[0,1,2,3,4,5,6,7],\"precipitation_probability\":[0,5,10,15,null,25,30,35]}}";
    assert(weather_parse_forecast(fc,strlen(fc),city,&w));
    assert(!w.station&&w.icon==WX_PARTLY&&w.temperature==2.5f&&w.humidity_valid&&w.wind_valid&&w.feels_valid);
    assert(!strcmp(w.stamp,"2026-12-29 09:15"));
    assert(w.points[0].hour==9&&w.points[0].temperature==1&&w.points[0].rain==5);
    assert(w.points[1].hour==12&&w.points[1].temperature==4&&!w.points[1].rain_valid);
    assert(w.points[2].hour==15&&w.points[2].rain==35&&!w.points[3].valid);
    const char *night="{\"current\":{\"temperature_2m\":0,\"weather_code\":0,\"is_day\":0}}";
    assert(weather_parse_forecast(night,strlen(night),city,&w)&&w.icon==WX_NIGHT&&!w.pressure_valid&&!w.points[0].valid);
    assert(!weather_parse_forecast("{}",2,city,&w));
    puts("Weather parser: station schema, invalid/stale data, sensor exclusion, geocoding, 3h forecast, missing values and night icon passed.");
    return 0;
}
