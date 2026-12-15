// Kerosene - Garage (2026-12-14): as many cars as you like, not the game's one personal car.
//  * Save the car you're in: its model and every part fitted (paint, wrap, wheels: the Mod Shop's parts are kit items).
//  * Car Dealer: buy any road car, boat or aircraft at our own price (the game has no prices for them), delivered
//    beside you. Paid in cash, or BuckMe when the wallet can't cover it (homes::charge).
//  * Your cars stay where you left them: a saved car you got out of is remembered where it stands; when you go far
//    away it's taken out of the world, and it's back in the same place, with its parts, when you return.
//  * Bring It Here: any saved car, next to you, at once.
// Data: Kerosene\garage.txt, one car a line: name|model key|parts|placed|x|y|z|heading|price paid
#include "kerosene.h"

#include <algorithm>
#include <cmath>

namespace garage {
namespace {

struct Car {
    std::string name;
    uint64_t key = 0;
    std::vector<uint32_t> items;
    bool placed = false;  // it has a spot it comes back to
    Vector3 at{};
    float heading = 0.f;
    int64_t paid = 0;
    Vehicle v;            // in the world now (this session)
    bool busy = false;    // a job is making or removing it
};
std::vector<Car> g_cars;
bool g_loaded = false, g_dirty = false, g_stay = true;
int g_main = -1, g_car = -1, g_dealer = -1, g_dealerCat = -1;
int g_cur = -1, g_curCat = 0;
double g_saveAt = 0;

std::wstring path() { return util::dataDir() + L"garage.txt"; }

void load() {
    g_loaded = true;
    g_cars.clear();
    for (const std::string& raw : util::readLines(path())) {
        const std::string l = util::trim(raw);
        if (l.empty() || l[0] == '#') continue;
        const std::vector<std::string> f = util::split(l, '|');
        if (f.size() < 9) continue;
        Car c;
        c.name = f[0];
        c.key = strtoull(f[1].c_str(), nullptr, 16);
        for (const std::string& it : util::split(f[2], ','))
            if (!util::trim(it).empty()) c.items.push_back(uint32_t(strtoul(it.c_str(), nullptr, 16)));
        c.placed = f[3] == "1";
        c.at = game::vec(strtof(f[4].c_str(), nullptr), strtof(f[5].c_str(), nullptr), strtof(f[6].c_str(), nullptr));
        c.heading = strtof(f[7].c_str(), nullptr);
        c.paid = _atoi64(f[8].c_str());
        if (c.key) g_cars.push_back(c);
    }
}
void save() {
    std::string out = "# Kerosene garage: name|model key|parts|placed|x|y|z|heading|price paid\n";
    for (const Car& c : g_cars) {
        std::string items;
        for (size_t i = 0; i < c.items.size(); ++i) items += util::fmt(i ? ",%08X" : "%08X", c.items[i]);
        out += util::fmt("%s|%016llX|%s|%d|%.2f|%.2f|%.2f|%.3f|%lld\n", c.name.c_str(), (unsigned long long)c.key, items.c_str(),
                         c.placed ? 1 : 0, c.at.x, c.at.y, c.at.z, c.heading, (long long)c.paid);
    }
    util::writeFile(path(), out);
    g_dirty = false;
}

std::string modelName(uint64_t key) {
    const models::Model* m = models::find(models::VEHICLES, key);
    return m ? models::prettyName(m->name) : util::fmt("0x%016llX", (unsigned long long)key);
}
int indexOf(const Vehicle& v) {
    if (!v.valid()) return -1;
    for (size_t i = 0; i < g_cars.size(); ++i)
        if (g_cars[i].v == v && game::exists(v)) return int(i);
    return -1;
}

// ---- prices: our own list (the game's catalogue has none), steady per model ----
struct Band { const char* cat; int64_t lo, hi; };
const Band kBands[] = {
    {"Super", 420000, 1150000},       {"Sports", 95000, 320000},         {"Sports Classics", 70000, 420000},
    {"Muscle", 28000, 95000},         {"Coupes & Sedans", 9000, 65000},  {"SUVs & Pickups", 22000, 98000},
    {"Off-Road", 26000, 120000},      {"Motorcycles & Bicycles", 900, 42000}, {"Vans & Buses", 18000, 70000},
    {"Industrial & Utility", 45000, 160000}, {"Boats", 30000, 650000}, {"Planes", 280000, 2600000},
    {"Helicopters", 650000, 2100000},
};
const Band* bandOf(const std::string& cat) {
    for (const Band& b : kBands)
        if (cat == b.cat) return &b;
    return nullptr;  // trailers, trains, police and military: not for sale
}
int64_t priceOf(const models::Model& m) {
    const Band* b = bandOf(m.category);
    if (!b) return 0;
    const uint32_t h = util::joaat(m.name.c_str());
    const int64_t p = b->lo + int64_t(double(h % 1000) / 999.0 * double(b->hi - b->lo));
    return std::max<int64_t>(500, (p + 250) / 500 * 500);
}

// ---- in the world ----
// Worker fiber: makes car `i` at the spot with its parts back on. Its own vehicle: not one of the spawner's.
bool make(int i, Vector3 at, float heading) {
    if (i < 0 || i >= int(g_cars.size())) return false;
    const uint64_t key = g_cars[size_t(i)].key;
    if (!game::loadModel(key, 6000)) util::log("garage: model %016llX didn't report loaded", (unsigned long long)key);
    Vehicle v;
    bool ok = game::createVehicle(key, at, heading, &v);
    game::releaseModel(key);
    if (!ok || i >= int(g_cars.size())) return false;
    for (int k = 0; k < 3; ++k) WAIT(0);  // its parts are set up in its first frames
    Car& c = g_cars[size_t(i)];
    if (!c.items.empty()) {
        const int wrong = myshop::restore(v, c.items);
        util::log("garage: %s parts put back, %d not matched", c.name.c_str(), wrong);
    }
    if (vtrackers::enabled()) vtrackers::watch(v, true, c.name);  // the tracker comes off, the look stays
    if (vnokey::enabled()) vnokey::watch(v);
    c.v = v;
    util::log("garage: %s made at (%.1f, %.1f, %.1f), %zu parts put on", c.name.c_str(), at.x, at.y, at.z, c.items.size());
    return true;
}
// Worker fiber: takes our copy of car `i` out of the world (never one you're in).
void unmake(int i) {
    if (i < 0 || i >= int(g_cars.size())) return;
    Vehicle v = g_cars[size_t(i)].v;
    g_cars[size_t(i)].v = Vehicle{};
    if (!v.valid() || !game::exists(v) || game::vehicle() == v) return;
    if (game::spawnedByKerosene(v)) game::deleteEntity(v);
}

void bringHere(int i) {
    jobs::post("Bringing your car", [i] {
        if (i < 0 || i >= int(g_cars.size())) return;
        if (g_cars[size_t(i)].v.valid() && game::vehicle() == g_cars[size_t(i)].v) return util::notify("You're in it");
        unmake(i);
        Vector3 at; float hd;
        if (!vehicles::spotFor(g_cars[size_t(i)].key, &at, &hd)) return util::notify("No clear spot near you: move somewhere more open");
        if (!make(i, at, hd)) return util::notify("Couldn't bring %s", g_cars[size_t(i)].name.c_str());
        Car& c = g_cars[size_t(i)];
        c.placed = true, c.at = at, c.heading = hd, g_dirty = true;
        util::notify("%s is here", c.name.c_str());
    });
}

void saveCurrent(const std::string& typed) {
    const Vehicle v = game::vehicle();
    if (!v.valid()) return util::notify("Get in the car first");
    const int known = indexOf(v);
    Car c = known >= 0 ? g_cars[size_t(known)] : Car{};
    c.key = game::modelOf(v);
    c.items = myshop::parts(v);
    c.v = v;
    if (!util::trim(typed).empty()) c.name = util::trim(typed);
    if (c.name.empty()) c.name = modelName(c.key);
    c.placed = false;  // you're in it: it gets its spot when you leave it
    if (known >= 0) g_cars[size_t(known)] = c;
    else g_cars.push_back(c);
    // keep it: a street car would otherwise be cleared away by the game once you walk off. Your own personal car is the game's.
    if (ENTITY::GET_ENTITY_POPULATION_TYPE(v) != 8u) ENTITY::SET_ENTITY_AS_MISSION_ENTITY(v, TRUE, TRUE);
    save();
    util::log("garage: saved %s (%016llX), %zu parts", c.name.c_str(), (unsigned long long)c.key, c.items.size());
    util::notify(known >= 0 ? "%s updated: %zu parts" : "%s is in your garage (%zu parts)", c.name.c_str(), c.items.size());
    ui::refresh();
}

void buy(const models::Model& m) {
    const int64_t price = priceOf(m);
    const uint64_t key = m.key;
    const std::string name = models::prettyName(m.name);
    jobs::post("Buying a car", [key, name, price] {
        Vector3 at; float hd;
        if (!vehicles::spotFor(key, &at, &hd)) return util::notify("No clear spot near you to deliver it: move somewhere more open");
        std::string how;
        if (!homes::charge(price, &how)) return util::notify("Can't buy %s: %s", name.c_str(), how.c_str());
        Car c;
        c.name = name, c.key = key, c.paid = price, c.placed = true, c.at = at, c.heading = hd;
        g_cars.push_back(c);
        const int i = int(g_cars.size()) - 1;
        if (!make(i, at, hd)) { homes::refundBank(price); g_cars.pop_back(); return util::notify("%s couldn't be delivered: refunded", name.c_str()); }
        g_cars[size_t(i)].items = myshop::parts(g_cars[size_t(i)].v);  // its factory parts are its look
        save();
        util::notify("Bought %s for %s (%s): it's beside you", name.c_str(), homes::moneyText(price).c_str(), how.c_str());
        ui::refresh();
    });
}

std::string whereText(const Car& c) {
    if (c.v.valid() && game::exists(c.v) && game::vehicle() == c.v) return "You're in it";
    if (!c.placed) return "Out somewhere";
    const Vector3 me = game::coords(game::me());
    const float dx = c.at.x - me.x, dy = c.at.y - me.y, d = std::hypot(dx, dy);
    static const char* kDir[] = {"north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west"};
    const float ang = std::atan2(dx, dy) * 57.2958f;  // 0 = north (+y), 90 = east (+x)
    const int k = int(std::floor((ang < 0 ? ang + 360.f : ang) / 45.f + 0.5f)) % 8;
    if (d < 30.f) return "Right here";
    return d < 1000.f ? util::fmt("%.0f m %s", d, kDir[k]) : util::fmt("%.1f km %s", d / 1000.f, kDir[k]);
}

}  // namespace

int buildMenu() {
    g_main = ui::create("Garage", "garage");
    g_car = ui::create("Car", "garage");
    g_dealer = ui::create("Car Dealer", "garage");
    g_dealerCat = ui::create("Car Dealer", "garage");

    ui::get(g_main).rebuild = [](ui::Menu& m) {
        if (!g_loaded) load();
        const Vehicle v = game::vehicle();
        if (v.valid()) {
            const int known = indexOf(v);
            if (known >= 0) {
                m.action("Update This Car", "Saves the parts on it now (after the Mod Shop).", [] { saveCurrent(std::string()); });
            } else {
                m.action("Save This Car", "Into your garage with its paint and parts: it stays where you leave it, and you can call it any time.",
                         [] { ui::textInput("Name it:", modelName(game::modelOf(game::vehicle())), [](const std::string& s) { saveCurrent(s); }); });
            }
        }
        m.toggle("Cars Stay Where You Leave Them", &g_stay, "A saved car you got out of is back in the same spot when you return.");
        m.link("Car Dealer", g_dealer, "Buy any car, bike, boat or aircraft, delivered beside you.");
        if (g_cars.empty()) m.info("No Cars Saved", "Get in a car and choose Save This Car, or buy one.");
        for (size_t i = 0; i < g_cars.size(); ++i) {
            const int ci = int(i);
            m.link(g_cars[i].name, g_car, modelName(g_cars[i].key), [ci] { g_cur = ci; }).val([ci] {
                return ci < int(g_cars.size()) ? whereText(g_cars[size_t(ci)]) : std::string();
            });
        }
    };

    ui::get(g_car).rebuild = [](ui::Menu& m) {
        if (g_cur < 0 || g_cur >= int(g_cars.size())) { m.info("Gone", "This car was removed."); return; }
        const int ci = g_cur;
        const Car& c = g_cars[size_t(ci)];
        m.info(c.name, modelName(c.key), [ci] { return ci < int(g_cars.size()) ? whereText(g_cars[size_t(ci)]) : std::string(); });
        m.action("Bring It Here", "Right next to you, with its paint and parts.", [ci] { bringHere(ci); });
        if (c.placed)
            m.action("Take Me To It", "Free fast travel to where it's parked.", [ci] {
                if (ci >= int(g_cars.size())) return;
                if (PLAYER::GET_PLAYER_WANTED_LEVEL(game::me()) > 0) return util::notify("Lose the police first");
                const Car& cc = g_cars[size_t(ci)];
                const float s = std::sin(cc.heading), co = std::cos(cc.heading);  // beside its door: 2.2 m to its left
                teleport::Request r;
                r.to = game::vec(cc.at.x - co * 2.2f, cc.at.y - s * 2.2f, cc.at.z + 0.5f);
                r.heading = true, r.headingRad = cc.heading, r.label = cc.name;
                teleport::go(r);
            });
        m.action("Rename", "Give it a name.", [ci] {
            ui::textInput("Name it:", g_cars[size_t(ci)].name, [ci](const std::string& s) {
                if (ci < int(g_cars.size()) && !util::trim(s).empty()) { g_cars[size_t(ci)].name = util::trim(s); save(); ui::refresh(); }
            });
        });
        if (c.paid > 0)
            m.action(util::fmt("Sell It (%s)", homes::moneyText(c.paid / 2).c_str()), "Half what you paid, into BuckMe. It's taken away.", [ci] {
                jobs::post("Selling a car", [ci] {
                    if (ci >= int(g_cars.size())) return;
                    if (g_cars[size_t(ci)].v.valid() && game::vehicle() == g_cars[size_t(ci)].v) return util::notify("Get out of it first");
                    const int64_t back = g_cars[size_t(ci)].paid / 2;
                    const std::string name = g_cars[size_t(ci)].name;
                    unmake(ci);
                    g_cars.erase(g_cars.begin() + ci);
                    homes::refundBank(back);
                    save();
                    util::notify("Sold %s: %s into BuckMe", name.c_str(), homes::moneyText(back).c_str());
                    ui::pop();
                });
            });
        m.action("Remove From Garage", "Forget this car. A copy Kerosene made is taken away; a car you saved off the street stays as it is.", [ci] {
            jobs::post("Removing a car", [ci] {
                if (ci >= int(g_cars.size())) return;
                const std::string name = g_cars[size_t(ci)].name;
                unmake(ci);
                g_cars.erase(g_cars.begin() + ci);
                save();
                util::notify("%s removed from your garage", name.c_str());
                ui::pop();
            });
        });
    };

    ui::get(g_dealer).rebuild = [](ui::Menu& m) {
        auto& cats = models::categories(models::VEHICLES);
        for (size_t c = 0; c < cats.size(); ++c) {
            if (!bandOf(cats[c].name)) continue;
            const Band* b = bandOf(cats[c].name);
            const int ci = int(c);
            m.link(cats[c].name, g_dealerCat, util::fmt("%s to %s.", homes::moneyText(b->lo).c_str(), homes::moneyText(b->hi).c_str()),
                   [ci] { g_curCat = ci; ui::get(g_dealerCat).filter.clear(); });
        }
    };
    ui::get(g_dealerCat).rebuild = [](ui::Menu& m) {
        auto& cats = models::categories(models::VEHICLES);
        if (g_curCat < 0 || g_curCat >= int(cats.size())) return;
        auto& all = models::list(models::VEHICLES);
        const std::string f = util::lower(ui::get(g_dealerCat).filter);
        std::vector<uint64_t> seen;
        for (int i : cats[size_t(g_curCat)].items) {
            const models::Model& md = all[size_t(i)];
            if (!md.setup.empty() || md.state < 0 || std::find(seen.begin(), seen.end(), md.key) != seen.end()) continue;
            const std::string pretty = models::prettyName(md.name);
            if (!f.empty() && util::lower(pretty).find(f) == std::string::npos) continue;
            seen.push_back(md.key);
            const int64_t price = priceOf(md);
            const int mi = i;
            m.action(pretty, util::fmt("Buy for %s: delivered beside you and kept in your garage.", homes::moneyText(price).c_str()),
                     [mi] { buy(models::list(models::VEHICLES)[size_t(mi)]); })
                .val([price] { return homes::moneyText(price); });
        }
    };
    return g_main;
}

// UI fiber. Every 1.5 s: remember where saved cars were left; take far ones out of the world; bring back near ones.
void tick(double now) {
    static double next = 0;
    if (now < next) return;
    next = now + 1.5;
    if (!g_loaded) load();
    if (g_dirty && now >= g_saveAt) { save(); g_saveAt = now + 10.0; }
    if (g_cars.empty() || jobs::busy() || !game::exists(game::me())) return;
    const Vector3 me = game::coords(game::me());
    const Vehicle mine = game::vehicle();
    for (size_t i = 0; i < g_cars.size(); ++i) {
        Car& c = g_cars[i];
        if (c.v.valid() && !game::exists(c.v)) c.v = Vehicle{};  // the game took it away: it comes back at its spot
        if (c.v.valid()) {
            if (c.v == mine) continue;
            const Vector3 p = game::coords(c.v);
            if (ENTITY::GET_ENTITY_SPEED(c.v) < 0.5f && (!c.placed || game::dist(p, c.at) > 1.0f)) {
                c.placed = true, c.at = p, c.heading = game::heading(c.v), g_dirty = true;
            }
            if (g_stay && game::dist(p, me) > 350.f && game::spawnedByKerosene(c.v)) {
                const int ci = int(i);
                jobs::post("garage", [ci] { unmake(ci); });
                return;
            }
        } else if (g_stay && c.placed && game::dist(c.at, me) < 150.f) {
            const int ci = int(i);
            const Vector3 at = c.at;
            const float hd = c.heading;
            jobs::post("garage", [ci, at, hd] { make(ci, at, hd); });
            return;  // one a tick
        }
    }
}

std::string lab(const std::string& sub, const std::string& arg) {
    if (!g_loaded) load();
    if (sub == "list") {
        std::string out;
        for (size_t i = 0; i < g_cars.size(); ++i)
            out += util::fmt("[%zu] %s %s parts %zu placed %d at %.0f,%.0f in world %d; ", i, g_cars[i].name.c_str(), modelName(g_cars[i].key).c_str(),
                             g_cars[i].items.size(), g_cars[i].placed ? 1 : 0, g_cars[i].at.x, g_cars[i].at.y, g_cars[i].v.valid() && game::exists(g_cars[i].v) ? 1 : 0);
        return out.empty() ? "empty" : out;
    }
    if (sub == "save") { saveCurrent(arg); return "saving"; }
    if (sub == "getin") {
        const int i = atoi(arg.c_str());
        if (i < 0 || i >= int(g_cars.size()) || !game::exists(g_cars[size_t(i)].v)) return "not in the world";
        PED::SET_PED_INTO_VEHICLE(game::me(), g_cars[size_t(i)].v, -1);
        return "in";
    }
    if (sub == "getout") { TASK::TASK_LEAVE_VEHICLE(game::me(), game::vehicle(), 0, Entity{}, 0, 0); return "out"; }
    if (sub == "bring") { bringHere(atoi(arg.c_str())); return "bringing"; }
    if (sub == "buy") {
        for (const models::Model& m : models::list(models::VEHICLES))
            if (m.name == arg && m.setup.empty()) { buy(m); return util::fmt("buying %s for %lld", arg.c_str(), (long long)priceOf(m)); }
        return "no such model";
    }
    if (sub == "price") {
        for (const models::Model& m : models::list(models::VEHICLES))
            if (m.name == arg) return util::fmt("%s (%s): %lld", arg.c_str(), m.category.c_str(), (long long)priceOf(m));
        return "no such model";
    }
    return "garage list|save NAME|bring N|buy MODEL|price MODEL";
}

}  // namespace garage
