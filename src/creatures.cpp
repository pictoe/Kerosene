// My Models, the moving ones: an animated model from outside the game is imported as one solid part per bone (character-creator\newmodel\creature.py)
// plus Kerosene\NAME.anim, where every part is in every picture of every clip. Here the parts are put together and moved every frame.
#include "kerosene.h"
#include <algorithm>
#include <cmath>

namespace creatures {
namespace {
struct Q { float x = 0, y = 0, z = 0, w = 1; };
struct Pose { float p[3]; Q q; float pad; };
static_assert(sizeof(Pose) == 32, "the file's layout");
struct Clip { std::string name; int frames = 0; float fps = 30, speed = 0; bool loops = true; std::vector<Pose> f; };
struct Rig { std::string model; int parts = 0; float height = 0, length = 0, width = 0; std::vector<Clip> clips; };
struct One {
    Rig rig;
    std::string label;
    std::vector<Entity> e;
    std::vector<Pose> now, from;  // the pose shown, and the one a change of clip starts from
    float at[3] = {}, heading = 0, pitch = 0, speed = 0, steer = 0, frame = 0, blend = 1;
    int clip = -1, once = -1;     // once: a clip that plays to its end (roar, bite)
    bool landed = false, ready = false;
    double nextLook = 0, nextThink = 0, nextBite = 0, nextScare = 0, nextShove = 0;
    float goal[2] = {};
    bool hasGoal = false;
    Ped prey;
};
std::vector<One> g_all;
int g_mode = 0;  // 0 follow, 1 wander, 2 attack people, 3 stay
double g_last = 0;
float g_rand = 0.37f;
float rnd() { g_rand = std::fmod(g_rand * 97.31f + 0.1234f, 1.f); return g_rand; }

Q mul(const Q& a, const Q& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
void turn(const Q& q, const float* v, float* o) {
    const float tx = 2 * (q.y * v[2] - q.z * v[1]), ty = 2 * (q.z * v[0] - q.x * v[2]), tz = 2 * (q.x * v[1] - q.y * v[0]);
    o[0] = v[0] + q.w * tx + q.y * tz - q.z * ty, o[1] = v[1] + q.w * ty + q.z * tx - q.x * tz, o[2] = v[2] + q.w * tz + q.x * ty - q.y * tx;
}
Q mix(const Q& a, Q b, float t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
    Q r{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    const float l = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    return {r.x / l, r.y / l, r.z / l, r.w / l};
}
Pose mix(const Pose& a, const Pose& b, float t) {
    Pose r{};
    for (int i = 0; i < 3; ++i) r.p[i] = a.p[i] + (b.p[i] - a.p[i]) * t;
    r.q = mix(a.q, b.q, t);
    return r;
}
// the game's rotation (order 2: about Z, then X, then Y; radians in GTA VI)
Vector3 euler(const Q& q) {
    const float r21 = 2 * (q.y * q.z + q.x * q.w), r01 = 2 * (q.x * q.y - q.z * q.w), r11 = 1 - 2 * (q.x * q.x + q.z * q.z), r20 = 2 * (q.x * q.z - q.y * q.w),
                r22 = 1 - 2 * (q.x * q.x + q.y * q.y);
    return game::vec(std::asin(std::clamp(r21, -1.f, 1.f)), std::atan2(-r20, r22), std::atan2(-r01, r11));
}
float wrap(float a) { return std::remainder(a, 6.2831853f); }

bool load(const std::string& model, Rig* r) {
    std::string s;
    if (FILE* f = _wfopen((util::dataDir() + util::toWide(model) + L".anim").c_str(), L"rb")) {
        char buf[65536];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) s.append(buf, n);
        fclose(f);
    }
    size_t at = 0;
    auto take = [&](void* to, size_t n) { if (at + n > s.size()) return false; memcpy(to, s.data() + at, n); at += n; return true; };
    char magic[4];
    uint32_t head[3];
    float size[4];
    if (!take(magic, 4) || memcmp(magic, "KANM", 4) || !take(head, 12) || head[0] != 1 || !head[1] || head[1] > 64 || head[2] > 200 || !take(size, 16)) return false;
    r->model = model, r->parts = int(head[1]), r->height = size[0], r->length = size[1], r->width = size[2];
    for (uint32_t c = 0; c < head[2]; ++c) {
        char name[24];
        uint32_t frames, loops;
        float fps, speed;
        if (!take(name, 24) || !take(&frames, 4) || !take(&fps, 4) || !take(&speed, 4) || !take(&loops, 4) || frames < 1 || frames > 20000) return false;
        Clip k;
        name[23] = 0, k.name = name, k.frames = int(frames), k.fps = fps, k.speed = speed, k.loops = loops != 0, k.f.resize(size_t(frames) * head[1]);
        if (!take(k.f.data(), k.f.size() * sizeof(Pose))) return false;
        r->clips.push_back(std::move(k));
    }
    return !r->clips.empty();
}
int clipOf(const One& o, const char* n) {
    for (int i = 0; i < int(o.rig.clips.size()); ++i) if (o.rig.clips[i].name == n) return i;
    return -1;
}
Pose sample(const One& o, int part) {
    const Clip& c = o.rig.clips[o.clip];
    const int a = std::min(int(o.frame), c.frames - 1), b = std::min(a + 1, c.frames - 1);  // a loop's last picture equals its first or comes right before it
    return mix(c.f[size_t(a) * o.rig.parts + part], c.f[size_t(c.loops && a == c.frames - 1 ? 0 : b) * o.rig.parts + part], std::clamp(o.frame - a, 0.f, 1.f));
}
void start(One& o, int clip) {
    if (clip < 0 || clip == o.clip) return;
    const bool gaits = o.clip >= 0 && o.rig.clips[o.clip].speed > 0 && o.rig.clips[clip].speed > 0;
    const float phase = o.clip >= 0 ? o.frame / o.rig.clips[o.clip].frames : 0.f;
    o.from = o.now, o.blend = o.clip < 0 ? 1.f : 0.f, o.clip = clip, o.frame = gaits ? phase * o.rig.clips[clip].frames : 0.f;  // walk <-> run keep the step
}
void playOnce(One& o, const char* n) {
    const int c = clipOf(o, n);
    if (c >= 0 && o.once < 0) o.once = c, start(o, c);
}
// what stands in the way of a straight line (buildings and the ground; people and cars get pushed)
bool blocked(Vector3 a, Vector3 b) {
    const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(a, b, 1, game::me(), 7);
    alignas(16) uint64_t hit[2] = {}, end[2] = {}, normal[2] = {}, ent[2] = {};
    return vh::invoke<uint32_t>(0xAEF704E212175383ull, h, hit, end, normal, ent, FALSE) == 2 && (hit[0] & 0xFF);
}
// The ground under a point, seen from UP above the feet. The parts are solid, so a small creature would find its own back and climb on itself for ever:
// a hit on itself doesn't count, and it looks again from further down, below its belly.
bool ground(const One& o, float x, float y, float up, float* z) {
    for (float u : {up, std::min(up, o.rig.height * 0.3f), 0.12f}) {
        const float from = o.at[2] + u;
        const int h = SHAPETEST::START_EXPENSIVE_SYNCHRONOUS_SHAPE_TEST_LOS_PROBE(game::vec(x, y, from), game::vec(x, y, from - 80.f), 1, game::me(), 7);
        alignas(16) uint64_t hit[2] = {}, normal[2] = {}, ent[2] = {};
        alignas(16) float end[4] = {};
        if (vh::invoke<uint32_t>(0xAEF704E212175383ull, h, hit, end, normal, ent, FALSE) != 2 || !(hit[0] & 0xFF) || !std::isfinite(end[2])) continue;
        if (std::any_of(o.e.begin(), o.e.end(), [&](const Entity& e) { return e.a == ent[0] && e.b == ent[1]; })) continue;
        *z = end[2];
        return true;
    }
    if (o.landed) return false;
    alignas(16) float found[4] = {}, n[4] = {};  // not on the ground yet: the game's own lookup may know more
    if (!MISC::GET_GROUND_Z_AND_NORMAL_FOR_3D_COORD(game::vec(x, y, o.at[2] + up), reinterpret_cast<Any>(found), reinterpret_cast<Any>(n))) return false;
    *z = found[0];
    return std::isfinite(*z);
}
bool clearWay(const One& o, float dir, float ahead) {
    const float dx = -std::sin(dir), dy = std::cos(dir), up = std::max(0.6f, o.rig.height * 0.35f), half = std::min(1.f, o.rig.width * 0.4f);
    for (float s : {-half, half}) {
        const float x = o.at[0] + dy * s, y = o.at[1] - dx * s;
        if (blocked(game::vec(x, y, o.at[2] + up), game::vec(x + dx * ahead, y + dy * ahead, o.at[2] + up))) return false;
    }
    float z;
    return !ground(o, o.at[0] + dx * ahead * 0.5f, o.at[1] + dy * ahead * 0.5f, 2.f, &z) || z > o.at[2] - 3.f;  // no step off a wall or a quay
}
void look(One& o, double now, Vector3 me) {  // where to go, a few times a second
    if (now < o.nextLook) return;
    o.nextLook = now + 0.2;
    const float mx = me.x - o.at[0], my = me.y - o.at[1], md = std::sqrt(mx * mx + my * my), L = o.rig.length;
    if (g_mode == 0) o.hasGoal = md > L * 0.5f + 4.f, o.goal[0] = me.x, o.goal[1] = me.y;
    else if (g_mode == 3) o.hasGoal = false;
    else if (g_mode == 2) {
        if (!game::exists(o.prey) || PED::IS_PED_DEAD_OR_DYING(o.prey, TRUE) || now > o.nextThink) {
            o.nextThink = now + 6.0, o.prey = Ped{};
            float best = 60.f;
            for (const Ped& p : game::nearbyPeds(70.f, 48)) {
                // people of the street only: your partner, bodyguards and story people are mission peds
                if (p == game::me() || !game::exists(p) || PED::IS_PED_DEAD_OR_DYING(p, TRUE) || ENTITY::IS_ENTITY_A_MISSION_ENTITY(p) || !PED::IS_PED_ON_FOOT(p)) continue;
                const Vector3 c = game::coords(p);
                const float d = std::hypot(c.x - o.at[0], c.y - o.at[1]);
                if (d < best && std::fabs(c.z - o.at[2]) < 4.f) best = d, o.prey = p;
            }
        }
        o.hasGoal = game::exists(o.prey);
        if (o.hasGoal) { const Vector3 c = game::coords(o.prey); o.goal[0] = c.x, o.goal[1] = c.y; }
        if (now > o.nextScare) {
            o.nextScare = now + 2.0;
            for (const Ped& p : game::nearbyPeds(40.f, 16))
                if (!(p == game::me()) && !ENTITY::IS_ENTITY_A_MISSION_ENTITY(p) && PED::IS_PED_ON_FOOT(p) && game::dist(game::coords(p), game::vec(o.at[0], o.at[1], o.at[2])) < 25.f)
                    TASK::TASK_FLEE_COORD(p, game::vec(o.at[0], o.at[1], o.at[2]), 0, 0);
        }
    } else if (now > o.nextThink) {  // wander: a new spot around you, with a rest now and then
        o.hasGoal = rnd() > 0.25f;
        const float a = rnd() * 6.283f, d = 12.f + rnd() * 25.f;
        o.goal[0] = me.x + std::cos(a) * d, o.goal[1] = me.y + std::sin(a) * d;
        o.nextThink = now + (o.hasGoal ? 14.0 : 5.0);
    }
    if (!o.hasGoal) return;
    const float gx = o.goal[0] - o.at[0], gy = o.goal[1] - o.at[1], want = std::atan2(-gx, gy), ahead = std::min(L * 0.5f + 2.f + o.speed, std::max(2.f, std::hypot(gx, gy)));
    o.steer = want;
    for (float off : {0.f, 0.45f, -0.45f, 0.9f, -0.9f, 1.4f, -1.4f, 2.2f, -2.2f})
        if (clearWay(o, want + off, ahead)) { o.steer = want + off; break; }
}
void bite(One& o) {
    const float fx = -std::sin(o.heading), fy = std::cos(o.heading), reach = o.rig.length * 0.42f;
    const Vector3 jaw = game::vec(o.at[0] + fx * reach, o.at[1] + fy * reach, o.at[2] + 1.f);
    for (const Ped& p : game::nearbyPeds(90.f, 48)) {
        if (p == game::me() || !game::exists(p) || ENTITY::IS_ENTITY_A_MISSION_ENTITY(p)) continue;
        const Vector3 c = game::coords(p);
        if (std::hypot(c.x - jaw.x, c.y - jaw.y) > 1.2f + o.rig.length * 0.15f || std::fabs(c.z - jaw.z) > 3.f) continue;
        PED::APPLY_DAMAGE_TO_PED(p, 120, 0, Entity{}, FALSE, util::joaat("weapon_alligator"));
        ENTITY::APPLY_FORCE_TO_ENTITY(p, 1, game::vec(fx * 30.f, fy * 30.f, 12.f), game::vec(0, 0, 0), 0, FALSE, TRUE, TRUE, FALSE, TRUE);
        util::log("creatures: %s bit someone", o.label.c_str());
    }
}
// The parts are solid, but they are put in place, not pushed: what they touch would only feel an edge. So cars and people in the way get a shove.
void shove(One& o, double now) {
    if (now < o.nextShove || o.speed < 0.5f) return;
    o.nextShove = now + 0.12;
    const float fx = -std::sin(o.heading), fy = std::cos(o.heading), front = o.rig.length * 0.42f, half = std::max(0.5f, o.rig.width * 0.35f);
    auto inWay = [&](const Entity& e, float size, float* side) {
        const Vector3 c = game::coords(e);
        const float dx = c.x - o.at[0], dy = c.y - o.at[1], along = dx * fx + dy * fy;
        *side = dx * fy - dy * fx;  // to its right
        return along > -0.5f && along < front * 0.6f + size && std::fabs(*side) < half + size * 0.6f && c.z - o.at[2] > -1.5f && c.z - o.at[2] < o.rig.height;
    };
    float side = 0;
    const Vehicle mine = game::vehicle();
    for (const Vehicle& v : game::nearbyVehicles(60.f, 24)) {
        if (!game::exists(v) || v == mine || !inWay(v, 2.2f, &side)) continue;
        const float s = side < 0 ? -1.f : 1.f, push = std::max(4.f, o.speed * 1.5f), weigh = std::min(1.f, o.rig.height / 3.f);  // a small animal doesn't move a car
        PHYSICS::ACTIVATE_PHYSICS(v);
        ENTITY::SET_ENTITY_VELOCITY(v, game::vec((fx * 0.6f + fy * s * 0.8f) * push * weigh, (fy * 0.6f - fx * s * 0.8f) * push * weigh, 1.2f * weigh));
    }
    for (const Ped& p : game::nearbyPeds(60.f, 32)) {
        if (p == game::me() || !game::exists(p) || ENTITY::IS_ENTITY_A_MISSION_ENTITY(p) || !PED::IS_PED_ON_FOOT(p) || !inWay(p, 0.5f, &side)) continue;
        if (o.speed > 2.5f && !PED::IS_PED_RAGDOLL(p)) ENTITY::APPLY_FORCE_TO_ENTITY(p, 1, game::vec(fx * 8.f + fy * (side < 0 ? -6.f : 6.f), fy * 8.f - fx * (side < 0 ? -6.f : 6.f), 3.f), game::vec(0, 0, 0), 0, FALSE, TRUE, TRUE, FALSE, TRUE);
    }
}
void drop(size_t i) {  // off the list first: tick must not see it half gone
    std::vector<Entity> parts = std::move(g_all[i].e);
    g_all.erase(g_all.begin() + i);
    for (Entity& e : parts) if (game::exists(e)) game::deleteEntity(e);
}
void step(One& o, double now, float dt) {
    const Vector3 me = game::coords(game::me());
    const float away = std::hypot(me.x - o.at[0], me.y - o.at[1]);
    if (g_mode == 0 && away > 140.f) {  // you left by car or teleport: it catches up behind you
        const Vector3 b = game::offset(game::me(), 0.f, -(o.rig.length + 12.f), 0.f);
        o.at[0] = b.x, o.at[1] = b.y, o.at[2] = me.z, o.landed = false, o.speed = 0, o.heading = game::heading(game::me());
    }
    look(o, now, me);
    const int walk = clipOf(o, "walk"), run = clipOf(o, "run"), idle = clipOf(o, "idle");
    const float slow = walk >= 0 && o.rig.clips[walk].speed > 0 ? o.rig.clips[walk].speed : std::max(0.6f, o.rig.height * 0.35f), fast = run >= 0 && o.rig.clips[run].speed > slow ? o.rig.clips[run].speed : slow;
    const float gd = o.hasGoal ? std::hypot(o.goal[0] - o.at[0], o.goal[1] - o.at[1]) : 0.f, stop = g_mode == 1 ? 2.f : o.rig.length * 0.42f + (g_mode == 0 ? 3.f : 0.3f);
    float want = 0;
    if (o.once < 0 && o.hasGoal && gd > stop) want = g_mode == 2 ? (gd > stop + 2.f ? fast * 1.5f : slow) : gd > stop + (g_mode == 1 ? 60.f : 40.f) ? fast * 1.5f : gd > stop + 12.f && g_mode == 0 ? fast : slow;  // a sprint after people, or when you are far ahead
    if (g_mode == 2 && o.once < 0 && o.hasGoal && gd <= stop + 1.2f && now > o.nextBite && std::fabs(wrap(o.steer - o.heading)) < 0.6f) playOnce(o, "attack"), o.nextBite = now + 1.6;
    const float off = wrap(o.steer - o.heading);
    if (want > 0 && std::fabs(off) > 1.0f) want = std::min(want, slow * 0.7f);  // big turns at a walk
    o.speed += std::clamp(want - o.speed, -fast * 1.6f * dt, fast * 0.9f * dt);
    if (o.speed < 0.02f) o.speed = 0;
    if (o.hasGoal && o.once < 0) { const float rate = o.speed > slow * 1.2f ? 1.3f : 1.0f; o.heading = wrap(o.heading + std::clamp(off * 2.5f, -rate, rate) * dt); }
    const float fx = -std::sin(o.heading), fy = std::cos(o.heading);
    const float nx = o.at[0] + fx * o.speed * dt, ny = o.at[1] + fy * o.speed * dt;
    float z, zf, zb;
    if (ground(o, nx, ny, o.landed ? 1.6f : 3.f, &z)) {
        if (!o.landed) o.at[2] = z, o.landed = true;
        o.at[2] += std::clamp(z - o.at[2], -9.f * dt, 6.f * dt);
        const float b = o.rig.length * 0.15f;
        if (ground(o, nx + fx * b, ny + fy * b, 1.6f, &zf) && ground(o, nx - fx * b, ny - fy * b, 1.6f, &zb))
            o.pitch += (std::clamp(std::atan2(zf - zb, 2 * b), -0.4f, 0.4f) - o.pitch) * std::min(1.f, dt * 4.f);
    }
    o.at[0] = nx, o.at[1] = ny;
    shove(o, now);
    // the clip: what it does once, else by its speed
    if (o.once < 0) start(o, o.speed > slow * 1.35f && run >= 0 ? run : o.speed > 0.15f && walk >= 0 ? walk : idle >= 0 ? idle : 0);
    const Clip& c = o.rig.clips[o.clip];
    const float before = o.frame;
    o.frame += dt * c.fps * (c.speed > 0 ? std::clamp(o.speed / c.speed, 0.35f, 1.7f) : 1.f);
    if (o.once >= 0) {
        if (c.name == "attack" && before < c.frames * 0.5f && o.frame >= c.frames * 0.5f) bite(o);
        if (o.frame >= c.frames - 1) o.frame = float(c.frames - 1), o.once = -1;
    } else while (o.frame >= c.frames) o.frame -= c.frames;
    o.blend = std::min(1.f, o.blend + dt / 0.28f);
    const float t = o.blend * o.blend * (3 - 2 * o.blend);
    const Q root = mul(Q{0, 0, std::sin(o.heading / 2), std::cos(o.heading / 2)}, Q{std::sin(o.pitch / 2), 0, 0, std::cos(o.pitch / 2)});
    for (int i = 0; i < o.rig.parts; ++i) {
        Pose p = sample(o, i);
        if (t < 1) p = mix(o.from[i], p, t);
        o.now[i] = p;
        float w[3];
        turn(root, p.p, w);
        const Vector3 to = game::vec(o.at[0] + w[0], o.at[1] + w[1], o.at[2] + w[2]), r = euler(mul(root, p.q));
        ENTITY::SET_ENTITY_COORDS_NO_OFFSET(o.e[i], to, FALSE, FALSE, FALSE, 0.f), ENTITY::SET_ENTITY_ROTATION(o.e[i], r, 2, FALSE);
    }
}
}  // namespace

// Worker fiber: makes every part, hidden until all are there.
bool spawn(const std::string& model, const std::string& label, float ahead, std::string* why) {
    One o;
    if (!load(model, &o.rig)) { *why = "its movement file (Kerosene\\" + model + ".anim) is missing or damaged"; return false; }
    o.label = label;
    const Vector3 at = game::offset(game::me(), 0.f, std::max(ahead, o.rig.length * 0.5f + 3.f), 0.f);
    o.at[0] = at.x, o.at[1] = at.y, o.at[2] = game::coords(game::me()).z - 1.f;
    o.heading = wrap(game::heading(game::me()) + 1.5707963f);  // side on
    for (int i = 0; i < o.rig.parts; ++i) {
        const uint64_t key = util::modelKey(util::fmt("%s_p%02d", model.c_str(), i));
        Entity e;
        const bool ok = game::loadModel(key, 8000) && vspawn::object(key, game::vec(at.x, at.y, o.at[2] - 20.f), &e, why);
        game::releaseModel(key);
        if (!ok) {
            if (why->empty()) *why = "a part of it would not load (restart the game after adding a model)";
            for (Entity& d : o.e) game::deleteEntity(d);
            return false;
        }
        ENTITY::FREEZE_ENTITY_POSITION(e, TRUE);
        ENTITY::SET_ENTITY_VISIBLE(e, FALSE);
        o.e.push_back(e);
    }
    o.now.resize(o.rig.parts);
    g_all.push_back(std::move(o));
    util::log("creatures: %s: %d parts, %d clips", label.c_str(), g_all.back().rig.parts, int(g_all.back().rig.clips.size()));
    return true;
}
Entity body() { return g_all.empty() ? Entity{} : g_all.back().e[0]; }
int count() { return int(g_all.size()); }
void act(const std::string& what) {
    for (One& o : g_all) playOnce(o, what.c_str());
}
void mode(int m) { g_mode = std::clamp(m, 0, 3); for (One& o : g_all) o.nextLook = o.nextThink = 0, o.hasGoal = false, o.prey = Ped{}; }
void removeAll() { while (!g_all.empty()) drop(g_all.size() - 1); }
std::string state() {
    std::string s;
    for (const One& o : g_all) s += util::fmt("%s at (%.2f, %.2f, %.2f) heading %.2f speed %.2f clip %s %.0f; ", o.label.c_str(), o.at[0], o.at[1], o.at[2], o.heading, o.speed, o.clip < 0 ? "-" : o.rig.clips[o.clip].name.c_str(), o.frame);
    return s.empty() ? "none" : s;
}
void rows(ui::Menu& m) {
    if (g_all.empty()) return;
    m.list("Creature Does", &g_mode, {"Follow You", "Wander", "Attack People", "Stay"}, "What your moving models do. Attack People never goes for you, your partner, bodyguards or story people.", [] { mode(g_mode); });
    m.action("Roar", "Every moving model that has a roar does it now.", [] { act("roar"); });
    m.action("Bite", "Every moving model that has an attack does it now.", [] { act("attack"); });
    m.action("Remove Creatures", "Takes away every moving model.", [] { jobs::post("remove creatures", [] { removeAll(); ui::refresh(); }); });
}
// UI fiber, every frame.
void tick(double now) {
    const float dt = std::clamp(float(now - g_last), 0.f, 0.1f);
    g_last = now;
    if (g_all.empty() || !game::exists(game::me())) return;
    for (size_t i = 0; i < g_all.size(); ++i) {
        One& o = g_all[i];
        bool whole = true;
        for (const Entity& e : o.e) whole = whole && game::exists(e);
        if (!whole) {  // the game cleared it away (a mission, a load)
            util::log("creatures: %s is gone", o.label.c_str());
            drop(i);
            return;
        }
        step(o, now, dt);
        if (!o.ready && o.landed) {
            o.ready = true;
            for (const Entity& e : o.e) ENTITY::SET_ENTITY_VISIBLE(e, TRUE);
        }
    }
}
}  // namespace creatures
