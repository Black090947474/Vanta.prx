/* aim.c - target selection and view angles
 * Angles use Minecraft's convention: yaw 0 = +Z, 90 = -X; pitch down positive. */
#include <math.h>
#include "vanta.h"

#define DEG 57.29577951f

void aim_angles(vec3_t from, vec3_t to, float drop, float *yaw, float *pitch) {
    float dx = to.x - from.x, dy = to.y + drop - from.y, dz = to.z - from.z;
    *yaw = atan2f(-dx, dz) * DEG;
    *pitch = -atan2f(dy, sqrtf(dx * dx + dz * dz)) * DEG;
}

void aim_tick(vanta_state_t *st) {
    uint32_t raw = atomic_load(&st->raw_buttons);
    int aura = module_active(st, M_KILLAURA);
    int click = module_active(st, M_AIMBOT) && (raw & 0x0200u);
    int bow = module_active(st, M_BOWAIMBOT) && (raw & 0x0100u);
    float range = bow ? 60.0f : (float)st->value[M_AURA_RANGE] / 10.0f;

    atomic_store(&st->aura_fire, 0);
    if ((!aura && !click && !bow) || !st->local_valid || st->menu_open)
        return;

    const read_entity_t *best = NULL;
    for (int i = 0; i < st->entity_count; i++) {
        const read_entity_t *e = &st->entities[i];
        if (!e->valid || (e->cls != ENT_PLAYER && e->cls != ENT_HOSTILE_MOB))
            continue;
        if (e->distance < 0.3f || e->distance > range)      /* 0.3: that is us */
            continue;
        if (!best || e->distance < best->distance)
            best = e;
    }
    if (!best)
        return;

    /* Arrow drop at full charge, drag ignored: 3 blocks/tick, 0.05 blocks/tick^2 */
    float t = best->distance / 3.0f, yaw, pitch;
    aim_angles(st->local_pos, best->pos, bow ? 0.025f * t * t : 0.0f, &yaw, &pitch);
    if (game_write_angles(st, yaw, pitch) && aura)
        atomic_store(&st->aura_fire, 1);
}
