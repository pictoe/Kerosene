// Kerosene - Animations: every scenario animation set in the game, played on you or on peds around you.
//
// GTA VI plays its ambient and player animations through scenarios: a scenario info (data/scenario/info/*.zmt,
// keyed by name hash) picks conditional anim groups (data/scenario/conditionalanims) that play the clip
// dictionaries in anim.rpf. The list below is generated from those files, and each entry is labelled from the
// clip dictionaries it plays ("ambient@scenarios@stand@dance@techno@..." -> Dance / "Techno ..."). Individual
// clips can't be played on their own in this build: the clip-playing native takes a script object whose layout
// is reflection-driven (see CHANGELOG), so scenarios are the way in.
//
// Translations (0.10.0): animation and group names in the selected language, by xuanwoa (github.com/xuanwoa, pull
// request #15).
#include "kerosene.h"

namespace anims {
namespace {
struct AnimEntry { uint32_t hash; uint8_t group; const char* name; };
#include "animations_data.inc"
const int kCount = int(sizeof(kAnims) / sizeof(kAnims[0]));
const int kGroupCount = int(sizeof(kGroups) / sizeof(kGroups[0]));

int g_groupMenu = -1, g_group = 0, g_searchMenu = -1, g_quickMenu = -1;
int g_target = 0;   // 0 you, 1 nearest ped, 2 everyone nearby, 3 the NPC Inspector's ped
int g_method = 0;   // 0 in place, 1 at your position
bool g_enter = true;
uint32_t g_last = 0;
std::string g_lastName;
const std::vector<std::string> kTargets = {"You", "Nearest Ped", "Everyone Nearby", "Inspected Ped"};
const std::vector<std::string> kMethods = {"In Place", "At Your Position"};

void playOn(const Ped& p, uint32_t h) {
    if (!game::exists(p)) return;
    TASK::CLEAR_PED_TASKS(p, TRUE, FALSE);
    if (g_method == 0) {
        TASK::TASK_START_SCENARIO_IN_PLACE_HASH(p, h, -1, g_enter ? TRUE : FALSE, 0, -1.0f, FALSE);
    } else {
        Vector3 c = game::coords(p);
        TASK::TASK_START_SCENARIO_AT_POSITION(p, h, c, game::heading(p), -1, FALSE, TRUE, 0, -1.0f, FALSE);
    }
}

std::vector<Ped> targets() {
    std::vector<Ped> out;
    Ped me = game::me();
    if (g_target == 0) out.push_back(me);
    else if (g_target == 3) {
        const Ped p = npc::selected();
        if (game::exists(p)) out.push_back(p);
        else util::notify("Select a ped in the NPC Inspector first");
    } else {
        std::vector<Ped> around = game::nearbyPeds(25.f, 32);
        for (const Ped& p : around) {
            if (p == me || !PED::IS_PED_HUMAN(p)) continue;
            out.push_back(p);
            if (g_target == 1) break;
        }
        if (out.empty()) util::notify("No peds nearby");
    }
    return out;
}

void play(uint32_t h, const std::string& name) {
    g_last = h;
    g_lastName = name;
    for (const Ped& p : targets()) {
        if (g_target == 3) {  // or the street's own reactions end it
            PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(p, TRUE);
            PED::SET_PED_KEEP_TASK(p, TRUE);
        }
        playOn(p, h);
    }
}

void stop() {
    Ped me = game::me();
    if (g_target == 0) TASK::CLEAR_PED_TASKS(me, TRUE, FALSE);
    else if (g_target == 3) {
        if (game::exists(npc::selected())) TASK::CLEAR_PED_TASKS(npc::selected(), TRUE, FALSE);
    } else
        for (const Ped& p : game::nearbyPeds(25.f, 32))
            if (p != me) TASK::CLEAR_PED_TASKS(p, TRUE, FALSE);
}

// 0.12.1: a search matches the name and group as the menu shows them too, not only the English (in Polish, Chinese
// and the rest the names are translated, and a search in that language found nothing).
bool matches(const AnimEntry& a, const std::string& f) {
    if (f.empty()) return true;
    auto has = [&f](const std::string& s) { return util::lower(s).find(f) != std::string::npos; };
    const char* g = kGroups[a.group];
    return has(a.name) || has(g) || has(i18n::nameHash("animation", a.hash, a.name)) || has(i18n::name("category", g, g));
}

void addItems(ui::Menu& m, int group, const std::string& filter) {
    const std::string f = util::lower(filter);
    for (int i = 0; i < kCount; ++i) {
        const AnimEntry& a = kAnims[i];
        if (group >= 0 && a.group != group) continue;
        if (!matches(a, f)) continue;
        const uint32_t h = a.hash;
        const std::string name = i18n::nameHash("animation", a.hash, a.name);
        const std::string group = i18n::name("category", kGroups[a.group], kGroups[a.group]);
        m.action(name, util::fmt("%s. Scenario 0x%08X.", group.c_str(), h), [h, name] { play(h, name); })
            .val([h] { return h == g_last ? i18n::tr("Playing") : std::string(); });
    }
}

// Quick Emotes (2026-12-14): the everyday ones (men and women both), one press away, plus your own picks
// (Add Last Played, kept in Kerosene\quick_emotes.txt as hash|name).
struct Quick { uint32_t hash; const char* name; };
const Quick kQuick[] = {
    {0x03F4C5C7u, "Arms Crossed"},   {0x739EC644u, "Cheer"},           {0x2D4B22B4u, "Dance: Hip-Hop"},
    {0x562CB17Du, "Dance: Latin"},   {0x7801796Bu, "Dance: Rock"},      {0xA1D77BBFu, "Sit on the Ground"},
    {0x780C425Au, "Sit on the Curb"}, {0xC244946Du, "Lie Down"},        {0x9074D356u, "Lie Down With Your Phone"},
    {0xCC094284u, "Sit and Drink"},  {0x6DD7B1BDu, "Sit and Smoke"},    {0xEF7C9ECAu, "Yoga"},
    {0x30CF8238u, "Sit-Ups"},        {0xA6E5EC27u, "Lean on a Post"},
};
std::vector<std::pair<uint32_t, std::string>> g_mine;
bool g_mineRead = false;
std::wstring minePath() { return util::dataDir() + L"quick_emotes.txt"; }
void readMine() {
    if (g_mineRead) return;
    g_mineRead = true;
    for (const std::string& l : util::readLines(minePath())) {
        const std::vector<std::string> f = util::split(util::trim(l), '|');
        if (f.size() >= 2 && !f[0].empty() && f[0][0] != '#') g_mine.push_back({uint32_t(strtoul(f[0].c_str(), nullptr, 16)), f[1]});
    }
}
void writeMine() {
    std::string out = "# Kerosene Quick Emotes you added: scenario hash|name\n";
    for (const auto& e : g_mine) out += util::fmt("%08X|%s\n", e.first, e.second.c_str());
    util::writeFile(minePath(), out);
}
// Always on you (whatever Play On says), in place, with its intro.
void playMe(uint32_t h, const std::string& name) {
    const Ped me = game::me();
    if (!game::exists(me)) return;
    g_last = h, g_lastName = name;
    TASK::CLEAR_PED_TASKS(me, TRUE, FALSE);
    TASK::TASK_START_SCENARIO_IN_PLACE_HASH(me, h, -1, TRUE, 0, -1.0f, FALSE);
}

void search(int menuId) {
    ui::textInput("Search animations (e.g. dance, smoke, sit, phone):", ui::get(menuId).filter, [menuId](const std::string& s) {
        ui::get(menuId).filter = s;
        ui::refresh();
    });
}
}  // namespace

void playOnInspected() { g_target = 3; }

int menuId() {
    static const int id = ui::create("Animations", "animations");
    return id;
}

// Simulator only: how many animations a search finds.
int testSearchCount(const char* q) {
    const std::string f = util::lower(q);
    int n = 0;
    for (int i = 0; i < kCount; ++i) n += matches(kAnims[i], f) ? 1 : 0;
    return n;
}

int buildMenu() {
    const int id = menuId();
    g_groupMenu = ui::create("Animations", "anim_group");
    g_searchMenu = ui::create("Search Animations", "anim_search");
    g_quickMenu = ui::create("Quick Emotes", "anim_quick");
    ui::get(g_quickMenu).rebuild = [](ui::Menu& m) {
        readMine();
        m.action("Stop", "Stop the emote.", [] { TASK::CLEAR_PED_TASKS(game::me(), TRUE, FALSE); });
        for (const Quick& q : kQuick) {
            const uint32_t h = q.hash;
            const std::string name = q.name;
            m.action(name, "Plays on you.", [h, name] { playMe(h, name); }).val([h] { return h == g_last ? i18n::tr("Playing") : std::string(); });
        }
        for (size_t i = 0; i < g_mine.size(); ++i) {
            const uint32_t h = g_mine[i].first;
            const std::string name = g_mine[i].second;
            m.action(name, "One you added. Plays on you.", [h, name] { playMe(h, name); }).val([h] { return h == g_last ? i18n::tr("Playing") : std::string(); });
        }
        m.action("Add Last Played", "Puts the animation you played last (from any list) on this page.", [] {
            if (!g_last) return util::notify("Play an animation first");
            for (const auto& e : g_mine) if (e.first == g_last) return util::notify("Already here");
            g_mine.push_back({g_last, g_lastName.empty() ? util::fmt("Scenario %08X", g_last) : g_lastName});
            writeMine();
            ui::refresh();
        });
        if (!g_mine.empty())
            m.action("Remove the Last Added", "Takes your newest pick off this page.", [] { g_mine.pop_back(); writeMine(); ui::refresh(); });
    };

    ui::get(id).rebuild = [](ui::Menu& m) {
        m.action("Stop Animation", "End the current animation (on whoever \"Play On\" points at).", [] { stop(); });
        m.link("Quick Emotes", g_quickMenu, "Dance, sit, lie down, cheer, yoga... and your own picks.");
        m.list("Play On", &g_target, kTargets, "Who plays the animation you pick.");
        m.list("Method", &g_method, kMethods, "In place plays where they stand; At Your Position anchors the scenario there.");
        m.toggle("Enter Animation", &g_enter, "Play the scenario's intro (sitting down, lighting up...) instead of snapping into it.");
        m.action("Replay Last", "Play the last animation again.", [] {
            if (!g_last) return util::notify("Nothing played yet");
            play(g_last, g_lastName);
        }).val([] { return g_lastName.empty() ? std::string("-") : g_lastName; });
        m.action("Random Animation", "Something different every time (people animations only).", [] {
            int tries = 0, i;
            do { i = rand() % kCount; } while (std::string(kGroups[kAnims[i].group]) == "Animals" && ++tries < 50);
            const std::string name = i18n::nameHash("animation", kAnims[i].hash, kAnims[i].name);
            play(kAnims[i].hash, name);
            util::notify("%s", name.c_str());
        });
        m.link("Search All Animations", g_searchMenu, "Find an animation by name: dance, smoke, sit, lean, phone, workout...");
        for (const auto& o : npc::ownScenarios()) {  // Kerosene\\scenarios.txt and addons
            const uint32_t h = o.second;
            const std::string name = o.first;
            m.action(name, "From scenarios.txt or an addon.", [h, name] { play(h, name); });
        }
        for (int g = 0; g < kGroupCount; ++g) {
            int n = 0;
            for (int i = 0; i < kCount; ++i) n += kAnims[i].group == g;
            if (!n) continue;
            const int gi = g;
            m.link(kGroups[g], g_groupMenu, util::fmt("%d animations.", n), [gi] { g_group = gi; ui::get(g_groupMenu).filter.clear(); })
                .val([n] { return util::fmt("%d", n); });
        }
        m.info("Animations", "Scenario animation sets in the game's data (people and animals).", [] { return util::fmt("%d", kCount); });
    };
    ui::get(g_groupMenu).rebuild = [](ui::Menu& m) {
        if (g_group < 0 || g_group >= kGroupCount) return;
        m.title = i18n::name("category", kGroups[g_group], kGroups[g_group]);
        m.action("Stop Animation", "End the current animation.", [] { stop(); });
        m.action(util::fmt("Search in %s", i18n::tr(m.title).c_str()), "Filter by name.", [] { search(ui::currentMenu()); });
        if (!m.filter.empty()) m.action("Clear Search", "Show the whole group.", [] { ui::get(ui::currentMenu()).filter.clear(); ui::refresh(); });
        addItems(m, g_group, m.filter);
    };
    ui::get(g_searchMenu).rebuild = [](ui::Menu& m) {
        m.action("Search...", "Type part of a name.", [] { search(g_searchMenu); })
            .val([] { return ui::get(g_searchMenu).filter.empty() ? i18n::tr("(type)") : "\"" + ui::get(g_searchMenu).filter + "\""; });
        m.action("Stop Animation", "End the current animation.", [] { stop(); });
        if (ui::get(g_searchMenu).filter.empty()) return;
        addItems(m, -1, m.filter);
    };
    return id;
}

}  // namespace anims
