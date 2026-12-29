#pragma once
#include <stdbool.h>
#include <stddef.h>
#define WEATHER_POINTS 8
#define WEATHER_CITY_MAX 80

typedef enum { WX_UNKNOWN, WX_SUN, WX_PARTLY, WX_CLOUD, WX_FOG, WX_RAIN, WX_SNOW, WX_STORM, WX_NIGHT } weather_icon_t;
typedef struct { bool valid, rain_valid; float temperature; unsigned hour, rain; } weather_point_t;
typedef struct {
    char city[WEATHER_CITY_MAX], stamp[48];
    bool available, station, fallback, stale, pressure_valid, humidity_valid, wind_valid, feels_valid, aqi_valid;
    float temperature, pressure, humidity, wind, feels;
    int aqi;
    weather_icon_t icon;
    weather_point_t points[WEATHER_POINTS];
} weather_t;
const char *weather_condition(weather_icon_t icon);
bool weather_parse_station(const char *json, size_t len, long long now, weather_t *out);
bool weather_parse_forecast(const char *json, size_t len, const char *city, weather_t *out);
bool weather_parse_place(const char *json, size_t len, double *lat, double *lon, char *city, size_t city_cap);
