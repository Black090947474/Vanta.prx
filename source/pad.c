/*
 * pad.c - Controller filter: menu input and autoclicker.
 * No game offsets involved; everything here works on the pad data itself.
 */
#include <string.h>
#include "vanta.h"

#define BTN_R3    0x0004u
#define BTN_L2    0x0100u
#define BTN_R2    0x0200u
#define MENU_MASK (0x4000u | 0x00F0u) /* cross + D-pad */

/* Square wave while held: returns 1 when the trigger should read as pressed. */
int autoclick_phase(int held, int cps, uint64_t now_us, uint64_t *start_us) {
    if (!held) {
        *start_us = 0;
        return 0;
    }
    if (*start_us == 0)
        *start_us = now_us ? now_us : 1;
    if (cps < CPS_MIN) cps = CPS_MIN;
    if (cps > CPS_MAX) cps = CPS_MAX;
    uint64_t period = 1000000u / (uint64_t)cps;
    return (now_us - *start_us) % period < period / 2;
}

/* Feed the newest raw buttons to the menu, then compute what the game may see. */
pad_verdict_t pad_evaluate(vanta_state_t *st, uint32_t raw, uint64_t now_us) {
    pad_verdict_t v = { BTN_R3, 0, 0 }; /* R3 belongs to the menu */

    menu_update(st, raw);
    if (st->menu.state == MENU_OPEN) {
        v.clear |= MENU_MASK;
        st->click_r2_start = st->click_l2_start = 0;
        return v;
    }
    if (st->features.autoclick &&
        !autoclick_phase((raw & BTN_R2) != 0, st->features.cps, now_us, &st->click_r2_start)) {
        v.clear |= BTN_R2;
        v.zero_r2 = 1;
    }
    if (st->features.autoplace &&
        !autoclick_phase((raw & BTN_L2) != 0, st->features.cps, now_us, &st->click_l2_start)) {
        v.clear |= BTN_L2;
        v.zero_l2 = 1;
    }
    return v;
}

/* Record every aligned slot in [base, base+size) that holds `target`. */
int import_find(uint64_t base, uint64_t size, uint64_t target,
                uint64_t **slots, int count, int max) {
    base = (base + 7) & ~7ull;
    for (uint64_t off = 0; off + 8 <= size && count < max; off += 8) {
        uint64_t *p = (uint64_t *)(base + off);
        if (*p == target)
            slots[count++] = p;
    }
    return count;
}
