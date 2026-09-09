#pragma once

#include "app.h"

#include <Arduino_GFX_Library.h>

void lcdBegin(Arduino_GFX* canvas);
void lcdDrawBoot(Arduino_GFX* canvas, const char* status, const char* detail);
void lcdDraw(Arduino_GFX* canvas);
