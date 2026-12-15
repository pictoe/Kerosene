// Kerosene - garment colours: our own colours on chosen clothes (the game's garment presets, pedgarmentpresets_v2).
//
// The game keeps each preset's colours, numbers and texture names in small heap blocks of their own: a 16-byte header whose
// first u32 is the low half of the block's own address, then the entries as they are in the file. Kerosene\garments.ini lists
// blocks as they come from the game and as we want them (hex, the same length):
//     name=ORIGINAL>OURS        a block of its own, with that header
//     name@=ORIGINAL>OURS       bytes inside a bigger block or a small one without a header (fabrics, recipes, patch layers)
// A thread looks for them once the game is in the world (about a second) and writes ours in. Only this process's memory is
// changed, never a game file; a game start without this file has the game's own colours again. Clothes put on after that
// are drawn in our colours. When the file changes, the blocks already found are written again.
#include "kerosene.h"

#include <windows.h>
#include <atomic>
#include <cstring>

namespace garments {
namespace {
struct Block { std::string name; std::vector<uint8_t> from, to; uint8_t* at = nullptr; std::vector<uint8_t*> more; };  // more: further copies of raw bytes
std::vector<Block> g_blocks;
std::atomic<int> g_state{0};  // 0 not started, 1 looking, 2 done
std::atomic<bool> g_stop{false};
HANDLE g_thread = nullptr;
int g_left = 0;
double g_next = 0, g_started = 0;
bool g_told = false, g_again = false;
uint64_t g_stamp = 0;

std::wstring path() { return util::dataDir() + L"garments.ini"; }
uint64_t stamp() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path().c_str(), GetFileExInfoStandard, &a)) return 0;
    return (uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime) ^ a.nFileSizeLow;
}
std::vector<uint8_t> bytes(const std::string& s) {
    std::vector<uint8_t> v;
    int hi = -1;
    for (char c : s) {
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) continue;
        if (hi < 0) hi = d; else { v.push_back(uint8_t(hi << 4 | d)); hi = -1; }
    }
    return v;
}
std::vector<Block> read() {
    std::vector<Block> r;
    for (const std::string& l : util::readLines(path())) {
        const size_t e = l.find('='), g = l.find('>');
        if (l.empty() || l[0] == '#' || !e || e == std::string::npos || g == std::string::npos || g < e) continue;
        Block b{l.substr(0, e), bytes(l.substr(e + 1, g - e - 1)), bytes(l.substr(g + 1))};
        if (b.from.size() < 12 || b.from.size() != b.to.size()) { util::log("garments: %s: the two halves differ in length, left out", b.name.c_str()); continue; }
        r.push_back(std::move(b));
    }
    return r;
}
// one region, from base: 1 ran, 0 a fault (it went away under us). Plain pointers only: no C++ objects under SEH.
struct Want { const uint8_t *from, *to; size_t n; uint8_t* at; bool raw; uint8_t* more[7]; int copies; };
int scan(uint8_t* base, size_t size, Want* w, int n, int* left, bool raws) {
    __try {
        for (uint8_t *p = base, *end = base + size - 32; p < end && (raws || *left > 0); p += 8) {
            if (raws) {
                const uint64_t v = *reinterpret_cast<uint64_t*>(p);
                if (v) for (int i = 0; i < n; ++i) {
                    if (!w[i].raw || size_t(base + size - p) < w[i].n) continue;  // every copy: the game may hold two while it starts
                    if (v != *reinterpret_cast<const uint64_t*>(w[i].from) && v != *reinterpret_cast<const uint64_t*>(w[i].to)) continue;
                    if (memcmp(p, w[i].from, w[i].n) && memcmp(p, w[i].to, w[i].n)) continue;
                    memcpy(p, w[i].to, w[i].n);
                    if (!w[i].at) { w[i].at = p; --*left; }
                    else if (w[i].at != p && w[i].copies < 7) w[i].more[w[i].copies++] = p;
                }
            }
            if ((reinterpret_cast<uintptr_t>(p) & 15) || *reinterpret_cast<uint32_t*>(p) != uint32_t(reinterpret_cast<uintptr_t>(p))) continue;
            for (int i = 0; i < n; ++i) {
                if (w[i].raw || w[i].at || size_t(base + size - (p + 16)) < w[i].n) continue;
                if (memcmp(p + 16, w[i].from, w[i].n) && memcmp(p + 16, w[i].to, w[i].n)) continue;
                memcpy(p + 16, w[i].to, w[i].n);
                w[i].at = p + 16;
                --*left;
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool put(uint8_t* at, const uint8_t* to, size_t n) {
    __try { memcpy(at, to, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
DWORD WINAPI look(void*) {
    std::vector<Want> w;
    for (Block& b : g_blocks) w.push_back({b.from.data(), b.to.data(), b.from.size(), nullptr, b.name.back() == '@', {}, 0});
    int left = int(w.size());
    MEMORY_BASIC_INFORMATION m{};
    for (uint8_t* a = nullptr; left > 0 && !g_stop && VirtualQuery(a, &m, sizeof m); a = static_cast<uint8_t*>(m.BaseAddress) + m.RegionSize)
        if (m.State == MEM_COMMIT && m.Type == MEM_PRIVATE && m.Protect == PAGE_READWRITE && m.RegionSize >= 0x100000)
            for (size_t o = 0; o < m.RegionSize && (left > 0 || m.RegionSize >= 0x4000000) && !g_stop; o += 0x4000000) {  // 64 MB at a time, so a stop is quick
                const size_t n = m.RegionSize - o;
                if (!scan(static_cast<uint8_t*>(m.BaseAddress) + o, n < 0x4010000 ? n : 0x4010000, w.data(), int(w.size()), &left,
                          m.RegionSize >= 0x4000000)) break;  // raw bytes only in the game's big heap: our own copies of them lie in small ones
            }
    for (size_t i = 0; i < w.size(); ++i) g_blocks[i].at = w[i].at, g_blocks[i].more.assign(w[i].more, w[i].more + w[i].copies);
    g_left = left;
    g_state = 2;
    return 0;
}
void start(double now) {
    g_blocks = read();
    g_stamp = stamp();
    g_told = false;
    g_started = now;
    g_left = 0;
    if (g_blocks.empty()) { g_state = 2; g_told = true; return; }
    g_state = 1;
    if (g_thread) CloseHandle(g_thread);
    g_thread = CreateThread(nullptr, 0, look, nullptr, 0, nullptr);
    if (!g_thread) g_state = 2;
}
}  // namespace

bool ready() { return g_state == 2; }

void tick(double now) {
    if (g_state == 0) return start(now);
    if (g_state != 2) return;
    if (!g_told) {
        g_told = true;
        std::string no;
        size_t copies = 0;
        for (const Block& b : g_blocks) { copies += b.more.size(); if (!b.at) no += " " + b.name; }
        util::log("garments: %d of %d blocks in our colours after %.1f s, %d more copies%s%s", int(g_blocks.size()) - g_left, int(g_blocks.size()), now - g_started, int(copies), no.empty() ? "" : "; not found:", no.c_str());
    }
    if (!g_again && now - g_started > 15.0) {  // once more: a recipe can be loaded again while the game starts
        g_again = true;
        return start(now);
    }
    if (now < g_next) return;
    g_next = now + 1.0;
    const uint64_t s = stamp();
    if (s == g_stamp) return;
    g_stamp = s;
    std::vector<Block> n = read();
    int wrote = 0, unknown = 0;
    for (Block& b : n) {
        for (const Block& o : g_blocks) if (o.at && o.from == b.from) b.at = o.at, b.more = o.more;
        for (uint8_t* p : b.more) put(p, b.to.data(), b.to.size());
        if (!b.at) ++unknown; else if (put(b.at, b.to.data(), b.to.size())) ++wrote;
    }
    g_blocks = std::move(n);
    util::log("garments: the file changed: %d blocks written again, %d new", wrote, unknown);
    if (unknown) start(now);
}

void shutdown() {
    g_stop = true;
    // under the loader lock a thread can't finish, so its work is waited for, not the thread
    for (int i = 0; i < 300 && g_state == 1; ++i) Sleep(10);
    Sleep(20);
    if (g_thread) { CloseHandle(g_thread); g_thread = nullptr; }
}
}  // namespace garments
