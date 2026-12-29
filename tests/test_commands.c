#include "commands.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
static void check(const char *s,command_kind_t k,int val){command_t c=parse_command(s);assert(c.kind==k);if(k==CMD_VOLUME||k==CMD_BRIGHTNESS||k==CMD_TIMER)assert(c.value==val);}
int main(void){
 assert(wake_match("Hey, Hector!","Hey Hector"));assert(!wake_match("he said hey Hector","Hey Hector"));assert(!wake_match("Hey Hector play music","Hey Hector"));assert(!wake_match("","Hey Hector"));assert(wake_match("Hello Computer","hello computer"));
 check("Set volume to 40 percent",CMD_VOLUME,40);check("Ustaw głośność na 40",CMD_VOLUME,40);check("Set brightness to 0",CMD_BRIGHTNESS,10);check("Volume up",CMD_VOLUME,101);check("Volume down",CMD_VOLUME,-1);check("Set volume to 500",CMD_NONE,0);check("What is brightness?",CMD_NONE,0);
 check("Pokaż pogodę",CMD_WEATHER,0);check("What time is it?",CMD_CLOCK,0);check("Pokaż dashboard",CMD_DASHBOARD,0);check("What do you see?",CMD_VISION,0);check("Play music",CMD_PLAY,0);assert(!strcmp(parse_command("Play music").argument,""));assert(!strcmp(parse_command("Play playlist Evening").argument,"evening"));check("Play SD jazz",CMD_SD,0);check("Show picture Mountains",CMD_PICTURE,0);check("Yes",CMD_YES,0);check("nie",CMD_NO,0);check("Resume music",CMD_RESUME,0);check("Disable wake word",CMD_WAKE_OFF,0);check("Set a timer for 5 minutes",CMD_TIMER,300);check("Set timer 25 hours",CMD_NONE,0);check("Please execute rm -rf /",CMD_NONE,0);puts("Command parser and wake matching tests passed");return 0;}
