/* dr_flac_impl.c — единственная единица компиляции с реализацией dr_flac
 * (public domain / MIT-0, David Reid, https://github.com/mackron/dr_libs).
 * В проекте используется только декодирование из памяти. */
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_WCHAR
#define DR_FLAC_NO_SIMD
#include "dr_flac.h"
