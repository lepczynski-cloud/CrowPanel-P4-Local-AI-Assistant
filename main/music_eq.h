#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
void music_eq_get(int *bass,int *mid,int *treble);
void music_eq_set(int bass,int mid,int treble);
bool music_eq_save(void);
void music_eq_load(void);
typedef struct {int32_t low, wide;} music_eq_state_t;
void music_eq_apply(music_eq_state_t *state,const int16_t *input,int16_t *output,size_t count,int bass,int mid,int treble);
