// Kerosene - Businesses (2026-12-15): buy the places on the map (shops, restaurants, gas stations, motels, clubs,
// barbers, garages...) and they pay you every in-game day. The game has no business you can own in free roam
// (GAME-INTERNALS.md 7), so this is our own: the places come from Kerosene\locations.txt (named, with their district),
// prices and income are ours, steady per place. Income is paid at midnight (game clock) into BuckMe; what BuckMe can't
// hold waits under Uncollected. Kept in Kerosene\businesses.ini: own.<id>=1, paid.<id>, uncollected, lastday.
#include "kerosene.h"

#include <algorithm>
#include <cmath>

namespace biz {
namespace {

struct Place {
    std::string id, name, district, region, category;
    Vector3 at{};
    int64_t price = 0, income = 0;
    int blip = 0;
};
std::vector<Place> g_all;
std::vector<std::string> g_cats;
bool g_loaded = false;
util::Ini g_ini;
int g_main = -1, g_mine = -1, g_sale = -1, g_cat = -1, g_page = -1;
int g_cur = -1, g_curCat = 0;
int g_lastHour = -1;

struct Band { const char* cat; const char* shown; int64_t lo, hi; };
// price range per category; income is price / 40 a day (paid back in about 40 in-game days, ~32 hours of play)
const Band kBands[] = {
    {"Gas Stations", "Gas Stations", 350000, 750000},
    {"Food & Drink", "Restaurants & Bars", 120000, 480000},
    {"Shops", "Shops", 90000, 420000},
    {"Hotels & Motels", "Hotels & Motels", 400000, 1250000},
    {"Entertainment & Leisure", "Clubs & Venues", 250000, 950000},
    {"Services", "Services", 80000, 320000},
};
const Band* bandOf(const std::string& c) {
    for (const Band& b : kBands)
        if (c == b.cat) return &b;
    return nullptr;
}
// Not businesses: parks, landmarks, signs and the like that the community list files under these categories.
bool notABusiness(const std::string& name) {
    static const char* kSkip[] = {"park", "memorial", "statue", "sign", "beach", "trail", "church", "school", "stadium", "monument",
                                  "fountain", "garden", "lake", "river", "pier", "marina", "zoo", "museum", "library", "cemetery", "hospital"};
    const std::string n = util::lower(name);
    for (const char* k : kSkip)
        if (n.find(k) != std::string::npos) return true;
    return false;
}
std::string unquote(std::string s) {
    s = util::trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return s;
}
std::wstring iniPath() { return util::dataDir() + L"businesses.ini"; }
void saveIni() { g_ini.save(iniPath(), "Kerosene: your businesses (Businesses page). own.<place id>=1, paid.<id>: price paid, uncollected: income BuckMe couldn't hold"); }
bool owned(const Place& p) { return g_ini.geti("own." + p.id, 0) == 1; }

void load() {
    g_loaded = true;
    g_all.clear(), g_cats.clear();
    g_ini.load(iniPath());
    for (const std::string& raw : util::readLines(util::dataDir() + L"locations.txt")) {
        const std::string l = util::trim(raw);
        if (l.empty() || l[0] == '#') continue;
        const std::vector<std::string> f = util::split(l, '|');
        if (f.size() < 9) continue;
        const Band* b = bandOf(util::trim(f[6]));
        if (!b) continue;
        Place p;
        p.id = util::trim(f[0]), p.region = util::trim(f[4]), p.district = util::trim(f[5]), p.category = b->cat, p.name = unquote(f[8]);
        if (p.name.empty() || notABusiness(p.name)) continue;
        p.at = game::vec(strtof(f[1].c_str(), nullptr), strtof(f[2].c_str(), nullptr), strtof(f[3].c_str(), nullptr));
        const uint32_t h = util::joaat(p.name.c_str());
        const int64_t raw2 = b->lo + int64_t(double(h % 1000) / 999.0 * double(b->hi - b->lo));
        p.price = (raw2 + 2500) / 5000 * 5000;
        p.income = (p.price / 40 + 50) / 100 * 100;
        if (std::find(g_cats.begin(), g_cats.end(), p.category) == g_cats.end()) g_cats.push_back(p.category);
        g_all.push_back(p);
    }
    std::sort(g_all.begin(), g_all.end(), [](const Place& a, const Place& b) { return a.district != b.district ? a.district < b.district : a.name < b.name; });
    util::log("businesses: %zu places for sale or owned", g_all.size());
}

std::string shownCat(const std::string& c) {
    const Band* b = bandOf(c);
    return b ? b->shown : c;
}
int64_t dailyTotal() {
    int64_t t = 0;
    for (const Place& p : g_all) t += owned(p) ? p.income : 0;
    return t;
}
int64_t uncollected() { return _atoi64(g_ini.get("uncollected", "0").c_str()); }

// Into BuckMe up to its cap; the rest waits. True if anything went in.
bool deposit(int64_t amount) {
    int64_t bal[4] = {};
    if (wallet::balances(bal) != wallet::Result::Ok) {
        g_ini.set("uncollected", std::to_string(uncollected() + amount)), saveIni();
        return false;
    }
    const int64_t room = std::max<int64_t>(0, wallet::kBuckMeCap - bal[1]);
    const int64_t in = std::min(room, amount);
    if (in > 0) homes::refundBank(in);
    g_ini.set("uncollected", std::to_string(uncollected() + (amount - in)));
    saveIni();
    return in > 0;
}

void payday() {
    const int64_t total = dailyTotal();
    if (total <= 0) return;
    int n = 0;
    for (const Place& p : g_all) n += owned(p) ? 1 : 0;
    deposit(total);
    if (n == 1) util::notify("Your business made %s today (BuckMe)", homes::moneyText(total).c_str());
    else util::notify("Your %d businesses made %s today (BuckMe)", n, homes::moneyText(total).c_str());
    util::log("businesses: payday %lld from %d, uncollected now %lld", (long long)total, n, (long long)uncollected());
}

void updateBlips() {
    if (!engine::blips::available()) return;
    for (Place& p : g_all) {
        const bool want = owned(p);
        if (p.blip && !engine::blips::exists(p.blip)) p.blip = 0;
        if (!want) { if (p.blip) engine::blips::remove(p.blip), p.blip = 0; continue; }
        if (!p.blip) {
            p.blip = engine::blips::addAt(toVec3(p.at), util::joaat("blip_style_safehouse"));
            engine::blips::setIcon(p.blip, util::joaat("blip_app_property"));
            engine::blips::setScale(p.blip, 0.8f);
        }
    }
}

void buy(int i) {
    jobs::post("Buying a business", [i] {
        Place& p = g_all[size_t(i)];
        if (owned(p)) return util::notify("You already own it");
        std::string how;
        if (!homes::charge(p.price, &how)) return util::notify("Can't buy %s: %s", p.name.c_str(), how.c_str());
        g_ini.seti("own." + p.id, 1), g_ini.set("paid." + p.id, std::to_string(p.price)), saveIni();
        util::notify("You own %s (%s, %s). It pays %s a day.", p.name.c_str(), homes::moneyText(p.price).c_str(), how.c_str(), homes::moneyText(p.income).c_str());
        updateBlips();
        ui::refresh();
    });
}
void sell(int i) {
    jobs::post("Selling a business", [i] {
        Place& p = g_all[size_t(i)];
        if (!owned(p)) return;
        const int64_t back = _atoi64(g_ini.get("paid." + p.id, std::to_string(p.price)).c_str()) * 70 / 100;
        g_ini.set("own." + p.id, ""), g_ini.set("paid." + p.id, ""), saveIni();
        deposit(back);
        util::notify("Sold %s: %s back to BuckMe", p.name.c_str(), homes::moneyText(back).c_str());
        updateBlips();
        ui::refresh();
    });
}
void goTo(int i) {
    if (PLAYER::GET_PLAYER_WANTED_LEVEL(game::me()) > 0) return util::notify("Lose the police first");
    teleport::Request r;
    r.to = g_all[size_t(i)].at;
    r.mode = teleport::Mode::Ground;
    r.label = g_all[size_t(i)].name;
    if (!teleport::go(r)) return;
    // The ground probe answers the highest surface, often the roof: once there, step down to the street out front (the
    // nearest road node, which only loads near you), on the place's side of the road.
    const Vector3 place = g_all[size_t(i)].at;
    jobs::post("Out front", [place] {
        for (int k = 0; k < 100 && game::dist(game::coords(game::me()), place) > 40.f; ++k) WAIT(100);
        WAIT(800);
        alignas(16) float pos[8] = {};
        alignas(16) float hdg[4] = {};
        Vector3 probe = place;
        probe.z = game::coords(game::me()).z;  // the place's own height is 0 (unknown) in locations.txt
        const bool node = PATHFIND::GET_CLOSEST_VEHICLE_NODE_WITH_HEADING(probe, reinterpret_cast<Any>(pos), reinterpret_cast<Any>(hdg), 1, 3.0f, FALSE) != FALSE;
        const float dx = place.x - pos[0], dy = place.y - pos[1], d = std::hypot(dx, dy);
        util::log("businesses: road node %d at (%.1f, %.1f, %.1f), %.1f m from the place", node ? 1 : 0, pos[0], pos[1], pos[2], d);
        if (!node || !std::isfinite(d) || d > 80.f || pos[2] == 0.f) return;
        const float step = std::min(5.0f, d * 0.6f);
        const Vector3 at = game::vec(pos[0] + (d > 0.1f ? dx / d * step : 0.f), pos[1] + (d > 0.1f ? dy / d * step : 0.f), pos[2] + 1.0f);
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(game::mover(), at, FALSE, FALSE, FALSE, -1.0f);
        ENTITY::SET_ENTITY_HEADING(game::mover(), std::atan2(-dx, dy));
        util::log("businesses: out front at (%.1f, %.1f, %.1f), %.1f m from the place", at.x, at.y, at.z, d - step);
    });
}

void placePage(ui::Menu& m) {
    if (g_cur < 0 || g_cur >= int(g_all.size())) return;
    const int i = g_cur;
    const Place& p = g_all[size_t(i)];
    m.title = p.name;
    m.info("What It Is", shownCat(p.category), [i] { return shownCat(g_all[size_t(i)].category); });
    m.info("Where", p.region, [i] {
        const float d = game::dist(game::coords(game::me()), g_all[size_t(i)].at);
        return util::fmt("%s, %.1f km", g_all[size_t(i)].district.c_str(), d / 1000.f);
    });
    m.info("Pays", "Every in-game day at midnight, into BuckMe.", [i] { return homes::moneyText(g_all[size_t(i)].income) + " a day"; });
    m.action("Go There", "Free fast travel to it. Places come from a community map and are approximate.", [i] { goTo(i); });
    if (!owned(p))
        m.action("Buy", "Paid from pocket cash when it covers it, else from BuckMe.", [i] { buy(i); }).val([i] { return homes::moneyText(g_all[size_t(i)].price); });
    else
        m.action("Sell", "70% of what you paid, into BuckMe. It stops paying.", [i] { sell(i); })
            .val([i] { return homes::moneyText(_atoi64(g_ini.get("paid." + g_all[size_t(i)].id, "0").c_str()) * 70 / 100); });
}

}  // namespace

int buildMenu() {
    g_main = ui::create("Businesses", "biz");
    g_mine = ui::create("My Businesses", "biz");
    g_sale = ui::create("Businesses For Sale", "biz");
    g_cat = ui::create("Businesses For Sale", "biz");
    g_page = ui::create("Business", "biz");

    ui::get(g_main).rebuild = [](ui::Menu& m) {
        if (!g_loaded) load();
        if (g_all.empty()) { m.info("No places", "Kerosene\\locations.txt is missing or has no shops, restaurants or gas stations."); return; }
        int n = 0;
        for (const Place& p : g_all) n += owned(p) ? 1 : 0;
        m.info("Income", "What your businesses pay each in-game day, at midnight.", [] { return homes::moneyText(dailyTotal()) + " a day"; });
        if (uncollected() > 0)
            m.action("Collect", "Income BuckMe couldn't hold when it was paid (BuckMe has a cap).", [] {
                const int64_t u = uncollected();
                g_ini.set("uncollected", "0"), saveIni();
                deposit(u);
                util::notify(uncollected() > 0 ? "BuckMe is full: %s still waiting" : "Collected", homes::moneyText(uncollected()).c_str());
                ui::refresh();
            }).val([] { return homes::moneyText(uncollected()); });
        m.link("My Businesses", g_mine, "The places you own.").val([n] { return std::to_string(n); });
        m.link("For Sale", g_sale, "Shops, restaurants and bars, gas stations, motels, clubs, services.");
    };
    ui::get(g_mine).rebuild = [](ui::Menu& m) {
        bool any = false;
        for (int i = 0; i < int(g_all.size()); ++i) {
            if (!owned(g_all[size_t(i)])) continue;
            any = true;
            m.link(g_all[size_t(i)].name, g_page, shownCat(g_all[size_t(i)].category) + ", " + g_all[size_t(i)].district, [i] { g_cur = i; })
                .val([i] { return homes::moneyText(g_all[size_t(i)].income) + "/day"; });
        }
        if (!any) m.info("None yet", "Buy one under For Sale.");
    };
    ui::get(g_sale).rebuild = [](ui::Menu& m) {
        for (size_t c = 0; c < g_cats.size(); ++c) {
            int n = 0;
            for (const Place& p : g_all) n += p.category == g_cats[c] && !owned(p) ? 1 : 0;
            const int ci = int(c);
            const Band* b = bandOf(g_cats[c]);
            m.link(shownCat(g_cats[c]), g_cat, util::fmt("%d places, %s to %s.", n, homes::moneyText(b->lo).c_str(), homes::moneyText(b->hi).c_str()),
                   [ci] { g_curCat = ci; ui::get(g_cat).filter.clear(); })
                .val([n] { return std::to_string(n); });
        }
    };
    ui::get(g_cat).rebuild = [](ui::Menu& m) {
        if (g_curCat < 0 || g_curCat >= int(g_cats.size())) return;
        m.title = shownCat(g_cats[size_t(g_curCat)]);
        m.action("Search...", "Find by name or district.", [] {
            ui::textInput("Search places:", ui::get(g_cat).filter, [](const std::string& s) { ui::get(g_cat).filter = s; ui::refresh(); });
        });
        const std::string f = util::lower(ui::get(g_cat).filter);
        for (int i = 0; i < int(g_all.size()); ++i) {
            const Place& p = g_all[size_t(i)];
            if (p.category != g_cats[size_t(g_curCat)] || owned(p)) continue;
            if (!f.empty() && util::lower(p.name).find(f) == std::string::npos && util::lower(p.district).find(f) == std::string::npos) continue;
            m.link(p.name, g_page, p.district + ". Pays " + homes::moneyText(p.income) + " a day.", [i] { g_cur = i; })
                .val([i] { return homes::moneyText(g_all[size_t(i)].price); });
        }
    };
    ui::get(g_page).rebuild = placePage;
    return g_main;
}

// UI fiber: payday when the game clock passes midnight (sleeping through it counts); blips for what you own.
void tick(double now) {
    static double next = 0;
    if (now < next) return;
    next = now + 2.0;
    if (!g_loaded) load();
    static double blipsAt = 0;
    if (now - blipsAt > 10.0) blipsAt = now, updateBlips();
    const int h = CLOCK::GET_CLOCK_HOURS();
    if (g_lastHour >= 0 && h < g_lastHour && !jobs::busy()) payday();
    g_lastHour = h;
}

std::string lab(const std::string& sub, const std::string& arg) {
    if (!g_loaded) load();
    if (sub == "count") {
        std::string out = util::fmt("%zu places:", g_all.size());
        for (const std::string& c : g_cats) {
            int n = 0;
            for (const Place& p : g_all) n += p.category == c;
            out += util::fmt(" %s %d", c.c_str(), n);
        }
        return out;
    }
    if (sub == "find") {
        for (int i = 0; i < int(g_all.size()); ++i)
            if (util::lower(g_all[size_t(i)].name).find(util::lower(arg)) != std::string::npos)
                return util::fmt("%s %s (%s) %lld pays %lld", g_all[size_t(i)].id.c_str(), g_all[size_t(i)].name.c_str(), g_all[size_t(i)].district.c_str(),
                                 (long long)g_all[size_t(i)].price, (long long)g_all[size_t(i)].income);
        return "none";
    }
    auto byId = [&](const std::string& id) {
        for (int i = 0; i < int(g_all.size()); ++i)
            if (g_all[size_t(i)].id == id) return i;
        return -1;
    };
    if (sub == "buy") { const int i = byId(arg); if (i < 0) return "no such id"; buy(i); return "buying"; }
    if (sub == "sell") { const int i = byId(arg); if (i < 0) return "no such id"; sell(i); return "selling"; }
    if (sub == "go") { const int i = byId(arg); if (i < 0) return "no such id"; goTo(i); return "going"; }
    if (sub == "payday") { payday(); return util::fmt("paid %lld, uncollected %lld", (long long)dailyTotal(), (long long)uncollected()); }
    return "biz count|find NAME|buy ID|sell ID|go ID|payday";
}

}  // namespace biz
