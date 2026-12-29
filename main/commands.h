#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef enum { CMD_NONE, CMD_VOLUME, CMD_BRIGHTNESS, CMD_MUTE, CMD_WAKE_ON, CMD_WAKE_OFF,
 CMD_CLOCK, CMD_WEATHER, CMD_DASHBOARD, CMD_PICTURE, CMD_VISION, CMD_PLAY, CMD_PLAYLIST, CMD_SD,
 CMD_PAUSE, CMD_RESUME, CMD_NEXT, CMD_PREVIOUS, CMD_TIMER, CMD_CANCEL_TIMER, CMD_YES, CMD_NO } command_kind_t;
typedef struct {command_kind_t kind; int value; char argument[256];} command_t;
void normalize(const char *in,char*out,size_t cap);
bool wake_match(const char *text,const char *phrase);
command_t parse_command(const char *text);
