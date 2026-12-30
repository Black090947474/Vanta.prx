// Settings in one small binary file. Found addresses are never stored: they change with every start.
#include "rdr.h"

namespace rdr::config {

static constexpr const char *PATH = RDR_DIR "rdr_cfg.bin";
static constexpr uint32_t MAGIC = 0x5244594B, VERSION = 1;
struct File { uint32_t magic, version, size; Config cfg; };

void defaults() {
    g_config = {};
    g_config.rapid_rate = 8;
    g_config.gallop_rate = 4;
    g_config.cross_size = 4;
}

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void sanitize(Config &c) {
    c.rapid_rate = clamp(c.rapid_rate, 1, 15);
    c.gallop_rate = clamp(c.gallop_rate, 1, 10);
    c.cross_size = clamp(c.cross_size, 1, 12);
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
    g_config.walk = g_config.anti_afk = false;       // nothing that moves on its own starts switched on
}

} // namespace rdr::config
