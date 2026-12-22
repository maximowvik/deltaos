#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct FFstrbuf {
    const char* chars;
    uint32_t length;
} FFstrbuf;

static inline void ffStrbufSetStatic(FFstrbuf* strbuf, const char* value) {
    uint32_t len = 0;
    if (value) {
        while (value[len]) ++len;
    }
    strbuf->chars = value ? value : "";
    strbuf->length = len;
}

typedef struct FFModuleArgs {
    FFstrbuf outputFormat;
    FFstrbuf key;
    FFstrbuf keyIcon;
} FFModuleArgs;

typedef struct FFTitleOptions { FFModuleArgs moduleArgs; } FFTitleOptions;
typedef struct FFSeparatorOptions { FFModuleArgs moduleArgs; } FFSeparatorOptions;
typedef struct FFOSOptions { FFModuleArgs moduleArgs; } FFOSOptions;
typedef struct FFHostOptions { FFModuleArgs moduleArgs; } FFHostOptions;
typedef struct FFKernelOptions { FFModuleArgs moduleArgs; } FFKernelOptions;
typedef struct FFUptimeOptions { FFModuleArgs moduleArgs; } FFUptimeOptions;
typedef struct FFPackagesOptions {
    FFModuleArgs moduleArgs;
    bool combined;
} FFPackagesOptions;
typedef struct FFShellOptions { FFModuleArgs moduleArgs; } FFShellOptions;
typedef struct FFDisplayOptions {
    FFModuleArgs moduleArgs;
    uint32_t compactType;
} FFDisplayOptions;
typedef struct FFDEOptions { FFModuleArgs moduleArgs; } FFDEOptions;
typedef struct FFWMOptions {
    FFModuleArgs moduleArgs;
    bool detectPlugin;
} FFWMOptions;
typedef struct FFWMThemeOptions { FFModuleArgs moduleArgs; } FFWMThemeOptions;
typedef struct FFThemeOptions { FFModuleArgs moduleArgs; } FFThemeOptions;
typedef struct FFIconsOptions { FFModuleArgs moduleArgs; } FFIconsOptions;
typedef struct FFTerminalOptions { FFModuleArgs moduleArgs; } FFTerminalOptions;
typedef struct FFTerminalFontOptions { FFModuleArgs moduleArgs; } FFTerminalFontOptions;
typedef struct FFCPUOptions {
    FFModuleArgs moduleArgs;
    bool showPeCoreCount;
} FFCPUOptions;
typedef struct FFGPUOptions { FFModuleArgs moduleArgs; } FFGPUOptions;
typedef struct FFMemoryOptions { FFModuleArgs moduleArgs; } FFMemoryOptions;
typedef struct FFBreakOptions { FFModuleArgs moduleArgs; } FFBreakOptions;
typedef struct FFColorsOptions { FFModuleArgs moduleArgs; } FFColorsOptions;

typedef struct FFOptionsDisplay {
    uint8_t sizeMaxPrefix;
    uint8_t sizeNdigits;
    uint8_t freqNdigits;
    uint8_t freqSpaceBeforeUnit;
    uint8_t sizeSpaceBeforeUnit;
} FFOptionsDisplay;

typedef struct FFOptionsLogo {
    uint8_t type;
} FFOptionsLogo;

typedef struct FFOptionsGeneral {
    bool detectVersion;
} FFOptionsGeneral;

typedef struct FFconfig {
    FFOptionsLogo logo;
    FFOptionsDisplay display;
    FFOptionsGeneral general;
} FFconfig;

typedef struct FFinstance {
    FFconfig config;
} FFinstance;

extern FFinstance instance;

#define FF_SPACE_BEFORE_UNIT_NEVER 0
#define FF_DISPLAY_COMPACT_TYPE_ORIGINAL_BIT 1u

#define FF_DECLARE_MODULE(Name) \
    void ffInit##Name##Options(FF##Name##Options* options); \
    void ffDestroy##Name##Options(FF##Name##Options* options); \
    bool ffPrint##Name(FF##Name##Options* options);

FF_DECLARE_MODULE(Title)
FF_DECLARE_MODULE(Separator)
FF_DECLARE_MODULE(OS)
FF_DECLARE_MODULE(Host)
FF_DECLARE_MODULE(Kernel)
FF_DECLARE_MODULE(Uptime)
FF_DECLARE_MODULE(Packages)
FF_DECLARE_MODULE(Shell)
FF_DECLARE_MODULE(Display)
FF_DECLARE_MODULE(DE)
FF_DECLARE_MODULE(WM)
FF_DECLARE_MODULE(WMTheme)
FF_DECLARE_MODULE(Theme)
FF_DECLARE_MODULE(Icons)
FF_DECLARE_MODULE(Terminal)
FF_DECLARE_MODULE(TerminalFont)
FF_DECLARE_MODULE(CPU)
FF_DECLARE_MODULE(GPU)
FF_DECLARE_MODULE(Memory)
FF_DECLARE_MODULE(Break)
FF_DECLARE_MODULE(Colors)

void ffInitInstance(void);
void ffStart(void);
void ffFinish(void);
void ffDestroyInstance(void);
