// Kerosene (local build) - Character Creator research. Not part of upstream Kerosene.
//
// While Kerosene\creator-research.run exists, ~15 s after a load, a job spawns each adult ped model (story characters
// first) as a helper ped behind the player, puts each of its looks on, and writes every piece it wears to
// Kerosene\creator-catalog.tsv: the model, the look, the body gender, the piece's item, its MetaPed category, and its
// key when the game's record holds one. The two leads' own pieces come first. Models already written are listed in
// Kerosene\creator-research.progress, so a later load carries on where this one stopped. It pauses while the player
// moves or drives. Each run stops after
// kBudgetSeconds; delete creator-research.run to stop it early. When every model is done the .run file becomes .done.
#include "kerosene.h"

#include <algorithm>
#include <cstdio>
#include <set>

namespace creator_research {
namespace {
#include "bodyshape_adult.inc"

constexpr double kBudgetSeconds = 50 * 60;
constexpr int kStoryLooks = 4, kAmbientLooks = 1;

std::wstring runFile() { return util::dataDir() + L"creator-research.run"; }
std::wstring progressFile() { return util::dataDir() + L"creator-research.progress"; }
std::wstring catalogFile() { return util::dataDir() + L"creator-catalog.tsv"; }

bool adult(uint64_t k) { return std::binary_search(std::begin(kAdultModels), std::end(kAdultModels), k); }

std::set<uint64_t> doneModels() {
    std::set<uint64_t> out;
    if (FILE* f = _wfopen(progressFile().c_str(), L"r")) {
        char line[64];
        while (fgets(line, sizeof line, f)) if (uint64_t k = strtoull(line, nullptr, 16)) out.insert(k);
        fclose(f);
    }
    return out;
}
void markDone(uint64_t k) {
    if (FILE* f = _wfopen(progressFile().c_str(), L"a")) { fprintf(f, "%016llX\n", (unsigned long long)k); fclose(f); }
}

// model \t name \t look \t gender \t item \t category \t category name \t key lo \t key hi \t key at
int writePieces(FILE* f, uint64_t model, const std::string& name, int look, int gender, const Ped& p) {
    std::vector<metaped::Worn> w;
    std::string why;
    if (!metaped::worn(p, &w, &why)) {
        fprintf(f, "%016llX\t%s\t%d\t%d\t-\t-\tunreadable: %s\t-\t-\t-\n", (unsigned long long)model, name.c_str(), look, gender,
                why.c_str());
        return 0;
    }
    for (const metaped::Worn& x : w)
        fprintf(f, "%016llX\t%s\t%d\t%d\t%08X\t%08X\t%s\t%016llX\t%08X\t%d\n", (unsigned long long)model, name.c_str(), look, gender,
                x.item, x.cat, metaped::name(x.cat).c_str(), (unsigned long long)x.key.lo, x.key.hi, x.keyAt);
    return int(w.size());
}

bool readyToRender(const Ped& p) { return vh::invoke<BOOL>(0x273014C35F437051ull, p) != FALSE; }

void run() {
    const double start = util::now();
    util::log("creator research: start");
    if (!metaped::supported(nullptr) || !looks::supported(nullptr)) {
        util::log("creator research: MetaPed or looks not supported on this build: stopped");
        return;
    }
    FILE* f = _wfopen(catalogFile().c_str(), L"a");
    if (!f) { util::log("creator research: can't open creator-catalog.tsv"); return; }
    std::set<uint64_t> done = doneModels();
    const Ped me = game::me();
    // the lead played now, as the game dresses them
    {
        const uint64_t k = game::modelOf(me);
        const int n = writePieces(f, k, "lead:" + peds::nameOf(k), -1, metaped::bodyGender(me), me);
        fflush(f);
        util::log("creator research: the lead wears %d pieces", n);
    }
    // story characters first, then everyone else; adults only
    std::vector<const models::Model*> order;
    for (int pass = 0; pass < 2; ++pass)
        for (const models::Model& m : models::list(models::PEDS)) {
            const bool story = m.category == "Story Characters" || m.name.rfind("cs_", 0) == 0 || m.name.rfind("player_", 0) == 0;
            if ((pass == 0) != story || m.state < 0 || !adult(m.key) || done.count(m.key)) continue;
            if (std::find(order.begin(), order.end(), &m) == order.end()) order.push_back(&m);
        }
    util::log("creator research: %d models to read (%d done before)", int(order.size()), int(done.size()));
    int models = 0, pieces = 0, failed = 0;
    for (const models::Model* m : order) {
        if (util::now() - start > kBudgetSeconds || !util::fileExists(runFile())) break;
        // only while the player stands still on foot, out of the way of play: moving, driving or no player pauses it
        int paused = 0;
        while (game::exists(game::me()) && (PED::IS_PED_IN_ANY_VEHICLE(game::me(), FALSE, FALSE, FALSE) || ENTITY::GET_ENTITY_SPEED(game::me()) > 0.5f)) {
            if (paused++ == 0) util::log("creator research: paused while you move");
            WAIT(1000);
            if (util::now() - start > kBudgetSeconds || !util::fileExists(runFile())) break;
        }
        if (!game::exists(game::me())) { WAIT(1000); continue; }
        if (util::now() - start > kBudgetSeconds || !util::fileExists(runFile())) break;
        const bool story = m->name.rfind("cs_", 0) == 0 || m->category == "Story Characters";
        Ped p;
        const Ped self = game::me();
        if (!game::loadModel(m->key, 8000) || !game::createHelperPed(m->key, game::offset(self, 0.f, -5.f, 0.f), game::heading(self), &p)) {
            fprintf(f, "%016llX\t%s\t-\t-\t-\t-\tnot spawned\t-\t-\t-\n", (unsigned long long)m->key, m->name.c_str());
            fflush(f);
            markDone(m->key);
            ++failed;
            game::releaseModel(m->key);
            continue;
        }
        for (int i = 0; i < 60 && !readyToRender(p); ++i) WAIT(50);
        const int gender = metaped::bodyGender(p);
        const int n = looks::count(p);
        const int cap = std::min(std::max(n, 1), story ? kStoryLooks : kAmbientLooks);
        for (int i = 0; i < cap; ++i) {
            if (n > 0) {
                std::string why;
                const looks::Result r = looks::wear(p, i, &why);
                if (r != looks::Result::Done) {
                    fprintf(f, "%016llX\t%s\t%d\t%d\t-\t-\tlook not worn: %s %s\t-\t-\t-\n", (unsigned long long)m->key, m->name.c_str(), i,
                            gender, looks::text(r), why.c_str());
                    continue;
                }
                WAIT(250);
            }
            pieces += writePieces(f, m->key, m->name, n > 0 ? i : -1, gender, p);
        }
        fflush(f);
        game::deleteEntity(p);
        game::releaseModel(m->key);
        markDone(m->key);
        if (++models % 25 == 0) {
            util::log("creator research: %d models, %d pieces so far", models, pieces);
            util::toast("Creator research: %d models read", models);
        }
    }
    fclose(f);
    const bool all = doneModels().size() >= done.size() + order.size();
    util::log("creator research: this run read %d models (%d not spawned), %d pieces, in %.0f s%s", models, failed, pieces,
              util::now() - start, all ? "; every model is done" : "; the rest on the next load");
    util::notify("Creator research: %d models read%s", models, all ? ", all done" : " (continues next load)");
    if (all) MoveFileExW(runFile().c_str(), (util::dataDir() + L"creator-research.done").c_str(), MOVEFILE_REPLACE_EXISTING);
}
}  // namespace

void tick(double now) {
    static double start = now;
    static bool done = false;
    if (done || now - start < 15.0 || !models::validationDone() || !game::me().valid()) return;
    done = true;
    if (util::fileExists(runFile())) jobs::post("Creator research", run);
}
}  // namespace creator_research
