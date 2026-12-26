/* Host-тест libmeteorit-gl (пункт 5.5): конфигурация и имена бэкендов. */
#include <stdio.h>
#include "meteorit_gl.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) { fails++; printf("FAIL: %s\n", what); }
}

static int name_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

int main(void)
{
    meteorit_gl_config_t cfg;

    meteorit_gl_config_default(&cfg);
    check(cfg.backend == METEORIT_GL_BACKEND_DGL, "default backend is dgl");
    check(cfg.depth_bits == 24, "default depth bits");
    check(cfg.double_buffer == 0, "default double buffer");
    check(cfg.allow_virgl == 0, "virgl opt-in by default");
    check(name_eq(meteorit_gl_backend_name(METEORIT_GL_BACKEND_DGL), "dgl"),
          "dgl backend name");
    check(name_eq(meteorit_gl_backend_name(METEORIT_GL_BACKEND_VIRGL), "virgl"),
          "virgl backend name");
    check(name_eq(meteorit_gl_backend_name(METEORIT_GL_BACKEND_AUTO), "auto"),
          "auto backend name");
    check(name_eq(meteorit_gl_backend_name(99u), "unknown"),
          "unknown backend name");
    check(METEORIT_GL_BACKEND_DGL != METEORIT_GL_BACKEND_VIRGL,
          "distinct backend ids");

    if (fails) {
        printf("METEORIT GL TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("METEORIT GL TEST: PASS\n");
    return 0;
}
