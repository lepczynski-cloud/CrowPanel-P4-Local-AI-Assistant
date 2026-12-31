#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef struct { const uint8_t *samples; size_t frames; unsigned channels, rate, format, bits, align; } wav_info_t;
void wav_header(uint8_t h[44], uint32_t samples, uint32_t rate);
bool wav_parse(const uint8_t *data,size_t size,wav_info_t *info);
int16_t wav_sample(const wav_info_t *info,size_t i);
