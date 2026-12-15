// Kerosene - Gameplay Tweaks (2026-12-14): the in-between settings players ask for, between the game's own and
// Player's all-or-nothing switches (Never Wanted, Infinite Stamina).
//  * Police: how quickly they want you (SET_WANTED_LEVEL_DIFFICULTY), the most stars a chase can reach, and car bumps
//    not counting as crimes (SET_VEHICLE_INFLUENCES_WANTED_LEVEL off on the car you're in).
//  * Stamina: how fast running tires you and how fast it comes back (_SET_STAMINA_DEPLETION / RECHARGE_MULTIPLIER).
// Kept in Kerosene\tweaks.ini; put on again after a character swap or a load (tick, every 3 s).
#include "kerosene.h"

#include <algorithm>

namespace tweaks {
namespace {

const std::vector<std::string> kPoliceNames = {"Relaxed", "Normal", "Strict"};
const float kPoliceDifficulty[] = {0.35f, 1.0f, 1.75f};
const std::vector<std::string> kStarNames = {"1", "2", "3", "4", "5"};
const std::vector<std::string> kTireNames = {"Never", "Much Less", "Less", "Normal", "More"};
const float kTire[] = {0.0f, 0.25f, 0.5f, 1.0f, 1.5f};
const std::vector<std::string> kBackNames = {"Normal", "Faster", "Much Faster"};
const float kBack[] = {1.0f, 2.0f, 4.0f};

int g_police = 1, g_stars = 4, g_tire = 3, g_back = 0;
bool g_bumps = false, g_loaded = false, g_downOn = false;
// Knocked down instead of dying: 0 up, 1 down
int g_down = 0;
double g_downUntil = 0;
Ped g_helper;
util::Ini g_ini;
Vehicle g_bumpCar;
Ped g_appliedTo;

std::wstring path() { return util::dataDir() + L"tweaks.ini"; }
void load() {
    g_loaded = true;
    g_ini.load(path());
    g_police = std::clamp(g_ini.geti("police", 1), 0, 2);
    g_stars = std::clamp(g_ini.geti("most_stars", 5) - 1, 0, 4);
    g_tire = std::clamp(g_ini.geti("stamina_use", 3), 0, 4);
    g_back = std::clamp(g_ini.geti("stamina_back", 0), 0, 2);
    g_bumps = g_ini.geti("bumps_dont_count", 0) == 1;
    g_downOn = g_ini.geti("knocked_down", 0) == 1;
}
void save() {
    g_ini.seti("police", g_police);
    g_ini.seti("most_stars", g_stars + 1);
    g_ini.seti("stamina_use", g_tire);
    g_ini.seti("stamina_back", g_back);
    g_ini.seti("bumps_dont_count", g_bumps ? 1 : 0);
    g_ini.seti("knocked_down", g_downOn ? 1 : 0);
    g_ini.save(path(), "Kerosene: Gameplay Tweaks. police 0 relaxed 1 normal 2 strict; most_stars 1-5; stamina_use 0 never .. 3 normal 4 more; stamina_back 0-2");
}

void applyPolice() {
    const Ped p = game::me();
    if (!game::exists(p)) return;
    if (g_police == 1) PLAYER::RESET_WANTED_LEVEL_DIFFICULTY(p);
    else PLAYER::SET_WANTED_LEVEL_DIFFICULTY(p, kPoliceDifficulty[g_police]);
}
void applyStars() {
    // Never Wanted (Player) holds the cap at 0 itself: leave it alone while that's on
    if (PLAYER::GET_MAX_WANTED_LEVEL() == 0) return;
    PLAYER::SET_MAX_WANTED_LEVEL(g_stars + 1);
}
void applyStamina() {
    const Ped p = game::me();
    if (!game::exists(p)) return;
    PED::_SET_STAMINA_DEPLETION_MULTIPLIER(p, kTire[g_tire]);
    PED::_SET_STAMINA_RECHARGE_MULTIPLIER(p, kBack[g_back]);
}
void changed() {
    save();
    applyPolice();
    applyStars();
    applyStamina();
    g_bumpCar = Vehicle{};
}

// ---- knocked down instead of dying (off unless switched on) ----
constexpr uint32_t kLieHurt = 0xF96C7EA6u;   // Lying Down: Ground On Back Exhausted (men and women)
constexpr uint32_t kKneel = 0x0A7E6674u;     // Kneel & Squat
constexpr float kDownAt = 0.25f;             // of max health
void getUp(const Ped& me) {
    g_down = 0;
    if (!game::exists(me)) return;
    TASK::CLEAR_PED_TASKS(me, TRUE, FALSE);
    const int mx = ENTITY::GET_ENTITY_MAX_HEALTH(me, FALSE);
    ENTITY::SET_ENTITY_HEALTH(me, std::max(ENTITY::GET_ENTITY_HEALTH(me), int(mx * 0.45f)), Entity{}, FALSE, FALSE);
    ENTITY::SET_ENTITY_INVINCIBLE(me, FALSE);
    if (game::exists(g_helper)) {
        TASK::CLEAR_PED_TASKS(g_helper, TRUE, FALSE);
        TASK::TASK_FOLLOW_TO_OFFSET_OF_ENTITY(g_helper, me, game::vec(-1.0f, -0.6f, 0.f), 1.0f, -1, 0.75f, TRUE, FALSE, FALSE, FALSE, FALSE);
    }
    g_helper = Ped{};
    util::notify("Back on your feet");
}
// UI fiber, every frame.
void injuryTick(double now) {
    const Ped me = game::me();
    if (g_down) {
        if (!game::exists(me) || ENTITY::IS_ENTITY_DEAD(me)) { g_down = 0; g_helper = Ped{}; return; }
        // the helper reaching you: kneels by you and you're up sooner
        // the partner's own routine walks them off (lab 2026-12-15: a follow task lost to it, 18 m to 24 m away), so after
        // 3 s they're put kneeling beside you, as the repair jobs place them
        if (game::exists(g_helper) && g_downUntil - now < 12.0 && g_downUntil - now > 6.0) {
            const Vector3 at = game::offset(me, 0.8f, 0.3f, 0.f);
            ENTITY::SET_ENTITY_COORDS_NO_OFFSET(g_helper, game::vec(at.x, at.y, game::coords(me).z + 0.1f), FALSE, FALSE, FALSE, -1.0f);
            ENTITY::SET_ENTITY_HEADING(g_helper, game::heading(me) - 1.5708f);
            TASK::CLEAR_PED_TASKS_IMMEDIATELY(g_helper, FALSE, TRUE);
            TASK::TASK_START_SCENARIO_IN_PLACE_HASH(g_helper, kKneel, -1, TRUE, 0, -1.0f, FALSE);
            g_downUntil = now + 6.0;
            util::notify("%s is helping you up", homes::partnerLabel().c_str());
        }
        if (now >= g_downUntil) getUp(me);
        return;
    }
    if (!g_downOn || !game::exists(me) || ENTITY::IS_ENTITY_DEAD(me)) return;
    const int hp = ENTITY::GET_ENTITY_HEALTH(me), mx = ENTITY::GET_ENTITY_MAX_HEALTH(me, FALSE);
    if (mx <= 0 || hp <= 0 || hp > int(mx * kDownAt)) return;
    if (PLAYER::GET_PLAYER_WANTED_LEVEL(me) > 0 || game::vehicle().valid()) return;  // chases and cars: the game's own way
    g_down = 1;
    g_downUntil = now + 15.0;
    ENTITY::SET_ENTITY_INVINCIBLE(me, TRUE);
    TASK::CLEAR_PED_TASKS_IMMEDIATELY(me, FALSE, TRUE);
    TASK::TASK_START_SCENARIO_IN_PLACE_HASH(me, kLieHurt, -1, TRUE, 0, -1.0f, FALSE);
    g_helper = homes::partnerAround(60.f);
    if (game::exists(g_helper)) {
        TASK::CLEAR_PED_TASKS(g_helper, TRUE, FALSE);
        PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(g_helper, TRUE);
        util::notify("You're down. %s is coming", homes::partnerLabel().c_str());
    } else {
        util::notify("You're down: back up in 15 seconds");
    }
    util::log("tweaks: knocked down at health %d/%d, helper %d", hp, mx, game::exists(g_helper) ? 1 : 0);
}

}  // namespace

int buildMenu() {
    const int m = ui::create("Gameplay Tweaks", "tweaks");
    if (!g_loaded) load();
    ui::get(m)
        .list("Police", &g_police, kPoliceNames, "How quickly the police come after you. Relaxed: small things are let go and stars come slower. "
              "Strict: the opposite.", [] { changed(); })
        .list("Most Stars", &g_stars, kStarNames, "The highest wanted level a chase can reach.", [] { changed(); })
        .toggle("Car Bumps Don't Count", &g_bumps, "Knocking into cars or signs while driving isn't a crime the police care about.", [] { changed(); })
        .list("Running Tires You", &g_tire, kTireNames, "How fast running and swimming use up stamina.", [] { changed(); })
        .list("Stamina Comes Back", &g_back, kBackNames, "How fast stamina refills when you rest.", [] { changed(); })
        .toggle("Knocked Down Instead Of Dying", &g_downOn, "Badly hurt on foot, you go down for 15 seconds and get back up, instead of dying. "
                "Your partner, when nearby, runs over and helps you up sooner. Not in chases or cars; big blasts still kill.", [] { changed(); });
    return m;
}

// UI fiber: puts the settings on again after a swap or load, and on each car you get in.
void tick(double now) {
    injuryTick(now);
    static double next = 0;
    if (now < next) return;
    next = now + 3.0;
    if (!g_loaded) load();
    const Ped p = game::me();
    if (!game::exists(p)) return;
    if (p != g_appliedTo) {  // a new character (swap, load): everything once
        g_appliedTo = p;
        applyPolice();
        if (g_stars != 4) applyStars();
    }
    if (g_tire != 3 || g_back != 0) applyStamina();
    if (g_bumps) {
        const Vehicle v = game::vehicle();
        if (v.valid() && v != g_bumpCar) {
            VEHICLE::SET_VEHICLE_INFLUENCES_WANTED_LEVEL(v, FALSE);
            g_bumpCar = v;
        }
    }
}

std::string lab(const std::string& sub, const std::string& arg) {
    if (!g_loaded) load();
    const int n = atoi(arg.c_str());
    if (sub == "police") g_police = std::clamp(n, 0, 2);
    else if (sub == "stars") g_stars = std::clamp(n - 1, 0, 4);
    else if (sub == "tire") g_tire = std::clamp(n, 0, 4);
    else if (sub == "back") g_back = std::clamp(n, 0, 2);
    else if (sub == "bumps") g_bumps = n != 0;
    else if (sub == "down") g_downOn = n != 0;
    else if (sub == "hurt") {  // test: health to this many points
        ENTITY::SET_ENTITY_HEALTH(game::me(), n, Entity{}, FALSE, FALSE);
        return util::fmt("health now %d/%d", ENTITY::GET_ENTITY_HEALTH(game::me()), ENTITY::GET_ENTITY_MAX_HEALTH(game::me(), FALSE));
    }
    else if (sub != "show") return "tweaks police 0-2|stars 1-5|tire 0-4|back 0-2|bumps 0/1|show";
    if (sub != "show") changed();
    const Ped p = game::me();
    return util::fmt("police %d stars %d (game max %d) tire x%.2f (game %.2f) back x%.2f (game %.2f) bumps %d stamina %.0f/%.0f", g_police, g_stars + 1,
                     PLAYER::GET_MAX_WANTED_LEVEL(), kTire[g_tire], PED::_GET_STAMINA_DEPLETION_MULTIPLIER(p), kBack[g_back],
                     PED::_GET_STAMINA_RECHARGE_MULTIPLIER(p), g_bumps ? 1 : 0, PED::_GET_PED_STAMINA(p), PED::_GET_PED_MAX_STAMINA(p));
}

}  // namespace tweaks
