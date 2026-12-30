// Kyas RDR - Red Dead Redemption 2 story mode menu. Shared types and module APIs.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "platform.h"

#define RDR_VERSION "1.2.0"
#define RDR_DIR     "/data/KyasHub/"
#define RDR_DUMP    RDR_DIR "rdr2/"

namespace rdr {

struct Config {
    bool rapid, gallop, walk, anti_afk;
    int  rapid_rate, gallop_rate;
    bool crosshair, fps, list;
    int  cross_size, accent;
};

// Finds values the player can see, without any address known in advance. All work runs on the worker thread.
namespace finder {
enum class What : int { Money, Ammo, Xp, Items, Number, Decimal, Count };     // Money is counted in cents
enum class Cmd : int { None, Search, Up, Down, Same, Set, Freeze, Reset };
enum class State : int { Empty, Busy, Ready, TooMany, NotFound, Set, Failed };

static constexpr int MAX_HITS = 200000, MAX_PLACES = 16, SLOTS = 6;
struct SlotView { bool used, frozen; What what; int value, places; };

void     request(Cmd c, What what, int value);   // any thread; ignored while busy or locked
void     tick(uint64_t now);                     // worker thread
State    state();
int      hits();
int      scanned_mb();
bool     active();                               // something is frozen
SlotView slot(int i);
void     set_frozen(int i, bool on);
void     remove(int i);
void     drop_all();                             // worker thread: forget every address
}

// Money, XP and collectables through the game's own script functions.
namespace recover {
struct Build { uint64_t table, wait; struct { uint64_t hash, rva; } pairs[2]; };
extern Build g_build;
enum class Job : int { AddMoney, TakeMoney, Xp, Items };   // x: cents | cents | bits health, stamina, Dead Eye | set; y: XP
enum class Msg : int { Starting, WrongVersion, NoHook, Missing, Ready, Locked, Online, Working, Paused, NoPlayer, Refused, CashFull,
                       MoneyDone, Scanning, XpNotFound, XpUnclear, XpFull, XpDone, NoSatchel, Giving, ItemsDone };
static constexpr int SETS = 15, MAX_CASH = 99999999;
void   request(Job j, int x, int y);                     // controller thread; ignored while busy or locked
void   tick(uint64_t now);                               // worker thread
void   disconnect();
bool   ready();
Msg    msg();
const char *set_name(int i);
void   text(char *out, size_t size);
size_t report(char *out, size_t size);
}

// Writes the running game's program to /data in parts, to look up addresses for more features.
namespace dump {
enum class State : int { Idle, Running, Done, Failed };
void  request();
void  tick();                                    // worker thread
State state();
int   done_mb();
int   total_mb();
int   parts();
}

// Story mode only: true while the console is signed out of PSN, which Red Dead Online cannot run without.
namespace guard { void tick(uint64_t now); const char *text(); int raw(); }

namespace menu {
void input(uint32_t pressed, uint32_t held, uint64_t now);
void row_text(char *out, size_t size);
extern std::atomic<int> revision;
void draw(const canvas_t *c);
void draw_screen(const canvas_t *c);             // crosshair, frame rate, active list
}
namespace config { void defaults(); void load(); bool save(); void sanitize(Config &c); }

extern Config            g_config;
extern std::atomic<bool> g_running, g_menu_open, g_allowed;

} // namespace rdr
