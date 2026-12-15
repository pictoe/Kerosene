// My Mod Shop: the Mod Shop Kerosene had locally before 0.11.1 brought its own (vehshop.cpp); kept as namespace myshop
// for its looks pages and the Garage (parts / restore).
// Kerosene - Mod Shop: paint, wraps, liveries and parts on the car you're in, anywhere.
//
// The game's own natives do it: 0xF8D9720AB9633C40 fits a mod item, 0xBAF45734DD937C4E takes one off, 0x5F92584040AFFA8B
// says what is in a slot. They work from a plugin when the hash is a mod item of the car's own kit (seen in game
// 2026-12-13: wrap, spoiler and paint on a Lowline); a shop catalog item or a part of another car does nothing.
#include "kerosene.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <set>
#include <unordered_map>

namespace myshop {
namespace {
constexpr uint64_t kFit = 0xF8D9720AB9633C40ull, kTakeOff = 0xBAF45734DD937C4Eull, kSlot = 0x5F92584040AFFA8Bull;
int g_cam = -1;
}  // namespace

uint32_t inSlot(const Vehicle& v, uint32_t slot) { return uint32_t(vh::invoke<int>(kSlot, v, uint64_t(slot))); }
void fit(const Vehicle& v, uint32_t item) { vh::invoke<void>(kFit, v, uint64_t(item), uint64_t(0)); }
void takeOff(const Vehicle& v, uint32_t item) { vh::invoke<void>(kTakeOff, v, uint64_t(item)); }

// A camera around a car: deg 0 = from the front, dist 0 = off.
void cam(const Vehicle& v, float deg, float dist, float up) {
    if (g_cam >= 0) {
        CAM::SET_CAM_ACTIVE(g_cam, FALSE);
        CAM::DESTROY_CAM(g_cam, FALSE);
        CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
        g_cam = -1;
    }
    if (dist <= 0.f || !game::exists(v)) return;
    const Vector3 c = game::coords(v), fw = game::offset(v, 0, 1, 0);
    float fx = fw.x - c.x, fy = fw.y - c.y;
    const float l = std::sqrt(fx * fx + fy * fy);
    if (l > 0.01f) fx /= l, fy /= l;
    const float a = deg * 0.01745329252f;
    const float dx = fx * std::cos(a) - fy * std::sin(a), dy = fx * std::sin(a) + fy * std::cos(a);
    g_cam = CAM::CREATE_CAMERA(util::joaat("DEFAULT_SCRIPTED_CAMERA"), FALSE);
    if (g_cam < 0) return;
    CAM::SET_CAM_ACTIVE(g_cam, TRUE);
    CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
    CAM::SET_CAM_COORD(g_cam, game::vec(c.x + dx * dist, c.y + dy * dist, c.z + up), FALSE);
    const float side = dist * 0.16f;  // aimed left of the car: the menu is on the left of the screen
    CAM::POINT_CAM_AT_COORD(g_cam, game::vec(c.x + dy * side, c.y - dx * side, c.z + 0.1f));
    CAM::SET_CAM_FOV(g_cam, 45.f);
}

// ---- The parts list: Kerosene\vehicle-parts.txt, made from the game's own files (character-creator\tools\vshop_write.py) ----
namespace {
struct Type { uint32_t slot = 0, none = 0; std::string group, label; };  // none: the item that stands for "nothing" in this slot
struct Part { uint32_t id = 0; int type = 0; std::string name; };
struct Kit { std::string model, name; std::vector<uint32_t> items, lists; };
std::vector<Type> g_types;
std::vector<Part> g_parts;
std::unordered_map<uint32_t, int> g_at;                      // item -> g_parts
std::unordered_map<uint32_t, std::vector<uint32_t>> g_lists;
std::unordered_map<uint32_t, Kit> g_kits;
bool g_read = false;

std::vector<uint32_t> hashes(const std::string& s) {
    std::vector<uint32_t> o;
    for (const std::string& h : util::split(s, ' '))
        if (uint32_t v = uint32_t(strtoul(util::trim(h).c_str(), nullptr, 16))) o.push_back(v);
    return o;
}
void readFile() {
    if (g_read) return;
    g_read = true;
    const double t0 = util::now();
    for (const std::string& l : util::readLines(util::dataDir() + L"vehicle-parts.txt")) {
        if (l.size() < 4 || l[1] != ' ') continue;
        const std::string r = l.substr(2);
        if (l[0] == 'T') {
            Type t;
            const size_t a = r.find(' '), bar = r.find('|');
            if (a == std::string::npos || bar == std::string::npos || bar < a + 19) continue;
            t.slot = uint32_t(strtoul(r.c_str() + a + 1, nullptr, 16));
            t.none = uint32_t(strtoul(r.c_str() + a + 10, nullptr, 16));
            t.group = r.substr(a + 19, bar - a - 19);
            t.label = util::trim(r.substr(bar + 1));
            g_types.push_back(t);
        } else if (l[0] == 'I' && r.size() > 10) {
            Part p;
            p.id = uint32_t(strtoul(r.c_str(), nullptr, 16));
            p.type = atoi(r.c_str() + 9);
            const size_t b = r.find(' ', 9);
            if (b == std::string::npos || p.type < 0 || p.type >= int(g_types.size())) continue;
            p.name = util::trim(r.substr(b + 1));
            g_at[p.id] = int(g_parts.size());
            g_parts.push_back(p);
        } else if (l[0] == 'S' && r.size() > 9) {
            g_lists[uint32_t(strtoul(r.c_str(), nullptr, 16))] = hashes(r.substr(9));
        } else if (l[0] == 'K' && r.size() > 9) {
            const std::vector<std::string> f = util::split(r.substr(9), '|');
            if (f.empty()) continue;
            Kit k;
            k.model = util::trim(f[0]);
            if (f.size() > 1) k.items = hashes(f[1]);
            if (f.size() > 2) k.lists = hashes(f[2]);
            if (f.size() > 3) k.name = util::trim(f[3]);
            g_kits[uint32_t(strtoul(r.c_str(), nullptr, 16))] = k;
        }
    }
    util::log("mod shop: %zu parts of %zu kinds for %zu cars (%.0f ms)", g_parts.size(), g_types.size(), g_kits.size(), (util::now() - t0) * 1000);
}

// ---- The car ----
using Fitted = std::vector<uint32_t>;
struct State { Vehicle v; uint32_t kit = 0; Fitted first; std::vector<Fitted> undo; };
std::vector<State> g_cars;        // the last few cars worked on
std::vector<int> g_avail;         // g_parts that go on the current car
uint32_t g_availKit = 0;
int g_menu = -1, g_groupMenu = -1, g_partMenu = -1, g_rgbMenu = -1, g_lookMenu = -1;
std::string g_group, g_label;
bool g_show = false;
int g_rgb[3] = {255, 62, 165}, g_rgbOn = 0;
Vehicle g_test;                   // the lab's car

bool fitted(const Vehicle& v, Fitted* out, uint32_t* kit = nullptr) {
    vmods::Info in;
    std::vector<vmods::Part> l;
    out->clear();
    if (!vmods::inspect(v, &in) || !vmods::parts(in, &l)) return false;
    for (const vmods::Part& p : l) out->push_back(p.hash);
    std::sort(out->begin(), out->end());
    if (kit) *kit = vmods::kit(in);
    return true;
}
bool has(const Fitted& f, uint32_t id) { return std::binary_search(f.begin(), f.end(), id); }

// The car you're in, else the one you last drove while you stand near it.
Vehicle car() {
    Vehicle v = game::vehicle();
    if (v.valid()) return v;
    auto isNear = [](const Vehicle& c) {
        if (!c.valid() || !game::exists(c)) return false;
        const Vector3 a = game::coords(c), b = game::coords(game::me());
        return (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) < 400.f && std::fabs(a.z - b.z) < 8.f;
    };
    if (isNear(g_test)) return g_test;
    const Entity last = vh::invoke<Entity>(0xF4F4E615D069188Dull);
    v = Vehicle(last);
    return isNear(v) ? v : Vehicle();
}
// ---- Your own cars keep their look ----
// The game saves your car without what was fitted here (Jason's '85 Sentinel came back stock after a restart, 2026-12-14), with
// exactly the parts it had before. That list says which car it is: when it's near again, its look goes back on.
struct Keep { uint32_t kit = 0; Fitted from, to; };
std::vector<Keep> g_keeps;
bool g_keepOn = true, g_keepsRead = false;
double g_keepNext = 0;
std::vector<std::pair<Vehicle, int>> g_keepTries;

std::wstring looksPath() { return util::dataDir() + L"vehicle_looks.ini"; }
std::string textOf(const Fitted& f) {
    std::string l;
    for (uint32_t id : f) l += util::fmt("%s%08X", l.empty() ? "" : " ", id);
    return l;
}
Fitted sorted(Fitted f) { std::sort(f.begin(), f.end()); return f; }
int apart(const Fitted& a, const Fitted& b) {
    Fitted d;
    std::set_symmetric_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(d));
    return int(d.size());
}
void readKeeps() {
    if (g_keepsRead) return;
    g_keepsRead = true;
    util::Ini ini;
    ini.load(looksPath());
    g_keepOn = ini.geti("keep", 1) != 0;
    for (int n = 1; n <= 40; ++n) {
        const std::vector<std::string> p = util::split(ini.get(util::fmt("own_%d", n)), '|');
        if (p.size() != 3) continue;
        Keep k;
        k.kit = uint32_t(strtoul(p[0].c_str(), nullptr, 16));
        k.from = sorted(hashes(p[1]));
        k.to = sorted(hashes(p[2]));
        if (k.kit && !k.from.empty() && !k.to.empty()) g_keeps.push_back(k);
    }
}
void saveKeeps() {
    util::Ini ini;
    ini.load(looksPath());
    ini.seti("keep", g_keepOn ? 1 : 0);
    for (int n = 1; n <= 40; ++n) {
        const bool is = n <= int(g_keeps.size());
        const std::string key = util::fmt("own_%d", n);
        if (is) ini.set(key, util::fmt("%08X|", g_keeps[n - 1].kit) + textOf(g_keeps[n - 1].from) + "|" + textOf(g_keeps[n - 1].to));
        else if (!ini.get(key).empty()) ini.set(key, "");
    }
    if (!ini.save(looksPath(), "# Kerosene Mod Shop: saved car looks (kit|parts) and your own cars' looks (kit|as the game has it|yours)\n")) util::log("mod shop: couldn't write vehicle_looks.ini");
}
const Keep* keptFor(uint32_t kit, const Fitted& wears) {
    readKeeps();
    for (const Keep& k : g_keeps)
        if (k.kit == kit && apart(wears, k.to) <= 6 && apart(wears, k.to) <= apart(wears, k.from)) return &k;
    return nullptr;
}
// A car of yours: one the game keeps in the world itself, not one Kerosene spawned.
bool yours(const Vehicle& v) { return ENTITY::GET_ENTITY_POPULATION_TYPE(v) == 8u && !game::spawnedByKerosene(v); }
void keep(const Vehicle& v, uint32_t kit, const Fitted& from, const Fitted& to) {
    readKeeps();
    if (!g_keepOn || !yours(v)) return;
    g_keeps.erase(std::remove_if(g_keeps.begin(), g_keeps.end(), [&](const Keep& k) { return k.kit == kit && apart(k.from, from) <= 6; }), g_keeps.end());
    if (apart(from, to) > 0) g_keeps.push_back({kit, from, to});
    if (g_keeps.size() > 40) g_keeps.erase(g_keeps.begin());
    saveKeeps();
}

State* state(const Vehicle& v) {
    for (State& s : g_cars)
        if (s.v == v) return &s;
    State s;
    s.v = v;
    if (!fitted(v, &s.first, &s.kit) || s.first.empty()) return nullptr;
    if (const Keep* k = keptFor(s.kit, s.first)) s.first = k->from;  // it wears the look kept for it: "how it was" is under that
    if (g_cars.size() >= 12) g_cars.erase(g_cars.begin());
    g_cars.push_back(s);
    return &g_cars.back();
}
std::string carName(uint32_t kit) {
    auto k = g_kits.find(kit);
    return k == g_kits.end() ? std::string("This car") : k->second.name.empty() ? models::prettyName(k->second.model) : k->second.name;
}
void available(uint32_t kit) {
    if (kit == g_availKit && !g_avail.empty()) return;
    g_availKit = kit;
    g_avail.clear();
    auto k = g_kits.find(kit);
    if (k == g_kits.end()) return;
    std::set<int> seen;
    auto add = [&](const std::vector<uint32_t>& l) {
        for (uint32_t id : l) {
            auto a = g_at.find(id);
            if (a != g_at.end() && seen.insert(a->second).second) g_avail.push_back(a->second);
        }
    };
    add(k->second.items);
    for (uint32_t l : k->second.lists) add(g_lists[l]);
}

// Worker fiber. The first livery on a car without one goes on but doesn't show; the next one does (seen on a Cheetah and a
// Lowline). So a bare car gets another livery for a moment first.
void put(const Vehicle& v, uint32_t id) {
    constexpr uint32_t kLivery = 0x805D8F10u, kNoLivery = 0x6DFC6011u, kOwnIt = 0x1AA839DFu, kOldSkool = 0xCF431576u;
    auto a = g_at.find(id);
    if (a != g_at.end() && g_types[g_parts[a->second].type].slot == kLivery) {
        const uint32_t now = inSlot(v, kLivery);
        if (!now || now == kNoLivery || !g_at.count(now)) {
            fit(v, id == kOwnIt ? kOldSkool : kOwnIt);
            WAIT(600);
        }
    }
    if (a != g_at.end() && g_types[g_parts[a->second].type].slot == 0x46268FEEu) {  // stripes don't go on a livery
        const uint32_t now = inSlot(v, kLivery);
        if (now && now != kNoLivery) {
            fit(v, kNoLivery);
            WAIT(250);
        }
    }
    fit(v, id);
}
// Worker fiber. Waits until the list of parts stops changing.
Fitted settled(const Vehicle& v, const Fitted& before, double most = 0.9) {
    Fitted a = before, b;
    const double t0 = util::now();
    double changed = 0;
    while (util::now() - t0 < most) {
        WAIT(40);
        if (!fitted(v, &b)) break;
        if (b != a) { a = b; changed = util::now(); }
        if (changed && util::now() - changed > 0.15) break;
    }
    return a;
}
// Worker fiber. Makes the car's parts the given list again; the number that couldn't be matched.
int putParts(const Vehicle& v, const Fitted& want) {
    Fitted now;
    int wrong = 0;
    for (int pass = 0; pass < 4 && game::exists(v); ++pass) {
        if (!fitted(v, &now)) return -1;
        std::vector<uint32_t> miss, extra;
        std::set_difference(want.begin(), want.end(), now.begin(), now.end(), std::back_inserter(miss));
        std::set_difference(now.begin(), now.end(), want.begin(), want.end(), std::back_inserter(extra));
        wrong = int(miss.size() + extra.size());
        if (!wrong) return 0;
        if (pass % 2 == 0) for (uint32_t id : extra) takeOff(v, id);
        if (!extra.empty() && pass % 2 == 0) settled(v, now, 0.4);
        for (uint32_t id : miss) put(v, id);
        settled(v, now, 0.7);
    }
    if (fitted(v, &now)) {
        std::vector<uint32_t> d;
        std::set_symmetric_difference(want.begin(), want.end(), now.begin(), now.end(), std::back_inserter(d));
        wrong = int(d.size());
        std::string s;
        for (size_t i = 0; i < d.size() && i < 12; ++i) s += util::fmt(" %08X", d[i]);
        if (wrong) util::log("mod shop: %d parts differ from the wanted list:%s", wrong, s.c_str());
    }
    return wrong;
}

// Worker fiber. The game refused a part: one of the others is in its way (a roof scoop and a roof rack, bull bars and a
// bumper). Takes the body parts off one at a time until it fits; what isn't in the way goes back. The name of what came off.
std::string makeRoom(const Vehicle& v, uint32_t id, const Fitted& before, Fitted* after) {
    auto a = g_at.find(id);
    if (a == g_at.end()) return "";
    const Type& mine = g_types[g_parts[a->second].type];
    if (mine.group != "Body" && mine.group != "Lights & Neon" && mine.group != "Windows" && mine.group != "Engine & Exhaust") return "";
    for (uint32_t other : before) {
        auto o = g_at.find(other);
        if (o == g_at.end()) continue;
        const Type& t = g_types[g_parts[o->second].type];
        if (t.slot == mine.slot || (t.group != "Body" && t.label != "Roof Lights" && t.label != "Front Lights" && t.label != "Sunstrip" && t.label != "Blower & Air Filter")) continue;
        takeOff(v, other);
        const Fitted less = settled(v, before, 0.4);
        fit(v, id);
        *after = settled(v, less, 0.5);
        if (has(*after, id)) return g_parts[o->second].name;
        putParts(v, before);
        *after = before;
    }
    return "";
}

// One change to the car, on the worker fiber, with Undo.
void change(const std::string& what, std::function<void(const Vehicle&)> fn, uint32_t id = 0) {
    const Vehicle v = car();
    if (!v.valid()) return util::notify("Get in a car first");
    jobs::post(what.c_str(), [v, what, fn, id] {
        Fitted before;
        if (!game::exists(v) || !fitted(v, &before)) return util::notify("This car's parts can't be read");
        state(v);
        fn(v);
        Fitted after = settled(v, before);
        std::string off;
        if (after == before && id && !has(before, id)) off = makeRoom(v, id, before, &after);
        State* s = state(v);
        if (after != before && s) {
            s->undo.push_back(before);
            if (s->undo.size() > 30) s->undo.erase(s->undo.begin());
            keep(v, s->kit, s->first, after);
            off.empty() ? util::notify("%s", what.c_str()) : util::notify("%s (%s came off: they don't go together)", what.c_str(), off.c_str());
        } else if (id && has(before, id)) {
            util::notify("%s is on already", what.c_str());
        } else {
            util::notify("%s: no change. It doesn't go with the other parts on the car", what.c_str());
        }
        ui::refresh();
    });
}

// The camera: each kind of part from the side it's on.
void look() {
    const Vehicle v = car();
    if (!g_show || !v.valid()) return cam(v, 0, 0, 0);
    static const std::set<std::string> kRear = {"Rear Bumper", "Rear Bumper Extra", "Spoiler", "Diffuser", "Tow Hook", "Tow Charm", "Exhaust", "Exhaust Flame", "Neon Rear",
        "Rear Window Sticker", "License Plate", "Plate Frame", "Plate Position", "Truck Bed", "Truck Bed Cage", "Truck Bed Lights", "Drag Chute", "Wheelie Bar", "Spare Wheel",
        "Rear Mudguard", "Rear Fairing", "Sissy Bar", "Cargo & Boxes", "Luggage"};
    static const std::set<std::string> kSide = {"Wheels", "Wheel Color", "Wheel Finish", "Wheel Color Layout", "Wheel Size", "Tires", "Tire Lettering", "Brake Discs", "Suspension & Stance",
        "Skirts", "Side Steps", "Neon Sides", "Nerf Bars"};
    static const std::set<std::string> kTop = {"Hood", "Roof", "Roof Scoop", "Hood Finish", "Roof Finish", "Soft Top Color", "Blower & Air Filter", "Roof Rack"};
    const bool inPart = ui::currentMenu() == g_partMenu;
    const float half = vehicles::halfLength(v);      // a bike fills the picture, a truck fits it
    float dist = 1.7f + half * 1.55f, deg = 35.f, up = 0.4f + half * 0.25f;
    if (inPart && kRear.count(g_label)) deg = 148.f;
    if (inPart && kSide.count(g_label)) deg = 62.f, up *= 0.5f, dist *= 0.9f;
    if (inPart && kTop.count(g_label)) up *= 2.4f, dist *= 0.9f;
    cam(v, deg, dist, up);
}

std::vector<std::string> inOrder(bool labels, const std::string& group) {
    std::vector<std::string> o;
    std::vector<char> any(g_types.size(), 0);
    for (int i : g_avail) any[g_parts[i].type] = 1;
    for (size_t t = 0; t < g_types.size(); ++t) {
        if (!any[t] || (labels && g_types[t].group != group)) continue;
        const std::string& n = labels ? g_types[t].label : g_types[t].group;
        if (std::find(o.begin(), o.end(), n) == o.end()) o.push_back(n);
    }
    return o;
}
// What's on now for a kind of part: its name, or empty.
std::string onNow(const std::string& label, const Fitted& f) {
    for (uint32_t id : f) {
        auto a = g_at.find(id);
        if (a != g_at.end() && g_types[g_parts[a->second].type].label == label) return g_parts[a->second].name;
    }
    return "";
}
bool ready(ui::Menu& m, Fitted* f, State** s) {
    readFile();
    const Vehicle v = car();
    if (g_parts.empty()) { m.info("No Parts List", "Kerosene\\vehicle-parts.txt is missing."); return false; }
    if (!v.valid()) { m.info("Get in a Car First", "Sit in any car, bike, truck or boat, or stand next to the one you just drove, then open this page again."); return false; }
    *s = state(v);
    if (!*s || !fitted(v, f)) { m.info("No Parts Here", "The game doesn't say which parts this one has, so it can't be changed."); return false; }
    available((*s)->kit);
    if (g_avail.empty()) { m.info("No Parts for This One", "The game has no mod shop parts for this vehicle."); return false; }
    return true;
}

void partsPage(ui::Menu& m) {
    Fitted f;
    State* s = nullptr;
    m.title = g_label;
    if (!ready(m, &f, &s)) return;
    const std::string label = g_label;
    m.action("Search", "Find one by name.", [] {
        ui::textInput("Name:", "", [](const std::string& t) { ui::get(g_partMenu).filter = util::trim(t); ui::refresh(); });
    });
    if (!m.filter.empty()) m.action("Clear Search", "Show them all.", [] { ui::get(g_partMenu).filter.clear(); ui::refresh(); });
    // the slots of this kind: what was there at first goes back, or the slot is emptied
    std::vector<std::pair<uint32_t, uint32_t>> slots;
    for (int i : g_avail) {
        const Type& t = g_types[g_parts[i].type];
        if (t.label == label && std::find(slots.begin(), slots.end(), std::make_pair(t.slot, t.none)) == slots.end()) slots.push_back({t.slot, t.none});
    }
    m.action("None / Take It Off", "Takes this kind of part off the car. Some kinds can't be empty: the car keeps one.", [slots, label] {
        change(label + ": off", [slots](const Vehicle& v) {
            for (const auto& [slot, none] : slots) {
                const uint32_t now = inSlot(v, slot);
                if (none) fit(v, none);
                else if (now) takeOff(v, now);
            }
        });
    });
    const std::string q = util::lower(m.filter);
    for (int i : g_avail) {
        const Part& p = g_parts[i];
        if (g_types[p.type].label != label || (!q.empty() && util::lower(p.name).find(q) == std::string::npos)) continue;
        const uint32_t id = p.id;
        const std::string name = p.name;
        const bool on = has(f, id);
        m.action(name, on ? "On the car now." : "Select to put it on.", [id, name] { change(name, [id](const Vehicle& v) { put(v, id); }, id); })
            .val([on] { return std::string(on ? "On" : ""); });
    }
}

int colorOf(uint32_t id, int* rgb) {
    vh::invoke<void>(0xCC9674C536710C5Cull, uint64_t(id), &rgb[0], &rgb[1], &rgb[2]);
    return rgb[0] + rgb[1] + rgb[2];
}
// The game paints from its own 247 colours: the one nearest to R G B.
int closest(int which) {
    static std::map<std::string, std::array<int, 3>> s_rgb;
    if (s_rgb.empty())
        for (const Part& p : g_parts)
            if (g_types[p.type].label == "Main Color") {
                int c[3] = {};
                colorOf(p.id, c);
                s_rgb[p.name] = {c[0], c[1], c[2]};
            }
    static const char* const kWhich[] = {"Main Color", "Second Color", "Third Color"};
    int best = -1;
    double bd = 1e18;
    for (int i : g_avail) {
        const Part& p = g_parts[i];
        if (g_types[p.type].label != kWhich[which]) continue;
        auto c = s_rgb.find(p.name);
        if (c == s_rgb.end()) continue;
        const double rm = (c->second[0] + g_rgb[0]) / 2.0, dr = c->second[0] - g_rgb[0], dg = c->second[1] - g_rgb[1], db = c->second[2] - g_rgb[2];
        const double d = (2 + rm / 256) * dr * dr + 4 * dg * dg + (2 + (255 - rm) / 256) * db * db;
        if (d < bd) bd = d, best = i;
    }
    return best;
}

void looksPage(ui::Menu& m) {
    Fitted f;
    State* s = nullptr;
    if (!ready(m, &f, &s)) return;
    util::Ini ini;
    ini.load(looksPath());
    const uint32_t kit = s->kit;
    for (int n = 1; n <= 20; ++n) {
        const std::string key = util::fmt("look_%d", n), cur = ini.get(key);
        const std::vector<std::string> p = util::split(cur, '|');  // kit|items
        const uint32_t k = p.size() == 2 ? uint32_t(strtoul(p[0].c_str(), nullptr, 16)) : 0;
        const bool mine = k == kit;
        m.action(util::fmt("Look %d", n), !k ? "Empty. Press Right to save this car's look here."
                         : mine ? "Select to put it on this car. Right: save over it."
                                : util::fmt("Made for the %s: it only goes on that one. Right: save over it.", carName(k).c_str()),
                 [=] {
                     if (!k) return util::notify("Look %d is empty: press Right to save this car's look", n);
                     if (!mine) return util::notify("Look %d is for the %s", n, carName(k).c_str());
                     Fitted want = hashes(p[1]);
                     std::sort(want.begin(), want.end());
                     change(util::fmt("Look %d", n), [want](const Vehicle& v) { putParts(v, want); });
                 })
            .val([=] { return k ? carName(k) : std::string("empty"); })
            .right([=] {
                Fitted now;
                const Vehicle v = car();
                if (!v.valid() || !fitted(v, &now)) return util::notify("Get in a car first");
                const std::string l = textOf(now);
                util::Ini in;
                in.load(looksPath());
                in.set(key, util::fmt("%08X|", kit) + l);
                if (!in.save(looksPath(), "# Kerosene Mod Shop: saved car looks (kit|parts) and your own cars' looks (kit|as the game has it|yours)\n")) return util::notify("Couldn't save the look");
                util::notify("Saved this %s as look %d", carName(kit).c_str(), n);
                ui::refresh();
            }, "Save Here");
    }
}

void randomLook() {
    readFile();
    const Vehicle v = car();
    State* s = v.valid() ? state(v) : nullptr;
    if (!s) return util::notify("Get in a car first");
    available(s->kit);
    std::vector<uint32_t> ids;
    auto pick = [&ids](const char* label, int percent) {
        if (rand() % 100 >= percent) return;
        std::vector<uint32_t> l;
        for (int i : g_avail) if (g_types[g_parts[i].type].label == label) l.push_back(g_parts[i].id);
        if (!l.empty()) ids.push_back(l[size_t(rand()) % l.size()]);
    };
    const bool livery = rand() % 100 < 30;
    ids.push_back(0x6DFC6011u);
    ids.push_back(0x4FC940E1u);
    if (livery) pick("Liveries", 100);
    else { pick("Main Color", 100); pick("Main Finish", 60); pick("Second Color", 100); pick("Stripes & Wraps", 50); }
    pick("Wheels", 100); pick("Wheel Color", 70); pick("Window Tint", 50); pick("Body Trim", 60);
    for (const char* l : {"Front Bumper", "Rear Bumper", "Skirts", "Spoiler", "Hood", "Exhaust", "Splitter", "Handlebars", "Forks"}) pick(l, 50);
    if (rand() % 100 < 40) { pick("Neon Front", 100); pick("Neon Rear", 100); pick("Neon Sides", 100); }
    change("Random look", [ids](const Vehicle& c) { for (uint32_t id : ids) { put(c, id); WAIT(60); } });
}

void mainPage(ui::Menu& m) {
    Fitted f;
    State* s = nullptr;
    if (!ready(m, &f, &s)) return;
    const uint32_t kit = s->kit;
    const size_t undo = s->undo.size();
    m.info("Car", "The one these changes go on.", [kit] { return carName(kit); });
    m.toggle("Show the Car", &g_show, "A camera on the car while you're in this menu, turned to the part you're picking. Goes off when you close the menu or drive.", [] { look(); });
    for (const std::string& g : inOrder(false, "")) {
        const std::vector<std::string> l = inOrder(true, g);
        int n = 0;
        for (int i : g_avail) n += g_types[g_parts[i].type].group == g;
        std::string d;
        for (size_t i = 0; i < l.size() && i < 7; ++i) d += (i ? ", " : "") + l[i];
        const bool one = l.size() == 1;
        m.link(g, one ? g_partMenu : g_groupMenu, d + (l.size() > 7 ? "..." : "."), [g, one, l] {
             g_group = g;
             if (one) { g_label = l[0]; ui::get(g_partMenu).filter.clear(); }
         })
            .val([n] { return util::fmt("%d", n); });
        if (g == "Paint") m.link("Paint by Red, Green, Blue", g_rgbMenu, "Mix a colour: the game's nearest paint goes on.");
    }
    m.action("Random Look", "Surprise: random paint or livery, wheels and body parts.", [] { randomLook(); });
    m.toggle("My Cars Keep Their Look", &g_keepOn, "The game forgets what's fitted here when it loads. With this on, your own parked car gets its look back by itself "
             "when you're near it. Spawned cars don't count: use Saved Looks for those.", [] { readKeeps(); saveKeeps(); });
    m.link("Saved Looks", g_lookMenu, "Keep a car's whole look and put it on the same model again.");
    m.action("Undo", "Takes back the last change.", [] {
         const Vehicle v = car();
         State* st = v.valid() ? state(v) : nullptr;
         if (!st || st->undo.empty()) return util::notify("Nothing to undo");
         const Fitted want = st->undo.back();
         st->undo.pop_back();
         jobs::post("Undo", [v, want] {
             const int w = putParts(v, want);
             if (State* now = state(v)) keep(v, now->kit, now->first, want);
             util::notify(w ? "Undone, but %d parts stayed different" : "Undone", w);
             ui::refresh();
         });
     }).val([undo] { return undo ? util::fmt("%zu", undo) : std::string(); });
    m.action("Back to How It Was", "Every part as it was when you first opened this menu in this car.", [] {
        const Vehicle v = car();
        State* st = v.valid() ? state(v) : nullptr;
        if (!st) return util::notify("Get in a car first");
        const Fitted want = st->first;
        change("Back to how it was", [want](const Vehicle& c) { putParts(c, want); });
    });
}
}  // namespace

void testCar(const Vehicle& v) { g_test = v; }

void tick() {
    const double now = util::now();
    if (now >= g_keepNext && !jobs::busy()) {
        g_keepNext = now + 2.0;
        readKeeps();
        if (g_keepOn && !g_keeps.empty() && game::exists(game::me())) {
            for (const Vehicle& c : game::vehiclesNear(game::me(), 32)) {
                Fitted f;
                uint32_t kit = 0;
                if (!yours(c) || !fitted(c, &f, &kit)) continue;
                for (const Keep& k : g_keeps) {
                    const int from = apart(f, k.from);
                    if (k.kit != kit || from > 6 || from >= apart(f, k.to)) continue;
                    auto t = std::find_if(g_keepTries.begin(), g_keepTries.end(), [&](const std::pair<Vehicle, int>& x) { return x.first == c; });
                    if (t == g_keepTries.end()) t = g_keepTries.insert(g_keepTries.end(), {c, 0});
                    if (++t->second > 4) break;
                    readFile();
                    const Fitted to = k.to;
                    jobs::post("Your car's look", [c, to, kit] {
                        const int w = putParts(c, to);
                        util::log("mod shop: your %s has its look back (%d parts differ)", carName(kit).c_str(), w);
                    });
                    break;
                }
            }
        }
    }
    if (g_cam < 0) return;
    const int m = ui::currentMenu();
    const bool here = ui::isOpen() && (m == g_menu || m == g_groupMenu || m == g_partMenu || m == g_rgbMenu || m == g_lookMenu);
    const Vehicle v = game::vehicle();
    if (g_show && (!here || (v.valid() && ENTITY::GET_ENTITY_SPEED(v) > 3.f))) {
        cam(v, 0, 0, 0);
        g_show = false;
    }
}

int buildMenu() {
    g_menu = ui::create("Mod Shop", "vehicle_options");
    g_groupMenu = ui::create("Parts", "vehicle_options");
    g_partMenu = ui::create("Part", "vehicle_options");
    g_rgbMenu = ui::create("Paint by Red, Green, Blue", "vehicle_options");
    g_lookMenu = ui::create("Saved Looks", "vehicle_options");
    ui::get(g_menu).rebuild = [](ui::Menu& m) { mainPage(m); if (g_show) look(); };
    ui::get(g_groupMenu).rebuild = [](ui::Menu& m) {
        Fitted f;
        State* s = nullptr;
        m.title = g_group;
        if (!ready(m, &f, &s)) return;
        for (const std::string& l : inOrder(true, g_group)) {
            int n = 0;
            for (int i : g_avail) n += g_types[g_parts[i].type].label == l;
            const std::string now = onNow(l, f);
            m.link(l, g_partMenu, util::fmt("%d to pick from.%s", n, now.empty() ? "" : (" On now: " + now + ".").c_str()), [l] {
                 g_label = l;
                 ui::get(g_partMenu).filter.clear();
             })
                .val([now, n] { return now.empty() ? util::fmt("%d", n) : now; });
        }
    };
    ui::get(g_partMenu).rebuild = [](ui::Menu& m) { partsPage(m); if (g_show) look(); };
    ui::get(g_rgbMenu).rebuild = [](ui::Menu& m) {
        Fitted f;
        State* s = nullptr;
        if (!ready(m, &f, &s)) return;
        static const std::vector<std::string> kWhich = {"Main Color", "Second Color", "Third Color"};
        m.list("Paint", &g_rgbOn, kWhich, "Which of the car's paints. The second and third only show on two-tone cars.")
            .integer("Red", &g_rgb[0], 0, 255, 5, "%d", "How much red.")
            .integer("Green", &g_rgb[1], 0, 255, 5, "%d", "How much green.")
            .integer("Blue", &g_rgb[2], 0, 255, 5, "%d", "How much blue.")
            .action("Paint It", "Puts on the game's paint that is nearest to your mix. A livery covers the paint: take that off first.", [] {
                const int i = closest(g_rgbOn);
                if (i < 0) return util::notify("This car has no such paint");
                const uint32_t id = g_parts[i].id;
                change(g_parts[i].name, [id](const Vehicle& v) { fit(v, id); });
            })
            .val([] {
                static int s_key = -1, s_i = -1;
                const int key = (g_rgbOn << 24 | g_rgb[0] << 16 | g_rgb[1] << 8 | g_rgb[2]) ^ int(g_availKit);
                if (key != s_key) s_key = key, s_i = closest(g_rgbOn);
                return s_i < 0 ? std::string("-") : g_parts[s_i].name;
            });
    };
    ui::get(g_lookMenu).rebuild = [](ui::Menu& m) { looksPage(m); };
    return g_menu;
}
std::vector<uint32_t> parts(const Vehicle& v) {
    Fitted f;
    if (!game::exists(v) || !fitted(v, &f)) f.clear();
    return f;
}
int restore(const Vehicle& v, const std::vector<uint32_t>& want) {
    Fitted w = want;
    std::sort(w.begin(), w.end());
    return putParts(v, w);
}

}  // namespace myshop
