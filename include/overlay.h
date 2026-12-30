// Internal to platform.c / overlay.c.
#pragma once
#include <stdatomic.h>
#include "platform.h"

typedef enum {
    OVL_NO_HOOK, OVL_SEARCHING, OVL_ACTIVE, OVL_NO_FLIP_PACKET, OVL_NO_TARGET,
    OVL_NO_ACCESS, OVL_SUBMIT_FAILED, OVL_TIMEOUT, OVL_NO_DRIVER, OVL_NO_MEMORY
} overlay_status_t;

typedef struct {
    atomic_int    running, modules_seen, pad_hooked, overlay_status;
    atomic_ullong last_draw_us;
    struct { uint64_t base, size; } module;
} plat_state_t;

typedef int32_t (*gnm_submit_fn)(uint32_t, void **, uint32_t *, void **, uint32_t *);
typedef int32_t (*gnm_flip_fn)(uint32_t, void **, uint32_t *, void **, uint32_t *,
                               uint32_t, uint32_t, uint32_t, int64_t);
typedef int32_t (*gnm_flip_wl_fn)(uint32_t, uint32_t, void **, uint32_t *, void **, uint32_t *,
                                  uint32_t, uint32_t, uint32_t, int64_t);
typedef struct {
    gnm_submit_fn  submit;
    gnm_flip_fn    flip;
    gnm_flip_wl_fn flip_wl;
    void         (*sleep_us)(uint32_t);
    uint64_t     (*now_us)(void);
    void          *gpu_mem;      /* CPU+GPU visible, OVERLAY_MEM bytes     */
} overlay_env_t;
#define OVERLAY_MEM 0x4000

typedef struct { uint32_t format, tiling, width, height, pitch; } display_attr_t;
void    overlay_register(int start, void *const *addrs, int num, const display_attr_t *attr);
void    overlay_present(plat_state_t *st, uint32_t index);
void    overlay_init(const overlay_env_t *env);
int32_t overlay_flip(plat_state_t *st, int use_wl, uint32_t wl, uint32_t count,
                     void **dcb, uint32_t *dcb_size, void **ccb, uint32_t *ccb_size,
                     uint32_t vo, uint32_t index, uint32_t mode, int64_t arg);
const char *overlay_status_text(int status);
void    overlay_note_submit(plat_state_t *st, uint32_t count, void **dcb, uint32_t *dcb_size);
size_t  overlay_report(char *out, size_t size);

uint64_t make_cpu_accessible(uint64_t addr, uint64_t size);
int      is_cpu_readable(uint64_t addr, uint64_t size);
