#ifndef METEORIT_DAMAGE_H
#define METEORIT_DAMAGE_H

/* 9.3.5: список damage-прямоугольников клиента (локальные координаты окна).
 * Максимум совпадает с MCL_IPC_MAX_DAMAGE; лишние области объединяются с
 * последним прямоугольником, чтобы не потерять пиксели. */
#include <stdint.h>

#define METEORIT_MAX_DAMAGE 4u

typedef struct meteorit_rect {
    int x, y;
    unsigned width, height;
} MeteoritRect;

typedef struct meteorit_damage_list {
    MeteoritRect rects[METEORIT_MAX_DAMAGE];
    unsigned count;
} MeteoritDamageList;

static inline void meteorit_damage_reset(MeteoritDamageList *list)
{
    if (list)
        list->count = 0u;
}

static inline void meteorit_damage_add(MeteoritDamageList *list, int x, int y,
                                       unsigned width, unsigned height)
{
    unsigned i;
    long long nx0, ny0, nx1, ny1;

    if (!list || width == 0u || height == 0u)
        return;
    nx0 = (long long)x;
    ny0 = (long long)y;
    nx1 = nx0 + (long long)width;
    ny1 = ny0 + (long long)height;
    for (i = 0u; i < list->count; i++) {
        MeteoritRect *r = &list->rects[i];
        long long rx0 = (long long)r->x;
        long long ry0 = (long long)r->y;
        long long rx1 = rx0 + (long long)r->width;
        long long ry1 = ry0 + (long long)r->height;
        if (nx0 >= rx0 && ny0 >= ry0 && nx1 <= rx1 && ny1 <= ry1)
            return;
        if (r->x == x && r->width == width &&
            ny0 <= ry1 && ny1 >= ry0) {
            if (y < r->y)
                r->y = y;
            if (ny1 > ry1)
                r->height = (unsigned)(ny1 - (long long)r->y);
            return;
        }
        if (r->y == y && r->height == height &&
            nx0 <= rx1 && nx1 >= rx0) {
            if (x < r->x)
                r->x = x;
            if (nx1 > rx1)
                r->width = (unsigned)(nx1 - (long long)r->x);
            return;
        }
    }
    if (list->count < METEORIT_MAX_DAMAGE) {
        MeteoritRect *r = &list->rects[list->count++];
        r->x = x;
        r->y = y;
        r->width = width;
        r->height = height;
        return;
    }
    if (list->count > 0u) {
        MeteoritRect *r = &list->rects[list->count - 1u];
        long long rx0 = (long long)r->x;
        long long ry0 = (long long)r->y;
        long long rx1 = rx0 + (long long)r->width;
        long long ry1 = ry0 + (long long)r->height;
        long long ux0 = nx0 < rx0 ? nx0 : rx0;
        long long uy0 = ny0 < ry0 ? ny0 : ry0;
        long long ux1 = nx1 > rx1 ? nx1 : rx1;
        long long uy1 = ny1 > ry1 ? ny1 : ry1;
        r->x = (int)ux0;
        r->y = (int)uy0;
        r->width = (unsigned)(ux1 - ux0);
        r->height = (unsigned)(uy1 - uy0);
    }
}

#endif
