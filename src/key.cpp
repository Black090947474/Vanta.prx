// Activation: the same HMAC code as the activation page, for one console and a limited time.
// Code = 12 digits = (last valid day, 14 bits) << 25 | first 25 bits of the HMAC.
#include "mc.h"
#include <cstdio>
#include <cstring>
#include "secret.h" // KYAS_KEY_HEX, made by the Makefile, never committed

namespace mc::key {

static constexpr const char *CODE_PATH = MC_DIR "mc_code.txt", *ID_PATH = MC_DIR "mc_id.bin";
static constexpr int64_t DAY = 86400, MIN_TIME = 1767225600; // before 2026 the clock is simply not set
static constexpr int MAX_DAYS = 8;

struct Sha {
    uint32_t h[8];
    uint8_t  buf[64];
    uint64_t n;
};
static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,
    0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,
    0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,
    0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,
    0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,
    0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static uint32_t rr(uint32_t v, int n) { return v >> n | v << (32 - n); }

static void block(Sha &s) {
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)s.buf[i * 4] << 24 | (uint32_t)s.buf[i * 4 + 1] << 16 | (uint32_t)s.buf[i * 4 + 2] << 8 | s.buf[i * 4 + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + (rr(w[i - 15], 7) ^ rr(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
               (rr(w[i - 2], 17) ^ rr(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, s.h, 32);
    for (int i = 0; i < 64; i++) {
        const uint32_t a = v[7] + (rr(v[4], 6) ^ rr(v[4], 11) ^ rr(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        const uint32_t b = (rr(v[0], 2) ^ rr(v[0], 13) ^ rr(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 28);
        v[4] += a;
        v[0] = a + b;
    }
    for (int i = 0; i < 8; i++) s.h[i] += v[i];
}
static void begin(Sha &s) {
    static const uint32_t h0[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s.h, h0, 32);
    s.n = 0;
}
static void add(Sha &s, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        s.buf[s.n++ & 63] = ((const uint8_t *)p)[i];
        if (!(s.n & 63)) block(s);
    }
}
static void finish(Sha &s, uint8_t out[32]) {
    const uint64_t bits = s.n * 8;
    const uint8_t one = 0x80, zero = 0;
    add(s, &one, 1);
    while ((s.n & 63) != 56) add(s, &zero, 1);
    for (int i = 7; i >= 0; i--) {
        const uint8_t b = (uint8_t)(bits >> (i * 8));
        add(s, &b, 1);
    }
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(s.h[i / 4] >> (24 - i % 4 * 8));
}

static uint32_t mac25(const char *text) {
    static_assert(sizeof(KYAS_KEY_HEX) == 65, "the key has 64 hex digits");
    auto hex = [](char c) { return (uint8_t)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10); };
    uint8_t pad[64], out[32];
    Sha s;
    for (int pass = 0; pass < 2; pass++) {
        memset(pad, pass ? 0x5c : 0x36, 64);
        for (int i = 0; i < 32; i++) pad[i] ^= (uint8_t)(hex(KYAS_KEY_HEX[i * 2]) << 4 | hex(KYAS_KEY_HEX[i * 2 + 1]));
        begin(s);
        add(s, pad, 64);
        if (pass) add(s, out, 32);
        else add(s, text, strlen(text));
        finish(s, out);
    }
    return ((uint32_t)out[0] << 24 | (uint32_t)out[1] << 16 | (uint32_t)out[2] << 8 | out[3]) >> 7;
}

static char s_number[9] = "00000000", s_shown[16] = "M ---- ----";
static char s_code[12];                    // written by the pad thread before s_store is set
static std::atomic<bool> s_store{false};
static std::atomic<int>  s_last_day{0};    // last day the accepted code works, 0 = none

const char *device() { return s_shown; }

static int today() {
    const int64_t t = plat_unix_time();
    return t < MIN_TIME ? 0 : (int)(t / DAY);
}

int days_left() {
    const int d = s_last_day.load() - today();
    return !s_last_day.load() || d < 0 ? 0 : d;
}

static Result check(const char *digits, int &last) {
    const int now = today();
    if (!now) return Result::NoClock;
    uint64_t v = 0;
    for (int i = 0; i < 12; i++) {
        if (digits[i] < '0' || digits[i] > '9') return Result::Wrong;
        v = v * 10 + (uint64_t)(digits[i] - '0');
    }
    const uint64_t day14 = v >> 25;
    if (day14 > 0x3fff) return Result::Wrong;
    char text[48];
    snprintf(text, sizeof(text), "kyas1|M|%s|%u", s_number, (unsigned)day14);
    if (mac25(text) != (v & 0x1ffffff)) return Result::Wrong;
    const int ahead = ((int)day14 - now) & 0x3fff;   // the day counter wraps at 14 bits
    if (ahead > MAX_DAYS) return Result::Expired;
    last = now + ahead;
    return Result::Ok;
}

Result enter(const char digits[12]) {
    int last = 0;
    const Result r = check(digits, last);
    if (r == Result::Ok) {
        memcpy(s_code, digits, 12);
        s_last_day.store(last);
        g_unlocked.store(true);
        s_store.store(true);
    }
    return r;
}

void init() {
    uint8_t id[16], hash[32];
    if (!plat_console_id(id) && plat_read_file(ID_PATH, id, 16) != 16) {
        // No console ID: make one up once and keep it.
        const uint64_t seed[2] = {plat_now_us() ^ (uint64_t)__builtin_ia32_rdtsc(), (uint64_t)plat_unix_time()};
        memcpy(id, seed, 16);
        plat_write_file(ID_PATH, id, 16, 0);
    }
    Sha s;
    begin(s);
    add(s, "kyas-mc", 7);
    add(s, id, 16);
    finish(s, hash);
    uint64_t n = 0;
    for (int i = 0; i < 8; i++) n = n << 8 | hash[i];
    snprintf(s_number, sizeof(s_number), "%08u", (unsigned)(n % 100000000));
    snprintf(s_shown, sizeof(s_shown), "M %.4s %.4s", s_number, s_number + 4);

    char saved[12];
    int last = 0;
    if (plat_read_file(CODE_PATH, saved, 12) == 12 && check(saved, last) == Result::Ok) {
        s_last_day.store(last);
        g_unlocked.store(true);
    }
}

void tick(uint64_t now) {
    static uint64_t next;
    if (s_store.exchange(false)) plat_write_file(CODE_PATH, s_code, 12, 0);
    if (now < next) return;
    next = now + 30000000;
    if (g_unlocked.load() && s_last_day.load() < today()) {
        g_unlocked.store(false);
        plat_notify("Kyas MC: your code has run out\nGet a new one, it is free");
    }
}

} // namespace mc::key
