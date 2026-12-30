#include "engine/player/skills.h"
#include "worldgen/assign/json_lite.h"

#include <cstdio>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace engine {
namespace player {

namespace {
const char* const kEffects[int(Effect::kCount)] = {
    "stamina_mult", "damage_mult", "noise_db", "visibility_mult", "radius_m", "crit_chance", "crit_mult", "carry_mult",
};
const char* const kActions[int(Action::kCount)] = {"sprint", "jump", "sneak", "swim", "chop", "pickup", "mine"};

Effect effect_from(const std::string& n, const std::string& who) {
    for (int i = 0; i < int(Effect::kCount); ++i)
        if (n == kEffects[i]) return Effect(i);
    std::string all;
    for (int i = 0; i < int(Effect::kCount); ++i) all += std::string(i ? ", " : "") + kEffects[i];
    throw std::runtime_error(who + ": unknown effect '" + n + "' (one of " + all + ")");
}
}  // namespace

const char* effect_name(Effect e) { return int(e) >= 0 && int(e) < int(Effect::kCount) ? kEffects[int(e)] : "?"; }
const char* action_name(Action a) { return int(a) >= 0 && int(a) < int(Action::kCount) ? kActions[int(a)] : "?"; }

float effect_neutral(Effect e) {
    switch (e) {
    case Effect::StaminaMult: case Effect::DamageMult: case Effect::VisibilityMult: case Effect::CritMult: case Effect::CarryMult: return 1.0f;
    default: return 0.0f;
    }
}

bool SkillTable::load(const char* path, std::string& error) {
    skills.clear();
    for (int& a : action_skill) a = -1;
    try {
        const jsonlite::Value root = jsonlite::parse_file(path);
        if (root.has("curve")) {
            const jsonlite::Value& c = root.at("curve");
            if (c.has("base")) base = float(c.number("base"));
            if (c.has("scale")) scale = float(c.number("scale"));
            if (c.has("power")) power = float(c.number("power"));
        }
        if (base + scale <= 0.0f || scale < 0.0f || base < 0.0f || power < 0.0f)
            throw std::runtime_error("curve: base and scale >= 0, not both 0, power >= 0");
        if (root.has("xp_scale")) xp_scale = float(root.number("xp_scale"));
        if (xp_scale < 0.0f) throw std::runtime_error("xp_scale >= 0");
        if (root.has("xp")) {
            const jsonlite::Value& x = root.at("xp");
            struct K { const char* n; float* v; } keys[] = {
                {"sprint_per_s", &xp_sprint_s}, {"jump", &xp_jump}, {"sneak_per_s", &xp_sneak_s},
                {"swim_per_s", &xp_swim_s}, {"chop", &xp_chop}, {"pickup", &xp_pickup}, {"hit", &xp_hit}, {"mine", &xp_mine},
                {"sneak_near_m", &sneak_near_m}, {"sneak_near_mult", &sneak_near_mult},
            };
            for (const K& k : keys)
                if (x.has(k.n)) {
                    *k.v = float(x.number(k.n));
                    if (*k.v < 0.0f) throw std::runtime_error(std::string("xp.") + k.n + " >= 0");
                }
            for (const auto& kv : x.obj) {
                if (kv.first.size() && kv.first[0] == '_') continue;
                bool known = false;
                for (const K& k : keys) known = known || kv.first == k.n;
                if (!known) throw std::runtime_error("xp: unknown key '" + kv.first + "'");
            }
        }
        const jsonlite::Array& list = root.array("skills");
        for (size_t i = 0; i < list.size(); ++i) {
            const jsonlite::Value& e = list[i];
            if (!e.has("id")) {
                if (e.has("_note")) continue;
                throw std::runtime_error("a skill row with no id (a comment is a row with only _note)");
            }
            SkillDef d;
            d.id = e.string("id");
            d.name = e.has("name") ? e.string("name") : d.id;
            if (e.has("group")) d.group = e.string("group");
            if (e.has("description")) d.description = e.string("description");
            if (e.has("rate")) d.rate = float(e.number("rate"));
            if (e.has("hidden_at_zero")) d.hidden_at_zero = e.boolean("hidden_at_zero");
            if (d.rate < 0.0f) throw std::runtime_error(d.id + ": rate >= 0");
            if (find(d.id) >= 0) throw std::runtime_error(d.id + ": twice in the table");
            if (e.has("effects")) {
                const jsonlite::Array& fx = e.array("effects");
                for (size_t k = 0; k < fx.size(); ++k) {
                    const jsonlite::Value& f = fx[k];
                    EffectDef ed;
                    ed.effect = effect_from(f.string("effect"), d.id);
                    if (f.has("from")) ed.from = float(f.number("from"));
                    // `at0` / `at100` for a smooth effect; a perk writes
                    // `start` (its value at `from`) and `end`.
                    ed.start = float(f.has("start") ? f.number("start") : f.has("at0") ? f.number("at0")
                                                                          : effect_neutral(ed.effect));
                    ed.end = float(f.has("end") ? f.number("end") : f.number("at100"));
                    if (f.has("name")) ed.name = f.string("name");
                    if (ed.from < 0.0f || ed.from >= 100.0f)
                        throw std::runtime_error(d.id + ": an effect's from is 0 to 99");
                    for (const EffectDef& o : d.effects)
                        if (o.effect == ed.effect)
                            throw std::runtime_error(d.id + ": " + effect_name(ed.effect) + " twice");
                    d.effects.push_back(ed);
                }
            }
            skills.push_back(d);
        }
        if (root.has("actions")) {
            const jsonlite::Value& a = root.at("actions");
            for (const auto& kv : a.obj) {
                if (kv.first.size() && kv.first[0] == '_') continue;
                int which = -1;
                for (int i = 0; i < int(Action::kCount); ++i)
                    if (kv.first == kActions[i]) which = i;
                if (which < 0) throw std::runtime_error("actions: unknown action '" + kv.first + "'");
                if (kv.second.type != jsonlite::Value::String)
                    throw std::runtime_error("actions." + kv.first + " is a skill id");
                const int s = find(kv.second.str);
                if (s < 0) throw std::runtime_error("actions." + kv.first + ": no skill '" + kv.second.str + "'");
                action_skill[which] = s;
            }
        }
    } catch (const std::exception& ex) {
        error = std::string(path) + ": " + ex.what();
        skills.clear();
        return false;
    }
    return true;
}

int SkillTable::find(const std::string& id) const {
    for (size_t i = 0; i < skills.size(); ++i)
        if (skills[i].id == id) return int(i);
    return -1;
}

float SkillTable::need(int level) const {
    if (level < 0) level = 0;
    if (level >= Skills::kMax) return 0.0f;
    return base + scale * std::pow(float(level + 1), power);
}

// --- Skills ---------------------------------------------------------------

void Skills::set_table(const SkillTable* t) {
    t_ = t;
    reset();
}

void Skills::reset() {
    s_.assign(size_t(t_ ? t_->size() : 0), State());
    ups_.clear();
}

int Skills::level(int s) const { return s >= 0 && size_t(s) < s_.size() ? s_[size_t(s)].level : 0; }
float Skills::progress(int s) const { return s >= 0 && size_t(s) < s_.size() ? s_[size_t(s)].progress : 0.0f; }
float Skills::need(int s) const { return t_ ? t_->need(level(s)) : 0.0f; }

float Skills::value(int s) const {
    const int l = level(s);
    if (l >= kMax) return float(kMax);
    const float n = need(s);
    return float(l) + (n > 0.0f ? std::min(progress(s) / n, 1.0f) : 0.0f);
}

float Skills::effect_at(int s, Effect e, float v) const {
    if (!t_ || s < 0 || s >= t_->size()) return effect_neutral(e);
    for (const EffectDef& d : (*t_)[s].effects) {
        if (d.effect != e) continue;
        if (v < d.from) return effect_neutral(e);
        const float span = 100.0f - d.from;
        const float k = span > 0.0f ? std::min(std::max((v - d.from) / span, 0.0f), 1.0f) : 1.0f;
        return d.start + (d.end - d.start) * k;
    }
    return effect_neutral(e);
}

float Skills::effect(int s, Effect e) const { return effect_at(s, e, value(s)); }

int Skills::add_xp(int s, float xp) {
    if (!t_ || s < 0 || size_t(s) >= s_.size() || xp <= 0.0f) return 0;
    State& st = s_[size_t(s)];
    if (st.level >= kMax) return 0;
    st.progress += xp * (*t_)[s].rate * t_->xp_scale;
    int ups = 0;
    while (st.level < kMax) {
        const float n = t_->need(st.level);
        if (st.progress < n) break;
        st.progress -= n;
        ++st.level;
        ++ups;
        LevelUp u;
        u.skill = s;
        u.level = st.level;
        for (const EffectDef& d : (*t_)[s].effects)
            if (d.from > 0.0f && int(std::ceil(d.from)) == st.level)
                u.perk = d.name.empty() ? std::string(effect_name(d.effect)) : d.name;
        ups_.push_back(u);
    }
    if (st.level >= kMax) st.progress = 0.0f;
    return ups;
}

std::vector<Skills::LevelUp> Skills::take_level_ups() {
    std::vector<LevelUp> u;
    u.swap(ups_);
    return u;
}

void Skills::on_death() {
    for (State& st : s_) st.progress = 0.0f;
}

void Skills::set(int s, int level, float progress) {
    if (s < 0 || size_t(s) >= s_.size()) return;
    State& st = s_[size_t(s)];
    st.level = std::min(std::max(level, 0), int(kMax));
    const float n = t_ ? t_->need(st.level) : 0.0f;
    st.progress = st.level >= kMax ? 0.0f : std::min(std::max(progress, 0.0f), n > 0.0f ? n * 0.9999f : 0.0f);
}

void Skills::save(FILE* f) const {
    if (!t_) return;
    for (size_t i = 0; i < s_.size(); ++i)
        if (s_[i].level > 0 || s_[i].progress > 0.0f)
            std::fprintf(f, "skill %s %d %.4f\n", (*t_)[int(i)].id.c_str(), s_[i].level, s_[i].progress);
}

bool Skills::load_line(const char* id, int level, float progress) {
    if (!t_) return false;
    const int s = t_->find(id);
    if (s < 0) return false;
    set(s, level, progress);
    return true;
}

void Skills::retable(const SkillTable* t, const SkillTable& previous) {
    std::vector<State> old = s_;
    t_ = t;
    ups_.clear();
    s_.assign(size_t(t_ ? t_->size() : 0), State());
    if (!t_) return;
    for (size_t i = 0; i < old.size() && int(i) < previous.size(); ++i) {
        const int s = t_->find(previous[int(i)].id);
        if (s >= 0) s_[size_t(s)] = old[i];
    }
}

}  // namespace player
}  // namespace engine
