/* pad.c - controller filter: menu input and input-only features */
#include "vanta.h"

#define BTN_L3    0x0002u
#define BTN_R3    0x0004u
#define BTN_L2    0x0100u
#define BTN_R2    0x0200u
#define BTN_O     0x2000u
#define BTN_X     0x4000u
#define MENU_MASK 0xFFF7u   /* everything except OPTIONS */

/* Square wave while held: 1 when the trigger should read as pressed. */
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

pad_verdict_t pad_evaluate(vanta_state_t *st, const pad_input_t *in, uint64_t now) {
    const uint32_t raw = in->buttons;
    pad_verdict_t v = { BTN_R3, 0, 0, 0, 0, 0 };       /* R3 belongs to the menu */

    menu_update(st, in, now);
    atomic_store(&st->raw_buttons, raw);
    if (st->menu_open) {
        v.clear |= MENU_MASK;
        v.zero_r2 = v.zero_l2 = v.center_sticks = 1;
        st->click_r2_start = st->click_l2_start = 0;
        return v;
    }

    int r2 = (raw & BTN_R2) != 0, l2 = (raw & BTN_L2) != 0;
    int aura = module_active(st, M_KILLAURA) && atomic_load(&st->aura_fire);
    if (aura || module_active(st, M_AUTOCLICK)) {
        if (autoclick_phase(r2 || aura, st->value[M_CPS], now, &st->click_r2_start)) {
            v.set |= BTN_R2;
            v.full_r2 = 1;
        } else {
            v.clear |= BTN_R2;
            v.zero_r2 = 1;
        }
    }
    if (module_active(st, M_FASTPLACE) &&
        !autoclick_phase(l2, st->value[M_CPS], now, &st->click_l2_start)) {
        v.clear |= BTN_L2;
        v.zero_l2 = 1;
    }
    if (module_active(st, M_CRITICALS) && (r2 || aura))
        v.set |= BTN_X;
    if (module_active(st, M_SPRINT) && in->ly < 48)
        v.set |= BTN_L3;
    if (module_active(st, M_SNEAK))
        v.set |= BTN_O;
    return v;
}

/* Record every aligned slot in [base, base+size) that holds `target`. */
int import_find(uint64_t base, uint64_t size, uint64_t target,
                uint64_t **slots, int count, int max) {
    uint64_t end = base + size;
    for (uint64_t a = (base + 7) & ~7ull; a + 8 <= end && count < max; a += 8)
        if (*(uint64_t *)a == target)
            slots[count++] = (uint64_t *)a;
    return count;
}
