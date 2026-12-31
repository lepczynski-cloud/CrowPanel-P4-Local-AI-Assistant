#pragma once
#include <stddef.h>
#include "cJSON.h"
typedef struct { char label[48], value[64]; int percent; } dashboard_card_t;
unsigned dashboard_parse(const cJSON *resources, const cJSON *system, const cJSON *version,
                         const char *chat_model, dashboard_card_t cards[6], char *title, size_t cap);
