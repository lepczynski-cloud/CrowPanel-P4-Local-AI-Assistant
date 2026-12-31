#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef enum { CMD_NONE, CMD_VOLUME, CMD_BRIGHTNESS, CMD_MUTE, CMD_WAKE_ON, CMD_WAKE_OFF,
 CMD_CLOCK, CMD_WEATHER, CMD_DASHBOARD, CMD_PICTURE, CMD_VISION, CMD_PLAY, CMD_PLAYLIST, CMD_SD,
 CMD_PAUSE, CMD_RESUME, CMD_NEXT, CMD_PREVIOUS, CMD_TIMER, CMD_CANCEL_TIMER, CMD_YES, CMD_NO,
 CMD_IDENTITY, CMD_GREETING, CMD_THANKS, CMD_CAMERA_BRIGHTNESS, CMD_CAMERA_CONTRAST,
 CMD_CAMERA_SATURATION, CMD_CAMERA_HFLIP, CMD_CAMERA_VFLIP, CMD_SHUFFLE_ON, CMD_SHUFFLE_OFF,
 CMD_SD_STATUS, CMD_SD_PICTURES, CMD_SAVE_PHOTO, CMD_CAMERA_PREVIEW, CMD_CAMERA_STOP, CMD_CAPTURE_PHOTO, CMD_WEATHER_CHOOSE, CMD_NETWORK } command_kind_t;
typedef struct {command_kind_t kind; int value; char argument[256];} command_t;
void normalize(const char *in,char*out,size_t cap);
bool wake_match(const char *text,const char *phrase);
command_t parse_command(const char *text);
