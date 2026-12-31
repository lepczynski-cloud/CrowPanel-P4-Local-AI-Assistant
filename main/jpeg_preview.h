#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
// Decode into an existing, letterboxed RGB565 framebuffer. Never abort on a
// corrupt JPEG. Optional progress callback lets the embedded worker yield.
bool jpeg_preview_decode(const uint8_t *jpeg,size_t size,uint16_t *pixels,unsigned width,unsigned height,
                         void (*progress)(void *),void *opaque,char *error,size_t cap);
