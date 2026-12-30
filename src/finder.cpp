// Value finder: search, narrow down, set and freeze.
#include "rdr.h"
#include <cmath>
#include <cstring>

namespace rdr::finder {

static uint64_t s_addr[MAX_HITS];
static uint32_t s_last[MAX_HITS];
static int      s_count;                                  // worker thread only
static What     s_kind;

static std::atomic<int>      s_hits{0}, s_mb{0};
static std::atomic<State>    s_state{State::Empty};
static std::atomic<uint64_t> s_request{0};                // command | what << 8 | value << 32

struct Slot {
    std::atomic<bool> used{false}, frozen{false}, drop{false};
    What     what = What::Number;
    int      value = 0, n = 0;
    std::atomic<int> places{0};
    uint64_t addr[MAX_PLACES] = {};
};
static Slot s_slot[SLOTS];

State state()      { return s_state.load(); }
int   hits()       { return s_hits.load(); }
int   scanned_mb() { return s_mb.load(); }

void request(Cmd c, What what, int value) {
    if (c == Cmd::None || !g_allowed.load() || s_state.load() == State::Busy) return;
    uint64_t none = 0;
    s_request.compare_exchange_strong(none, (uint64_t)c | (uint64_t)what << 8 | (uint64_t)(uint32_t)value << 32);
}

static float    as_float(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static uint32_t as_bits(What w, int v) {
    if (w != What::Decimal) return (uint32_t)v;
    const float f = (float)v;
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
static double number(What w, uint32_t v) { return w == What::Decimal ? (double)as_float(v) : (double)(int32_t)v; }

// The game shows decimals rounded or cut off, so anything within one of the shown number counts.
static bool matches(What w, uint32_t v, int want) {
    if (w != What::Decimal) return v == (uint32_t)want;
    const float d = as_float(v) - (float)want;
    return d > -0.51f && d < 1.0f;
}

static void finish(State ok) {
    s_hits.store(s_count);
    s_state.store(s_count ? ok : State::NotFound);
}

static void search_all(What what, int want) {
    static constexpr size_t CHUNK = 64 * 1024;
    alignas(16) static uint32_t buf[CHUNK / 4];
    uint64_t self_lo, self_hi, at = 0x10000, bytes = 0;
    mem_self(&self_lo, &self_hi);
    s_count = 0;
    s_kind = what;
    s_mb.store(0);
    s_hits.store(0);
    mem_region_t r;
    while (mem_next_heap(at, &r)) {
        const uint64_t end = r.addr + r.size;
        for (uint64_t a = (r.addr + 3) & ~3ull; a + 4 <= end;) {
            const uint64_t step = CHUNK - (a & (CHUNK - 1));
            const size_t n = (size_t)(end - a < step ? end - a : step) & ~(size_t)3;
            const bool own = a < self_hi && a + n > self_lo;
            if (!own && mem_read(a, buf, n))
                for (size_t i = 0; i < n / 4; i++) {
                    if (!matches(what, buf[i], want)) continue;
                    if (s_count == MAX_HITS) {            // a cut-off list could miss the right place
                        s_count = 0;
                        s_hits.store(0);
                        s_state.store(State::TooMany);
                        return;
                    }
                    s_addr[s_count] = a + i * 4;
                    s_last[s_count++] = buf[i];
                }
            a += n;
            const uint64_t before = bytes >> 20;
            bytes += n;
            if (bytes >> 20 != before) {                  // once per megabyte
                mem_cache_reset();                        // the game may have released memory meanwhile
                s_mb.store((int)(bytes >> 20));
                s_hits.store(s_count);
                guard::tick(plat_now_us());
                if (!g_allowed.load() || !g_running.load()) { s_count = 0; finish(State::Ready); s_state.store(State::Empty); return; }
            }
        }
        at = end;
    }
    finish(State::Ready);
}

static void narrow(Cmd c, int want) {
    int kept = 0;
    mem_cache_reset();
    for (int i = 0; i < s_count; i++) {
        uint32_t v;
        if (!mem_read(s_addr[i], &v, 4)) continue;
        const double now = number(s_kind, v), old = number(s_kind, s_last[i]);
        const bool keep = c == Cmd::Search ? matches(s_kind, v, want) : c == Cmd::Up ? now > old
                        : c == Cmd::Down ? now < old : v == s_last[i];
        if (!keep) continue;
        s_addr[kept] = s_addr[i];
        s_last[kept++] = v;
    }
    s_count = kept;
    finish(State::Ready);
}

static void set(What what, int value, bool freeze) {
    Slot *s = nullptr;
    for (Slot &x : s_slot)
        if (!s && !x.used.load()) s = &x;
    if (!s || what != s_kind || !s_count || s_count > MAX_PLACES) { s_state.store(State::Failed); return; }
    const uint32_t bits = as_bits(s_kind, value);
    s->what = s_kind;
    s->value = value;
    s->n = 0;
    mem_cache_reset();
    for (int i = 0; i < s_count; i++) {
        uint32_t v;
        // Changed since the last search: narrowing down again is safer than writing.
        if (!mem_read(s_addr[i], &v, 4) || v != s_last[i] || !mem_write32(s_addr[i], bits)) continue;
        s_last[i] = bits;
        s->addr[s->n++] = s_addr[i];
    }
    if (!s->n) { s_state.store(State::Failed); return; }
    s->places.store(s->n);
    s->drop.store(false);
    s->frozen.store(freeze);
    s->used.store(true);
    s_state.store(State::Set);
}

// Memory gets reused after loading a save: a number that no longer fits means the place is not ours any more.
static bool plausible(What w, uint32_t v, int target) {
    const double x = number(w, v);
    return std::isfinite(x) && x >= 0 && x <= 10.0 * target + 1000;
}

static void hold(Slot &s) {
    const uint32_t bits = as_bits(s.what, s.value);
    int kept = 0;
    for (int i = 0; i < s.n; i++) {
        uint32_t v;
        if (!mem_read(s.addr[i], &v, 4) || !plausible(s.what, v, s.value)) continue;
        if (v != bits && !mem_write32(s.addr[i], bits)) continue;
        s.addr[kept++] = s.addr[i];
    }
    s.n = kept;
    s.places.store(kept);
    if (!kept) { s.frozen.store(false); s.used.store(false); plat_notify("Kyas RDR: a value moved, search it again"); }
}

void tick(uint64_t) {
    const uint64_t q = s_request.load();
    if (q && g_allowed.load()) {
        const Cmd  c = (Cmd)(q & 0xFF);
        const What w = (What)(q >> 8 & 0xFF);
        const int  v = (int)(uint32_t)(q >> 32);
        s_state.store(State::Busy);
        s_request.store(0);
        switch (c) {
        case Cmd::Search: s_count && w == s_kind ? narrow(c, v) : search_all(w, v); break;
        case Cmd::Up: case Cmd::Down: case Cmd::Same: narrow(c, v); break;
        case Cmd::Set:    set(w, v, false); break;
        case Cmd::Freeze: set(w, v, true); break;
        default:          s_count = 0; s_hits.store(0); s_state.store(State::Empty); break;
        }
    } else if (q) s_request.store(0);
    mem_cache_reset();
    for (Slot &s : s_slot) {
        if (s.drop.exchange(false)) { s.frozen.store(false); s.used.store(false); }
        if (s.used.load() && s.frozen.load() && g_allowed.load()) hold(s);
    }
}

bool active() {
    for (Slot &s : s_slot) if (s.used.load() && s.frozen.load()) return true;
    return false;
}
SlotView slot(int i) {
    const Slot &s = s_slot[i];
    return {s.used.load(), s.frozen.load(), s.what, s.value, s.places.load()};
}
void set_frozen(int i, bool on) { if (s_slot[i].used.load() && g_allowed.load()) s_slot[i].frozen.store(on); }
void remove(int i)              { s_slot[i].drop.store(true); }
void drop_all() {
    for (Slot &s : s_slot) { s.frozen.store(false); s.used.store(false); }
    s_request.store(0);
    s_count = 0;
    s_hits.store(0);
    s_state.store(State::Empty);
}

} // namespace rdr::finder
