#pragma once

#include "fastfetch.h"

typedef enum FFLogoSize {
    FF_LOGO_SIZE_UNKNOWN = 0,
    FF_LOGO_SIZE_NORMAL = 1,
    FF_LOGO_SIZE_SMALL = 2,
} FFLogoSize;

void ffLogoPrintDetected(FFLogoSize size);
void ffLogoPrintRemaining(void);
