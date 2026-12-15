// Kerosene (local build) - Character Creator. Not part of upstream Kerosene.
//
// Jason's and Lucia's face, skin tone, eyes, lashes, teeth and body mixed from any adult character in the game.
// The parts on offer come from Kerosene\creator-catalog.tsv (written by creator_research.cpp): every piece each model
// wears, by MetaPed category. A part goes on the way the Wardrobe puts a piece on any ped (metaped.cpp: the game builds
// the piece's key for this body, loads it, and puts it on with its own script command), and the part it replaces in
// that category comes off. Only parts the game has a version of for the lead's body are listed.
//
// Kept on: the game builds a lead's look again on its own (a safe house, a respawn, a cutscene, a change of clothes).
// Twice a second the creator looks at the lead you play and at every ped of Jason's or Lucia's model around you
// (cutscenes use their own copy of the lead) and puts back whatever part the game took away.
//
// Hair, hair colour, brows, facial hair, makeup, nails and tattoos are the game's own wardrobe items: they're picked on
// the Wardrobe's Hair & Body page, which the game itself keeps on in cutscenes. Face shape, body and height: Body Shape.
//
// Kerosene\creator.ini: the parts picked per lead ("lucia.heads=ITEM"), the parts they had before ("lucia.orig.heads"),
// and saved looks ("look.NAME.lucia.heads=ITEM", names in "looks=").
//
// Kerosene\creator-test.run: a self-test on the lead you play (a few parts per category on and off again, then the
// keep-on path), written to Kerosene\creator-test.log; the file becomes creator-test.done.
#include "kerosene.h"

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace wardrobe { int hairBodyMenu(); }
namespace bodyshape { int rootMenu(); }

namespace creator {
namespace {

constexpr uint64_t kLeadKey[2] = {0xFBF1DAE41545B75Dull, 0x6B13B6B43F959856ull};  // Jason, Lucia
const char* const kLeadName[2] = {"Jason", "Lucia"};
const char* const kLeadId[2] = {"jason", "lucia"};

struct Slot { const char* label; const char* cat; const char* desc; };
const Slot kSlots[] = {
    {"Face", "heads", "The whole face and head: bone structure, nose, mouth, ears. From any character with a version for this body."},
    {"Skin Tone", "skintone", "The skin's colour and texture, all over the body."},
    {"Eyes", "eyes", "Eye colour."},
    {"Eye Detail", "eyecaps", "The wet layer and shading over the eyes."},
    {"Lashes", "lashes", "Eyelash shape and length."},
    {"Lash Colour", "lashescolor", "Eyelash colour."},
    {"Teeth", "teeth", "Teeth."},
    {"Upper Body", "bodyuppers", "The bare upper body under the clothes: torso and arms."},
    {"Lower Body", "bodylowers", "The bare lower body under the clothes: hips and legs."},
    {"Hair", "hair", "Hairstyle, kept on through clothes changes and loads. Cuts from the game's own catalog: Hair, Brows & Makeup, then Keep This Hair."},
    {"Hair Colour", "haircolor", "Hair colour, kept on with the hair."},
    {"Beard", "beard", "Beard, moustache or stubble."},
    {"Brows", "brows", "Eyebrow shape."},
    {"Brow Colour", "browscolor", "The colour of the eyebrows."},
    {"Beard Colour", "beardcolor", "The colour of the beard and moustache, kept on with the beard."},
};
constexpr int kSlotCount = int(sizeof kSlots / sizeof kSlots[0]);
constexpr int kHairSlot = 9, kHairColourSlot = 10, kBeardSlot = 11;  // from kHairSlot on: put on together (wearTogether)
void readNoFit();

// genders: who wears a part (bits), from what each character wears (readCatalog)
enum { G_WOMAN = 1, G_MAN = 2, G_UNKNOWN = 4 };
struct Cand {
    uint32_t item;
    std::string label;     // the first character wearing it, as a name
    std::string sources;   // every character wearing it, lower case, '|' between
    int more = 0;          // how many other characters wear it
    std::vector<std::string> models;  // the first few of their model names (cs_belinda_harrington), to load their files
    int genders = 0;
    float lum = -1.f;      // measured brightness (skin tones, eyes), -1: not measured
    std::string colour;    // measured: skin shade or eye colour words
};
std::vector<Cand> g_cands[kSlotCount];
struct Character { std::string name; int gender; };
std::vector<Character> g_chars;                    // every character in the catalog, by name
std::vector<uint32_t> g_leadRows[2][kSlotCount];   // parts the catalog saw on the lead
int g_filter[2] = {G_MAN, G_WOMAN};                // menu: whose faces and bodies to list, per lead (0: everyone)
int g_filterSel = 0;
uint32_t g_cmp[2][kSlotCount] = {};                // A on a part row: the pick to go back to after looking at their own
int g_copySel = 0;
std::vector<std::string> g_copyNames;
uint32_t g_catHash[kSlotCount] = {};
bool g_catalogRead = false;
int g_catalogModels = 0;

uint32_t g_pick[2][kSlotCount] = {};   // 0: the lead's own part
uint32_t g_orig[2][kSlotCount] = {};   // the part the lead had before the first change
double g_badAt = 0;
extern int g_badTries;
bool g_bad[2][kSlotCount] = {};        // the game has no version of the picked part for this body (this session)
bool g_keepOn = true;
bool g_noBruises = true;               // and without the bruises and blood the game paints on them when hurt (both with Keep It On)
bool g_natural[2] = {false, false};    // Natural Face: without the make-up layers (kMakeUp)
bool g_cleanSkin = true;               // a lead with a picked skin tone goes without the game's skin change layers (kSkinLayers)
int g_who = 0;                         // menu: 0 the lead you play, 1 Jason, 2 Lucia
int g_sel[kSlotCount] = {};            // menu list positions
std::vector<uint32_t> g_shown[kSlotCount];
std::map<uint32_t, int> g_fit[2];      // item -> 1 fits / 0 doesn't, per lead (this session)
double g_dirtyAt = 0;
bool g_loaded = false;
bool g_jobQueued = false;

int g_root = -1, g_looksMenu = -1;  // the menu pages

// Close-up camera (camTick) and measuring (measureJob)
int g_camMode = 0;                   // menu: 0 follows the row, 1 off, 2 face, 3 face from the left, 4 from the right, 5 whole body
bool g_daylight = true;              // midday while the camera is on, the clock as it was after
bool g_holdStill = true;             // no looking around or idle fidgets while the camera is on
int g_measuring = 0;                 // 1: the measuring pass runs, 2: it just finished
int g_measureView = 9;               // the camera it wants: 9 face (eyes), 10 midriff (skin)

// The temporary pick the self-test uses for the keep-on step (never saved).
int g_testPhase = 0;
double g_testAt = 0;
int g_testLead = -1, g_testSlot = -1;
uint32_t g_testItem = 0;

std::wstring iniFile() { return util::dataDir() + L"creator.ini"; }
std::wstring catalogFile() { return util::dataDir() + L"creator-catalog.tsv"; }
std::wstring testRun() { return util::dataDir() + L"creator-test.run"; }
std::wstring testLog() { return util::dataDir() + L"creator-test.log"; }
std::wstring closeupFile() { return util::dataDir() + L"creator-closeup.run"; }
std::wstring camStateFile() { return util::dataDir() + L"creator-closeup.active"; }  // the camera was on (hot reload)

// creator.ini's last write time: a change made outside the game (an editor, a test) is picked up live.
uint64_t g_iniTime = 0;
uint64_t iniTime() {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(iniFile().c_str(), GetFileExInfoStandard, &a)) return 0;
    return (uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
}

void testSay(const char* f, ...) {
    char buf[1024];
    va_list a;
    va_start(a, f);
    vsnprintf(buf, sizeof buf, f, a);
    va_end(a);
    util::log("creator test: %s", buf);
    if (FILE* o = _wfopen(testLog().c_str(), L"a")) { fprintf(o, "%s\n", buf); fclose(o); }
}

int leadOfModel(uint64_t k);

std::string pretty(std::string n) {
    for (const char* pre : {"cs_", "player_", "a_m_", "a_f_", "s_m_", "s_f_", "g_m_", "g_f_", "u_m_", "u_f_"})
        if (n.rfind(pre, 0) == 0) { n = n.substr(strlen(pre)); break; }
    bool up = true;
    for (char& c : n) {
        if (c == '_') { c = ' '; up = true; continue; }
        if (up && c >= 'a' && c <= 'z') c = char(c - 32);
        up = false;
    }
    return n;
}

int slotOf(const std::string& catName) {
    if (catName == "435C1AA9") return slotOf("beardcolor");  // the catalog has no name for it: 174 of the 176 wearing it have a beard
    for (int s = 0; s < kSlotCount; ++s) if (catName == kSlots[s].cat) return s;
    return -1;
}

// Measured skin tones and eye colours (Kerosene\creator-measure.tsv: cat, item, brightness, r, g, b, colour words),
// written by the screen sampler beside the game while the measuring pass runs (measureJob).
void readMeasure() {
    std::map<uint32_t, std::pair<float, std::string>> m[kSlotCount];
    for (const std::string& line : util::readLines(util::dataDir() + L"creator-measure.tsv")) {
        std::vector<std::string> c = util::split(util::trim(line), '\t');
        if (c.size() < 7) continue;
        const int s = slotOf(c[0]);
        if (s < 0) continue;
        m[s][uint32_t(strtoul(c[1].c_str(), nullptr, 16))] = {float(atof(c[2].c_str())), c[6]};
    }
    for (int s = 0; s < kSlotCount; ++s)
        for (Cand& c : g_cands[s]) {
            auto it = m[s].find(c.item);
            if (it != m[s].end()) c.lum = it->second.first, c.colour = it->second.second;
        }
    // skin tones: a shade word from where each one sits between the lightest and the darkest measured
    float lo = 1e9f, hi = -1e9f;
    for (const Cand& c : g_cands[1]) if (c.lum >= 0) lo = std::min(lo, c.lum), hi = std::max(hi, c.lum);
    static const char* const kShade[] = {"Dark", "Brown", "Tan", "Medium", "Light Medium", "Light", "Very Light"};
    for (Cand& c : g_cands[1])
        if (c.lum >= 0 && hi > lo) c.colour = kShade[std::min(6, int((c.lum - lo) / (hi - lo) * 7.f))];
}

void readCatalog() {
    g_catalogRead = true;
    for (auto& c : g_cands) c.clear();
    for (auto& l : g_leadRows) for (auto& v : l) v.clear();
    g_chars.clear();
    struct Row { std::string model; int s; uint32_t item; };
    std::vector<Row> rows;
    std::map<std::string, std::set<std::string>> cats;  // model -> every category it wears
    std::map<std::string, std::string> names;           // model -> name shown
    std::map<std::string, int> gender;                  // model -> G_WOMAN / G_MAN
    FILE* f = _wfopen(catalogFile().c_str(), L"r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        std::vector<std::string> c = util::split(util::trim(line), '\t');
        if (c.size() < 7 || c[4] == "-") continue;
        const uint64_t key = strtoull(c[0].c_str(), nullptr, 16);
        const uint32_t item = uint32_t(strtoul(c[4].c_str(), nullptr, 16));
        const int s = slotOf(c[6]);
        const int lead = leadOfModel(key);
        if (c[1].rfind("lead:", 0) == 0) {  // the lead as played (its parts may be picks: only used when nothing else says)
            if (lead >= 0 && s >= 0 && item &&
                std::find(g_leadRows[lead][s].begin(), g_leadRows[lead][s].end(), item) == g_leadRows[lead][s].end())
                g_leadRows[lead][s].push_back(item);
            continue;
        }
        cats[c[1]].insert(c[6]);
        if (!names.count(c[1])) names[c[1]] = lead >= 0 ? kLeadName[lead] : pretty(c[1]);
        if (lead >= 0) gender[c[1]] = lead == 0 ? G_MAN : G_WOMAN;
        if (s < 0 || !item) continue;
        g_catHash[s] = uint32_t(strtoul(c[5].c_str(), nullptr, 16));
        rows.push_back({c[1], s, item});
    }
    fclose(f);
    g_catalogModels = int(names.size());

    // Who's a woman and who's a man: the game doesn't say, what they wear does. A beard slot or men's underwear (category
    // 435C1AA9): a man (some men also have nails or makeup slots). Women's underwear, bras, dresses, skirts, makeup or
    // nails: a woman. Checked against the whole catalog 2026-12-13: 171 men, 90 women, ~50 neither.
    static const char* const kWomen[] = {"undies", "bras", "dress", "skirts", "makeuplipstick", "makeupeyeshadow", "makeupeyeliner", "fingernails"};
    for (auto& [m, cs] : cats) {
        if (gender.count(m)) continue;
        if (cs.count("beard") || cs.count("435C1AA9")) { gender[m] = G_MAN; continue; }
        for (const char* x : kWomen) if (cs.count(x)) { gender[m] = G_WOMAN; break; }
    }
    // Known by name (the rules below got these wrong or couldn't tell), then Kerosene\creator-gender.txt ("cs_name=f").
    static const std::pair<const char*, int> kKnown[] = {
        {"cs_alvan_west", G_MAN}, {"cs_joe_lannuzzi", G_MAN}, {"cs_ali", G_MAN}, {"cs_kevin_kueh", G_MAN},
        {"cs_ricardo_diaz", G_MAN}, {"cs_dealergoon_milton", G_MAN}, {"cs_nicole_kidnap3", G_WOMAN}, {"cs_nicole", G_WOMAN},
        {"cs_linda", G_WOMAN}, {"cs_mandy", G_WOMAN},
    };
    for (const auto& [m, g] : kKnown) if (cats.count(m)) gender[m] = g;
    for (const std::string& l : util::readLines(util::dataDir() + L"creator-gender.txt")) {
        std::vector<std::string> kv = util::split(util::trim(l), '=');
        if (kv.size() != 2 || kv[0].empty() || kv[0][0] == '#') continue;
        const std::string v = util::lower(util::trim(kv[1]));
        gender[util::trim(kv[0])] = v.rfind("m", 0) == 0 ? G_MAN : G_WOMAN;
    }
    // The rest: women and men wear different bodies, so whoever shares a body (then a face) with known characters.
    for (int s : {7, 8, 0}) {
        std::map<uint32_t, std::pair<int, int>> vote;  // item -> women, men wearing it
        for (const Row& r : rows) {
            if (r.s != s) continue;
            auto g = gender.find(r.model);
            if (g != gender.end()) (g->second == G_WOMAN ? vote[r.item].first : vote[r.item].second)++;
        }
        std::map<std::string, std::pair<int, int>> sum;
        for (const Row& r : rows) {
            if (r.s != s || gender.count(r.model)) continue;
            auto v = vote.find(r.item);
            if (v != vote.end()) sum[r.model].first += v->second.first, sum[r.model].second += v->second.second;
        }
        for (auto& [m, v] : sum) if (v.first != v.second) gender[m] = v.first > v.second ? G_WOMAN : G_MAN;
    }

    std::map<uint32_t, int> at[kSlotCount];  // item -> index in g_cands
    for (const Row& r : rows) {
        const std::string& nm = names[r.model];
        const std::string nl = util::lower(nm);
        auto g = gender.find(r.model);
        const int gb = g == gender.end() ? G_UNKNOWN : g->second;
        auto it = at[r.s].find(r.item);
        if (it != at[r.s].end()) {
            Cand& c = g_cands[r.s][size_t(it->second)];
            if (c.models.size() < 4 && std::find(c.models.begin(), c.models.end(), r.model) == c.models.end()) c.models.push_back(r.model);
            if (("|" + c.sources + "|").find("|" + nl + "|") == std::string::npos) { c.sources += "|" + nl; ++c.more; }
            c.genders |= gb;
            continue;
        }
        at[r.s][r.item] = int(g_cands[r.s].size());
        Cand c;
        c.item = r.item;
        c.label = nm;
        c.sources = nl;
        c.models.push_back(r.model);
        c.genders = gb;
        g_cands[r.s].push_back(c);
    }
    std::set<std::string> seen;
    for (auto& [m, nm] : names) {
        if (!seen.insert(nm).second) continue;
        auto g = gender.find(m);
        g_chars.push_back({nm, g == gender.end() ? G_UNKNOWN : g->second});
    }
    std::sort(g_chars.begin(), g_chars.end(), [](const Character& a, const Character& b) { return a.name < b.name; });
    for (int s = 0; s < kSlotCount; ++s) if (!g_catHash[s]) g_catHash[s] = util::joaat(kSlots[s].cat);
    readMeasure();
    readNoFit();
    int w = 0, mn = 0;
    for (const Character& c : g_chars) { if (c.gender == G_WOMAN) ++w; else if (c.gender == G_MAN) ++mn; }
    util::log("creator: %d characters in the catalog (%d women, %d men, %d not known); parts: %d faces, %d skin tones, %d eyes",
              g_catalogModels, w, mn, int(g_chars.size()) - w - mn, int(g_cands[0].size()), int(g_cands[1].size()),
              int(g_cands[2].size()));
}

void load() {
    g_loaded = true;
    util::Ini ini;
    ini.load(iniFile());
    g_keepOn = ini.geti("keep_on", 1) != 0;
    g_cleanSkin = ini.geti("clean_skin", 1) != 0;
    for (int l = 0; l < 2; ++l) g_natural[l] = ini.geti(util::fmt("%s.natural_face", kLeadId[l]), 0) != 0;
    g_noBruises = ini.geti("no_bruises", 1) != 0;
    g_camMode = std::max(0, std::min(5, ini.geti("camera", 0)));
    g_daylight = ini.geti("daylight", 1) != 0;
    g_holdStill = ini.geti("hold_still", 1) != 0;
    g_filter[0] = ini.geti("jason.show", G_MAN);
    g_filter[1] = ini.geti("lucia.show", G_WOMAN);
    for (int l = 0; l < 2; ++l)
        for (int s = 0; s < kSlotCount; ++s) {
            g_pick[l][s] = uint32_t(strtoul(ini.get(util::fmt("%s.%s", kLeadId[l], kSlots[s].cat)).c_str(), nullptr, 16));
            g_orig[l][s] = uint32_t(strtoul(ini.get(util::fmt("%s.orig.%s", kLeadId[l], kSlots[s].cat)).c_str(), nullptr, 16));
        }
}

void save() {
    util::Ini ini;
    ini.load(iniFile());
    ini.seti("keep_on", g_keepOn ? 1 : 0);
    ini.seti("clean_skin", g_cleanSkin ? 1 : 0);
    for (int l = 0; l < 2; ++l) ini.seti(util::fmt("%s.natural_face", kLeadId[l]), g_natural[l] ? 1 : 0);
    ini.seti("no_bruises", g_noBruises ? 1 : 0);
    ini.seti("camera", g_camMode);
    ini.seti("daylight", g_daylight ? 1 : 0);
    ini.seti("hold_still", g_holdStill ? 1 : 0);
    ini.seti("jason.show", g_filter[0]);
    ini.seti("lucia.show", g_filter[1]);
    for (int l = 0; l < 2; ++l)
        for (int s = 0; s < kSlotCount; ++s) {
            ini.set(util::fmt("%s.%s", kLeadId[l], kSlots[s].cat), g_pick[l][s] ? util::fmt("%08X", g_pick[l][s]) : "");
            if (g_orig[l][s]) ini.set(util::fmt("%s.orig.%s", kLeadId[l], kSlots[s].cat), util::fmt("%08X", g_orig[l][s]));
        }
    ini.save(iniFile(), "# Kerosene Character Creator: the parts picked for Jason and Lucia\n");
    g_iniTime = iniTime();
}

int leadOfModel(uint64_t k) { return k == kLeadKey[0] ? 0 : k == kLeadKey[1] ? 1 : -1; }
int leadPlayed() { return leadOfModel(game::modelOf(game::basePed())); }
int leadEdited() { return g_who == 1 ? 0 : g_who == 2 ? 1 : leadPlayed(); }
uint32_t pickOf(int lead, int s) {
    if (g_testPhase == 2 && lead == g_testLead && s == g_testSlot) return g_testItem;
    return g_pick[lead][s];
}
bool anyPick() {
    if (g_testPhase == 2 || g_natural[0] || g_natural[1]) return true;
    for (auto& l : g_pick) for (uint32_t x : l) if (x) return true;
    return false;
}

// The game darkens a lead's skin over time with a set of pieces, one per category, in six steps (0 to 5). They are made
// for the lead's own skin and body: on a picked skin tone, or with the swap mod's look, they show as brown patches on the
// face, arms and legs. Not shop pieces, so the script command refuses them: they come off by item (removeItem). The game
// puts them back whenever it rebuilds the look from its saved record, so this is part of Keep It On.
// Lucia has all four, Jason the first three. Seen in game 2026-12-13.
constexpr uint32_t kSkinLayers[] = {0x4BA99566u, 0x372BA880u, 0x1C7CD7F5u, 0x0F93A781u};

// The make-up layers Natural Face takes off: eyeshadow, lipstick, eyeliner, and three with no known name (around the eyes, on the lips). The
// blush (83973CBA) stays. Taken off one by one in game 2026-12-13.
constexpr uint32_t kMakeUp[] = {0x8CBFFD53u, 0x9F7CE58Fu, 0x424F80A0u, 0x1E047664u, 0xD45CC3CEu, 0xA9B16C2Eu};

// A layer this lead goes without: the game's skin change, or make-up.
bool unwanted(uint32_t cat, int lead) {
    if (g_cleanSkin && pickOf(lead, 1) && std::find(std::begin(kSkinLayers), std::end(kSkinLayers), cat) != std::end(kSkinLayers)) return true;  // slot 1: skin tone
    return lead >= 0 && lead < 2 && g_natural[lead] && std::find(std::begin(kMakeUp), std::end(kMakeUp), cat) != std::end(kMakeUp);
}

// Jason's bodygenitals piece stays on under clothes put on live and can come through them: off while he has trousers or
// shorts on. A redress by the game brings it back, so it's there again without them.
bool underTrousers(const std::vector<metaped::Worn>& w, uint32_t cat, int lead) {
    static const uint32_t kPiece = util::joaat("bodygenitals"), kPants = util::joaat("pants"), kShorts = util::joaat("shorts");
    return lead == 0 && cat == kPiece && std::any_of(w.begin(), w.end(), [](const metaped::Worn& x) { return x.item && (x.cat == kPants || x.cat == kShorts); });
}

std::vector<uint32_t> skinLayers(const Ped& p, int lead) {
    std::vector<uint32_t> out;
    std::vector<metaped::Worn> w;
    if (!metaped::worn(p, &w, nullptr)) return out;
    for (const metaped::Worn& x : w) if (x.item && (unwanted(x.cat, lead) || underTrousers(w, x.cat, lead))) out.push_back(x.item);
    return out;
}

metaped::PieceKey allLods(metaped::PieceKey k) {
    k.hi = (k.hi & ~0x00FF0000u) | 0x000F0000u;
    return k;
}

std::vector<uint32_t> inCategory(const Ped& p, int s) {
    std::vector<uint32_t> out;
    std::vector<metaped::Worn> w;
    if (!metaped::worn(p, &w, nullptr)) return out;
    for (const metaped::Worn& x : w) if (x.cat == g_catHash[s] && x.item) out.push_back(x.item);
    return out;
}

// A part only has a key once the game has read the files of a character wearing it ("no version for this body" until
// then: after every start, for a part from a character who isn't around). So: load one of its owners, then ask again.
// Worker fiber. Seen in game 2026-12-13 with F6AB3946 (cs_belinda_harrington's eyes).
// The hidden copies parts are borrowed from stay until the parts are on: taken away sooner, their files can go before the
// game has built the look, and the part doesn't stay on. The outermost Borrow on a fiber's way out lets them go.
struct Owner { Ped p; uint64_t model; };
std::vector<Owner> g_owners;
int g_borrows = 0;
struct Borrow {
    Borrow() { ++g_borrows; }
    ~Borrow() {
        if (--g_borrows > 0) return;
        for (Owner& o : g_owners) {
            if (game::exists(o.p)) game::deleteEntity(o.p);
            game::releaseModel(o.model);
        }
        g_owners.clear();
    }
};
bool keyFromOwner(const Ped& p, int s, uint32_t item, metaped::PieceKey* k) {
    auto c = std::find_if(g_cands[s].begin(), g_cands[s].end(), [&](const Cand& x) { return x.item == item; });
    if (c == g_cands[s].end()) return false;
    int tried = 0;
    const std::vector<std::string> owners = c->models;
    for (const std::string& name : owners) {
        if (name.empty() || name.find(':') != std::string::npos) continue;  // "lead:...": the lead's own row
        if (++tried > 2) break;
        const uint64_t model = util::modelKey(name);
        const bool in = game::loadModel(model, 4000);
        bool ok = false;
        // Reading the model isn't enough: the game adds its pieces when a character of it is made. One is, out of sight
        // overhead (new peds stay invisible until a script shows them), and it's gone again right after.
        Ped owner;
        std::string spawnWhy;
        if (in && !metaped::pieceKey(p, item, k, nullptr)) vspawn::ped(model, game::offset(p, 0, 0, 30), 0.f, &owner, &spawnWhy);
        for (int i = 0; in && i < 60 && !ok && game::exists(p); ++i) { ok = metaped::pieceKey(p, item, k, nullptr); if (!ok) WAIT(50); }
        util::log("creator: %s %08X: files of %s %s: %s", kSlots[s].label, item, name.c_str(), in ? "loaded" : "didn't load", ok ? "it fits now" : "still no version");
        if (ok && g_borrows > 0) { g_owners.push_back({owner, model}); return true; }
        if (game::exists(owner)) game::deleteEntity(owner);
        game::releaseModel(model);
        if (ok) return true;
    }
    return false;
}

// Worker fiber: one part on p in its category, the others in that category off. "" when it's on, else why not.
std::string wearPart(const Ped& p, int s, uint32_t item, double* loadSecs = nullptr) {
    Borrow borrow;
    std::string why;
    metaped::PieceKey k;
    if (!metaped::pieceKey(p, item, &k, &why) && !keyFromOwner(p, s, item, &k)) return "no version for this body (" + why + ")";
    k = allLods(k);
    const double t0 = util::now();
    double nextAsk = 0;
    for (;;) {
        const int l = metaped::pieceLoaded(k);
        if (l == 1) break;
        if (l < 0) return "the game can't load it";
        if (util::now() - t0 > 8.0) return "didn't load in 8 s";
        if (!game::exists(p)) return "the ped is gone";
        if (util::now() >= nextAsk) { metaped::requestPiece(k, nullptr); nextAsk = util::now() + 1.0; }
        WAIT(100);
    }
    if (loadSecs) *loadSecs = util::now() - t0;
    const std::vector<uint32_t> before = inCategory(p, s);
    if (!metaped::wearPiece(p, k)) return "the game refused it";
    for (int i = 0; i < 30; ++i) {  // up to ~1.5 s for it to land
        WAIT(50);
        const std::vector<uint32_t> now = inCategory(p, s);
        if (std::find(now.begin(), now.end(), item) != now.end()) break;
    }
    for (uint32_t old : before)
        if (old != item) metaped::removeItem(p, old, nullptr);
    WAIT(0);
    const std::vector<uint32_t> after = inCategory(p, s);
    if (std::find(after.begin(), after.end(), item) == after.end()) return "it didn't stay on";
    return "";
}

// Worker fiber: hair, beard, brows and their colours go on as one look: a colour put on by itself doesn't reach the hair
// (it keeps the old tint, or turns black), one built together with it does. Seen in game 2026-12-13, on both leads.
std::string wearTogether(const Ped& p, const std::vector<std::pair<int, uint32_t>>& parts) {
    Borrow borrow;
    std::string bad, why;
    std::vector<std::pair<int, uint32_t>> go;
    for (const auto& [s, item] : parts) {
        metaped::PieceKey k;
        if (!metaped::pieceKey(p, item, &k, &why) && !keyFromOwner(p, s, item, &k)) {
            bad += util::fmt("%s%s %08X: no version for this body", bad.empty() ? "" : "; ", kSlots[s].label, item);
            continue;
        }
        k = allLods(k);
        for (int i = 0; i < 60 && game::exists(p) && metaped::pieceLoaded(k) == 0; ++i) {
            if (i % 10 == 0) metaped::requestPiece(k, nullptr);
            WAIT(100);
        }
        go.push_back({s, item});
    }
    if (go.empty() || !game::exists(p)) return bad.empty() ? "nothing to put on" : bad;
    std::vector<uint32_t> items;
    for (const auto& g : go) items.push_back(g.second);
    if (!metaped::dress(p, items, &why)) return why;
    for (int i = 0; i < 60 && game::exists(p); ++i) {
        WAIT(100);
        int on = 0;
        for (const auto& [s, item] : go) {
            const std::vector<uint32_t> now = inCategory(p, s);
            on += std::find(now.begin(), now.end(), item) != now.end();
        }
        if (on == int(go.size())) break;
    }
    for (const auto& [s, item] : go) {
        const std::vector<uint32_t> now = inCategory(p, s);
        if (std::find(now.begin(), now.end(), item) == now.end()) {
            bad += util::fmt("%s%s %08X didn't stay on", bad.empty() ? "" : "; ", kSlots[s].label, item);
            continue;
        }
        for (uint32_t old : now) if (old != item) metaped::removeItem(p, old, nullptr);
    }
    return bad;
}
// The hair group's parts for this lead: what's picked, and for the rest what they have on (so a colour reaches all of it).
std::vector<std::pair<int, uint32_t>> hairGroup(const Ped& p, int lead) {
    std::vector<std::pair<int, uint32_t>> v;
    for (int s = kHairSlot; s < kSlotCount; ++s) {
        const uint32_t want = pickOf(lead, s);
        if (want && !g_bad[lead][s]) { v.push_back({s, want}); continue; }
        const std::vector<uint32_t> on = inCategory(p, s);
        if (on.size() == 1 && (s == kHairSlot || s == kHairColourSlot)) v.push_back({s, on[0]});
    }
    return v;
}

// Worker fiber: what's picked for this lead, on p.
void applyTo(Ped p, int lead) {
    if (game::exists(p)) {
        const std::vector<uint32_t> layers = skinLayers(p, lead);
        std::string why;
        for (uint32_t item : layers) if (!metaped::removeItem(p, item, &why)) break;
        if (!layers.empty()) {
            WAIT(0);
            util::log("creator: %s: %d skin change or make-up layer(s) taken off, %d left%s%s", kLeadName[lead], int(layers.size()),
                      int(skinLayers(p, lead).size()), why.empty() ? "" : ": ", why.c_str());
        }
    }
    bool group = false;
    for (int s = 0; s < kSlotCount; ++s) {
        const uint32_t want = pickOf(lead, s);
        if (!want || g_bad[lead][s] || !game::exists(p)) continue;
        const std::vector<uint32_t> on = inCategory(p, s);
        if (on.size() == 1 && on[0] == want) continue;
        if (!g_orig[lead][s] && !on.empty() && game::modelOf(p) == kLeadKey[lead]) {
            g_orig[lead][s] = on[0];
            save();
        }
        if (s >= kHairSlot) { group = true; continue; }
        const std::string why = wearPart(p, s, want);
        if (why.empty()) util::log("creator: %s's %s (%08X): on", kLeadName[lead], kSlots[s].label, want);
        if (!why.empty()) {
            util::log("creator: %s's %s (%08X): %s", kLeadName[lead], kSlots[s].label, want, why.c_str());
            if (why.rfind("no version", 0) == 0) {
                g_bad[lead][s] = true;
                g_badAt = util::now();
                if (g_badTries == 0) util::notify("Character Creator: %s's %s doesn't fit this body", kLeadName[lead], kSlots[s].label);
            }
        }
    }
    if (!group || !game::exists(p)) return;
    for (int s = kHairSlot; s < kSlotCount; ++s) {  // a part with no version for this body: leave it out, ask again later
        const uint32_t want = pickOf(lead, s);
        metaped::PieceKey k;
        if (!want || g_bad[lead][s] || metaped::pieceKey(p, want, &k, nullptr) || keyFromOwner(p, s, want, &k)) continue;
        g_bad[lead][s] = true;
        g_badAt = util::now();
    }
    const std::vector<std::pair<int, uint32_t>> parts = hairGroup(p, lead);
    const std::string why = wearTogether(p, parts);
    std::string list;
    for (const auto& [s, item] : parts) list += util::fmt(" %s %08X", kSlots[s].cat, item);
    util::log("creator: %s: together:%s: %s", kLeadName[lead], list.c_str(), why.empty() ? "on" : why.c_str());
}

// The peds the creator keeps dressed: the lead you play and every ped of a lead's model nearby (cutscene copies).
struct Track { Ped p; double next = 0; int tries = 0; };
std::vector<Track> g_track;
double g_nextCheck = 0;
int g_badTries = 0;       // parts that didn't fit are asked for again a few times: right after a load the game may not have them yet

bool needs(const Ped& p, int lead) {
    std::vector<metaped::Worn> w;  // one reading of the ped for everything: this runs all the time
    if (!metaped::worn(p, &w, nullptr)) return false;
    for (const metaped::Worn& x : w) if (x.item && (unwanted(x.cat, lead) || underTrousers(w, x.cat, lead))) return true;
    for (int s = 0; s < kSlotCount; ++s) {
        const uint32_t want = pickOf(lead, s);
        if (!want || g_bad[lead][s]) continue;
        if (std::none_of(w.begin(), w.end(), [&](const metaped::Worn& x) { return x.cat == g_catHash[s] && x.item == want; })) return true;
    }
    return false;
}

// ---- Whole Outfit --------------------------------------------------------------------------------------------------
// Hair, hair colour and clothes as one set, with pieces the wardrobe doesn't own. The game only remembers its own wardrobe
// record, so a load (or any redress) put the owned clothes back over such a look. The set goes back on as one look, which
// also keeps the hair's colour (a hair put on by itself turns black), and only when the game has just dressed them from that
// record and the record is one the set was saved with or left behind (putting the set on changes the record, in game
// 2026-12-13): bought clothes, outfits picked in the Wardrobe and mission clothes stay.
// plain: what the game puts on them when its record has no clothes (a full redress after the set took the record's clothes off).
struct Whole { std::vector<uint32_t> items; std::vector<std::vector<uint32_t>> records; std::vector<uint32_t> plain; };
Ped g_wholeHeld[2];         // clothes were picked for this ped in Kerosene's Wardrobe: left alone while it lives or until a save. Per
                           // character: one flag for both left Jason in his old clothes after Lucia was dressed (2026-12-13)
Ped g_wholeTried;          // whose tries g_wholeTries counts
Ped g_wholeSeen;           // the ped it was last right on: a new one (a load) is dressed without looking at what shows
Whole g_whole[2];
bool g_wholeRead = false;
double g_wholeNext = 0;
int g_wholeTries = 0;
std::wstring wholePath() { return util::dataDir() + L"whole-outfit.ini"; }
std::vector<uint32_t> hexList(const std::string& s) {
    std::vector<uint32_t> v;
    for (const std::string& h : util::split(s, ',')) if (uint32_t id = uint32_t(strtoul(util::trim(h).c_str(), nullptr, 16))) v.push_back(id);
    return v;
}
std::string hexText(const std::vector<uint32_t>& v) {
    std::string s;
    for (uint32_t id : v) s += util::fmt("%s%08X", s.empty() ? "" : ",", id);
    return s;
}
void wholeRead() {
    if (g_wholeRead) return;
    g_wholeRead = true;
    util::Ini ini;
    ini.load(wholePath());
    for (int l = 0; l < 2; ++l) {
        g_whole[l].items = hexList(ini.get(kLeadId[l]));
        g_whole[l].plain = hexList(ini.get(std::string(kLeadId[l]) + ".plain"));
        for (const std::string& r : util::split(ini.get(std::string(kLeadId[l]) + ".record"), '|')) {
            std::vector<uint32_t> v = hexList(r);
            v.erase(std::remove_if(v.begin(), v.end(), [](uint32_t id) { return !wardrobe::clothesOrHair(id); }), v.end());
            std::sort(v.begin(), v.end());
            if (!v.empty()) g_whole[l].records.push_back(v);
        }
    }
}
void wholeWrite() {
    util::Ini ini;
    for (int l = 0; l < 2; ++l) {
        ini.set(kLeadId[l], hexText(g_whole[l].items));
        std::string r;
        for (const auto& v : g_whole[l].records) r += (r.empty() ? "" : "|") + hexText(v);
        ini.set(std::string(kLeadId[l]) + ".record", r);
        ini.set(std::string(kLeadId[l]) + ".plain", hexText(g_whole[l].plain));
    }
    ini.save(wholePath(), "# Kerosene Whole Outfit: hair, hair colour and clothes put back on as one set; .record: what the game's wardrobe wore then\n");
}
bool wholeCat(uint32_t cat) {
    static const uint32_t kHairColour = util::joaat("haircolor");
    return cat == kHairColour || metaped::hair(cat) || (metaped::listable(cat) && !metaped::bodyPart(cat));
}
std::vector<uint32_t> wholeOn(const Ped& p) {
    std::vector<uint32_t> v;
    std::vector<metaped::Worn> w;
    if (metaped::worn(p, &w, nullptr)) for (const metaped::Worn& x : w) if (x.item && wholeCat(x.cat)) v.push_back(x.item);
    std::sort(v.begin(), v.end());
    return v;
}
std::vector<uint32_t> recordWorn(const Ped& p, int lead) {
    std::vector<uint32_t> v;
    wardrobe::Contents c;
    if (wardrobe::load(p, &c, nullptr, lead == 1 ? 0 : 1)) for (const wardrobe::Owned& o : c.items) if (o.worn && wardrobe::clothesOrHair(o.item)) v.push_back(o.item);
    std::sort(v.begin(), v.end());
    return v;
}
int missingFrom(const std::vector<uint32_t>& want, const std::vector<uint32_t>& on) {
    int n = 0;
    for (uint32_t id : want) if (std::find(on.begin(), on.end(), id) == on.end()) ++n;
    return n;
}
bool wholeHeld(const Ped& p, int lead) { return !(g_wholeHeld[lead] != p); }
// The game has just dressed them from its record, and that's still the record the set was saved with.
bool wholeDue(const Ped& p, int lead) {
    const Whole& w = g_whole[lead];
    const std::vector<uint32_t> on = wholeOn(p);
    if (!garments::ready() || wholeHeld(p, lead) || w.items.empty() || on.empty() || !missingFrom(w.items, on)) return false;
    const std::vector<uint32_t> record = recordWorn(p, lead);
    if (std::find(w.records.begin(), w.records.end(), record) == w.records.end()) {
        // Not a record seen before, but nothing new in it either (the set took more of it off): the game's plain clothes say
        // it has just dressed them itself. A bought or newly picked piece is one nobody knows here, and stays.
        for (uint32_t id : record) {
            bool known = std::find(w.items.begin(), w.items.end(), id) != w.items.end();
            for (const auto& k : w.records) known = known || std::find(k.begin(), k.end(), id) != k.end();
            if (!known) return false;
        }
        return int(w.plain.size()) - missingFrom(w.plain, on) >= 2;
    }
    if (g_wholeSeen != p) return true;
    if (int(w.plain.size()) - missingFrom(w.plain, on) >= 2) return true;
    // Its clothes are on them.
    int own = 0, shown = 0;
    for (uint32_t id : record) {
        if (std::find(w.items.begin(), w.items.end(), id) != w.items.end()) continue;  // in the set too: says nothing
        ++own;
        if (std::find(on.begin(), on.end(), id) != on.end()) ++shown;
    }
    return shown >= 2 || (own && shown == own);
}
std::vector<uint32_t> allOn(const Ped& p) {
    std::vector<uint32_t> v;
    std::vector<metaped::Worn> w;
    if (metaped::worn(p, &w, nullptr)) for (const metaped::Worn& x : w) if (x.item) v.push_back(x.item);
    return v;
}
// Worker fiber. The clothes and every part picked in the creator (hair, colours, skin, eyes...) in one look: put on one after
// another just after a load, one of them often came out as the game's plain clothes and it all began again (2026-12-13).
void wholeWear(const Ped p, int lead) {
    const Whole w = g_whole[lead];
    if (w.items.empty() || !game::exists(p)) return;
    if (!missingFrom(w.items, wholeOn(p))) {  // put on a second time, it came out as the game's plain clothes
        g_wholeSeen = p;
        return util::log("creator: %s: whole outfit is on already", kLeadName[lead]);
    }
    std::string why;
    std::vector<metaped::Component> look;
    Borrow borrow;
    std::vector<uint32_t> items = w.items;
    for (int s = 0; s < kSlotCount; ++s) {
        const uint32_t want = pickOf(lead, s);
        metaped::PieceKey k;
        if (!want || g_bad[lead][s] || std::find(items.begin(), items.end(), want) != items.end()) continue;
        if (metaped::pieceKey(p, want, &k, nullptr) || keyFromOwner(p, s, want, &k)) items.push_back(want);
    }
    for (uint32_t item : items) {  // in memory first: a look with a piece that isn't there comes out as the game's plain clothes
        metaped::PieceKey k;
        if (!metaped::pieceKey(p, item, &k, nullptr)) continue;
        k = allLods(k);
        for (int i = 0; i < 40 && game::exists(p) && metaped::pieceLoaded(k) == 0; ++i) {
            if (i % 10 == 0) metaped::requestPiece(k, nullptr);
            WAIT(100);
        }
    }
    if (!game::exists(p)) return;
    if (!metaped::canDress(&why) || !metaped::look(p, &look, &why)) return util::log("creator: whole outfit: %s", why.c_str());
    // Over what they wear, then the leftovers off. Undressed first, a set with a salon hair colour came out as the game's plain
    // clothes (in game 2026-12-13).
    const bool asked = metaped::dress(p, items, &why);
    int missing = int(items.size());
    for (int i = 0; asked && i < 60 && missing && game::exists(p); ++i) { WAIT(100); missing = missingFrom(items, allOn(p)); }
    if (missing && game::exists(p)) {
        const std::vector<uint32_t> on = allOn(p);
        std::string no;
        for (uint32_t id : items) if (std::find(on.begin(), on.end(), id) == on.end()) {
            metaped::PieceKey k;
            const bool key = metaped::pieceKey(p, id, &k, nullptr);
            no += util::fmt(" %08X(%s)", id, !key ? "no version" : metaped::pieceLoaded(allLods(k)) == 1 ? "loaded" : "not loaded");
        }
        util::log("creator: whole outfit: not on:%s; on: %s", no.c_str(), hexText(on).c_str());
    }
    if (!asked && game::exists(p)) metaped::dress(p, {}, nullptr);  // never leave them undressed
    int extra = 0;
    if (!missing && game::exists(p)) {
        std::vector<uint32_t> ownHair;  // no hair (or colour) in the set: theirs stays
        for (int s : {kHairSlot, kHairColourSlot}) {
            const std::vector<uint32_t> on = inCategory(p, s);
            if (std::none_of(on.begin(), on.end(), [&](uint32_t id) { return std::find(items.begin(), items.end(), id) != items.end(); }))
                ownHair.insert(ownHair.end(), on.begin(), on.end());
        }
        for (uint32_t id : wholeOn(p))
            if (std::find(items.begin(), items.end(), id) == items.end() && std::find(ownHair.begin(), ownHair.end(), id) == ownHair.end() &&
                metaped::removeItem(p, id, nullptr)) ++extra;
        for (int s = 0; s < kSlotCount; ++s) {  // the part a picked one replaced
            const uint32_t want = pickOf(lead, s);
            if (!want || std::find(items.begin(), items.end(), want) == items.end()) continue;
            for (uint32_t old : inCategory(p, s)) if (old != want) metaped::removeItem(p, old, nullptr);
        }
        for (uint32_t item : skinLayers(p, lead)) metaped::removeItem(p, item, nullptr);
        WAIT(300);
        missing = missingFrom(items, allOn(p));
        util::log("creator: whole outfit: %d other piece(s) taken off; on: %s", extra, hexText(wholeOn(p)).c_str());
    }
    util::log("creator: %s: whole outfit put on: %d pieces, %d missing%s%s", kLeadName[lead], int(items.size()), missing, why.empty() ? "" : ": ", why.c_str());
    if (missing || !game::exists(p)) return;
    g_wholeSeen = p;
    WAIT(3000);  // the game takes the replaced clothes off in its record too, a moment later
    const std::vector<uint32_t> record = recordWorn(p, lead);
    auto& known = g_whole[lead].records;
    if (record.empty() || std::find(known.begin(), known.end(), record) != known.end() || missingFrom(w.items, wholeOn(p))) return;
    if (known.size() >= 8) known.erase(known.begin() + 1);
    known.push_back(record);
    wholeWrite();
    util::log("creator: whole outfit: the game's record is now %s", hexText(record).c_str());
}
void wholeSave() {
    const Ped p = game::basePed();
    const int lead = leadOfModel(game::modelOf(p));
    if (lead < 0) return util::notify("Whole Outfit: play as Jason or Lucia first");
    wholeRead();
    g_whole[lead].items = wholeOn(p);  // (.plain stays)
    for (int s : {kHairSlot, kHairColourSlot})  // a picked hair goes on with the set anyway, also after another one is picked
        if (const uint32_t want = pickOf(lead, s)) {
            auto& v = g_whole[lead].items;
            v.erase(std::remove(v.begin(), v.end(), want), v.end());
        }
    g_whole[lead].records = {recordWorn(p, lead)};
    g_wholeTries = 0;
    g_wholeHeld[lead] = Ped();
    g_wholeSeen = p;
    wholeWrite();
    util::log("creator: %s: whole outfit saved: %s; record %s", kLeadName[lead], hexText(g_whole[lead].items).c_str(), hexText(g_whole[lead].records[0]).c_str());
    util::notify("%s: whole outfit saved (%d pieces)", kLeadName[lead], int(g_whole[lead].items.size()));
}
void wholeForget() {
    const int lead = leadOfModel(game::modelOf(game::basePed()));
    if (lead < 0) return;
    g_whole[lead] = {};
    wholeWrite();
    util::notify("%s: whole outfit forgotten: the game's own clothes stay on", kLeadName[lead]);
}
void wholeTick(double now) {
    wholeRead();
    if (now < g_wholeNext) return;
    g_wholeNext = now + 3.0;
    const Ped p = game::basePed();
    if (g_wholeTried != p) { g_wholeTried = p; g_wholeTries = 0; }
    if (g_jobQueued || g_wholeTries >= 5 || !game::exists(p) || jobs::busy()) return;
    const int lead = leadOfModel(game::modelOf(p));
    if (lead < 0 || g_whole[lead].items.empty() || !missingFrom(g_whole[lead].items, wholeOn(p))) {
        g_wholeTries = 0;
        if (lead >= 0 && !g_whole[lead].items.empty()) g_wholeSeen = p;
        return;
    }
    if (!wholeDue(p, lead)) { g_wholeNext = now + 8.0; return; }
    ++g_wholeTries;
    jobs::post("Whole Outfit", [p, lead] { wholeWear(p, lead); });
}

void keepTick(double now) {
    if (now < g_nextCheck) return;
    g_nextCheck = now + 1.0;
    if (g_badAt && g_badTries < 3 && now > g_badAt + 20.0) {
        g_badAt = 0;
        ++g_badTries;
        for (auto& lead : g_bad) for (bool& b : lead) b = false;
    }
    if (!g_measuring && g_keepOn && g_testPhase != 2) wholeTick(now);
    if (g_measuring || !(g_keepOn || g_testPhase == 2) || !anyPick() || g_jobQueued || !metaped::canWear(nullptr)) return;
    std::vector<Ped> peds = {game::me()};
    const Ped base = game::basePed();
    if (base != peds[0]) peds.push_back(base);
    for (const Ped& p : game::nearbyPeds(80.0f, 48)) peds.push_back(p);
    static double nextBruise = 0;
    if (g_noBruises && now >= nextBruise) {
        nextBruise = now + 1.0;
        for (const Ped& p : peds) {
            if (!p.valid() || !game::exists(p)) continue;
            const int lead = leadOfModel(game::modelOf(p));
            if (lead >= 0 && pickOf(lead, 1)) PED::CLEAR_PED_BLOOD_DAMAGE(p);  // slot 1: skin tone
        }
    }
    g_track.erase(std::remove_if(g_track.begin(), g_track.end(), [](const Track& t) { return !game::exists(t.p); }), g_track.end());
    for (const Ped& p : peds) {
        if (!p.valid() || !game::exists(p)) continue;
        const int lead = leadOfModel(game::modelOf(p));
        if (lead < 0 || !needs(p, lead)) continue;
        auto it = std::find_if(g_track.begin(), g_track.end(), [&](const Track& t) { return t.p == p; });
        if (it == g_track.end()) { g_track.push_back({p}); it = g_track.end() - 1; }
        if (now < it->next) continue;
        if (it->tries >= 6) continue;  // the game keeps undoing it on this ped: leave it
        ++it->tries;
        it->next = now + 1.0 + it->tries;
        g_jobQueued = true;
        if (!jobs::post("Character Creator", [p, lead] { applyTo(p, lead); g_jobQueued = false; })) g_jobQueued = false;
        return;  // one ped at a time
    }
    for (Track& t : g_track) if (now >= t.next + 10.0) t.tries = 0;  // settled for a while: try again later if needed
}

// Worker fiber: a part set back to the lead's own.
void restoreOwn(int lead, int s) {
    const Ped p = game::basePed();
    if (leadOfModel(game::modelOf(p)) != lead || !g_orig[lead][s]) return;
    const std::string why = s >= kHairSlot ? wearTogether(p, {{s, g_orig[lead][s]}}) : wearPart(p, s, g_orig[lead][s]);
    if (!why.empty()) util::log("creator: %s's own %s back: %s", kLeadName[lead], kSlots[s].label, why.c_str());
}

// ---- Self-test ------------------------------------------------------------------------------------------------------
void testJob() {
    const Ped p = game::basePed();
    const int lead = leadOfModel(game::modelOf(p));
    if (lead < 0) { testSay("the ped played isn't Jason or Lucia: stopped"); g_testPhase = 9; return; }
    testSay("start on %s; catalog: %d models", kLeadName[lead], g_catalogModels);
    int firstFace = -1;
    for (int s = 0; s < kSlotCount; ++s) {
        const std::vector<uint32_t> own = inCategory(p, s);
        int fit = 0, nofit = 0;
        std::vector<int> tryIdx;
        std::set<std::string> from;
        for (int i = 0; i < int(g_cands[s].size()); ++i) {
            metaped::PieceKey k;
            const bool ok = metaped::pieceKey(p, g_cands[s][i].item, &k, nullptr);
            ok ? ++fit : ++nofit;
            if (ok && tryIdx.size() < 3 && std::find(own.begin(), own.end(), g_cands[s][i].item) == own.end() &&
                from.insert(g_cands[s][i].label).second)
                tryIdx.push_back(i);
            if ((i & 31) == 31) WAIT(0);
        }
        testSay("%s (%s %08X): own [%s], %d parts in the catalog, %d fit this body, %d don't", kSlots[s].label, kSlots[s].cat,
                g_catHash[s], own.empty() ? "" : util::fmt("%08X%s", own[0], own.size() > 1 ? " +more" : "").c_str(),
                int(g_cands[s].size()), fit, nofit);
        if (own.empty()) continue;
        for (int i : tryIdx) {
            double secs = 0;
            const std::string why = wearPart(p, s, g_cands[s][i].item, &secs);
            const std::vector<uint32_t> now = inCategory(p, s);
            testSay("  %08X from %s: %s (loaded in %.1f s; now in the category: %d piece(s))", g_cands[s][i].item,
                    g_cands[s][i].label.c_str(), why.empty() ? "ON" : why.c_str(), secs, int(now.size()));
            if (why.empty() && s == 0 && firstFace < 0) firstFace = i;
            WAIT(1200);
        }
        const std::string back = wearPart(p, s, own[0]);
        testSay("  own part back: %s", back.empty() ? "ok" : back.c_str());
    }
    if (firstFace >= 0) {
        g_testLead = lead;
        g_testSlot = 0;
        g_testItem = g_cands[0][firstFace].item;
        g_testAt = util::now();
        g_testPhase = 2;
        testSay("keep-on: face %08X picked for the test, without putting it on: the keep-on check should do it", g_testItem);
    } else {
        g_testPhase = 9;
    }
}

void testTick(double now) {
    static double start = now;
    if (g_testPhase == 0) {
        if (now - start < 20.0 || jobs::busy() || jobs::queued() || leadPlayed() < 0 || !util::fileExists(testRun())) return;
        g_testPhase = 1;
        _wremove(testLog().c_str());
        jobs::post("Character Creator self-test", testJob);
        return;
    }
    if (g_testPhase == 2 && now - g_testAt > 10.0) {
        const Ped p = game::basePed();
        const std::vector<uint32_t> on = inCategory(p, g_testSlot);
        const bool ok = std::find(on.begin(), on.end(), g_testItem) != on.end();
        testSay("keep-on: after 10 s the face is %s (%d piece(s) in the category)", ok ? "ON" : "NOT on", int(on.size()));
        g_testPhase = 3;
        const int lead = g_testLead;
        jobs::post("Character Creator self-test", [lead] {
            const Ped p = game::basePed();
            const uint32_t own = g_orig[lead][0];
            const std::string why = own ? wearPart(p, 0, own) : "own face not known";
            testSay("keep-on: own face back: %s", why.empty() ? "ok" : why.c_str());
            g_testPhase = 9;
        });
        return;
    }
    if (g_testPhase == 9) {
        g_testPhase = 10;
        testSay("done");
        _wrename(testRun().c_str(), (util::dataDir() + L"creator-test.done").c_str());
        util::toast("Character Creator self-test done");
    }
}

// ---- creator.ini changed outside the game -------------------------------------------------------------------------------
void iniWatch(double now) {
    static double next = 0;
    if (now < next || g_testPhase == 2 || g_measuring) return;
    next = now + 1.0;
    const uint64_t t = iniTime();
    if (!t || t == g_iniTime) return;
    g_iniTime = t;
    uint32_t was[2][kSlotCount];
    memcpy(was, g_pick, sizeof was);
    load();
    int changed = 0;
    for (int l = 0; l < 2; ++l)
        for (int s = 0; s < kSlotCount; ++s) {
            if (g_pick[l][s] == was[l][s]) continue;
            ++changed;
            g_bad[l][s] = false;
            if (!g_pick[l][s] && leadPlayed() == l) jobs::post("Character Creator", [l, s] { restoreOwn(l, s); });
        }
    for (Track& t2 : g_track) { t2.tries = 0; t2.next = 0; }
    g_nextCheck = 0;
    if (changed) util::log("creator: creator.ini changed outside the game: %d part(s) picked again", changed);
    if (ui::isOpen()) ui::refresh();
}

// ---- Close-up camera ----------------------------------------------------------------------------------------------------
// A script camera on the lead you play while the creator page is open, so a part can be judged where it shows. By default
// it follows the row the cursor is on (Face, Eyes, Lashes, Teeth: the face; Skin Tone and the body rows: the whole body).
// On a pad the right stick turns it around them and zooms. With Daylight on, the clock is held at midday while it's on
// and put back after. Off when the menu closes. Kerosene\creator-closeup.run (face, left, right or body) turns it on from
// outside the game for 2 minutes at most (tests). The camera type is the one the Freecam found (settings.ini
// freecam_cam_hash), else DEFAULT_SCRIPTED_CAMERA (renders in this build, tested 2026-12-13).
// Views: 1 face, 2 face from the left, 3 face from the right, 4 whole body, 9 the measuring close-up (straight on).
int g_cam = -1;
int g_camShown = 0;                  // the view the camera shows now
int g_autoView = 4;                  // what "follows the row" shows now
double g_fileCamUntil = 0;
bool g_camChecked = false;
double g_camCheckAt = 0;
Vector3 g_camPos{};
float g_orbit = 0.f, g_zoom = 1.f;   // right stick: degrees around them, distance factor
bool g_clockHeld = false;
int g_clockH = 0, g_clockM = 0;

void daylightOn() {
    if (g_clockHeld || !g_daylight) return;
    g_clockH = CLOCK::GET_CLOCK_HOURS();
    g_clockM = CLOCK::GET_CLOCK_MINUTES();
    g_clockHeld = true;
    CLOCK::SET_CLOCK_TIME(13, 0, 0, FALSE);
    CLOCK::PAUSE_CLOCK(TRUE, FALSE);
    util::writeFile(camStateFile(), util::fmt("%d %d", g_clockH, g_clockM));
}

void daylightOff() {
    if (!g_clockHeld) return;
    g_clockHeld = false;
    CLOCK::SET_CLOCK_TIME(g_clockH, g_clockM, 0, FALSE);
    CLOCK::PAUSE_CLOCK(FALSE, FALSE);
    util::writeFile(camStateFile(), "-1 -1");
}

// Hold Still: this build has no native that pauses an animation (no TASK_PLAY_ANIM, no anim speed), so the idle motion
// is cut at its sources instead: head IK and look-ats (looking around), ambient and base idle anims, gestures. Put back
// to the game's defaults (all allowed) when the camera goes off. Every half second, since the game may switch them back.
// Seen 2026-12-13 (frames every 2 s): no more looking away or turning round; a little tilting and nodding stays.
// GET_PED_BONE_COORDS on the head doesn't follow the animation in this build (always the same point).
bool g_held = false;
Ped g_heldPed{};
void holdSet(const Ped& p, bool hold) {
    const BOOL can = hold ? FALSE : TRUE;
    if (game::nativeOk(0xD3AACF233EE3E7F6ull)) PED::SET_PED_CAN_HEAD_IK(p, can);
    if (game::nativeOk(0x66DA58F19C8C2ECBull)) PED::SET_PED_CAN_PLAY_AMBIENT_ANIMS(p, can);
    if (game::nativeOk(0xEADAB8BFF14FA7A2ull)) PED::SET_PED_CAN_PLAY_AMBIENT_BASE_ANIMS(p, can);
    if (game::nativeOk(0xCDFA7FDB450DF3ABull)) PED::SET_PED_CAN_PLAY_GESTURE_ANIMS(p, can, 0);
    if (hold && game::nativeOk(0x4E646976F07FB0E2ull)) TASK::TASK_CLEAR_LOOK_AT(p);
}
void holdTick(const Ped& p, bool want, double now) {
    static double next = 0;
    if (!want) {
        if (g_held) {
            if (game::exists(g_heldPed)) holdSet(g_heldPed, false);
            g_held = false;
            util::log("creator: hold still off");
        }
        return;
    }
    if (now < next && g_held && g_heldPed == p) return;
    next = now + 0.5;
    if (g_held && !(g_heldPed == p) && game::exists(g_heldPed)) holdSet(g_heldPed, false);
    if (!g_held) util::log("creator: hold still on");
    holdSet(p, true);
    g_held = true;
    g_heldPed = p;
}

void camOff() {
    if (g_cam >= 0) {
        CAM::SET_CAM_ACTIVE(g_cam, FALSE);
        CAM::DESTROY_CAM(g_cam, FALSE);
        CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
        util::log("creator: close-up camera off");
    }
    daylightOff();
    _wremove(camStateFile().c_str());
    g_cam = -1;
    g_camShown = 0;
    g_orbit = 0.f;
    g_zoom = 1.f;
}

int fileCamMode() {
    std::vector<std::string> l = util::readLines(closeupFile());
    const std::string m = l.empty() ? "face" : util::lower(util::trim(l[0]));
    return m == "left" ? 2 : m == "right" ? 3 : m == "body" ? 4 : m == "measure" ? 9 : m == "hair" ? 5 : m == "back" ? 6 : m == "feet" ? 7 : m == "feetside" ? 8 : m == "armleft" ? 11 : m == "armright" ? 12 : 1;
}

// The view the menu asks for: none unless the creator page is open.
int menuView() {
    if (!ui::isOpen() || ui::currentMenu() != g_root || g_camMode == 1) return 0;
    if (g_camMode >= 2) return g_camMode - 1;
    const int sel = ui::selectedIndex();
    const std::vector<ui::Item>& items = ui::get(g_root).items;
    if (sel >= 0 && sel < int(items.size())) {
        const std::string& l = items[size_t(sel)].label;
        for (const char* x : {"Face", "Eyes", "Eye Detail", "Lashes", "Lash Colour", "Teeth", "Hair", "Hair Colour", "Beard", "Brows", "Brow Colour", "Beard Colour", "Copy From", "Search By Name..."})
            if (l == x) g_autoView = 1;
        for (const char* x : {"Skin Tone", "Upper Body", "Lower Body", "Show Parts From"})
            if (l == x) g_autoView = 4;
    }
    return g_autoView;
}

// The head: the game's head bone (SKEL_Head) when it answers sensibly, else above the ped's centre.
Vector3 headOf(const Ped& p) {
    const Vector3 c = game::coords(p);
    Vector3 head = PED::GET_PED_BONE_COORDS(p, 31086, game::vec(0, 0, 0));
    if (!(head.z - c.z > 0.3f && head.z - c.z < 1.1f && game::dist(head, c) < 1.2f)) head = game::vec(c.x, c.y, c.z + 0.62f);
    return head;
}

void camTick(double now) {
    static bool first = true;
    static double last = now;
    const float dt = float(std::min(0.1, now - last));
    last = now;
    if (first) {  // a copy before a hot reload left its camera (and maybe the clock and a frozen lead) as they were
        first = false;
        std::vector<std::string> st = util::readLines(camStateFile());
        if (util::fileExists(camStateFile())) {
            CAM::RENDER_SCRIPT_CAMS(FALSE, FALSE, 0, TRUE, FALSE, 0);
            const std::vector<std::string> hm = st.empty() ? std::vector<std::string>{} : util::split(util::trim(st[0]), ' ');
            if (hm.size() == 2 && atoi(hm[0].c_str()) >= 0) {
                CLOCK::SET_CLOCK_TIME(atoi(hm[0].c_str()), atoi(hm[1].c_str()), 0, FALSE);
                CLOCK::PAUSE_CLOCK(FALSE, FALSE);
            }
            const Ped p = game::basePed();
            if (p.valid() && !player::state().freeze) ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
            if (p.valid() && game::exists(p)) holdSet(p, false);  // held still by the copy before
            _wremove(camStateFile().c_str());
            util::log("creator: a close-up camera left on before a reload: game camera and clock back");
        }
    }
    static double nextFile = 0;
    static bool fileOn = false;
    if (now >= nextFile) {
        nextFile = now + 0.5;
        const bool f = util::fileExists(closeupFile());
        if (f && !fileOn) g_fileCamUntil = now + 900.0;
        fileOn = f;
    }
    int want = 0;
    if (g_measuring == 1) want = g_measureView;
    else if (fileOn && now < g_fileCamUntil) want = fileCamMode();
    else want = menuView();
    const Ped p = fileOn ? game::me() : game::basePed();  // from a file: whoever is played (the lead is hidden while you're a model)
    if (!want || !p.valid() || !game::exists(p)) {
        if (g_cam >= 0) camOff();
        holdTick(p, false, now);
        return;
    }
    holdTick(p, g_holdStill, now);

    // right stick: around them and closer / further (not while measuring)
    util::Pad pad{};
    if (want < 9 && g_cam >= 0 && util::padState(&pad)) {
        auto axis = [](SHORT v) { const float f = float(v) / 32767.f; return std::fabs(f) < 0.25f ? 0.f : f; };
        g_orbit += axis(pad.rx) * 120.f * dt;
        g_zoom = std::max(0.5f, std::min(2.0f, g_zoom * (1.f - axis(pad.ry) * 0.9f * dt)));
    }
    const Vector3 c = game::coords(p);
    const Vector3 head = headOf(p);
    const Vector3 fwd = game::offset(p, 0, 1, 0);
    float fx = fwd.x - c.x, fy = fwd.y - c.y;
    const float fl = std::sqrt(fx * fx + fy * fy);
    if (fl > 0.01f) fx /= fl, fy /= fl; else fx = 0.f, fy = 1.f;
    const float deg = (want == 2 ? -45.f : want == 3 ? 45.f : want == 6 ? 180.f : want == 7 ? -25.f : want == 8 || want == 11 ? -90.f : want == 12 ? 90.f : 0.f) + (want >= 9 ? 0.f : g_orbit);
    const float a = deg * 0.01745329252f;
    const float dx = fx * std::cos(a) - fy * std::sin(a), dy = fx * std::sin(a) + fy * std::cos(a);
    const bool body = want == 4;
    // the face sits about 10 cm under the head bone (measured from the first close-ups)
    const Vector3 at = body ? game::vec(c.x, c.y, c.z + 0.05f)
                     : want == 10 ? game::vec(c.x, c.y, c.z + 0.08f)  // the midriff
                     : want >= 11 ? game::vec(c.x, c.y, c.z + 0.25f)  // an arm from the side
                     : want == 6 ? game::vec(c.x, c.y, c.z + 0.28f)   // the back
                     : want == 7 || want == 8 ? game::vec(c.x, c.y, c.z - 0.90f)  // the shoes
                                  : game::vec(head.x, head.y, head.z - 0.08f);
    const float dist = want == 9 ? 0.5f : want == 10 ? 0.9f : want >= 11 ? 1.5f : (body ? 2.6f : want == 5 ? 1.1f : want == 6 ? 1.35f : want == 7 || want == 8 ? 0.95f : 0.75f) * g_zoom;  // 5: the whole hairstyle
    g_camPos = game::vec(at.x + dx * dist, at.y + dy * dist, at.z + (body ? 0.15f : want == 10 ? 0.f : want == 5 ? 0.12f : want == 7 || want == 8 ? 0.35f : 0.02f));
    if (g_cam < 0) {
        if (!game::nativeOk(0x15B993B9A8320786ull)) { util::log("creator: close-up camera: CREATE_CAMERA isn't available"); g_camMode = 1; g_fileCamUntil = 0; return; }
        util::Ini ini;
        ini.load(util::dataDir() + L"settings.ini");
        uint32_t h = uint32_t(strtoul(ini.get("freecam_cam_hash", "0").c_str(), nullptr, 0));
        if (!h) h = util::joaat("DEFAULT_SCRIPTED_CAMERA");
        g_cam = CAM::CREATE_CAMERA(h, FALSE);
        if (g_cam < 0) { util::log("creator: close-up camera: the game made no camera (type %08X)", h); g_camMode = 1; return; }
        CAM::SET_CAM_ACTIVE(g_cam, TRUE);
        CAM::RENDER_SCRIPT_CAMS(TRUE, FALSE, 0, TRUE, FALSE, 0);
        util::writeFile(camStateFile(), "-1 -1");
        g_camChecked = false;
        g_camCheckAt = now + 0.5;
        util::log("creator: close-up camera on (type %08X, view %d)", h, want);
    }
    if (g_daylight || want == 9) {
        if (!g_clockHeld) { const bool d = g_daylight; g_daylight = true; daylightOn(); g_daylight = d; }
    } else daylightOff();
    g_camShown = want;
    CAM::SET_CAM_COORD(g_cam, g_camPos, FALSE);
    CAM::POINT_CAM_AT_COORD(g_cam, at);
    CAM::SET_CAM_FOV(g_cam, body ? 45.f : want >= 9 ? 30.f : 38.f);
    if (!g_camChecked && now >= g_camCheckAt) {
        g_camChecked = true;
        const Vector3 rc = CAM::GET_FINAL_RENDERED_CAM_COORD();
        const bool ok = CAM::IS_CAM_RENDERING(g_cam) || game::dist(rc, g_camPos) < 1.0f;
        util::log("creator: close-up camera %s (rendered at %.1f m from it)", ok ? "renders" : "doesn't render", game::dist(rc, g_camPos));
        if (!ok) { camOff(); g_camMode = 1; g_fileCamUntil = 0; util::toast("Close-up camera: the game didn't show it"); }
    }
}

// ---- Measuring skin tones and eye colours -------------------------------------------------------------------------------
// The game says nothing about how light a skin tone is or what colour an eye is, so they're measured once on screen.
// Kerosene\creator-measure.run (content: skin, eyes, or both) starts it on the lead you play: midday, the lead held
// still, a straight-on close-up; each skin tone, then each eye colour that fits goes on in turn. For each one the pass
// writes Kerosene\creator-measure.now (sequence, category, item, then where the head and both eyes are on screen, 0..1)
// and waits for Kerosene\creator-measure.ack to name that sequence: a sampler beside the game (measure.ps1) reads the
// screen there and adds a line to creator-measure.tsv. Afterwards the lead's own parts (or the picks) go back on, and
// the lists sort by what was measured. The .run file becomes .done.
std::wstring measureRun() { return util::dataDir() + L"creator-measure.run"; }
std::wstring measureNow() { return util::dataDir() + L"creator-measure.now"; }
std::wstring measureAck() { return util::dataDir() + L"creator-measure.ack"; }

std::string screenPoint(const Vector3& w) {
    float x = -1.f, y = -1.f;
    if (!game::worldToScreen(w, &x, &y)) x = y = -1.f;
    return util::fmt("%.4f\t%.4f", x, y);
}

bool listedFor(int lead, int s, const Cand& c);

void measureJob(std::vector<int> slots) {
    const Ped p = game::basePed();
    const int lead = leadOfModel(game::modelOf(p));
    if (lead < 0) { util::log("creator measure: play Jason or Lucia to measure"); g_measuring = 2; return; }
    util::toast("Character Creator: measuring skin tones and eye colours (a few minutes)");
    WAIT(3000);  // the camera and the light settle
    // the eye bones, when this skeleton has them where GTA V had them (FB_L_Eye_000 / FB_R_Eye_000)
    {
        const Vector3 h = headOf(p);
        const Vector3 l = PED::GET_PED_BONE_COORDS(p, 25260, game::vec(0, 0, 0)), r = PED::GET_PED_BONE_COORDS(p, 27474, game::vec(0, 0, 0));
        util::log("creator measure: head %.3f %.3f %.3f, eye bones %.3f %.3f %.3f / %.3f %.3f %.3f (%.3f m and %.3f m from the head)",
                  h.x, h.y, h.z, l.x, l.y, l.z, r.x, r.y, r.z, game::dist(l, h), game::dist(r, h));
    }
    int seq = 0, done = 0;
    for (int s : slots) {
        const std::vector<uint32_t> own = inCategory(p, s);
        std::vector<uint32_t> todo;
        if (!own.empty()) todo.push_back(own[0]);
        for (size_t i = 0; i < g_cands[s].size(); ++i) {
            metaped::PieceKey k;
            const uint32_t it = g_cands[s][i].item;
            if (std::find(todo.begin(), todo.end(), it) == todo.end() && listedFor(lead, s, g_cands[s][i]) &&
                metaped::pieceKey(p, it, &k, nullptr))
                todo.push_back(it);
            if ((i & 31) == 31) WAIT(0);
        }
        util::log("creator measure: %s: %d parts to measure", kSlots[s].label, int(todo.size()));
        g_measureView = s == 1 ? 10 : 9;  // skin on the bare midriff (the head turns as they idle), eyes on the face
        // Never frozen: borrowed eyes put on a frozen ped stay floating above the head (they never reach the face),
        // so the first pass's eye crops showed empty sockets. The camera follows the ped anyway.
        WAIT(1500);
        for (uint32_t item : todo) {
            if (!util::fileExists(measureRun()) || !game::exists(p)) break;  // stopped
            if (!wearPart(p, s, item).empty()) continue;
            WAIT(s == 1 ? 1500 : 3000);  // textures stream in (eyes: and settle into the face)
            // where to look: the head (eyes), or a point on the midriff's skin 11 cm in front of the ped's centre (skin)
            Vector3 anchor = headOf(p);
            if (s == 1) {
                const Vector3 c = game::coords(p), fw = game::offset(p, 0, 0.11f, 0.08f);
                anchor = game::vec(fw.x, fw.y, c.z + 0.08f);
            }
            ++seq;
            util::writeFile(measureNow(), util::fmt("%d\t%s\t%08X\t%s\t-1\t-1\t-1\t-1\n", seq, kSlots[s].cat, item, screenPoint(anchor).c_str()));
            const double t0 = util::now();
            bool acked = false;
            while (util::now() - t0 < 20.0) {
                WAIT(100);
                std::vector<std::string> a = util::readLines(measureAck());
                if (!a.empty() && atoi(a[0].c_str()) == seq) { acked = true; break; }
            }
            if (!acked) { util::log("creator measure: no sampler answered in 20 s: stopped (run measure.ps1 beside the game)"); goto out; }
            ++done;
        }
        {
            const uint32_t back = g_pick[lead][s] ? g_pick[lead][s] : (own.empty() ? 0 : own[0]);
            if (back) wearPart(p, s, back);
        }
    }
out:
    for (int s : slots) {  // the lead's look as it was
        const uint32_t back = g_pick[lead][s] ? g_pick[lead][s] : g_orig[lead][s];
        if (back) wearPart(p, s, back);
    }
    if (!player::state().freeze) ENTITY::FREEZE_ENTITY_POSITION(p, FALSE);
    util::writeFile(measureNow(), util::fmt("%d\tdone\n", seq + 1));
    util::log("creator measure: %d parts measured", done);
    g_measuring = 2;
}

void measureTick(double now) {
    static double start = now, next = 0;
    if (g_measuring == 2) {
        g_measuring = 0;
        _wrename(measureRun().c_str(), (util::dataDir() + L"creator-measure.done").c_str());
        readMeasure();
        readNoFit();
        util::toast("Character Creator: skin tones and eye colours measured");
        if (ui::isOpen()) ui::refresh();
        return;
    }
    if (g_measuring || now < next || now - start < 15.0) return;
    next = now + 2.0;
    if (!util::fileExists(measureRun()) || jobs::busy() || jobs::queued() || leadPlayed() < 0 || g_testPhase == 1 || g_testPhase == 2) return;
    std::vector<std::string> l = util::readLines(measureRun());
    const std::string what = l.empty() ? "" : util::lower(util::trim(l[0]));
    std::vector<int> slots;
    if (what != "eyes") slots.push_back(1);
    if (what != "skin") slots.push_back(2);
    g_measuring = 1;
    _wremove(measureAck().c_str());
    if (!jobs::post("Character Creator measuring", [slots] { measureJob(slots); })) g_measuring = 0;
}

// ---- Menu -----------------------------------------------------------------------------------------------------------

const Cand* candOf(int s, uint32_t item) {
    for (const Cand& c : g_cands[s]) if (c.item == item) return &c;
    return nullptr;
}

std::string partName(int s, uint32_t item) {
    for (const Cand& c : g_cands[s]) if (c.item == item) return c.label;
    return util::fmt("%08X", item);
}

void picked(int lead, int s, uint32_t item) {
    const uint32_t was = g_pick[lead][s];
    g_pick[lead][s] = item;
    g_bad[lead][s] = false;
    for (Track& t : g_track) { t.tries = 0; t.next = 0; }
    g_dirtyAt = util::now();
    if (!item && was && leadPlayed() == lead) jobs::post("Character Creator", [lead, s] { restoreOwn(lead, s); });
}

// The lead's own part in a category: what they had before the first change, else what the catalog saw on them.
uint32_t ownOf(int lead, int s) {
    if (g_orig[lead][s]) return g_orig[lead][s];
    return g_leadRows[lead][s].size() == 1 ? g_leadRows[lead][s][0] : 0;
}

// Parts seen not to sit on a lead (Kerosene\creator-nofit.txt, lines "lucia eyes 0DE7977A"): left out of the lists.
std::set<uint32_t> g_noFit[2][kSlotCount];
void readNoFit() {
    for (auto& l : g_noFit) for (auto& s : l) s.clear();
    int n = 0;
    for (const std::string& line : util::readLines(util::dataDir() + L"creator-nofit.txt")) {
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> f;
        for (const std::string& w : util::split(util::trim(line), ' ')) if (!w.empty()) f.push_back(w);
        if (f.size() < 3) continue;
        const int lead = util::lower(f[0]) == "jason" ? 0 : util::lower(f[0]) == "lucia" ? 1 : -1;
        int s = -1;
        for (int i = 0; i < kSlotCount; ++i) if (util::lower(f[1]) == kSlots[i].cat) s = i;
        if (lead < 0 || s < 0) continue;
        g_noFit[lead][s].insert(uint32_t(strtoul(f[2].c_str(), nullptr, 16)));
        ++n;
    }
    if (n) util::log("creator: %d part(s) left out as not fitting (creator-nofit.txt)", n);
}

// Eyes and Eye Detail come from the lead's own sex only, whatever Show Parts From says: they're placed at the height
// of the body they were made for, so a man's eyes float above Lucia's head (seen 2026-12-13: every man's eyes tried on
// her did, nearly every woman's sat right). Faces and bodies follow Show Parts From; skin, lashes, teeth: anyone's.
bool listedFor(int lead, int s, const Cand& c) {
    if (g_noFit[lead][s].count(c.item)) return false;
    if (s == 2 || s == 3) return (c.genders & ((lead == 0 ? G_MAN : G_WOMAN) | G_UNKNOWN)) != 0;
    if (s != 0 && s != 7 && s != 8) return true;
    const int f = g_filter[lead];
    return !f || (c.genders & (f | G_UNKNOWN));
}

std::string optLabel(int s, const Cand& c) {
    std::string n = c.label + (c.more ? util::fmt(" (+%d)", c.more) : "");
    if ((s == 1 || s == 2) && !c.colour.empty() && c.colour != "-") n = c.colour + " - " + n;
    return n;
}

int colourRank(const std::string& c) {
    static const char* const kOrder[] = {"Blue", "Grey", "Green", "Hazel", "Light Brown", "Brown", "Dark Brown"};
    for (int i = 0; i < 7; ++i) if (c == kOrder[i]) return i;
    return 9;
}

// Every part of one character that's listed for this lead goes on. How many did.
int copyFrom(int lead, const std::string& who) {
    const std::string key = "|" + util::lower(who) + "|";
    int got = 0;
    for (int s = 0; s < kSlotCount; ++s)
        for (int i = 1; i < int(g_shown[s].size()); ++i) {
            const Cand* c = candOf(s, g_shown[s][i]);
            if (c && ("|" + c->sources + "|").find(key) != std::string::npos) { picked(lead, s, g_shown[s][i]); ++got; break; }
        }
    return got;
}

// A / Enter on a part row: their own part, and again back to the pick (before / after).
void compare(int lead, int s) {
    if (g_pick[lead][s]) {
        g_cmp[lead][s] = g_pick[lead][s];
        picked(lead, s, 0);
        util::toast("%s's own %s (A / Enter again: back to %s)", kLeadName[lead], kSlots[s].label, partName(s, g_cmp[lead][s]).c_str());
    } else if (g_cmp[lead][s]) {
        picked(lead, s, g_cmp[lead][s]);
        util::toast("%s: %s again", kSlots[s].label, partName(s, g_cmp[lead][s]).c_str());
        g_cmp[lead][s] = 0;
    } else {
        util::toast("Pick a %s with Left / Right first: A / Enter then switches between it and their own", kSlots[s].label);
        return;
    }
    ui::refresh();
}

void rootPage(ui::Menu& m) {
    if (!g_catalogRead) readCatalog();
    const int lead = leadEdited();
    static const std::vector<std::string> kWho = {"The One You Play", "Jason", "Lucia"};
    m.list("Character", &g_who, kWho, "Whose look you're making. Changes show on them live when you play them.", [] { ui::refresh(); })
        .val([] { const int l = leadEdited(); return std::string(l < 0 ? "-" : kLeadName[l]); });
    if (lead < 0) {
        m.info("Play Jason or Lucia", "Their looks are made while you play them (or pick one above).");
        return;
    }
    if (g_cands[0].empty()) {
        m.info("No parts yet", "The parts come from Kerosene\\creator-catalog.tsv, which the research pass writes. It's empty or missing.");
    }
    static const std::vector<std::string> kShow = {"Women", "Men", "Everyone"};
    g_filterSel = g_filter[lead] == G_WOMAN ? 0 : g_filter[lead] == G_MAN ? 1 : 2;
    m.list("Show Parts From", &g_filterSel, kShow, "Whose faces and bodies are listed below (and in Copy From). Skin, eyes, lashes "
           "and teeth come from everyone. Characters the creator couldn't tell are always listed.", [lead] {
        g_filter[lead] = g_filterSel == 0 ? G_WOMAN : g_filterSel == 1 ? G_MAN : 0;
        g_dirtyAt = util::now();
        ui::refresh();
    });
    const bool live = leadPlayed() == lead;
    const Ped me = game::basePed();
    for (int s = 0; s < kSlotCount; ++s) {
        // the options: their own part, then every part that fits this body (checked live while you play them)
        const uint32_t own = ownOf(lead, s);
        std::vector<const Cand*> list;
        for (const Cand& c : g_cands[s]) {
            if (c.item == own || !listedFor(lead, s, c)) continue;
            if (live) {
                auto f = g_fit[lead].find(c.item);
                if (f == g_fit[lead].end()) {
                    metaped::PieceKey k;
                    f = g_fit[lead].emplace(c.item, metaped::pieceKey(me, c.item, &k, nullptr) ? 1 : 0).first;
                }
                if (!f->second) continue;
            }
            list.push_back(&c);
        }
        std::sort(list.begin(), list.end(), [s](const Cand* a, const Cand* b) {
            if (s == 1 && (a->lum >= 0) != (b->lum >= 0)) return a->lum >= 0;  // measured first, lightest to darkest
            if (s == 1 && a->lum != b->lum) return a->lum > b->lum;
            if (s == 2) {                                                        // by eye colour, then lighter first
                const int ra = colourRank(a->colour), rb = colourRank(b->colour);
                if (ra != rb) return ra < rb;
                if (a->lum != b->lum) return a->lum > b->lum;
            }
            return a->label < b->label;
        });
        std::vector<std::string> opts = {util::fmt("%s's Own", kLeadName[lead])};
        g_shown[s].assign(1, 0);
        for (const Cand* c : list) { g_shown[s].push_back(c->item); opts.push_back(optLabel(s, *c)); }
        g_sel[s] = 0;
        for (int i = 1; i < int(g_shown[s].size()); ++i) if (g_shown[s][i] == g_pick[lead][s]) g_sel[s] = i;
        if (g_pick[lead][s] && !g_sel[s]) {  // picked, but not listed now (doesn't fit, or Show Parts From)
            g_shown[s].push_back(g_pick[lead][s]);
            const Cand* c = candOf(s, g_pick[lead][s]);
            opts.push_back((c ? optLabel(s, *c) : partName(s, g_pick[lead][s])) + (live && g_fit[lead].count(g_pick[lead][s]) && !g_fit[lead][g_pick[lead][s]] ? " (doesn't fit)" : ""));
            g_sel[s] = int(opts.size()) - 1;
        }
        const int n = int(opts.size()) - 1;
        std::string order = s == 1 ? " Lightest first." : s == 2 ? " Grouped by colour." : "";
        m.list(kSlots[s].label, &g_sel[s], opts,
               util::fmt("%s %d to look through with Left / Right (D-pad): it changes on them when you stop; hold to go fast.%s "
                         "A / Enter: their own, and again back to this one. Named after the character it comes from (+N: N more "
                         "share it).", kSlots[s].desc, n, order.c_str()),
               [lead, s] { picked(lead, s, g_shown[s][g_sel[s]]); })
            .onEnter([lead, s] { compare(lead, s); });
    }
    // Copy From: a whole character at once, picked from a list (no typing: works on a pad)
    g_copyNames.clear();
    for (const Character& c : g_chars) {
        if (c.name == kLeadName[lead]) continue;
        if (g_filter[lead] && !(c.gender & (g_filter[lead] | G_UNKNOWN))) continue;
        g_copyNames.push_back(c.name);
    }
    if (!g_copyNames.empty()) {
        g_copySel = std::max(0, std::min(g_copySel, int(g_copyNames.size()) - 1));
        m.list("Copy From", &g_copySel, g_copyNames, "Left / Right to choose a character, A / Enter to put on their face, skin tone, eyes "
               "and every other part above that fits. Fine-tune each one afterwards.", [] {})
            .onEnter([lead] {
                const std::string who = g_copyNames[size_t(g_copySel)];
                const int got = copyFrom(lead, who);
                if (got) util::toast("%s: %d part%s from %s", kLeadName[lead], got, got == 1 ? "" : "s", who.c_str());
                else util::toast("None of %s's parts fit %s", who.c_str(), kLeadName[lead]);
                ui::refresh();
            });
    }
    m.action("Search By Name...", "Type part of a character's name (\"bianca\", \"alicia\") to copy them, as Copy From does.", [lead] {
        ui::textInput("Copy which character?", "", [lead](const std::string& q) {
            const std::string ql = util::lower(util::trim(q));
            if (ql.empty()) return;
            for (const Character& c : g_chars) {
                if (c.name == kLeadName[lead] || util::lower(c.name).find(ql) == std::string::npos) continue;
                const int got = copyFrom(lead, c.name);
                if (!got) continue;
                for (int i = 0; i < int(g_copyNames.size()); ++i) if (g_copyNames[size_t(i)] == c.name) g_copySel = i;
                util::toast("%s: %d part%s from %s", kLeadName[lead], got, got == 1 ? "" : "s", c.name.c_str());
                ui::refresh();
                return;
            }
            util::toast("No character matches \"%s\"", q.c_str());
        });
    });
    m.action("Random Face & Skin", "Picks a random face, skin tone and eye colour from the parts listed.", [lead] {
        for (int s : {0, 1, 2})
            if (g_shown[s].size() > 1) picked(lead, s, g_shown[s][1 + rand() % (g_shown[s].size() - 1)]);
        ui::refresh();
    });
    m.action("Back To Their Own Look", "Every part above back to the character's own.", [lead] {
        for (int s = 0; s < kSlotCount; ++s) if (g_pick[lead][s]) picked(lead, s, 0);
        ui::refresh();
    });
    if (const int hb = wardrobe::hairBodyMenu(); hb >= 0)
        m.link("Hair, Brows & Makeup", hb, "Hairstyle, hair colour, brows, facial hair, makeup, nails, tattoos: the game's own wardrobe, kept on in "
               "cutscenes by the game itself.");
    if (const int bs = bodyshape::rootMenu(); bs >= 0)
        m.link("Face Shape, Body & Height", bs, "Body Shape: face shape, fat and muscle, chest, hips, height. Jason and Lucia each keep their own.");
    m.link("Saved Looks", g_looksMenu, "Save this look, or put a saved one on.");
    static const std::vector<std::string> kCam = {"Follows The Row", "Off", "Face", "Face, Left Side", "Face, Right Side", "Whole Body"};
    m.list("Close-Up Camera", &g_camMode, kCam, "A camera on them while this page is open. Follows The Row: their face on the face "
           "rows, their whole body on Skin Tone and the body rows. On a pad the right stick turns it around them and zooms. "
           "Back to the game camera when the menu closes.", [] { g_dirtyAt = util::now(); });
    m.toggle("Daylight While Previewing", &g_daylight, "Midday while the close-up camera is on, so skin and eyes show as they are; "
             "the clock goes back to where it was after.", [] { g_dirtyAt = util::now(); });
    m.toggle("Hold Still While Editing", &g_holdStill, "While the close-up camera is on, the character stops looking around and "
             "fidgeting, so the face stays put while you compare parts. They move as normal again when it's off.",
             [] { g_dirtyAt = util::now(); });
    m.toggle("Keep It On", &g_keepOn, "Puts the parts back whenever the game rebuilds the character's look (safe houses, respawns, cutscenes). "
             "Off: they stay until the game changes them.", [] { g_dirtyAt = util::now(); });
    m.toggle("Keep Skin Clean", &g_cleanSkin, "With a Skin Tone picked: leaves out the layers the game darkens their skin with over time, "
             "which show as brown patches on another skin. Needs Keep It On.", [] { g_dirtyAt = util::now(); });
    m.toggle("Natural Face", &g_natural[lead], "Without eyeshadow, eyeliner and lipstick (the blush stays), through clothes changes and loads. Turn it off "
             "to wear make-up from the salon again. Needs Keep It On.", [] { g_dirtyAt = util::now(); });
    m.action("Keep This Hair", "The hair and hair colour they have on now stay on through clothes changes and loads, until you pick another one "
             "here (or their own).", [lead] {
        const Ped p = game::basePed();
        if (leadOfModel(game::modelOf(p)) != lead) return util::toast("Play %s first", kLeadName[lead]);
        for (int s : {kHairSlot, kHairColourSlot}) {
            const std::vector<uint32_t> on = inCategory(p, s);
            if (on.size() == 1) picked(lead, s, on[0]);
        }
        util::toast("%s's hair stays on", kLeadName[lead]);
        ui::refresh();
    });
    m.action("Save Whole Outfit", "Keeps the hair, hair colour and clothes they wear now as one set, and puts it back on after a load. "
             "Bought clothes, other outfits and mission clothes are left alone. Needs Keep It On.", [] { wholeSave(); });
    m.action("Forget Whole Outfit", "The game's own saved clothes stay on after a load.", [] { wholeForget(); });
    m.toggle("No Bruises", &g_noBruises, "With a Skin Tone picked: no black eye, split lip, cuts or blood after they get hurt. "
             "Their health isn't changed. Needs Keep It On.", [] { g_dirtyAt = util::now(); });
    m.info("Catalog", "How many characters the parts were read from, and how many skin tones and eye colours were measured for sorting.",
           [] {
               int ms = 0;
               for (int s : {1, 2}) for (const Cand& c : g_cands[s]) if (c.lum >= 0) ++ms;
               return util::fmt("%d characters, %d measured", g_catalogModels, ms);
           });
}

// A saved look's body shape: look.<name>.<lead>.shape = 1, then look.<name>.<lead>.shape.<Body Shape key> = value.
std::string lookShapeKey(const std::string& name, int lead) { return util::fmt("look.%s.%s.shape", name.c_str(), kLeadId[lead]); }
void clearLookShape(util::Ini& ini, const std::string& name, int lead) {
    const std::string p = lookShapeKey(name, lead);
    for (auto& kv : ini.kv)
        if (kv.first == p || (kv.first.size() > p.size() && kv.first.compare(0, p.size() + 1, p + ".") == 0)) kv.second.clear();
}

void saveLook(int lead, const std::string& raw) {
    std::string name = util::trim(raw);
    name.erase(std::remove_if(name.begin(), name.end(), [](char c) { return c == '|' || c == '=' || c == '.'; }), name.end());
    if (name.empty()) return;
    util::Ini ini;
    ini.load(iniFile());
    std::vector<std::string> names = util::split(ini.get("looks"), '|');
    if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    std::string joined;
    for (const std::string& n : names) if (!n.empty()) joined += (joined.empty() ? "" : "|") + n;
    ini.set("looks", joined);
    for (int s = 0; s < kSlotCount; ++s)
        ini.set(util::fmt("look.%s.%s.%s", name.c_str(), kLeadId[lead], kSlots[s].cat), g_pick[lead][s] ? util::fmt("%08X", g_pick[lead][s]) : "");
    // the body shape too (face shape, body, height: Body Shape's values), so a saved look is the whole person
    clearLookShape(ini, name, lead);
    ini.set(lookShapeKey(name, lead), "1");
    for (const auto& kv : bodyshape::exportShape(lead)) ini.set(lookShapeKey(name, lead) + "." + kv.first, kv.second);
    ini.save(iniFile(), "# Kerosene Character Creator: the parts picked for Jason and Lucia\n");
    g_iniTime = iniTime();
    util::toast("Saved \"%s\" (parts and body shape)", name.c_str());
    ui::refresh();
}

bool lookHas(const util::Ini& ini, const std::string& name, int lead) {
    for (int s = 0; s < kSlotCount; ++s)
        if (!ini.get(util::fmt("look.%s.%s.%s", name.c_str(), kLeadId[lead], kSlots[s].cat)).empty()) return true;
    return ini.get(lookShapeKey(name, lead)) == "1";
}

// Puts a saved look's body shape back, when it has one (looks saved before 2026-12-13 don't: the shape is left as it is).
bool wearLookShape(const util::Ini& ini, const std::string& name, int lead) {
    const std::string p = lookShapeKey(name, lead);
    if (ini.get(p) != "1") return false;
    std::map<std::string, std::string> v;
    for (const auto& kv : ini.kv)
        if (kv.first.size() > p.size() + 1 && kv.first.compare(0, p.size() + 1, p + ".") == 0 && !kv.second.empty())
            v[kv.first.substr(p.size() + 1)] = kv.second;
    bodyshape::importShape(lead, v);
    return true;
}

void looksPage(ui::Menu& m) {
    util::Ini ini;
    ini.load(iniFile());
    const int lead = leadEdited();
    if (lead < 0) { m.info("Play Jason or Lucia", "Looks are saved per character."); return; }
    m.action("Save As New Look", "Saves every part picked for this character, and their Body Shape (face shape, body, height), as \"Look 1\", \"Look 2\"... (no typing: works on a pad).", [lead] {
        util::Ini ini;
        ini.load(iniFile());
        const std::vector<std::string> names = util::split(ini.get("looks"), '|');
        for (int n = 1;; ++n) {
            const std::string name = util::fmt("Look %d", n);
            if (std::find(names.begin(), names.end(), name) == names.end() || !lookHas(ini, name, lead)) { saveLook(lead, name); break; }
        }
    });
    m.action("Save With A Name...", "Saves every part picked for this character, and their Body Shape, under a name you type.", [lead] {
        ui::textInput("Name this look", "", [lead](const std::string& raw) { saveLook(lead, raw); });
    });
    for (const std::string& name : util::split(ini.get("looks"), '|')) {
        if (name.empty() || !lookHas(ini, name, lead)) continue;
        m.action(name, "A / Enter: put this saved look on (parts, and the body shape when it was saved with one). Right: delete it.", [name, lead] {
            util::Ini ini;
            ini.load(iniFile());
            for (int s = 0; s < kSlotCount; ++s)
                picked(lead, s, uint32_t(strtoul(ini.get(util::fmt("look.%s.%s.%s", name.c_str(), kLeadId[lead], kSlots[s].cat)).c_str(), nullptr, 16)));
            const bool shape = wearLookShape(ini, name, lead);
            util::toast("Wearing \"%s\"%s", name.c_str(), shape ? " (parts and body shape)" : "");
        }).right([name, lead] {
            util::Ini ini;
            ini.load(iniFile());
            for (int s = 0; s < kSlotCount; ++s) ini.set(util::fmt("look.%s.%s.%s", name.c_str(), kLeadId[lead], kSlots[s].cat), "");
            clearLookShape(ini, name, lead);
            ini.save(iniFile(), "# Kerosene Character Creator: the parts picked for Jason and Lucia\n");
            g_iniTime = iniTime();
            util::toast("Deleted \"%s\" for %s", name.c_str(), kLeadName[lead]);
            ui::refresh();
        }, "Delete");
    }
}

}  // namespace

int buildMenu() {
    if (!g_loaded) load();
    g_root = ui::create("Character Creator", "character_creator");
    g_looksMenu = ui::create("Saved Looks");
    ui::get(g_root).rebuild = rootPage;
    ui::get(g_looksMenu).rebuild = looksPage;
    return g_root;
}

void tick(double now) {
    if (!g_loaded) { load(); g_iniTime = iniTime(); }
    if (g_dirtyAt && now - g_dirtyAt > 0.5) {
        g_dirtyAt = 0;
        save();
        g_iniTime = iniTime();
        g_nextCheck = 0;
    }
    iniWatch(now);
    measureTick(now);
    camTick(now);
    if (!g_catalogRead && game::me().valid()) readCatalog();
    testTick(now);
    keepTick(now);
}

void wholeHold() {
    const Ped p = game::basePed();
    const int lead = leadOfModel(game::modelOf(p));
    if (lead >= 0) g_wholeHeld[lead] = p;
}
void testWhole(const std::string& what) {
    wholeRead();
    const Ped p = game::basePed();
    const int lead = leadOfModel(game::modelOf(p));
    if (what == "save") return wholeSave();
    if (what == "forget") return wholeForget();
    if (what == "unhold") { g_wholeHeld[0] = g_wholeHeld[1] = Ped(); return; }
    if (what.rfind("set:", 0) == 0) {  // set:ITEM,ITEM: these pieces on as one look, next to what's there (nothing saved)
        const std::vector<uint32_t> items = hexList(what.substr(4));
        jobs::post("Lab", [p, items] {
            std::string why;
            const bool ok = metaped::dress(p, items, &why);
            for (int i = 0; ok && i < 50 && missingFrom(items, wholeOn(p)); ++i) WAIT(100);
            util::log("creator: whole: set: %d asked, %d missing %s", int(items.size()), missingFrom(items, wholeOn(p)), why.c_str());
        });
        return;
    }
    if (lead < 0) return util::log("creator: whole: not Jason or Lucia");
    if (what == "wear") { jobs::post("Whole Outfit", [p, lead] { wholeWear(p, lead); }); return; }
    std::string known;
    for (const auto& v : g_whole[lead].records) known += (known.empty() ? "" : "|") + hexText(v);
    util::log("creator: whole: set %s; records %s; on %s; record now %s; held %d, due %d", hexText(g_whole[lead].items).c_str(), known.c_str(),
              hexText(wholeOn(p)).c_str(), hexText(recordWorn(p, lead)).c_str(), wholeHeld(p, lead) ? 1 : 0, wholeDue(p, lead) ? 1 : 0);
}
}  // namespace creator
