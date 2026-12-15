// Kerosene - Homes: buy a house, trailer, mansion or houseboat, go inside, sleep, keep cash in its safe, fix it up and furnish it.
//
// Where the homes come from (character-creator\homes\make_data.py -> Kerosene\homes.txt): every interior the game places in the
// world has a map file with its position and turn; the shared layouts list each room's box. Only homes with a finished inside that no
// story mission, side activity or random event uses are listed (GAME-INTERNALS.md 5.2, homes-and-missions.tsv): 128 of them.
// Going in is a teleport to the middle of the biggest room (the game's own doors stay as they are). The game's save knows nothing of
// this: what you own is in Kerosene\homes.ini, the furniture in Kerosene\homes-furniture.txt.
//
// Optional on top (the user asked for it, 2026-12-14): a home bought as a fixer-upper needs repairs, done room by room with the game's
// own work animations (hammering, drilling, mopping, sweeping, cleaning windows); furniture from the game's own furniture models, moved
// by picking it up and carrying it. Your partner (the other lead) can come home and help.
#include "kerosene.h"
#include <cmath>
#include <algorithm>

namespace homes {
namespace {
struct Room { float x, y, w, d; };
struct Home {
    std::string id, kind, label, district, region, design;
    Vector3 origin{};
    float turn = 0, lx = 0, ly = 0, lz = 0, area = 0;
    int rooms = 0;
    int64_t price = 0;
    std::vector<Room> roomList;
    int blip = 0;
};
struct Piece { std::string home, model, label; uint64_t key = 0; Vector3 at{}; float heading = 0; Entity e; bool trying = false; double next = 0; int price = 0; };
struct Furn { std::string cat, model, label; int price; };

std::vector<Home> g_homes;
std::vector<Furn> g_furn;
std::vector<std::string> g_furnCats;
std::vector<Piece> g_pieces;
util::Ini g_ini;
bool g_loaded = false, g_showForSale = false, g_fixers = true;
int g_main = -1, g_home = -1, g_mine = -1, g_sale = -1, g_district = -1, g_repairs = -1, g_furniture = -1, g_shop = -1, g_shopCat = -1, g_safe = -1;
int g_cur = -1;             // the home the home page shows
std::string g_curDistrict;  // the district page's district
int g_curCat = 0;           // the furniture shop's category
int g_selPiece = -1;
int g_carrying = -1;        // a piece being carried
float g_ahead = 2.0f;
int g_safeAmount = 2;
const std::vector<std::string> kSafeAmounts = {"$100", "$500", "$1,000", "$5,000", "$10,000", "All"};
const int64_t kSafeValues[] = {100, 500, 1000, 5000, 10000, -1};
double g_next = 0, g_forSaleShownAt = 0;
int g_partnerJob = 0;
bool g_partnerHome = false;  // the partner was brought home: kept visible until you leave

std::wstring homesTxt() { return util::dataDir() + L"homes.txt"; }
std::wstring iniPath() { return util::dataDir() + L"homes.ini"; }
std::wstring furnPath() { return util::dataDir() + L"homes-furniture.txt"; }

std::string money(int64_t v) {
    std::string s = std::to_string(v < 0 ? -v : v), o;
    for (size_t i = 0; i < s.size(); ++i) { if (i && (s.size() - i) % 3 == 0) o += ','; o += s[i]; }
    return (v < 0 ? "-$" : "$") + o;
}
bool owned(const Home& h) { return g_ini.geti("own." + h.id, 0) == 1; }
bool fixer(const Home& h) { return g_ini.geti("fixer." + h.id, 0) == 1; }
int condition(const Home& h) { return fixer(h) ? g_ini.geti("cond." + h.id, 35) : 100; }
void saveIni() { g_ini.save(iniPath(), "Kerosene: your homes (Homes page). own.<id>=1, door.<id>=x,y,z,heading, fixer/cond/done: repairs, safe.<id>: cash in its safe"); }

// ---- geometry: a point of the home's layout (metres, the layout's own axes) in the world ----
int turnSign(const Home& h) { return g_ini.geti("sign." + h.id, 0); }
Vector3 world(const Home& h, float x, float y, float z, int sign) {
    const float a = h.turn * float(sign ? sign : 1), c = std::cos(a), s = std::sin(a);
    return game::vec(h.origin.x + x * c - y * s, h.origin.y + x * s + y * c, h.origin.z + z);
}
Vector3 inside(const Home& h, int sign) { return world(h, h.lx, h.ly, h.lz + 0.05f, sign); }
float layoutHeading(const Home& h, float localHeading, int sign) { return localHeading + h.turn * float(sign ? sign : 1); }
// Which way the layout turns isn't certain from the file (a quaternion may be stored inverted): the game says whether a point is in an
// interior, so both are tried once and the answer is kept.
int resolveSign(Home& h) {
    int s = turnSign(h);
    if (s) return s;
    for (int t : {1, -1}) {
        const Vector3 p = inside(h, t);
        const int in = INTERIOR::GET_INTERIOR_AT_COORDS(game::vec(p.x, p.y, p.z + 1.0f));
        util::log("homes: %s sign %d -> interior %d at %.1f %.1f %.1f", h.id.c_str(), t, in, p.x, p.y, p.z);
        if (in != 0) { s = t; break; }
    }
    if (!s) return 1;  // unknown yet (not streamed): don't remember
    g_ini.seti("sign." + h.id, s), saveIni();
    return s;
}
Vector3 centre(const Home& h) { return world(h, h.lx, h.ly, h.lz, turnSign(h)); }
bool insideHome(const Home& h, const Vector3& p) {
    const int s = turnSign(h) ? turnSign(h) : 1;
    const float a = -h.turn * float(s), c = std::cos(a), sn = std::sin(a);
    const float dx = p.x - h.origin.x, dy = p.y - h.origin.y;
    const float x = dx * c - dy * sn, y = dx * sn + dy * c;
    if (p.z < h.origin.z - 1.5f || p.z > h.origin.z + 7.0f) return false;
    for (const Room& r : h.roomList)
        if (std::fabs(x - r.x) <= r.w / 2 + 0.3f && std::fabs(y - r.y) <= r.d / 2 + 0.3f) return true;
    return false;
}
// Outside: in front of the layout's lowest edge, 4 m out (the ground found there). A front door set by you wins.
bool doorOf(const Home& h, Vector3* at, float* heading) {
    const std::string d = g_ini.get("door." + h.id);
    if (!d.empty()) {
        float x, y, z, hd;
        if (sscanf(d.c_str(), "%f,%f,%f,%f", &x, &y, &z, &hd) == 4) { *at = game::vec(x, y, z); *heading = hd; return true; }
    }
    float miny = 0;
    for (const Room& r : h.roomList) miny = std::min(miny, r.y - r.d / 2);
    *at = world(h, h.lx, miny - 4.0f, 1.0f, turnSign(h));
    *heading = layoutHeading(h, 3.14159f, turnSign(h));
    return false;
}

// ---- probes: what's solid around a point (the house must be streamed in: you're inside or next to it) ----
bool rayHit(Vector3 a, Vector3 b, Vector3* at) {
    const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(a, b, 1, game::me(), 7);
    alignas(16) uint64_t hit[2] = {}, normal[2] = {}, ent[2] = {};
    alignas(16) float end[4] = {};
    if (vh::invoke<uint32_t>(0xAEF704E212175383ull, h, hit, end, normal, ent, FALSE) != 2 || !(hit[0] & 0xFF) || !std::isfinite(end[2])) return false;
    if (at) *at = game::vec(end[0], end[1], end[2]);
    return true;
}
// The floor under (x, y), looked for from `from` down 3 m.
bool floorAt(float x, float y, float from, float* z) {
    Vector3 hit;
    if (!rayHit(game::vec(x, y, from), game::vec(x, y, from - 3.f), &hit)) return false;
    *z = hit.z;
    return true;
}
// How many of the home's rooms have a floor at the expected height, with the layout turned one way or the other.
int roomsWithFloor(const Home& h, int sign, float floorZ) {
    int n = 0;
    for (const Room& r : h.roomList) {
        const Vector3 c = world(h, r.x, r.y, 0.f, sign);
        float z;
        if (floorAt(c.x, c.y, floorZ + 1.4f, &z) && std::fabs(z - floorZ) < 0.5f) ++n;
    }
    return n;
}

int nearestHome(const Vector3& p, bool ownedOnly, float* dist) {
    int best = -1;
    float bd = 1e9f;
    for (int i = 0; i < int(g_homes.size()); ++i) {
        if (ownedOnly && !owned(g_homes[i])) continue;
        const float d = game::dist(p, centre(g_homes[i]));
        if (d < bd) bd = d, best = i;
    }
    if (dist) *dist = bd;
    return best;
}
int homeYouAreIn() {
    const Vector3 me = game::coords(game::me());
    for (int i = 0; i < int(g_homes.size()); ++i)
        if (game::dist(me, g_homes[i].origin) < 40.f && insideHome(g_homes[i], me)) return i;
    return -1;
}

// ---- loading ----
void load() {
    g_loaded = true;
    g_homes.clear();
    for (const std::string& raw : util::readLines(homesTxt())) {
        const std::string l = util::trim(raw);
        if (l.empty() || l[0] == '#') continue;
        const std::vector<std::string> f = util::split(l, '|');
        if (f.size() < 16) continue;
        Home h;
        h.id = f[0], h.kind = f[1], h.label = f[2], h.district = f[3], h.region = f[4];
        h.origin = game::vec(strtof(f[5].c_str(), nullptr), strtof(f[6].c_str(), nullptr), strtof(f[7].c_str(), nullptr));
        h.turn = strtof(f[8].c_str(), nullptr), h.lx = strtof(f[9].c_str(), nullptr), h.ly = strtof(f[10].c_str(), nullptr), h.lz = strtof(f[11].c_str(), nullptr);
        h.rooms = atoi(f[12].c_str()), h.area = strtof(f[13].c_str(), nullptr), h.price = _atoi64(f[14].c_str()), h.design = f[15];
        if (f.size() > 16)
            for (const std::string& r : util::split(f[16], ';')) {
                Room rm{};
                if (sscanf(r.c_str(), "%f,%f,%f,%f", &rm.x, &rm.y, &rm.w, &rm.d) == 4) h.roomList.push_back(rm);
            }
        g_homes.push_back(h);
    }
    g_furn.clear(), g_furnCats.clear();
    for (const std::string& raw : util::readLines(util::dataDir() + L"furniture.txt")) {
        const std::string l = util::trim(raw);
        if (l.empty() || l[0] == '#') continue;
        const std::vector<std::string> f = util::split(l, '|');
        if (f.size() < 4) continue;
        g_furn.push_back({f[0], f[1], f[2], atoi(f[3].c_str())});
        if (std::find(g_furnCats.begin(), g_furnCats.end(), f[0]) == g_furnCats.end()) g_furnCats.push_back(f[0]);
    }
    g_ini.load(iniPath());
    g_showForSale = g_ini.geti("show_for_sale", 0) == 1;
    g_fixers = g_ini.geti("fixer_uppers", 1) == 1;
    g_pieces.clear();
    for (const std::string& raw : util::readLines(furnPath())) {
        const std::string l = util::trim(raw);
        const std::vector<std::string> f = util::split(l, '|');
        if (l.empty() || l[0] == '#' || f.size() < 7) continue;
        Piece p;
        p.home = f[0], p.model = f[1], p.label = f[2], p.key = util::modelKey(f[1]);
        p.at = game::vec(strtof(f[3].c_str(), nullptr), strtof(f[4].c_str(), nullptr), strtof(f[5].c_str(), nullptr));
        p.heading = strtof(f[6].c_str(), nullptr), p.price = f.size() > 7 ? atoi(f[7].c_str()) : 0;
        g_pieces.push_back(p);
    }
    util::log("homes: %zu homes, %zu furniture models, %zu pieces placed", g_homes.size(), g_furn.size(), g_pieces.size());
}
void saveFurniture() {
    std::string out = "# Kerosene: furniture in your homes. home|model|label|x|y|z|heading|price paid\n";
    for (const Piece& p : g_pieces) out += util::fmt("%s|%s|%s|%.3f|%.3f|%.3f|%.3f|%d\n", p.home.c_str(), p.model.c_str(), p.label.c_str(), p.at.x, p.at.y, p.at.z, p.heading, p.price);
    util::writeFile(furnPath(), out);
}

// ---- money: pocket cash first, BuckMe for what it can't cover (the wallet holds at most $20,000) ----
bool pay(int64_t price, std::string* how) {
    int64_t cash = 0, bal[4] = {};
    if (wallet::read(&cash) != wallet::Result::Ok) cash = 0;
    if (cash - price >= 1 && wallet::set(cash - price) == wallet::Result::Ok) { *how = "paid in cash"; return true; }
    if (wallet::balances(bal) != wallet::Result::Ok) { *how = "your money can't be read now"; return false; }
    const int64_t bank = bal[1];
    if (bank - price < 1) { *how = util::fmt("not enough money: %s cash, %s in BuckMe", money(cash).c_str(), money(bank).c_str()); return false; }
    const wallet::Result r = wallet::set(bank - price, nullptr, nullptr, wallet::Bucket::Bank);
    if (r != wallet::Result::Ok) { *how = std::string("BuckMe couldn't be charged: ") + wallet::text(r); return false; }
    *how = "charged to BuckMe";
    return true;
}
// Into BuckMe. Worker fiber. Since 0.12.0 as the game's own deposit (wallet::creditBank): writing the bank number by hand
// can make the game refuse bank transactions until a reload. The old write only where the deposit can't run.
void refund(int64_t amount) {
    if (amount <= 0) return;
    if (wallet::bankCreditSupported()) {
        const wallet::Result r = wallet::creditBank(amount);
        if (r != wallet::Result::Ok) util::log("homes: BuckMe deposit of %lld: %s", (long long)amount, wallet::text(r));
        return;
    }
    int64_t bal[4] = {};
    if (wallet::balances(bal) == wallet::Result::Ok) wallet::set(std::min(wallet::kBuckMeCap, bal[1] + amount), nullptr, nullptr, wallet::Bucket::Bank);
}

// ---- blips ----
void updateBlips() {
    if (!engine::blips::available()) return;
    for (Home& h : g_homes) {
        const bool want = owned(h) || g_showForSale;
        if (!want) { if (h.blip) engine::blips::remove(h.blip); continue; }
        const bool mine = owned(h);
        if (h.blip && !engine::blips::exists(h.blip)) h.blip = 0;
        if (!h.blip) {
            h.blip = engine::blips::addAt(toVec3(centre(h)), util::joaat(mine ? "blip_style_safehouse" : "blip_style_store"));
            engine::blips::setIcon(h.blip, util::joaat(mine ? "blip_safehouse" : "blip_app_property"));
            if (!mine) engine::blips::setScale(h.blip, 0.7f);
        }
    }
}
void dropBlip(Home& h) { if (h.blip) engine::blips::remove(h.blip); }

// ---- going in and out ----
void enter(int i, bool rememberOutside) {
    if (i < 0) return;
    if (PLAYER::GET_PLAYER_WANTED_LEVEL(game::me()) > 0) return util::notify("Lose the police first");
    Home& h = g_homes[size_t(i)];
    if (rememberOutside && g_ini.get("door." + h.id).empty()) {
        const Vector3 me = game::coords(game::me());
        if (game::dist(me, h.origin) < 60.f && !insideHome(h, me))
            g_ini.set("door." + h.id, util::fmt("%.2f,%.2f,%.2f,%.3f", me.x, me.y, me.z, game::heading(game::me()) + 3.14159f)), saveIni();
    }
    const int s = turnSign(h) ? turnSign(h) : 1;
    teleport::Request r;
    r.to = inside(h, s);
    r.mode = teleport::Mode::Exact;
    r.label = h.label;
    r.heading = true, r.headingRad = layoutHeading(h, 0.f, s);
    teleport::go(r);
    if (!turnSign(h)) {  // which way the layout turns: once inside, count the rooms with a floor each way
        const int hi = i;
        jobs::post("home layout", [hi] {
            for (int k = 0; k < 60 && teleport::busy(); ++k) WAIT(100);
            WAIT(1500);
            Home& hh = g_homes[size_t(hi)];
            const float floorZ = game::coords(game::me()).z - 1.0f;
            const int a = roomsWithFloor(hh, 1, floorZ), b = roomsWithFloor(hh, -1, floorZ);
            util::log("homes: %s layout: %d of %zu rooms have a floor turned +, %d turned -", hh.id.c_str(), a, hh.roomList.size(), b);
            if (a == b) return;
            g_ini.seti("sign." + hh.id, a > b ? 1 : -1), saveIni();
            if (b > a) util::log("homes: %s turns the other way", hh.id.c_str());
        });
    }
}
void leave(int i) {
    if (i < 0) return;
    g_partnerHome = false;
    Vector3 at;
    float hd;
    const bool set = doorOf(g_homes[size_t(i)], &at, &hd);
    teleport::Request r;
    r.to = at;
    r.mode = set ? teleport::Mode::Exact : teleport::Mode::Ground;
    r.label = "outside";
    r.heading = true, r.headingRad = hd;
    r.remember = false;
    teleport::go(r);
}

// ---- partner: the other lead, home with you ----
uint32_t partnerHash() {
    const Ped lucia = PERSCHAR::_GET_PERSCHAR_PED_INDEX(PERSCHAR::VI_GET_PERSISTENT_CHARACTER(0xD058819Fu));
    return game::exists(lucia) && lucia == game::basePed() ? 0x072B3FF4u : 0xD058819Fu;
}
Ped partnerPed(bool spawn) {
    const uint32_t other = partnerHash();
    Entity pc = PERSCHAR::VI_GET_PERSISTENT_CHARACTER(other);
    Ped p = PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc);
    if (spawn) {
        p = PERSCHAR::_FORCE_SPAWN_PERSCHAR(pc);
        for (int k = 0; k < 40 && !game::exists(p); ++k) { WAIT(50); p = PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc); }
        if (!game::exists(p)) { util::log("homes: partner didn't spawn"); return Ped{}; }
        const Ped me = game::me();
        if (p == me) return Ped{};
        const Vector3 at = game::offset(me, 0.9f, 1.4f, 0.f);
        ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p, at, FALSE, FALSE, FALSE, -1.0f);
        ENTITY::SET_ENTITY_HEADING(p, game::heading(me) + 3.14159f);
        ENTITY::SET_ENTITY_VISIBLE(p, TRUE);
        WAIT(100);
        // The game keeps the lead you aren't playing out of the world (parked at 4000, 4000, 2500; SET_ENTITY_VISIBLE does
        // nothing). Played for a moment (CHANGE_PLAYER_PED there and back) it reports visible but still isn't drawn
        // (lab 2026-12-15 00:10), so that isn't done: the partner comes only when the game has them in the world.
        g_partnerHome = ENTITY::IS_ENTITY_VISIBLE(p) != FALSE;
        if (!g_partnerHome) { util::log("homes: partner is kept out of the world by the game"); return Ped{}; }
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
        TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY(p, me, game::vec(-1.0f, -0.6f, 0.f), 1.0f, -1, 0.75f, TRUE, FALSE, FALSE, FALSE, FALSE);
    }
    return p;
}
std::string partnerName() {
    const Ped lucia = PERSCHAR::_GET_PERSCHAR_PED_INDEX(PERSCHAR::VI_GET_PERSISTENT_CHARACTER(0xD058819Fu));
    return game::exists(lucia) && lucia == game::basePed() ? "Jason" : "Lucia";
}
bool partnerNear() {
    const Ped p = partnerPed(false);
    return g_partnerHome && game::exists(p) && p != game::me() && ENTITY::IS_ENTITY_VISIBLE(p) && game::dist(game::coords(p), game::coords(game::me())) < 25.f;
}

// ---- repairs (optional: homes bought as fixer-uppers) ----
struct Chore { const char* name; uint32_t scenarios[3]; int wall; };  // wall: 1 face a wall, 0 middle of the room. Tried in order.
// The game's own work animations (Animations > Work & Chores); most are made for men, so each job has fallbacks the game plays on women.
const Chore kChores[] = {
    {"Patch the wall", {0x9315BEADu, 0x4EDF0519u, 0xA1784D18u}, 1},          // Hammer Wall, Drill Wall, Inspect
    {"Put up shelves", {0x4EDF0519u, 0x9315BEADu, 0xA1784D18u}, 1},          // Drill Wall, Hammer Wall, Inspect
    {"Mop the floor", {0x2BAB131Eu, 0x6013A401u, 0x6FCA9678u}, 0},           // Mop Floor Bucket #1 / #4, Grabber Arm Pickup Trash (women)
    {"Sweep up", {0x359B2A4Bu, 0x5D59F505u, 0x6FCA9678u}, 0},                // Straw Broom, Dustpan, Grabber
    {"Clean the windows", {0x435A0DA1u, 0xBAE80858u, 0x0CD3EC7Bu}, 1},       // Clean Window, Clean Bar (women too), Table Spray
    {"Wipe down the counters", {0xC1B4D5A9u, 0x0CD3EC7Bu, 0xBAE80858u}, 1},  // Clean Table, Table Spray, Clean Bar
};
const int kChoreCount = int(sizeof(kChores) / sizeof(kChores[0]));
struct Task { int room; int chore; };
std::vector<Task> tasksOf(const Home& h) {
    std::vector<Task> t;
    for (int r = 0; r < int(h.roomList.size()); ++r) {
        const float a = h.roomList[r].w * h.roomList[r].d;
        const int n = a > 30.f ? 3 : a > 12.f ? 2 : 1;
        for (int k = 0; k < n; ++k) t.push_back({r, (r * 2 + k * 3) % kChoreCount});
    }
    return t;
}
bool taskDone(const Home& h, int i) { return g_ini.get("done." + h.id).find(util::fmt("|%d|", i)) != std::string::npos; }
void markDone(Home& h, int i) {
    std::string d = g_ini.get("done." + h.id);
    if (d.empty()) d = "|";
    if (d.find(util::fmt("|%d|", i)) == std::string::npos) d += util::fmt("%d|", i);
    g_ini.set("done." + h.id, d);
    const std::vector<Task> all = tasksOf(h);
    int n = 0;
    for (int k = 0; k < int(all.size()); ++k) n += taskDone(h, k);
    const int cond = 35 + (65 * n) / std::max(1, int(all.size()));
    g_ini.seti("cond." + h.id, cond);
    if (n >= int(all.size())) g_ini.seti("fixer." + h.id, 0), util::notify("%s is all fixed up", h.label.c_str());
    saveIni();
}
// Where to stand for a task: a room's middle, or 0.6 m off one of its walls (which wall follows the task's number), facing it.
void spotOf(const Home& h, const Task& t, int idx, Vector3* at, float* heading) {
    const Room& r = h.roomList[size_t(t.room)];
    float x = r.x, y = r.y, lh = 0.f;
    if (kChores[t.chore].wall) {
        switch (idx % 4) {
            case 0: y = r.y + r.d / 2 - 0.6f, lh = 0.f; break;              // the layout's +Y wall
            case 1: x = r.x + r.w / 2 - 0.6f, lh = -1.5708f; break;         // +X
            case 2: y = r.y - r.d / 2 + 0.6f, lh = 3.14159f; break;         // -Y
            default: x = r.x - r.w / 2 + 0.6f, lh = 1.5708f; break;         // -X
        }
    } else {
        x += 0.4f * float((idx % 3) - 1), lh = float(idx) * 1.1f;
    }
    const int s = turnSign(h) ? turnSign(h) : 1;
    *at = world(h, x, y, h.lz + 0.05f, s);
    *heading = layoutHeading(h, lh, s);
}
// Checks a spot against the house as it really is: a floor under it, and for wall jobs a wall in front of it (0.55 m away).
// When the layout's box and the walls disagree, the wall is found from the room's middle by looking along the job's direction.
void fitSpot(const Home& h, const Task& t, Vector3* at, float* heading) {
    const float standZ = at->z, floorZ = standZ - 1.0f;
    const Room& r = h.roomList[size_t(t.room)];
    const int s = turnSign(h) ? turnSign(h) : 1;
    Vector3 c = world(h, r.x, r.y, 0.f, s);
    float z;
    if (!floorAt(c.x, c.y, floorZ + 1.4f, &z) || std::fabs(z - floorZ) > 0.5f) {  // this room isn't where the layout says: the living room then
        c = world(h, h.lx, h.ly, 0.f, s);
        util::log("homes: room %d has no floor where expected; using the living room", t.room + 1);
    }
    c.z = standZ;
    if (kChores[t.chore].wall) {
        const float dx = -std::sin(*heading), dy = std::cos(*heading);  // where the job faces
        Vector3 hit;
        if (rayHit(game::vec(c.x, c.y, standZ + 0.2f), game::vec(c.x + dx * 8.f, c.y + dy * 8.f, standZ + 0.2f), &hit)) {
            const float d = std::hypot(hit.x - c.x, hit.y - c.y);
            const float back = std::max(0.f, d - 0.55f);
            *at = game::vec(c.x + dx * back, c.y + dy * back, standZ);
        } else {
            *at = c;
        }
    } else {
        if (!floorAt(at->x, at->y, floorZ + 1.4f, &z) || std::fabs(z - floorZ) > 0.5f) *at = c;
        at->z = standZ;
    }
    util::log("homes: job spot %.2f %.2f %.2f heading %.2f", at->x, at->y, at->z, *heading);
}
bool female(const Ped& p) { return PED::IS_PED_MALE(p) == FALSE; }
// Worker fiber: starts the first of the job's animations the game takes on this ped (PED_HAS_USE_SCENARIO_TASK; the "active in
// scenario" check stays 0 even while one plays). Returns the scenario playing, 0 if none.
uint32_t startChore(const Ped& who, const Chore& c) {
    for (uint32_t sc : c.scenarios) {
        if (!sc) continue;
        TASK::CLEAR_PED_TASKS_IMMEDIATELY(who, FALSE, TRUE);
        WAIT(250);
        TASK::TASK_START_SCENARIO_IN_PLACE_HASH(who, sc, -1, TRUE, 0, -1.0f, FALSE);
        WAIT(1200);
        const bool on = TASK::PED_HAS_USE_SCENARIO_TASK(who) != FALSE;
        util::log("homes: chore '%s' scenario %08X on %s: %s", c.name, sc, female(who) ? "a woman" : "a man", on ? "playing" : "refused");
        if (on) return sc;
    }
    return 0;
}
void endChore(const Ped& who) {
    TASK::CLEAR_PED_TASKS(who, TRUE, FALSE);  // the exit animation puts the tool away
    for (int k = 0; k < 16 && TASK::PED_HAS_USE_SCENARIO_TASK(who); ++k) WAIT(250);
    if (TASK::PED_HAS_USE_SCENARIO_TASK(who)) TASK::CLEAR_PED_TASKS_IMMEDIATELY(who, FALSE, TRUE);
}
// Worker fiber: who does the chore at the spot for `secs` seconds (or until you walk off). True if it ran to the end.
bool doChore(const Ped& who, const Chore& c, Vector3 at, float heading, double secs, bool isPlayer) {
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(who, at, FALSE, FALSE, FALSE, -1.0f);
    ENTITY::SET_ENTITY_HEADING(who, heading);
    startChore(who, c);
    const double end = util::now() + secs;
    while (util::now() < end) {
        WAIT(250);
        if (!game::exists(who)) return false;
        if (isPlayer && game::dist(game::coords(who), at) > 3.0f) { util::notify("Repair stopped"); return false; }
    }
    endChore(who);
    return true;
}
int nextTask(const Home& h, int after) {
    const std::vector<Task> all = tasksOf(h);
    for (int k = 0; k < int(all.size()); ++k) if (k != after && !taskDone(h, k)) return k;
    return -1;
}
// The partner's job: one in another room when there is one (two people don't share a corner).
int partnerTask(const Home& h, int mine) {
    const std::vector<Task> all = tasksOf(h);
    int any = -1;
    for (int k = 0; k < int(all.size()); ++k) {
        if (k == mine || taskDone(h, k)) continue;
        if (all[size_t(k)].room != all[size_t(mine)].room) return k;
        if (any < 0) any = k;
    }
    return any;
}
void startRepair(int hi, int ti) {
    jobs::post("repair", [hi, ti] {
        Home& h = g_homes[size_t(hi)];
        const std::vector<Task> all = tasksOf(h);
        if (ti < 0 || ti >= int(all.size())) return;
        Vector3 at; float hd;
        spotOf(h, all[size_t(ti)], ti, &at, &hd);
        at.z = game::coords(game::me()).z;  // a ped's position is its hips: the height you stand at, not the floor's
        fitSpot(h, all[size_t(ti)], &at, &hd);
        // your partner takes another job at the same time, when home with you
        const int pt = partnerNear() ? partnerTask(h, ti) : -1;
        if (pt >= 0) {
            const Ped p = partnerPed(false);
            Vector3 pa; float ph;
            spotOf(h, all[size_t(pt)], pt, &pa, &ph);
            pa.z = at.z;
            fitSpot(h, all[size_t(pt)], &pa, &ph);
            if (game::dist(pa, at) < 1.5f) {  // same corner: step aside along the wall
                const float sx = std::cos(ph), sy = std::sin(ph);
                pa.x += sx * 1.6f, pa.y += sy * 1.6f;
            }
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p, pa, FALSE, FALSE, FALSE, -1.0f);
            ENTITY::SET_ENTITY_HEADING(p, ph);
            ENTITY::SET_ENTITY_VISIBLE(p, TRUE);
            startChore(p, kChores[all[size_t(pt)].chore]);
            util::notify("%s: %s", partnerName().c_str(), kChores[all[size_t(pt)].chore].name);
        }
        util::notify("%s (room %d)", kChores[all[size_t(ti)].chore].name, all[size_t(ti)].room + 1);
        const bool ok = doChore(game::me(), kChores[all[size_t(ti)].chore], at, hd, 14.0, true);
        if (pt >= 0) {
            const Ped p = partnerPed(false);
            if (game::exists(p)) {
                endChore(p);
                TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY(p, game::me(), game::vec(-1.0f, -0.6f, 0.f), 1.0f, -1, 0.75f, TRUE, FALSE, FALSE, FALSE, FALSE);
            }
            if (ok) markDone(h, pt);
        }
        if (ok) { markDone(h, ti); util::notify("Done. %s is at %d%%", h.label.c_str(), condition(h)); }
        ui::refresh();
    });
}

// ---- furniture ----
bool makePiece(Piece* p, std::string* why) {
    if (!game::loadModel(p->key, 8000)) { *why = "the game has no model of that name"; return false; }
    Entity e;
    const bool ok = vspawn::object(p->key, p->at, &e, why);
    game::releaseModel(p->key);
    if (!ok) return false;
    ENTITY::SET_ENTITY_VISIBLE(e, TRUE);
    ENTITY::SET_ENTITY_HEADING(e, p->heading);
    ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
    p->e = e;
    return true;
}
Vector3 floorAhead(float ahead) {
    Vector3 at = game::offset(game::me(), 0.f, ahead, 0.f);
    float z = 0;
    const Vector3 me = game::coords(game::me());
    at.z = game::groundZ(at, &z) && std::fabs(z - me.z) < 2.f ? z : me.z - 1.f;
    return at;
}
Piece* selPiece() { return g_selPiece >= 0 && g_selPiece < int(g_pieces.size()) ? &g_pieces[size_t(g_selPiece)] : nullptr; }
void putPiece(Piece* p) {
    if (game::exists(p->e)) { ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p->e, p->at, FALSE, FALSE, FALSE, 0.f); ENTITY::SET_ENTITY_HEADING(p->e, p->heading); }
    saveFurniture();
}
void buyPiece(const Furn f) {
    const int hi = homeYouAreIn();
    if (hi < 0 || !owned(g_homes[size_t(hi)])) return util::notify("Go inside one of your homes first");
    jobs::post("buy furniture", [f, hi] {
        std::string how;
        Piece p;
        p.home = g_homes[size_t(hi)].id, p.model = f.model, p.label = f.label, p.key = util::modelKey(f.model), p.price = f.price;
        p.at = floorAhead(g_ahead), p.heading = game::heading(game::me()) + 3.14159f;
        std::string why;
        if (!makePiece(&p, &why)) return util::notify("%s: %s", f.label.c_str(), why.c_str());
        if (!pay(f.price, &how)) { game::deleteEntity(p.e); return util::notify("%s", how.c_str()); }
        g_pieces.push_back(p);
        g_selPiece = int(g_pieces.size()) - 1;
        saveFurniture();
        util::notify("%s delivered (%s, %s)", f.label.c_str(), money(f.price).c_str(), how.c_str());
        ui::refresh();
    });
}
// Picking a piece up: it's held in front of you while you walk; Put Down sets it on the floor where you stand.
void pickUp(int i) {
    jobs::post("pick up", [i] {
        if (i < 0 || i >= int(g_pieces.size())) return;
        Piece& p = g_pieces[size_t(i)];
        if (!game::exists(p.e)) return util::notify("That piece isn't here");
        const Ped me = game::me();
        ENTITY::FREEZE_ENTITY_POSITION(p.e, FALSE);
        ENTITY::SET_ENTITY_COLLISION(p.e, FALSE, FALSE, FALSE);
        alignas(16) float mn[8] = {}, mx[8] = {};
        vh::invoke<void>(0x2FAB58182347222Aull, p.key, reinterpret_cast<Any>(mn), reinterpret_cast<Any>(mx));  // GET_MODEL_DIMENSIONS
        float half = std::max(std::fabs(mn[1]), std::fabs(mx[1]));
        if (!std::isfinite(half) || half < 0.1f || half > 4.f) half = 0.6f;
        ENTITY::ATTACH_ENTITY_TO_ENTITY(p.e, me, -1, game::vec(0.f, 0.45f + half, -0.45f), game::vec(0.f, 0.f, 180.f), FALSE, FALSE, FALSE, FALSE, 2);
        const uint32_t carry = uint32_t(g_ini.geti("carry_scenario", 0));
        if (carry) TASK::TASK_START_SCENARIO_IN_PLACE_HASH(me, carry, -1, TRUE, 0, -1.0f, FALSE);
        g_carrying = i;
        util::notify("Carrying %s: walk to where it goes, then Put Down", p.label.c_str());
        ui::refresh();
    });
}
void putDown() {
    jobs::post("put down", [] {
        if (g_carrying < 0 || g_carrying >= int(g_pieces.size())) return;
        Piece& p = g_pieces[size_t(g_carrying)];
        if (game::exists(p.e)) {
            ENTITY::DETACH_ENTITY(p.e, TRUE, FALSE);
            ENTITY::SET_ENTITY_COLLISION(p.e, TRUE, TRUE, FALSE);
            p.at = floorAhead(1.0f);
            p.heading = game::heading(game::me()) + 3.14159f;
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p.e, p.at, FALSE, FALSE, FALSE, 0.f);
            ENTITY::SET_ENTITY_HEADING(p.e, p.heading);
            ENTITY::FREEZE_ENTITY_POSITION(p.e, TRUE);
        }
        TASK::CLEAR_PED_TASKS(game::me(), TRUE, FALSE);
        g_selPiece = g_carrying;
        g_carrying = -1;
        saveFurniture();
        util::notify("%s put down", p.label.c_str());
        ui::refresh();
    });
}

// ---- sleeping, the safe ----
void sleepHere() {
    jobs::post("sleep", [] {
        const Ped me = game::me();
        TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, TRUE);
        WAIT(250);
        TASK::TASK_START_SCENARIO_IN_PLACE_HASH(me, 0xCFA764BCu, -1, TRUE, 0, -1.0f, FALSE);  // Ground Sleep Pillow
        WAIT(1200);
        util::log("homes: sleep scenario %s", TASK::PED_HAS_USE_SCENARIO_TASK(me) ? "playing" : "refused");
        WAIT(4000);
        CLOCK::ADD_TO_CLOCK_TIME(8, 0, 0);
        ENTITY::SET_ENTITY_HEALTH(me, ENTITY::GET_ENTITY_MAX_HEALTH(me, FALSE), Entity{}, FALSE, FALSE);
        PED::_RESTORE_PED_STAMINA(me, 100.f);
        WAIT(2000);
        TASK::CLEAR_PED_TASKS(me, TRUE, FALSE);
        util::notify("Slept 8 hours. It's %02d:00", CLOCK::GET_CLOCK_HOURS());
    });
}
void safeMove(int hi, bool deposit) {
    jobs::post("safe", [hi, deposit] {
        Home& h = g_homes[size_t(hi)];
        const std::string key = "safe." + h.id;
        int64_t inSafe = _atoi64(g_ini.get(key, "0").c_str()), cash = 0;
        if (wallet::read(&cash) != wallet::Result::Ok) return util::notify("Your cash can't be read now");
        int64_t amt = kSafeValues[g_safeAmount];
        if (deposit) {
            if (amt < 0) amt = cash - 1;
            amt = std::min(amt, cash - 1);
            if (amt <= 0) return util::notify("No cash to put in");
            if (wallet::set(cash - amt) != wallet::Result::Ok) return util::notify("Your cash couldn't be changed");
            inSafe += amt;
        } else {
            if (amt < 0) amt = inSafe;
            amt = std::min({amt, inSafe, wallet::kWalletCap - cash});
            if (amt <= 0) return util::notify(inSafe ? "Your wallet is full ($20,000)" : "The safe is empty");
            if (wallet::set(cash + amt) != wallet::Result::Ok) return util::notify("Your cash couldn't be changed");
            inSafe -= amt;
        }
        g_ini.set(key, std::to_string(inSafe)), saveIni();
        util::notify("%s %s. In the safe: %s", deposit ? "Put in" : "Took out", money(amt).c_str(), money(inSafe).c_str());
        ui::refresh();
    });
}

// ---- buying and selling ----
void buy(int i, bool asFixer) {
    jobs::post("buy home", [i, asFixer] {
        Home& h = g_homes[size_t(i)];
        if (owned(h)) return util::notify("You own it already");
        const int64_t price = asFixer ? h.price * 60 / 100 : h.price;
        std::string how;
        if (!pay(price, &how)) return util::notify("%s", how.c_str());
        g_ini.seti("own." + h.id, 1);
        g_ini.set("paid." + h.id, std::to_string(price));
        if (asFixer) g_ini.seti("fixer." + h.id, 1), g_ini.seti("cond." + h.id, 35), g_ini.set("done." + h.id, "|");
        saveIni();
        dropBlip(h);
        updateBlips();
        util::notify("You bought %s for %s (%s)%s", h.label.c_str(), money(price).c_str(), how.c_str(), asFixer ? ". It needs work: Homes > Repairs" : "");
        ui::refresh();
    });
}
void sell(int i) {
    jobs::post("sell home", [i] {
        Home& h = g_homes[size_t(i)];
        if (!owned(h)) return;
        const int64_t back = _atoi64(g_ini.get("paid." + h.id, std::to_string(h.price)).c_str()) * 70 / 100;
        for (size_t k = g_pieces.size(); k-- > 0;)
            if (g_pieces[k].home == h.id) { game::deleteEntity(g_pieces[k].e); g_pieces.erase(g_pieces.begin() + long(k)); }
        saveFurniture();
        const int64_t safe = _atoi64(g_ini.get("safe." + h.id, "0").c_str());
        refund(back + safe);
        for (const char* k : {"own.", "paid.", "fixer.", "cond.", "done.", "safe.", "door."}) g_ini.set(std::string(k) + h.id, "");
        saveIni();
        dropBlip(h);
        updateBlips();
        g_selPiece = -1;
        util::notify("Sold %s: %s back to BuckMe%s", h.label.c_str(), money(back).c_str(), safe ? util::fmt(" (and %s from its safe)", money(safe).c_str()).c_str() : "");
        ui::refresh();
    });
}

std::string kindLine(const Home& h) { return util::fmt("%s, %d rooms, %.0f m2, %s", h.kind.c_str(), h.rooms, h.area, h.district.c_str()); }

// ---- pages ----
void homePage(ui::Menu& m) {
    if (g_cur < 0 || g_cur >= int(g_homes.size())) return;
    Home& h = g_homes[size_t(g_cur)];
    m.title = h.label;
    const int hi = g_cur;
    m.info("What It Is", kindLine(h), [hi] { return util::fmt("%d rooms, %.0f m2", g_homes[size_t(hi)].rooms, g_homes[size_t(hi)].area); });
    m.info("Where", h.region, [hi] {
        const float d = game::dist(game::coords(game::me()), centre(g_homes[size_t(hi)]));
        return util::fmt("%s, %.1f km", g_homes[size_t(hi)].district.c_str(), d / 1000.f);
    });
    if (!owned(h)) {
        m.info("Price", "Paid from your pocket cash when it covers it, else from BuckMe.", [hi] { return money(g_homes[size_t(hi)].price); });
        m.action("Look Inside", "Takes you inside to look around. Leave Home on the Homes page brings you back out.", [hi] { enter(hi, false); });
        m.action("Go To It", "Takes you outside it.", [hi] { leave(hi); });
        m.action("Buy", "Buy it, ready to move in.", [hi] { buy(hi, false); }).val([hi] { return money(g_homes[size_t(hi)].price); });
        if (g_fixers)
            m.action("Buy As A Fixer-Upper", "40% off, but it needs repairs: patching walls, shelves, mopping, sweeping, windows. Done room by room with "
                     "the game's own work animations, on your own or with your partner (Homes > Repairs).", [hi] { buy(hi, true); })
                .val([hi] { return money(g_homes[size_t(hi)].price * 60 / 100); });
        return;
    }
    m.action("Go Home", "Takes you inside.", [hi] { enter(hi, false); });
    m.action("Go Outside", "Takes you out the front.", [hi] { leave(hi); });
    if (fixer(h)) m.link("Repairs", g_repairs, "What still needs doing.", [hi] { g_cur = hi; }).val([hi] { return util::fmt("%d%%", condition(g_homes[size_t(hi)])); });
    m.link("Furniture", g_furniture, "Buy, place, move and sell furniture here.", [hi] { g_cur = hi; });
    m.link("Safe", g_safe, "Cash kept here is safe from the police and from dying.", [hi] { g_cur = hi; })
        .val([hi] { return money(_atoi64(g_ini.get("safe." + g_homes[size_t(hi)].id, "0").c_str())); });
    m.action("Set Front Door Here", "Stand outside where you want to come out (by the front door, the driveway...) and press this.", [hi] {
        Home& hh = g_homes[size_t(hi)];
        const Vector3 me = game::coords(game::me());
        if (game::dist(me, hh.origin) > 80.f) return util::notify("Stand outside the home first");
        g_ini.set("door." + hh.id, util::fmt("%.2f,%.2f,%.2f,%.3f", me.x, me.y, me.z, game::heading(game::me()))), saveIni();
        util::notify("Front door set");
    });
    m.action("Sell", "Sells it back for 70% of what you paid (to BuckMe), with its furniture; cash left in its safe comes too. Press twice.", [hi] {
        static double armed = 0;
        if (util::now() - armed > 4.0) { armed = util::now(); return util::notify("Press Sell again to sell %s", g_homes[size_t(hi)].label.c_str()); }
        armed = 0;
        sell(hi);
    });
}

}  // namespace

int buildMenu() {
    g_main = ui::create("Homes", "homes");
    g_home = ui::create("Home", "homes");
    g_mine = ui::create("My Homes", "homes");
    g_sale = ui::create("Homes For Sale", "homes");
    g_district = ui::create("Homes For Sale", "homes");
    g_repairs = ui::create("Repairs", "homes");
    g_furniture = ui::create("Furniture", "homes");
    g_shop = ui::create("Furniture Shop", "homes");
    g_shopCat = ui::create("Furniture Shop", "homes");
    g_safe = ui::create("Safe", "homes");

    ui::get(g_main).rebuild = [](ui::Menu& m) {
        if (!g_loaded) load();
        if (g_homes.empty()) { m.info("No homes list", "Kerosene\\homes.txt is missing: run character-creator\\homes\\make_data.py."); return; }
        const int in = homeYouAreIn();
        const Vector3 me = game::coords(game::me());
        if (in >= 0 && owned(g_homes[size_t(in)])) {
            const int hi = in;
            m.info("You're Home", g_homes[size_t(in)].label, [hi] { return g_homes[size_t(hi)].label; });
            m.action("Sleep", "Lie down and sleep 8 hours: health and stamina back.", [] { sleepHere(); });
            if (fixer(g_homes[size_t(in)])) m.link("Repairs", g_repairs, "What still needs doing here.", [hi] { g_cur = hi; }).val([hi] { return util::fmt("%d%%", condition(g_homes[size_t(hi)])); });
            m.link("Furniture", g_furniture, "Buy, place, move and sell furniture here.", [hi] { g_cur = hi; });
            m.link("Safe", g_safe, "Cash kept here.", [hi] { g_cur = hi; });
            m.action(util::fmt("Bring %s Home", partnerName().c_str()), "Your partner comes in and stays with you; helps with repairs.", [] {
                jobs::post("partner", [] { const Ped p = partnerPed(true);
                util::notify(game::exists(p) ? "%s is here" : "%s can't come now: the game keeps the other lead out of the world in free roam", partnerName().c_str()); });
            });
            m.action("Leave Home", "Out the front door.", [hi] { leave(hi); });
        } else if (in >= 0) {
            const int hi = in;
            m.info("Looking Around", g_homes[size_t(in)].label, [hi] { return money(g_homes[size_t(hi)].price); });
            m.link("About This Home", g_home, "Price, buying.", [hi] { g_cur = hi; });
            m.action("Leave", "Back outside.", [hi] { leave(hi); });
        } else {
            float d = 0;
            const int nh = nearestHome(me, true, &d);
            if (nh >= 0 && d < 45.f) {
                const int hi = nh;
                m.action("Go Inside " + g_homes[size_t(nh)].label, "You're at your home: in you go.", [hi] { enter(hi, true); });
            }
            const int sale = nearestHome(me, false, &d);
            if (sale >= 0 && d < 45.f && !owned(g_homes[size_t(sale)])) {
                const int hi = sale;
                m.link("For Sale Here: " + g_homes[size_t(sale)].label, g_home, "The home you're next to is for sale.", [hi] { g_cur = hi; })
                    .val([hi] { return money(g_homes[size_t(hi)].price); });
            }
        }
        int n = 0;
        for (const Home& h : g_homes) n += owned(h);
        m.link("My Homes", g_mine, "The homes you own.").val([n] { return std::to_string(n); });
        m.link("Homes For Sale", g_sale, "Every home with a finished inside that no mission uses, by area.").val([] {
            int k = 0;
            for (const Home& h : g_homes) k += !owned(h);
            return std::to_string(k);
        });
        m.toggle("Show Homes For Sale On The Map", &g_showForSale, "Puts every home for sale on the map and minimap.", [] {
            g_ini.seti("show_for_sale", g_showForSale ? 1 : 0), saveIni(), updateBlips();
        });
        m.toggle("Fixer-Uppers", &g_fixers, "Offer homes for 40% off when you're happy to repair them yourself.", [] { g_ini.seti("fixer_uppers", g_fixers ? 1 : 0), saveIni(); });
    };
    ui::get(g_home).rebuild = homePage;
    ui::get(g_mine).rebuild = [](ui::Menu& m) {
        bool any = false;
        for (int i = 0; i < int(g_homes.size()); ++i) {
            if (!owned(g_homes[size_t(i)])) continue;
            any = true;
            m.link(g_homes[size_t(i)].label, g_home, kindLine(g_homes[size_t(i)]), [i] { g_cur = i; });
        }
        if (!any) m.info("None yet", "Buy one in Homes For Sale.");
    };
    ui::get(g_sale).rebuild = [](ui::Menu& m) {
        std::vector<std::pair<std::string, int>> ds;
        for (const Home& h : g_homes) {
            if (owned(h)) continue;
            auto it = std::find_if(ds.begin(), ds.end(), [&](const auto& p) { return p.first == h.district; });
            if (it == ds.end()) ds.push_back({h.district, 1}); else ++it->second;
        }
        std::sort(ds.begin(), ds.end());
        for (const auto& d : ds) {
            const std::string name = d.first;
            m.link(name, g_district, util::fmt("%d homes for sale.", d.second), [name] { g_curDistrict = name; }).val([d] { return std::to_string(d.second); });
        }
    };
    ui::get(g_district).rebuild = [](ui::Menu& m) {
        m.title = g_curDistrict;
        for (int i = 0; i < int(g_homes.size()); ++i) {
            const Home& h = g_homes[size_t(i)];
            if (owned(h) || h.district != g_curDistrict) continue;
            m.link(h.label, g_home, kindLine(h), [i] { g_cur = i; }).val([i] { return money(g_homes[size_t(i)].price); });
        }
    };
    ui::get(g_repairs).rebuild = [](ui::Menu& m) {
        if (g_cur < 0) return;
        Home& h = g_homes[size_t(g_cur)];
        const int hi = g_cur;
        m.title = "Repairs: " + h.label;
        m.info("Condition", "Goes up with each job done. At 100% the home is finished.", [hi] { return util::fmt("%d%%", condition(g_homes[size_t(hi)])); });
        if (!fixer(h)) { m.info("Nothing to fix", "This home is in good shape."); return; }
        if (homeYouAreIn() != hi) { m.action("Go Home", "Repairs are done inside.", [hi] { enter(hi, false); }); return; }
        m.action("Do The Next Job", util::fmt("Starts the next unfinished job (about 15 s; walk off to stop). With %s home, they take another job at the same time.",
                 partnerName().c_str()), [hi] { const int t = nextTask(g_homes[size_t(hi)], -1); if (t < 0) return util::notify("Nothing left"); startRepair(hi, t); });
        m.action(util::fmt("Bring %s Home", partnerName().c_str()), "Two pairs of hands: every job you start, they do one too.", [] {
            jobs::post("partner", [] { const Ped p = partnerPed(true); util::notify(game::exists(p) ? "%s is here" : "%s can't come now", partnerName().c_str()); });
        });
        const std::vector<Task> all = tasksOf(h);
        for (int k = 0; k < int(all.size()); ++k) {
            const int ti = k;
            m.action(util::fmt("Room %d: %s", all[size_t(k)].room + 1, kChores[all[size_t(k)].chore].name), "Do this job now.", [hi, ti] { startRepair(hi, ti); })
                .val([hi, ti] { return taskDone(g_homes[size_t(hi)], ti) ? std::string("Done") : std::string(); });
        }
    };
    ui::get(g_furniture).rebuild = [](ui::Menu& m) {
        if (g_cur < 0) return;
        const int hi = g_cur;
        const Home& h = g_homes[size_t(g_cur)];
        m.title = "Furniture: " + h.label;
        if (homeYouAreIn() != hi) { m.action("Go Home", "Furniture is placed inside.", [hi] { enter(hi, false); }); return; }
        m.link("Furniture Shop", g_shop, util::fmt("%zu pieces from the game's own furniture, delivered in front of you.", g_furn.size()));
        m.real("Delivery Distance", &g_ahead, 0.8f, 6.f, 0.2f, "%.1f m", "How far in front of you new furniture is set down.");
        if (g_carrying >= 0) { m.action("Put Down", "Sets what you carry on the floor in front of you.", [] { putDown(); }); return; }
        m.action("Select Nearest", "Selects the piece of furniture closest to you.", [] {
            const Vector3 me = game::coords(game::me());
            float best = 1e9f;
            for (int i = 0; i < int(g_pieces.size()); ++i) {
                if (g_pieces[size_t(i)].home != g_homes[size_t(g_cur)].id) continue;
                const float d = game::dist(me, g_pieces[size_t(i)].at);
                if (d < best) best = d, g_selPiece = i;
            }
            ui::refresh();
        });
        if (Piece* p = selPiece()) {
            static float turn = 0, lift = 0, slide = 0, side = 0;
            m.info("Selected", "The rows below move this piece.", [] { Piece* q = selPiece(); return q ? q->label : std::string("-"); });
            m.action("Pick Up And Carry", "Pick it up and carry it to where you want it, then Put Down.", [] { pickUp(g_selPiece); });
            m.real("Turn", &turn, -180.f, 180.f, 5.f, "%.0f deg", "Turns it.", [] {
                if (Piece* q = selPiece()) { static float last = 0; q->heading += (turn - last) * 0.0174533f; last = turn; putPiece(q); } });
            m.real("Height", &lift, -1.f, 3.f, 0.05f, "%.2f m", "Raises or lowers it.", [] {
                if (Piece* q = selPiece()) { static float last = 0; q->at.z += lift - last; last = lift; putPiece(q); } });
            m.real("Slide Forward/Back", &slide, -3.f, 3.f, 0.05f, "%.2f m", "Moves it away from you or towards you.", [] {
                if (Piece* q = selPiece()) { static float last = 0; const float hd = game::heading(game::me()); q->at.x -= std::sin(hd) * (slide - last); q->at.y += std::cos(hd) * (slide - last); last = slide; putPiece(q); } });
            m.real("Slide Left/Right", &side, -3.f, 3.f, 0.05f, "%.2f m", "Moves it sideways.", [] {
                if (Piece* q = selPiece()) { static float last = 0; const float hd = game::heading(game::me()); q->at.x += std::cos(hd) * (side - last); q->at.y += std::sin(hd) * (side - last); last = side; putPiece(q); } });
            m.action("Sell Piece", "Takes it away for half what you paid.", [] {
                jobs::post("sell piece", [] {
                    if (Piece* q = selPiece()) {
                        refund(q->price / 2);
                        game::deleteEntity(q->e);
                        g_pieces.erase(g_pieces.begin() + g_selPiece);
                        g_selPiece = -1;
                        saveFurniture();
                        util::notify("Sold");
                        ui::refresh();
                    }
                });
            });
            (void)p;
        }
    };
    ui::get(g_shop).rebuild = [](ui::Menu& m) {
        for (int c = 0; c < int(g_furnCats.size()); ++c) {
            int n = 0;
            for (const Furn& f : g_furn) n += f.cat == g_furnCats[size_t(c)];
            m.link(g_furnCats[size_t(c)], g_shopCat, util::fmt("%d pieces.", n), [c] { g_curCat = c; ui::get(g_shopCat).filter.clear(); }).val([n] { return std::to_string(n); });
        }
    };
    ui::get(g_shopCat).rebuild = [](ui::Menu& m) {
        if (g_curCat < 0 || g_curCat >= int(g_furnCats.size())) return;
        m.title = g_furnCats[size_t(g_curCat)];
        m.action("Search...", "Find by name (sofa, bed, lamp, plant...).", [] {
            ui::textInput("Search furniture:", ui::get(g_shopCat).filter, [](const std::string& s) { ui::get(g_shopCat).filter = s; ui::refresh(); });
        }).val([] { return ui::get(g_shopCat).filter; });
        const std::string flt = util::lower(m.filter);
        for (const Furn& f : g_furn) {
            if (f.cat != g_furnCats[size_t(g_curCat)]) continue;
            if (!flt.empty() && util::lower(f.label).find(flt) == std::string::npos) continue;
            const Furn copy = f;
            m.action(f.label, "Buy it: delivered in front of you. Model " + f.model + ".", [copy] { buyPiece(copy); }).val([copy] { return money(copy.price); });
        }
    };
    ui::get(g_safe).rebuild = [](ui::Menu& m) {
        if (g_cur < 0) return;
        const int hi = g_cur;
        m.title = "Safe: " + g_homes[size_t(hi)].label;
        m.info("In The Safe", "Kept here until you take it out, even if you die or get arrested.", [hi] { return money(_atoi64(g_ini.get("safe." + g_homes[size_t(hi)].id, "0").c_str())); });
        m.list("Amount", &g_safeAmount, kSafeAmounts, "How much the rows below move.");
        if (homeYouAreIn() != hi) { m.action("Go Home", "The safe is opened inside.", [hi] { enter(hi, false); }); return; }
        m.action("Put Cash In", "From your pocket into the safe.", [hi] { safeMove(hi, true); });
        m.action("Take Cash Out", "From the safe into your pocket (it holds at most $20,000).", [hi] { safeMove(hi, false); });
    };
    return g_main;
}

// Every half second: map blips, furniture you left come back when you're near.
void tick(double now) {
    if (now < g_next) return;
    g_next = now + 0.5;
    if (!g_loaded) load();
    const Ped me = game::me();
    if (!game::exists(me)) return;
    if (g_partnerHome) {
        const Ped p = partnerPed(false);
        if (game::exists(p) && p != me && !ENTITY::IS_ENTITY_VISIBLE(p)) ENTITY::SET_ENTITY_VISIBLE(p, TRUE);
    }
    static double blipsAt = 0;
    if (now - blipsAt > 5.0) blipsAt = now, updateBlips();
    const Vector3 at = game::coords(me);
    // Your home is yours: passers-by the street put inside (population 1-5, GTA's random kinds) are sent off. Never a
    // story character, a scene's cast, your partner or anyone Kerosene made.
    static double strangersAt = 0;
    if (now - strangersAt > 2.0 && !jobs::busy()) {
        strangersAt = now;
        const int in = homeYouAreIn();
        if (in >= 0 && owned(g_homes[size_t(in)])) {
            for (Ped q : game::nearbyPeds(25.f, 24)) {
                if (!game::exists(q) || q == me || game::spawnedByKerosene(q) || !PED::IS_PED_HUMAN(q)) continue;
                const Entity pc = PERSCHAR::_GET_PERSCHAR_INDEX_FROM_PED_INDEX(q);
                if (pc.valid() && PERSCHAR::VI_GET_PERSCHAR_CHARACTER_HASH(pc)) continue;
                const uint32_t pop = ENTITY::GET_ENTITY_POPULATION_TYPE(q);
                if (pop < 1 || pop > 5 || ENTITY::IS_ENTITY_A_MISSION_ENTITY(q)) continue;
                if (!insideHome(g_homes[size_t(in)], game::coords(q))) continue;
                util::log("homes: a stranger (population %u) inside %s sent off", pop, g_homes[size_t(in)].label.c_str());
                game::deleteEntity(q);
            }
        }
    }
    for (Piece& p : g_pieces) {
        if (p.trying || now < p.next || game::exists(p.e) || game::dist(at, p.at) > 80.f) continue;
        p.trying = true, p.next = now + 15.0;
        const uint64_t key = p.key;
        const Vector3 where = p.at;
        jobs::post("furniture back", [key, where] {
            for (Piece& q : g_pieces) {
                if (q.key != key || !q.trying || game::dist(q.at, where) > 0.01f) continue;
                std::string why;
                if (!makePiece(&q, &why)) util::log("homes: %s: %s", q.label.c_str(), why.c_str());
                q.trying = false;
                break;
            }
        });
        break;
    }
}

// lab: homes list|enter ID|buy ID|leave|sign ID
std::string lab(const std::string& sub, const std::string& arg) {
    if (!g_loaded) load();
    auto find = [&](const std::string& id) { for (int i = 0; i < int(g_homes.size()); ++i) if (g_homes[size_t(i)].id == id || g_homes[size_t(i)].label == id) return i; return -1; };
    if (sub == "enter") { const int i = find(arg); enter(i, false); return i < 0 ? "no such home" : "entering " + g_homes[size_t(i)].label; }
    if (sub == "leave") { const int i = homeYouAreIn(); leave(i); return i < 0 ? "not in a home" : "leaving"; }
    if (sub == "buy") { const int i = find(arg); if (i < 0) return "no such home"; buy(i, false); return "buying"; }
    if (sub == "fixer") { const int i = find(arg); if (i < 0) return "no such home"; buy(i, true); return "buying as a fixer-upper"; }
    if (sub == "sell") { const int i = find(arg); if (i < 0) return "no such home"; g_ini.seti("own." + g_homes[size_t(i)].id, 1); sell(i); return "selling"; }
    if (sub == "repair") { const int i = homeYouAreIn(); if (i < 0) return "not in a home"; startRepair(i, nextTask(g_homes[size_t(i)], -1)); return "repairing"; }
    if (sub == "partner") { jobs::post("partner", [] { partnerPed(true); }); return "partner"; }
    if (sub == "sleep") { sleepHere(); return "sleeping"; }
    if (sub == "vis") {  // research: why the lead you aren't playing stays hidden
        jobs::post("vis", [] {
            const Entity pc = PERSCHAR::VI_GET_PERSISTENT_CHARACTER(partnerHash());
            Ped p = PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc);
            auto st = [&](const char* when) {
                util::log("homes vis %s: exists %d visible %d to-script %d alpha %d coll? pos %.1f %.1f %.1f", when, game::exists(p) ? 1 : 0,
                          ENTITY::IS_ENTITY_VISIBLE(p) ? 1 : 0, ENTITY::IS_ENTITY_VISIBLE_TO_SCRIPT(p) ? 1 : 0, ENTITY::GET_ENTITY_ALPHA(p),
                          game::coords(p).x, game::coords(p).y, game::coords(p).z);
            };
            st("start");
            ENTITY::RESET_ENTITY_ALPHA(p); ENTITY::SET_ENTITY_ALPHA(p, 255, FALSE); ENTITY::SET_ENTITY_VISIBLE(p, TRUE); WAIT(0); st("alpha+visible");
            for (int k = 0; k < 90; ++k) { ENTITY::SET_ENTITY_VISIBLE(p, TRUE); WAIT(0); }
            st("after 90 frames of visible");
            PERSCHAR::_FORCE_DESPAWN_PERSCHAR(pc); WAIT(500);
            p = PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc); st("despawned");
            p = PERSCHAR::_FORCE_SPAWN_PERSCHAR(pc);
            for (int k = 0; k < 60 && !game::exists(p); ++k) { WAIT(50); p = PERSCHAR::_GET_PERSCHAR_PED_INDEX(pc); }
            st("respawned");
            ENTITY::SET_ENTITY_VISIBLE(p, TRUE); WAIT(0); st("respawned+visible");
            PERSCHAR::_RETASK_PERSISTENT_CHARACTER(pc); WAIT(200); ENTITY::SET_ENTITY_VISIBLE(p, TRUE); WAIT(0); st("retask+visible");
        });
        return "vis";
    }
    if (sub == "safein" || sub == "safeout") { const int i = homeYouAreIn(); if (i < 0) return "not in a home"; g_safeAmount = atoi(arg.c_str()); safeMove(i, sub == "safein"); return "safe"; }
    if (sub == "furn") {
        for (const Furn& f : g_furn) if (f.model == arg) { buyPiece(f); return "buying " + f.label; }
        return "no such furniture";
    }
    if (sub == "pickup") { pickUp(g_selPiece >= 0 ? g_selPiece : int(g_pieces.size()) - 1); return "picking up"; }
    if (sub == "putdown") { putDown(); return "putting down"; }
    if (sub == "carry") { g_ini.seti("carry_scenario", int(strtoul(arg.c_str(), nullptr, 16))); saveIni(); return "carry scenario " + arg; }
    if (sub == "probe") {
        const int i = homeYouAreIn() >= 0 ? homeYouAreIn() : nearestHome(game::coords(game::me()), false, nullptr);
        if (i < 0) return "no home";
        const float floorZ = game::coords(game::me()).z - 1.0f;
        std::string o;
        for (int sg : {1, -1}) {
            o += util::fmt(" sign %d:", sg);
            for (const Room& r : g_homes[size_t(i)].roomList) {
                const Vector3 c = world(g_homes[size_t(i)], r.x, r.y, 0.f, sg);
                float z = -999;
                const bool f = floorAt(c.x, c.y, floorZ + 1.4f, &z);
                o += f ? util::fmt(" %.2f", z - floorZ) : std::string(" -");
            }
        }
        return g_homes[size_t(i)].id + o;
    }
    if (sub == "where") {
        const int i = homeYouAreIn();
        const Vector3 me = game::coords(game::me());
        float d = 0;
        const int n = nearestHome(me, false, &d);
        return util::fmt("in %s; nearest %s at %.1f m; interior here %d", i < 0 ? "-" : g_homes[size_t(i)].label.c_str(), n < 0 ? "-" : g_homes[size_t(n)].id.c_str(), d,
                         INTERIOR::GET_INTERIOR_AT_COORDS(me));
    }
    return util::fmt("%zu homes (sub: enter|leave|buy|fixer|sell|repair|partner|sleep|furn|pickup|putdown|carry|where)", g_homes.size());
}

bool charge(int64_t price, std::string* how) { return pay(price, how); }
Ped partnerAround(float within) {
    const Ped p = partnerPed(false);
    if (!game::exists(p) || p == game::me() || !ENTITY::IS_ENTITY_VISIBLE(p) || ENTITY::IS_ENTITY_DEAD(p)) return Ped{};
    return game::dist(game::coords(p), game::coords(game::me())) < within ? p : Ped{};
}
std::string partnerLabel() { return partnerName(); }
void refundBank(int64_t amount) { refund(amount); }
std::string moneyText(int64_t v) { return money(v); }

}  // namespace homes
