// Settings in one small binary file.
#include "mc.h"

namespace mc::config {

static constexpr const char *PATH = MC_DIR "mc_cfg.bin";
static constexpr uint32_t MAGIC = 0x434D594B, VERSION = 1;
struct File { uint32_t magic, version, size; Config cfg; };

void defaults() {
    g_config = {};
    g_config.cps = 12;
    g_config.place_cps = 10;
    g_config.click_random = true;
    g_config.labels = true;
    g_config.range = 100;
    g_config.fov = 70;
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void sanitize(Config &c) {
    c.cps = clamp(c.cps, 1, 20);
    c.place_cps = clamp(c.place_cps, 1, 20);
    c.range = clamp(c.range, 10, 300);
    c.fov = clamp(c.fov, 30, 120);
    c.accent = clamp(c.accent, 0, 3);
}

bool save() {
    File f{MAGIC, VERSION, sizeof(Config), g_config};
    return plat_write_file(PATH, &f, sizeof(f), 0) != 0;
}

void load() {
    File f;
    defaults();
    if (plat_read_file(PATH, &f, sizeof(f)) != (long)sizeof(f) || f.magic != MAGIC || f.version != VERSION ||
        f.size != sizeof(Config))
        return;
    sanitize(f.cfg);
    g_config = f.cfg;
    // Nothing that presses buttons on its own starts switched on.
    g_config.clicker_always = g_config.walk = g_config.anti_afk = g_config.sneak = false;
}

} // namespace mc::config
