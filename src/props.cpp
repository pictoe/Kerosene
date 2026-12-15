// My Models: props from outside the game, added to its archives under names of their own (nothing of the game's is replaced; made by
// character-creator\newmodel, listed in Kerosene\models-own.txt as `model name|label|what it is`). The game's own streamer loads them.
// Any other prop of the game works too, by name. Kept props are put back in later sessions (Kerosene\props-placed.txt).
#include "kerosene.h"
#include <cmath>

namespace props {
namespace {
struct Own { std::string model, label, about; bool moves = false; };
struct Placed { std::string model, label; uint64_t key = 0; Vector3 at{}; float heading = 0; Entity e; bool trying = false; double next = 0; };
std::vector<Own> g_own;
std::vector<Placed> g_placed;
int g_menu = -1, g_sel = -1;
float g_ahead = 4.f, g_lift = 0.f, g_turn = 0.f, g_baseZ = 0.f, g_baseHeading = 0.f;  // Turn and Height count from where it stood when selected
bool g_keep = false, g_loaded = false;
double g_next = 0;

std::wstring ownPath() { return util::dataDir() + L"models-own.txt"; }
std::wstring keptPath() { return util::dataDir() + L"props-placed.txt"; }

void loadOwn() {
    g_own.clear();
    for (const std::string& raw : util::readLines(ownPath())) {
        const std::string l = util::trim(raw);
        if (l.empty() || l[0] == '#') continue;
        const std::vector<std::string> p = util::split(l, '|');
        g_own.push_back({util::trim(p[0]), p.size() > 1 ? util::trim(p[1]) : util::trim(p[0]), p.size() > 2 ? util::trim(p[2]) : "", p.size() > 3 && util::trim(p[3]) == "moves"});
    }
}
void saveKept() {
    std::string out = "# Kerosene: props you placed (My Models): model|label|x|y|z|heading. Written while Keep For Next Time is on.\n";
    if (g_keep) for (const Placed& p : g_placed) out += util::fmt("%s|%s|%.3f|%.3f|%.3f|%.2f\n", p.model.c_str(), p.label.c_str(), p.at.x, p.at.y, p.at.z, p.heading);
    util::writeFile(keptPath(), out);
}
uint64_t keyOf(const std::string& s) {
    return s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') ? strtoull(s.c_str(), nullptr, 16) : util::modelKey(s);
}
// Worker fiber. The prop stands still: these models bring no physics of their own.
bool make(Placed* p, std::string* why) {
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
Vector3 spotAhead(float ahead) {
    Vector3 at = game::offset(game::me(), 0.f, ahead, 0.f);
    float z = 0;
    const Vector3 me = game::coords(game::me());
    // the ground there, unless a roof or a bridge over you was found
    at.z = game::groundZ(at, &z) && std::fabs(z - me.z) < 3.f ? z : me.z - 1.f;
    return at;
}
void select(int i) {
    g_sel = i, g_lift = g_turn = 0;
    if (i >= 0 && i < int(g_placed.size())) g_baseZ = g_placed[i].at.z, g_baseHeading = g_placed[i].heading;
}
void place(const std::string& model, const std::string& label) {
    jobs::post("place prop", [model, label] {
        if (!game::exists(game::me())) return;
        Placed p;
        p.model = model, p.label = label, p.key = keyOf(model);
        p.at = spotAhead(g_ahead);
        p.heading = game::heading(game::me());  // a model's front is its -Y side: it faces you
        std::string why;
        if (!make(&p, &why)) return util::notify("%s: %s", label.c_str(), why.c_str());
        g_placed.push_back(p);
        select(int(g_placed.size()) - 1);
        if (g_keep) saveKept();
        util::notify("%s placed", label.c_str());
        ui::refresh();
    });
}
Placed* sel() { return g_sel >= 0 && g_sel < int(g_placed.size()) ? &g_placed[g_sel] : nullptr; }
void put(Placed* p) {
    if (game::exists(p->e)) {
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(p->e, p->at, FALSE, FALSE, FALSE, 0.f);
        ENTITY::SET_ENTITY_HEADING(p->e, p->heading);
    }
    if (g_keep) saveKept();
}
void removeAt(int i) {
    if (i < 0 || i >= int(g_placed.size())) return;
    game::deleteEntity(g_placed[i].e);
    g_placed.erase(g_placed.begin() + i);
    select(int(g_placed.size()) - 1);
    if (g_keep) saveKept();
}
}  // namespace

int buildMenu() {
    g_menu = ui::create("My Models", "world");
    ui::get(g_menu).rebuild = [](ui::Menu& m) {
        loadOwn();
        for (const Own& o : g_own) {
            if (o.moves) {
                m.action(o.label, o.about + " Comes alive in front of you and follows you. Gone after a game restart.", [o] {
                    jobs::post("creature", [o] {
                        std::string why;
                        if (!creatures::spawn(o.model, o.label, g_ahead, &why)) return util::notify("%s: %s", o.label.c_str(), why.c_str());
                        util::notify("%s is here", o.label.c_str());
                        ui::refresh();
                    });
                });
                continue;
            }
            m.action(o.label, o.about.empty() ? "Stands it on the ground in front of you." : o.about + " Stands on the ground in front of you.", [o] { place(o.model, o.label); });
        }
        creatures::rows(m);
        if (g_own.empty()) m.info("No models added yet", "Add your own with character-creator\\newmodel\\import-model.ps1; they show up here after a game restart.");
        m.action("Any Prop By Name...", "Type the model name of any prop in the game, or its 0x key.", [] {
            ui::textInput("Prop model name:", "", [](const std::string& s) { const std::string n = util::trim(s); if (!n.empty()) place(n, n); });
        });
        m.real("Distance", &g_ahead, 1.5f, 30.f, 0.5f, "%.1f m", "How far in front of you the next one is placed.");
        if (sel()) {
            m.info("Selected", "The prop the rows below work on: the last one placed, or the one picked with Select Nearest.", [] { Placed* q = sel(); return q ? q->label : std::string("none"); });
            m.real("Turn", &g_turn, -180.f, 180.f, 5.f, "%.0f deg", "Turns the selected prop.", [] {
                if (Placed* q = sel()) q->heading = g_baseHeading + g_turn * 0.0174532925f, put(q);  // the game's headings are radians
            });
            m.real("Height", &g_lift, -3.f, 20.f, 0.1f, "%.1f m", "Raises or lowers the selected prop.", [] {
                if (Placed* q = sel()) q->at.z = g_baseZ + g_lift, put(q);
            });
            m.action("Bring Here", "Moves the selected prop to the ground in front of you, facing you.", [] { if (Placed* q = sel()) { q->at = spotAhead(g_ahead); q->heading = game::heading(game::me()); put(q); select(g_sel); } });
            m.action("Select Nearest", "Selects the placed prop closest to you.", [] {
                const Vector3 me = game::coords(game::me());
                float best = 1e9f;
                for (int i = 0; i < int(g_placed.size()); ++i) { const float d = game::dist(me, g_placed[i].at); if (d < best) best = d, g_sel = i; }
                select(g_sel);
                ui::refresh();
            });
            m.action("Remove Selected", "Takes the selected prop away.", [] { jobs::post("remove prop", [] { removeAt(g_sel); ui::refresh(); }); });
            m.action("Remove All", "Takes away every prop you placed here.", [] { jobs::post("remove props", [] { while (!g_placed.empty()) removeAt(int(g_placed.size()) - 1); ui::refresh(); }); });
        }
        m.toggle("Keep For Next Time", &g_keep, "Remembers what you placed and where, and puts it back in later sessions when you come near.", [] { saveKept(); });
    };
    return g_menu;
}

// Props the game dropped (or that were kept from an earlier session) come back when you're within 120 m.
void tick(double now) {
    if (!g_loaded) {
        g_loaded = true;
        loadOwn();
        for (const std::string& raw : util::readLines(keptPath())) {
            const std::string l = util::trim(raw);
            const std::vector<std::string> f = util::split(l, '|');
            if (l.empty() || l[0] == '#' || f.size() < 6) continue;
            Placed p;
            p.model = f[0], p.label = f[1], p.key = keyOf(f[0]);
            p.at = game::vec(strtof(f[2].c_str(), nullptr), strtof(f[3].c_str(), nullptr), strtof(f[4].c_str(), nullptr));
            p.heading = strtof(f[5].c_str(), nullptr);
            g_placed.push_back(p);
        }
        g_keep = !g_placed.empty();
        select(int(g_placed.size()) - 1);
        if (g_keep) util::log("props: %zu kept from before", g_placed.size());
    }
    if (now < g_next || g_placed.empty()) return;
    g_next = now + 1.0;
    const Ped me = game::me();
    if (!game::exists(me)) return;
    const Vector3 at = game::coords(me);
    for (size_t i = 0; i < g_placed.size(); ++i) {
        Placed& p = g_placed[i];
        if (p.trying || now < p.next || game::exists(p.e) || game::dist(at, p.at) > 120.f) continue;
        p.trying = true, p.next = now + 15.0;
        const uint64_t key = p.key;
        const Vector3 where = p.at;
        jobs::post("put prop back", [key, where] {
            for (Placed& q : g_placed) {
                if (q.key != key || game::dist(q.at, where) > 0.01f) continue;
                Placed copy = q;
                std::string why;
                const bool ok = make(&copy, &why);
                bool used = false;
                for (Placed& r : g_placed) if (r.key == key && r.trying && game::dist(r.at, copy.at) < 0.01f) { r.trying = false; if (ok) r.e = copy.e, used = true; break; }
                if (ok && !used) game::deleteEntity(copy.e);  // removed or moved meanwhile
                if (!ok) util::log("props: %s: %s", copy.label.c_str(), why.c_str());
                break;
            }
        });
        break;  // one at a time
    }
}

}  // namespace props
