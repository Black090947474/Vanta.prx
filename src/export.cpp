// Writes the game's program as it sits in memory, in parts small enough to send from a phone.
#include "rdr.h"
#include <cstdio>

namespace rdr::dump {

static constexpr size_t CHUNK = 256 * 1024, PART = 24u << 20;
static std::atomic<bool>  s_wanted{false};
static std::atomic<State> s_state{State::Idle};
static std::atomic<int>   s_done{0}, s_total{0}, s_parts{0};

void  request()  { if (s_state.load() != State::Running) s_wanted.store(true); }
State state()    { return s_state.load(); }
int   done_mb()  { return s_done.load(); }
int   total_mb() { return s_total.load(); }
int   parts()    { return s_parts.load(); }

static bool run() {
    static uint8_t buf[CHUNK];
    static char info[2048];
    mem_region_t seg[4];
    char id[17], version[7], path[64];
    uint64_t total = 0, done = 0;
    const int n = mem_segments(seg, 4);
    plat_title(id, version);
    size_t len = (size_t)snprintf(info, sizeof(info), "Kyas RDR " RDR_VERSION "\ntitle=%s version=%s\npart_size=%zu\n", id, version, PART);
    for (int i = 0; i < n; i++) {                         // runtime addresses; offset = place in the joined parts
        len += (size_t)snprintf(info + len, sizeof(info) - len, "segment %d: va=0x%llx size=0x%llx offset=0x%llx\n", i,
                                (unsigned long long)seg[i].addr, (unsigned long long)seg[i].size, (unsigned long long)total);
        total += seg[i].size;
    }
    s_total.store((int)(total >> 20));
    if (!total || total > (1ull << 30)) return false;
    for (int i = 0; i < n; i++)
        for (uint64_t at = 0; at < seg[i].size;) {
            if (!g_running.load()) return false;
            guard::tick(plat_now_us());
            const uint64_t room = PART - done % PART, left = seg[i].size - at;
            size_t k = CHUNK;
            if (k > left) k = (size_t)left;
            if (k > room) k = (size_t)room;
            if (!mem_read_code(seg[i].addr + at, buf, k)) return false;
            snprintf(path, sizeof(path), RDR_DUMP "part_%02d.bin", (int)(done / PART));
            if (!plat_write_file(path, buf, k, done % PART != 0)) return false;
            at += k;
            done += k;
            s_done.store((int)(done >> 20));
            s_parts.store((int)((done + PART - 1) / PART));
        }
    return plat_write_file(RDR_DUMP "info.txt", info, len, 0) != 0;      // last: its presence means complete
}

void tick() {
    if (!s_wanted.exchange(false)) return;
    s_done.store(0);
    s_state.store(State::Running);
    const bool ok = run();
    s_state.store(ok ? State::Done : State::Failed);
    plat_notify(ok ? "Kyas RDR: export finished\n" RDR_DUMP : "Kyas RDR: export failed");
}

} // namespace rdr::dump
