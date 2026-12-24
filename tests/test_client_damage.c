/* Host-тест 9.3.5: список damage-прямоугольников клиентов. */
#include <stdio.h>
#include "meteorit/damage.h"

static int fails;
static void check(int ok, const char *what)
{
    if (!ok) {
        fails++;
        printf("FAIL: %s\n", what);
    }
}

int main(void)
{
    MeteoritDamageList l;

    meteorit_damage_reset(&l);
    meteorit_damage_add(&l, 0, 10, 100, 20);
    meteorit_damage_add(&l, 0, 50, 100, 20);
    check(l.count == 2u && l.rects[0].y == 10 && l.rects[1].y == 50,
          "non-contiguous rows stay separate");

    meteorit_damage_reset(&l);
    meteorit_damage_add(&l, 0, 10, 100, 20);
    meteorit_damage_add(&l, 0, 30, 100, 20);
    check(l.count == 1u && l.rects[0].y == 10 && l.rects[0].height == 40u,
          "adjacent rows merge vertically");

    meteorit_damage_add(&l, 10, 20, 20, 10);
    check(l.count == 1u && l.rects[0].height == 40u,
          "contained rect is skipped");

    meteorit_damage_reset(&l);
    meteorit_damage_add(&l, 0, 0, 10, 5);
    meteorit_damage_add(&l, 10, 0, 10, 5);
    check(l.count == 1u && l.rects[0].x == 0 && l.rects[0].width == 20u,
          "adjacent rects merge horizontally");

    meteorit_damage_reset(&l);
    for (unsigned i = 0; i < 5u; i++)
        meteorit_damage_add(&l, 5, (int)(i * 100u), 30, 10);
    check(l.count == METEORIT_MAX_DAMAGE,
          "damage list bounded by max");
    check(l.rects[3].y == 300 && l.rects[3].height >= 110u,
          "overflow rect unions with last");

    meteorit_damage_reset(&l);
    meteorit_damage_add(&l, 0, 0, 0, 10);
    check(l.count == 0u, "zero-width damage ignored");

    if (fails) {
        printf("CLIENT DAMAGE TEST: FAIL (%d)\n", fails);
        return 1;
    }
    printf("CLIENT DAMAGE TEST: PASS\n");
    return 0;
}
