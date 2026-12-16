#pragma once

#include <stdint.h>
#include "buttons.h"

#ifdef __cplusplus
extern "C" {
#endif

void snake_init(void);

void snake_tick(uint32_t dt_ms, const button_events_t *ev);

#ifdef __cplusplus
}
#endif
