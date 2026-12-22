#pragma once

#include <stdint.h>

#include "buttons.h"

void initGame(void);
void updateGame(uint32_t dtMs, const ButtonInput* input);
