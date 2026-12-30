// Recovery through the game's own script functions: money, player XP and satchel collectables. Story mode only.
#include "rdr.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace rdr::recover {

// Every build-dependent value. RVAs: offsets from the load address of the game program.
// Source: disassembly of rdr2_menu.sprx (sha256 a9479804...7d56f7), supplied by the user. That file does not name the
// game version it was made for, so the running game is checked against these pairs before anything is changed.
Build g_build = {0x940FC80, 0x5D32140, {{0x8E34C953364A76DDull, 0x21FD450}, {0xEC9A1261BF0CE510ull, 0x2145480}}};
static constexpr uint64_t WAIT = 0x4EDE34FBADD967A6ull;

// Function hashes: public RDR3 native database (alloc8or). Their addresses come from the game's own table.
enum Fn { InProgress, SessionStarted, InSession, PlayerPed, CashGet, CashAdd, CashTake, PointsGet, PointsMax, PointsSet,
          InvOfPed, BackupInv, GuidOf, GuidValid, KeyValid, FitsSlot, DefaultSlot, AddItem, CountItem, REQUIRED,
          CardAt = REQUIRED, CardItem, CardFound, CardTurnedIn, CardAddFound, FN_COUNT };
static constexpr uint64_t HASH[FN_COUNT] = {
    0x10FAB35428CCC9D7ull, 0x9DE624D2FC4B603Full, 0xCA97246103B63917ull, 0x096275889B8E0EE0ull, 0x0C02DABFA3B98176ull,
    0xBC3422DC91667621ull, 0x466BC8769CF26A7Aull, 0x219DA04BAA9CB065ull, 0x223BF310F854871Cull, 0x09A59688C26D88DFull,
    0x13D234A2A3F66E63ull, 0x7C7E4AB748EA3B07ull, 0x886DFD3E185C8A89ull, 0xB881CA836CC4B6D4ull, 0x6D5D51B188333FD1ull,
    0x780C5B9AE2819807ull, 0x6452B1D357D81742ull, 0xCB5D11F9508A928Dull, 0xE787F05DFC977BDEull,
    0x126CBEBBA46693CFull, 0xEC3959E9950BF56Bull, 0xF83D3DDA4D3C8169ull, 0x9A03F22AD446EEACull, 0x3EA62E56F386C997ull};

struct Call {                                            // what a script function receives
    uint64_t *ret;
    uint32_t  argc, pad0;
    uint64_t *args;
    uint32_t  vectors, pad1;
    uint8_t   vector_space[0xC0];
};
static_assert(sizeof(Call) == 0xE0 && offsetof(Call, vectors) == 0x18);
using Handler = void (*)(Call *);

static uint64_t             s_fn[FN_COUNT];
static std::atomic<bool>    s_ready{false};
static std::atomic<Handler> s_original{nullptr};
static uint64_t             s_slot, s_seen;              // WAIT's place in the table; the handler found there
static bool                 s_other_menu;
static std::atomic<int>     s_missing{-1};

enum class Phase : int { Idle, Queued, Scan, Commit };
static std::atomic<Phase> s_phase{Phase::Idle};
static std::atomic<bool>  s_inside{false};
static std::atomic<Msg>   s_msg{Msg::Starting};
static std::atomic<int>   s_a{0}, s_b{0}, s_c{0};        // numbers for the message
static std::atomic<uint64_t> s_alive{0};                 // last time a job moved on
static Job s_job;
static int s_x, s_y, s_at, s_added, s_owned, s_failed;

Msg  msg()   { return s_msg.load(); }
bool ready() { return s_ready.load(); }

static void say(Msg m, int a = 0, int b = 0, int c = 0) { s_a = a; s_b = b; s_c = c; s_msg = m; menu::revision++; }
static void end(Msg m, int a = 0, int b = 0, int c = 0) { say(m, a, b, c); s_phase = Phase::Idle; }

// ---- Function table (worker thread) ------------------------------------------

static uint64_t find(uint64_t base, uint64_t hash, uint64_t *slot) {
    struct { uint64_t next, handler[7]; uint32_t count, pad; uint64_t hash[7]; } n;
    static_assert(sizeof(n) == 0x80);
    uint64_t at = 0;
    if (!mem_read(base + g_build.table + (hash & 0xFF) * 8, &at, 8)) return 0;
    for (int i = 0; at && i < 4096; i++, at = n.next) {
        if ((at & 7) || !mem_read(at, &n, sizeof(n)) || n.count > 7) return 0;
        for (uint32_t k = 0; k < n.count; k++)
            if (n.hash[k] == hash) {
                if (slot) *slot = at + 8 + k * 8;
                return n.handler[k];
            }
    }
    return 0;
}

static void step();
static void wait_hook(Call *c) {                         // game's script thread, on every script pause
    step();
    s_original.load()(c);
}

static void connect(uint64_t now) {
    static uint64_t next, since;
    if (s_ready.load() || s_msg.load() == Msg::WrongVersion || now < next) return;
    next = now + 250000;
    uint64_t base, lo, size;
    mem_module(&lo, &size);
    if (!(base = plat_game_base()) || !size) return;
    mem_cache_reset();
    auto in_game = [&](uint64_t p) { return p >= lo && p < lo + size; };

    if (!s_original.load()) {
        const uint64_t h = find(base, WAIT, &s_slot);
        if (!h) return;                                  // the game has not filled the table yet
        s_seen = h;
        s_other_menu = !in_game(h);                      // another menu was first: it gets called after us
        if (!s_other_menu && h != base + g_build.wait) { say(Msg::WrongVersion); return; }
        for (const auto &p : g_build.pairs) {
            const uint64_t v = find(base, p.hash, nullptr);
            if (!v) return;
            if (in_game(v) ? v != base + p.rva : !s_other_menu) { say(Msg::WrongVersion); return; }
        }
        s_original.store((Handler)h);
        if (!mem_swap64(s_slot, h, (uint64_t)wait_hook)) { s_original.store(nullptr); say(Msg::NoHook); return; }
        since = now;
    }
    int missing = -1;
    for (int i = 0; i < FN_COUNT; i++) {
        s_fn[i] = find(base, HASH[i], nullptr);
        if (!s_fn[i] && i < REQUIRED && missing < 0) missing = i;
    }
    s_missing = missing;
    if (missing < 0) { s_ready = true; say(Msg::Ready); }
    else if (now - since > 60000000) say(Msg::Missing, missing);
}

// ---- Calls into the game (script thread only) --------------------------------

template <class... A> static int call(Fn f, A... a) {
    uint64_t ret[4] = {}, args[16] = {(uint64_t)a...};
    Call c{};
    c.ret = ret; c.args = args; c.argc = sizeof...(a);
    ((Handler)s_fn[f])(&c);
    return (int)(uint32_t)ret[0];
}
static uint64_t ptr(const void *p) { return (uint64_t)p; }

static constexpr uint32_t joaat(const char *s) {
    uint32_t h = 0;
    for (; *s; s++) { h += (uint8_t)(*s >= 'A' && *s <= 'Z' ? *s + 32 : *s); h += h << 10; h ^= h >> 6; }
    h += h << 3; h ^= h >> 11;
    return h + (h << 15);
}
static_assert(joaat("DOCUMENT_CIG_CARD_ACT_1") == 0xA01720A9);
static constexpr uint32_t ADD_REASON = joaat("ADD_REASON_DEFAULT"), CARDS = joaat("CIGARETTE_CARDS");

static constexpr int CARD_SETS = 12, CARD_ITEMS = 13;    // twelve cards and the finished set
static const char *const CARD_CODE[CARD_SETS] = {"ACT", "PAM", "AML", "ART", "GRL", "GUN", "HOR", "INV", "LND", "PLT", "SPT", "VEH"};
static const char *const SET_NAME[SETS] = {
    "All cigarette cards", "Stars of the Stage", "Americans", "Fauna", "Artists", "Gems of Beauty", "Gunslingers", "Horses",
    "Inventions", "Vistas", "Flora", "World Champions", "Marvels of Travel", "Talismans", "Trinkets"};
static const char *const TALISMANS[] = {"ALLIGATOR_TOOTH", "BEAR_CLAW", "BOAR_TUSK", "BUFFALO_HORN", "EAGLE_TALON", "RAVEN_CLAW"};
static const char *const TRINKETS[] = {
    "BEAVER_TOOTH", "BISON_HORN", "BUCK_ANTLER", "CAT_EYE", "COUGAR_FANG", "COYOTE_FANG", "CROW_BEAK", "ELK_ANTLER", "FOX_CLAW",
    "HAWK_TALON", "IGUANA_SCALE", "LION_PAW", "MOOSE_ANTLER", "OWL_FEATHER", "PANTHER_EYE", "PRONGHORN_ANTLER", "RAM_HORN",
    "SHARK_TOOTH", "TURTLE_SHELL", "WOLF_HEART"};
const char *set_name(int i) { return SET_NAME[i]; }

static int set_size(int set) {
    return set == 0 ? CARD_SETS * CARD_ITEMS : set <= CARD_SETS ? CARD_ITEMS : set == 13 ? 6 : 20;
}
static uint32_t item_key(int set, int i) {
    char n[64];
    if (set > CARD_SETS) {
        snprintf(n, sizeof(n), "PROVISION_%s_%s", set == 13 ? "TALISMAN" : "TRINKET", set == 13 ? TALISMANS[i] : TRINKETS[i]);
        return joaat(n);
    }
    const char *code = CARD_CODE[set ? set - 1 : i / CARD_ITEMS];
    if (i % CARD_ITEMS == 12) snprintf(n, sizeof(n), "DOCUMENT_CIG_CARD_%s_SET", code);
    else snprintf(n, sizeof(n), "DOCUMENT_CIG_CARD_%s_%d", code, i % CARD_ITEMS + 1);
    return joaat(n);
}

// The game counts found cards separately from the satchel; this mirrors what its own scripts do on a pickup.
static uint32_t card_entry(uint32_t item) {
    for (int f = CardAt; f < FN_COUNT; f++) if (!s_fn[f]) return 0;
    for (int i = 0; i < CARD_SETS * 12; i++) {
        const uint32_t e = (uint32_t)call(CardAt, i, CARDS, 0);
        if (e && (uint32_t)call(CardItem, e) == item) return e;
    }
    return 0;
}

enum class Got { Added, Owned, Failed };
static Got give(uint32_t item, bool card) {
    static constexpr int STORY = 1;
    auto count = [&] { return call(CountItem, STORY, item, 0); };
    if (!call(KeyValid, item, 0)) return Got::Failed;
    if (count() > 0) return Got::Owned;
    const uint32_t entry = card ? card_entry(item) : 0;
    if (entry && call(CardTurnedIn, entry) > 0) return Got::Owned;   // already mailed

    alignas(16) uint64_t none[8] = {}, owner[8] = {}, made[8] = {};
    if (!call(GuidOf, STORY, ptr(none), joaat("CHARACTER"), joaat("SLOTID_NONE"), ptr(owner)) || !call(GuidValid, ptr(owner)))
        return Got::Failed;
    const uint32_t slot = call(FitsSlot, item, joaat("SLOTID_UPGRADE")) ? joaat("SLOTID_UPGRADE")
                        : call(FitsSlot, item, joaat("SLOTID_SATCHEL")) ? joaat("SLOTID_SATCHEL")
                        : (uint32_t)call(DefaultSlot, item, joaat("CHARACTER"));
    if (!slot) return Got::Failed;
    call(AddItem, STORY, ptr(made), ptr(owner), item, slot, 1, ADD_REASON);
    if (count() <= 0) return Got::Failed;                // only what is really in the satchel counts
    if (entry && !call(CardFound, entry)) call(CardAddFound, entry, 1);
    return Got::Added;
}

// ---- XP ----------------------------------------------------------------------
// The story scripts keep player XP in an array of their own and overwrite the character's points from it. It is found by
// its content: array size, then health, stamina and Dead Eye XP next to each other. Script values are 8 bytes apart.

static constexpr int MAX_PLACES = 8, SPAN = 18;          // size + the first 17 values
static uint64_t s_place[MAX_PLACES];
static int      s_places, s_points[3];

static float as_float(uint64_t v) { const uint32_t u = (uint32_t)v; float f; memcpy(&f, &u, 4); return f; }
static bool is_xp(const uint64_t *v, const int *points) {
    const uint32_t n = (uint32_t)v[0];
    if (n < 17 || n > 64) return false;
    for (int i = 0; i < 3; i++) {
        const float d = as_float(v[1 + i]) - (float)points[i];
        if (!(d > -0.51f && d < 1.0f)) return false;
    }
    for (int i = 4; i < SPAN; i++) if (!(std::fabs(as_float(v[i])) < 1000000.f)) return false;
    return std::fabs(as_float(v[11])) <= 100.f && std::fabs(as_float(v[13])) <= 100.f;    // drunkenness and temperature
}

static void scan() {                                     // worker thread
    static constexpr size_t N = 8192;
    static uint64_t buf[N];
    uint64_t self_lo, self_hi, at = 0x10000, bytes = 0;
    mem_self(&self_lo, &self_hi);
    s_places = 0;
    mem_cache_reset();
    mem_region_t r;
    while (mem_next_heap(at, &r)) {
        const uint64_t stop = r.addr + r.size;
        for (uint64_t a = (r.addr + 7) & ~7ull; a + SPAN * 8 <= stop;) {
            const size_t left = (size_t)(stop - a) / 8, n = left < N ? left : N;
            const bool own = a < self_hi && a + n * 8 > self_lo;
            if (!own && mem_read(a, buf, n * 8))
                for (size_t i = 0; i + SPAN <= n; i++) {
                    if (!is_xp(buf + i, s_points)) continue;
                    if (s_places == MAX_PLACES) { end(Msg::XpUnclear); return; }
                    s_place[s_places++] = a + i * 8;
                }
            a += n == left ? n * 8 : (N - SPAN + 1) * 8;
            const uint64_t before = bytes >> 20;
            bytes += n * 8;
            if (bytes >> 20 != before) {
                mem_cache_reset();
                say(Msg::Scanning, (int)(bytes >> 20));
                guard::tick(plat_now_us());
                if (!g_allowed.load() || !g_running.load()) { end(Msg::Locked); return; }
            }
        }
        at = stop;
    }
    if (!s_places) { end(Msg::XpNotFound); return; }
    s_alive = plat_now_us();
    s_phase = Phase::Commit;
}

static bool read_points(int ped, int *p) {
    int sum = 0;
    for (int i = 0; i < 3; i++) { p[i] = call(PointsGet, ped, i); if (p[i] < 0) return false; sum += p[i]; }
    return sum > 0;                                      // three zeros would match empty memory everywhere
}

static void write_xp(int ped) {
    int p[3], places = 0, gained = 0;
    uint64_t good[MAX_PLACES];
    static uint64_t v[SPAN];                             // not on the game's stack, where the next search would find the copy
    if (!read_points(ped, p)) { end(Msg::NoPlayer); return; }
    for (int i = 0; i < s_places; i++)                   // still the same place, seconds later?
        if (mem_read_live(s_place[i], v, sizeof(v)) && is_xp(v, p)) good[places++] = s_place[i];
    if (!places) { end(Msg::XpNotFound); return; }
    for (int i = 0; i < 3; i++) {
        if (!(s_x & 1 << i)) continue;
        const int top = call(PointsMax, ped, i);
        int want = p[i] + s_y;
        if (top > 0 && want > top) want = top;
        if (want <= p[i]) continue;
        call(PointsSet, ped, i, want);
        const int now = call(PointsGet, ped, i);
        if (now <= p[i]) continue;
        int written = 0;
        for (int k = 0; k < places; k++) {
            const uint64_t a = good[k] + 8 + (uint64_t)i * 8;
            uint64_t old;
            if (!mem_read_live(a, &old, 8)) continue;
            const float f = as_float(old) + (float)(now - p[i]);
            uint32_t bits;
            memcpy(&bits, &f, 4);
            written += mem_write32(a, bits);
        }
        if (!written) { call(PointsSet, ped, i, p[i]); continue; }
        gained += now - p[i];
    }
    end(gained ? Msg::XpDone : Msg::XpFull, gained);
}

// ---- Jobs --------------------------------------------------------------------

static void run() {
    if (!g_allowed.load() || !g_running.load()) { end(Msg::Locked); return; }
    if (call(InProgress) || call(SessionStarted) || call(InSession)) { end(Msg::Online); return; }
    const int ped = call(PlayerPed);
    if (!ped) { end(Msg::NoPlayer); return; }
    if (s_phase.load() == Phase::Commit) { write_xp(ped); return; }

    switch (s_job) {
    case Job::AddMoney: case Job::TakeMoney: {           // cents
        const int have = call(CashGet);
        if (have < 0) { end(Msg::Refused); return; }
        if (s_job == Job::AddMoney) {
            if (have > MAX_CASH - s_x) { end(Msg::CashFull, have); return; }
            call(CashAdd, s_x, ADD_REASON);
        } else if (have) call(CashTake, s_x < have ? s_x : have);
        const int now = call(CashGet);
        end(now == have ? Msg::Refused : Msg::MoneyDone, now);
        return;
    }
    case Job::Xp:
        if (!read_points(ped, s_points)) { end(Msg::NoPlayer); return; }
        say(Msg::Scanning);
        s_phase = Phase::Scan;
        return;
    case Job::Items: {
        if (call(InvOfPed, ped) != 1 || call(BackupInv)) { end(Msg::NoSatchel); return; }
        const int total = set_size(s_x);
        bool card = s_x <= CARD_SETS, whole = true;
        const int part = s_at % CARD_ITEMS;
        if (card && part == 12) {                        // the set belongs to the player once all twelve cards do
            for (int i = 1; i <= 12 && whole; i++) whole = call(CountItem, 1, item_key(s_x, s_at - i), 0) > 0;
            card = false;
        }
        if (whole) {
            const Got g = give(item_key(s_x, s_at), card);
            (g == Got::Added ? s_added : g == Got::Owned ? s_owned : s_failed)++;
        }
        s_at++;
        s_alive = plat_now_us();
        if (s_at >= total) end(Msg::ItemsDone, s_added, s_owned, s_failed);
        else say(Msg::Giving, s_at, total);
        return;
    }
    default: end(Msg::Ready); return;
    }
}

static void step() {
    const Phase p = s_phase.load();
    if ((p != Phase::Queued && p != Phase::Commit) || s_inside.exchange(true)) return;
    const Phase again = s_phase.load();                  // the worker may just have given up on it
    if (again == Phase::Queued || again == Phase::Commit) run();
    s_inside = false;
}

void request(Job j, int x, int y) {                      // controller thread
    if (!s_ready.load() || !g_allowed.load() || s_phase.load() != Phase::Idle || s_inside.load()) return;
    s_job = j; s_x = x; s_y = y;
    s_at = s_added = s_owned = s_failed = 0;
    s_alive = plat_now_us();
    say(Msg::Working);
    s_phase = Phase::Queued;
}

void tick(uint64_t now) {                                // worker thread
    connect(now);
    const Phase p = s_phase.load();
    if (p == Phase::Scan) scan();
    else if ((p == Phase::Queued || p == Phase::Commit) && now > s_alive.load() + 8000000 && !s_inside.exchange(true)) {
        if (s_phase.load() == p) end(Msg::Paused);       // no script ran for eight seconds
        s_inside = false;
    }
}

// Scripts keep the address they were given when they were loaded, so the hook itself has to stay callable.
void disconnect() {
    s_phase = Phase::Idle;
    if (s_original.load()) mem_swap64(s_slot, (uint64_t)wait_hook, (uint64_t)s_original.load());
}

void text(char *out, size_t size) {
    const int a = s_a, b = s_b, c = s_c;
    switch (s_msg.load()) {
    case Msg::Starting:     snprintf(out, size, "Waiting for the game to load..."); break;
    case Msg::WrongVersion: snprintf(out, size, "Other game version. Use the Finder tab instead."); break;
    case Msg::NoHook:       snprintf(out, size, "Could not connect to the game's scripts."); break;
    case Msg::Missing:      snprintf(out, size, "Game function %d not found. Send rdr_status.txt.", a); break;
    case Msg::Ready:        snprintf(out, size, "Ready. Make a separate save first."); break;
    case Msg::Locked:       snprintf(out, size, "Locked: story mode only."); break;
    case Msg::Online:       snprintf(out, size, "Not in Online. Story mode only."); break;
    case Msg::Working:      snprintf(out, size, "Working..."); break;
    case Msg::Paused:       snprintf(out, size, "Nothing happened. Load a save, leave the pause menu."); break;
    case Msg::NoPlayer:     snprintf(out, size, "No character with XP yet. Load a save first."); break;
    case Msg::Refused:      snprintf(out, size, "The game did not change your money."); break;
    case Msg::CashFull:     snprintf(out, size, "Too much. You have $%d.%02d.", a / 100, a % 100); break;
    case Msg::MoneyDone:    snprintf(out, size, "Done. You now have $%d.%02d.", a / 100, a % 100); break;
    case Msg::Scanning:     snprintf(out, size, "Looking for your XP... %d MB", a); break;
    case Msg::XpNotFound:   snprintf(out, size, "XP not found. Nothing was changed."); break;
    case Msg::XpUnclear:    snprintf(out, size, "XP not clear. Earn some XP and try again."); break;
    case Msg::XpFull:       snprintf(out, size, "No XP added. Already at the maximum?"); break;
    case Msg::XpDone:       snprintf(out, size, "Done. %d XP added.", a); break;
    case Msg::NoSatchel:    snprintf(out, size, "Satchel not available now (mission?). Try later."); break;
    case Msg::Giving:       snprintf(out, size, "Adding %d of %d...", a, b); break;
    case Msg::ItemsDone:    snprintf(out, size, "%d added, %d already yours, %d refused.", a, b, c); break;
    }
}

size_t report(char *out, size_t size) {
    char t[64];
    text(t, sizeof(t));
    const uint64_t base = plat_game_base();
    int cards = 0;
    for (int f = CardAt; f < FN_COUNT; f++) cards += s_fn[f] != 0;
    const int n = snprintf(out, size, "recover: %s\nscripts: base=0x%llx wait=0x%llx (wanted 0x%llx) other_menu=%d hooked=%d missing=%d cards=%d/5\n",
                           t, (unsigned long long)base, (unsigned long long)(s_seen ? s_seen - base : 0),
                           (unsigned long long)g_build.wait, s_other_menu, s_original.load() != nullptr, s_missing.load(), cards);
    return n < 0 ? 0 : (size_t)n < size ? (size_t)n : size - 1;
}

} // namespace rdr::recover
