// Story missions: skip to the next checkpoint, retry it, restart or quit the mission.
//
// The game has all four itself: the rows on the right of the pause menu during a mission (Skip Checkpoint is there too, but hidden
// unless the game decides to offer it). Choosing a row puts one message on the PAUSE_MENU channel of the game's UI event queue and
// the mission's script acts on it. This puts the same message there, without the menu.
// How it was found (2026-12-14): layout data.rpf/7586dd004de05e68.rpf/5e9d2ab23d800c3a.zmt, queue from EVENTS_UI_PEEK_MESSAGE.
#include "kerosene.h"

#include <cstring>

#ifdef _WIN32
#include <windows.h>

namespace mission {
namespace {
constexpr uint32_t kImageSize = 0xB06D000;
constexpr uint64_t kQueueRva = 0x9E249A8;     // pointer to the queue: lock at +8, channels {u32 groups +0x28, ptr +0x30}
constexpr uint64_t kLockRva = 0x4B40, kUnlockRva = 0x4D9DAB0;
constexpr uint32_t kPauseMenu = 0x01C46AD2;   // joaat("PAUSE_MENU")
constexpr uint32_t kSelected = 0xB841988C;    // the kind of message a chosen row sends
constexpr uint32_t kGroup = 0x210;            // 16 control bytes + 16 slots of 32 bytes
struct Sig { uint32_t rva; uint8_t n; uint8_t b[16]; };
constexpr Sig kSigs[] = {
    {0x44D1120, 8, {0x48, 0x8B, 0x05, 0x81, 0x38, 0x95, 0x05, 0xC3}},                          // mov rax,[queue]; ret
    {0x44CC5C0, 10, {0x56, 0x57, 0x48, 0x83, 0xEC, 0x28, 0x83, 0x79, 0x10, 0x00}},             // EVENTS_UI_IS_PENDING
};
using LockFn = void (*)(uint64_t);
struct Slot { uint32_t key, pad, cap, count, head, pad2; uint64_t data; };
static_assert(sizeof(Slot) == 32);
struct Message { uint32_t kind; int32_t value; uint32_t what; uint32_t rest[3]; };
static_assert(sizeof(Message) == 24);

uint64_t g_base = 0;
int g_state = 0;  // 0 unchecked, 1 works, -1 no
bool g_faulted = false;
std::string g_why;

bool peek(uint64_t p, void* out, size_t n) {
    if (!util::memReadable(p, n)) return false;
    memcpy(out, reinterpret_cast<const void*>(p), n);
    return true;
}

bool check() {
    if (g_state) return g_state > 0;
    g_state = -1;
    g_base = reinterpret_cast<uint64_t>(getGameBase());
    uint32_t pe = 0, stamp = 0, size = 0;
    if (!g_base || !peek(g_base + 0x3C, &pe, 4) || pe < 0x40 || pe > 0x1000 || !peek(g_base + pe + 8, &stamp, 4) ||
        !peek(g_base + pe + 0x18 + 0x38, &size, 4)) { g_why = "the game image can't be read"; return false; }
    if (stamp != KEROSENE_GAME_BUILD || size != kImageSize) { g_why = util::fmt("needs game build 1.0.2.1 (this one is %08X)", stamp); return false; }
    for (const Sig& s : kSigs) {
        uint8_t now[16] = {};
        if (!peek(g_base + s.rva, now, s.n) || memcmp(now, s.b, s.n) != 0) {
            g_why = util::fmt("the game's code at %08X isn't the expected one", s.rva);
            util::log("mission: locked: the bytes at RVA %08X don't match", s.rva);
            return false;
        }
    }
    g_state = 1;
    return true;
}

// No C++ objects below (SEH rules). Find the channel's slot; the caller holds the lock.
Slot* slotOf(uint64_t queue, uint32_t channel) {
    const uint32_t groups = *reinterpret_cast<const uint32_t*>(queue + 0x28);
    const uint64_t at = *reinterpret_cast<const uint64_t*>(queue + 0x30);
    if (!at || groups > 4096) return nullptr;
    for (uint32_t g = 0; g < groups; ++g) {
        const uint8_t* ctrl = reinterpret_cast<const uint8_t*>(at + uint64_t(g) * kGroup);
        for (int i = 0; i < 16; ++i) {
            if (ctrl[i] & 0x80) continue;
            Slot* s = reinterpret_cast<Slot*>(at + uint64_t(g) * kGroup + 16 + i * 32);
            if (s->key == channel) return s;
        }
    }
    return nullptr;
}
// 1 posted, 0 nobody listens or no room, -1 faulted. what 0: only ask how many messages wait (*waiting; -1 no channel).
int guarded(uint32_t what, int* waiting) {
    __try {
        const uint64_t queue = *reinterpret_cast<const uint64_t*>(g_base + kQueueRva);
        *waiting = -1;
        if (!queue) return 0;
        reinterpret_cast<LockFn>(g_base + kLockRva)(queue + 8);
        int r = 0;
        __try {
            if (Slot* s = slotOf(queue, kPauseMenu)) {
                *waiting = int(s->count);
                if (what && s->data && s->cap && s->cap < 4096 && s->count < s->cap) {
                    Message* m = reinterpret_cast<Message*>(s->data) + (s->head + s->count) % s->cap;
                    *m = Message{kSelected, 0, what, {0, 0, 0}};
                    ++s->count;
                    r = 1;
                }
            }
        } __finally {
            reinterpret_cast<LockFn>(g_base + kUnlockRva)(queue + 8);
        }
        return r;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

struct Wait { double until = 0; std::string done; } g_wait;

void send(uint32_t what, const char* doing, const char* done) {
    if (g_faulted || !check()) return util::notify("Not available: %s", g_faulted ? "turned off after a fault" : g_why.c_str());
    if (g_wait.until > 0) return util::notify("Wait a moment: the last one is still going through");
    int waiting = 0;
    const int r = guarded(what, &waiting);
    util::log("mission: %s: %s (%d waiting)", doing, r == 1 ? "sent" : r == 0 ? "not sent" : "faulted", waiting);
    if (r < 0) { g_faulted = true; return util::notify("The game's message queue couldn't be used: turned off"); }
    if (r == 0) return util::notify(waiting < 0 ? "No story mission is listening right now" : "The game is busy with another menu choice: try again");
    g_wait = {util::now() + 2.0, done};
}

// Restart and Quit lose progress: a second press within 3 s.
bool twice(int which, const char* name) {
    static int s_which = -1;
    static double s_until = 0;
    const double t = util::now();
    if (which == s_which && t < s_until) { s_which = -1; return true; }
    s_which = which;
    s_until = t + 3.0;
    util::notify("Press %s again within 3 s to confirm", name);
    return false;
}
}  // namespace

bool supported(std::string* why) {
    const bool ok = !g_faulted && check();
    if (why) *why = g_faulted ? std::string("turned off after a fault") : g_why;
    return ok;
}
void skip() { send(0xB0D1F534u, "skip checkpoint", "Asked the mission to skip ahead (nothing happens outside a story mission)"); }                // SkipStageForInstancedMission
void retry() { send(0x1BA4EF77u, "retry checkpoint", "Asked the mission for its last checkpoint (nothing happens outside a story mission)"); }                  // RestartStageForInstancedMission
void restart() { if (twice(0, "Restart Mission")) send(0x686063B4u, "restart mission", "Asked the mission to restart (nothing happens outside a story mission)"); }   // RestartInstancedMission
void quit() { if (twice(1, "Quit Mission")) send(0xC9738CD6u, "quit mission", "Asked the mission to quit (nothing happens outside a story mission)"); }              // QuitInstancedMission

void tick(double now) {
    if (g_wait.until <= 0) return;
    int waiting = 0;
    if (guarded(0, &waiting) < 0) { g_faulted = true; g_wait.until = 0; return; }
    if (waiting == 0) { util::notify("%s", g_wait.done.c_str()); g_wait.until = 0; return; }
    if (now > g_wait.until) { util::log("mission: the message wasn't taken"); g_wait.until = 0; util::notify("The mission didn't react: are you in a story mission?"); }
}
}  // namespace mission
#endif
