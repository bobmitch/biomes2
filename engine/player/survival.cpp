#include "engine/player/survival.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace engine {
namespace player {

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = char(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    return s;
}
}  // namespace

void Survival::init(const ItemTable* table) {
    table_ = table;
    inv_.set_table(table);
}

void Survival::new_character() {
    inv_.clear();
    foods_.clear();
    remedy_ = ActiveRemedy();
    equipped_ = -1;
    for (int& w : worn_) w = -1;
    for (float& w : worn_wear_) w = 0.0f;
    for (std::string& l : look_) l.clear();
    dead_ = false;
    airborne_ = false;
    regen_timer_ = 0.0f;
    since_use_ = 100.0f;
    health_ = tuning().base_health;
    stamina_ = tuning().base_stamina;
    breath_ = tuning().breath_s;
    held_.clear();
    journal_.clear();
    skills_.reset();
    marks_.clear();
    discovered_.clear();
    places_.clear();
    beds_.clear();
    pstate_.clear();
    self_ = 0;
    told_.clear();
    next_mark_ = 1;
    known_.assign(size_t(recipes_ ? recipes_->size() : 0), 0);
    for (const StartItem& s : table_->start) {
        const int it = table_->find(s.id);
        if (it < 0) continue;
        int left = s.count;
        if (Inventory::valid(s.slot)) left = inv_.add_at(s.slot, it, left);
        if (left > 0) inv_.add(it, left);
        // Silently: the recipes a start item unlocks are known from the
        // first second, and nobody wants a toast for what they woke up with.
        note_held(it, false);
    }
    // ...and what needs NOTHING (a costless piece: the campfire, for now)
    // is known whether or not anything was started with.
    refresh_known(false, std::string());
}

float Survival::food_share(const ActiveFood& f) const {
    if (!table_->valid(f.item)) return 0.0f;
    const float d = (*table_)[f.item].food.duration_s;
    return d > 0.0f ? std::max(0.0f, std::min(1.0f, f.time_left / d)) : 0.0f;
}

float Survival::food_value(const ActiveFood& f) const {
    const float s = food_share(f);
    return s <= 0.0f ? 0.0f : std::pow(s, tuning().food_decay_power);
}

bool Survival::can_eat_again(const ActiveFood& f) const {
    return food_share(f) < tuning().food_refresh_at;
}

float Survival::max_health() const {
    float h = tuning().base_health;
    for (const ActiveFood& f : foods_) h += (*table_)[f.item].food.health * food_value(f);
    return h;
}

float Survival::max_stamina() const {
    float s = tuning().base_stamina;
    for (const ActiveFood& f : foods_) s += (*table_)[f.item].food.stamina * food_value(f);
    return s;
}

void Survival::clamp_to_max() {
    health_ = std::min(health_, max_health());
    stamina_ = std::min(stamina_, max_stamina());
}

ToolUse Survival::hand() const {
    if (!Inventory::valid(equipped_)) return ToolUse::None;
    const Slot& s = inv_.at(equipped_);
    return s.empty() ? ToolUse::None : (*table_)[s.item].use;
}

void Survival::rest() {
    if (!dead_) health_ = max_health();
    regen_timer_ = 0.0f;
    airborne_ = false;
}

bool Survival::spend(float cost) {
    if (cost <= 0.0f) return true;
    // Valheim's leniency: an action needs SOME stamina, and may take it to 0.
    if (stamina_ <= 0.0f || stamina_ < 0.5f * cost) return false;
    stamina_ = std::max(0.0f, stamina_ - cost);
    since_use_ = 0.0f;
    return true;
}

void Survival::drain(float cost) {
    // Taken, not spent: a blow takes what is there, and never refuses.
    if (cost <= 0.0f) return;
    stamina_ = std::max(0.0f, stamina_ - cost);
    since_use_ = 0.0f;
}

void Survival::damage(float hp) {
    if (dead_ || hp <= 0.0f) return;
    health_ -= hp;
    if (health_ <= 0.0f) {
        health_ = 0.0f;
        dead_ = true;
        remedy_ = ActiveRemedy();
        say("You died");
    }
}

float Survival::remedy_share() const {
    if (!table_->valid(remedy_.item)) return 0.0f;
    return std::max(0.0f, std::min(1.0f, remedy_.time_left / (*table_)[remedy_.item].remedy.duration_s));
}

void Survival::struck() {
    if (remedy_.item < 0) return;
    say("The " + lower((*table_)[remedy_.item].name) + " is knocked loose");
    remedy_ = ActiveRemedy();
}

void Survival::train(int skill, float xp) {
    if (skill < 0 || !skills_.table()) return;
    skills_.add_xp(skill, xp);
    for (const Skills::LevelUp& u : skills_.take_level_ups()) {
        const SkillDef& d = (*skills_.table())[u.skill];
        std::string text = d.name + " rose to " + std::to_string(u.level);
        if (!u.perk.empty()) text += " -- " + u.perk + " unlocked";
        journal_.add(now(), JournalCat::Skill, text, d.id, true);
    }
}

void Survival::respawn() {
    // ADR-019 decision 6: dying costs the progress toward every next
    // level, never a level reached.
    skills_.on_death();
    foods_.clear();
    remedy_ = ActiveRemedy();
    dead_ = false;
    airborne_ = false;
    health_ = tuning().base_health;
    stamina_ = tuning().base_stamina;
    breath_ = max_breath();
    regen_timer_ = 0.0f;
}

int Survival::worn(int part) const {
    if (part < 0 || part >= kWearSlots) return -1;
    const int it = worn_[part];
    return table_->valid(it) && (*table_)[it].kind == ItemKind::Wear && (*table_)[it].wear.slot == part ? it : -1;
}

std::string Survival::take_off(int part) {
    const int it = worn(part);
    if (it < 0) return "";
    if (inv_.room_for(it) < 1) return "Your inventory is full";
    const std::string was = load().name;
    worn_[part] = -1;
    inv_.add(it, 1, worn_wear_[part]);
    worn_wear_[part] = 0.0f;
    std::string m = "Took off the " + lower((*table_)[it].name);
    if (load().name != was) m += " -- a " + load().name + " load";
    return m;
}

const std::string& Survival::look(int part) const {
    static const std::string none;
    return part < 0 || part >= kWearSlots ? none : look_[part];
}

bool Survival::set_look(int part, const std::string& look) {
    if (part < 0 || part >= kWearSlots) return false;
    if (!look.empty() && look != "-") {
        const int it = table_->find(look);
        if (it < 0 || (*table_)[it].kind != ItemKind::Wear || (*table_)[it].wear.slot != part) return false;
    }
    look_[part] = look;
    return true;
}

int Survival::shown(int part) const {
    const int on = worn(part);
    if (on < 0 || look_[part] == "-") return -1;
    // An id the table no longer has: what is worn.
    const int it = look_[part].empty() ? -1 : table_->find(look_[part]);
    return it >= 0 ? it : on;
}

float Survival::armor() const {
    float a = 0.0f;
    for (int p = 0; p < kWearSlots; ++p)
        if (worn(p) >= 0 && !broken(worn(p), worn_wear_[p])) a += (*table_)[worn(p)].wear.armor;
    return a;
}

float Survival::poise_max() const {
    float p = tuning().poise.base;
    for (int i = 0; i < kWearSlots; ++i)
        if (worn(i) >= 0 && !broken(worn(i), worn_wear_[i])) p += (*table_)[worn(i)].wear.poise;
    return p;
}

float Survival::worn_kg() const {
    float kg = 0.0f;
    for (int p = 0; p < kWearSlots; ++p)
        if (worn(p) >= 0) kg += (*table_)[worn(p)].wear.weight_kg;
    return kg;
}

float Survival::hand_speed() const {
    if (!Inventory::valid(equipped_) || inv_.at(equipped_).empty()) return 1.0f;
    return hand_speed(inv_.at(equipped_).item);
}

float Survival::hand_speed(int item) const {
    if (!table_->valid(item) || (*table_)[item].kind != ItemKind::Tool) return 1.0f;
    const ItemDef& d = (*table_)[item];
    const int use = d.tool.use_skill.empty() ? -1 : skill_id(d.tool.use_skill);
    return 1.0f - (1.0f - tuning().hands_speed[d.hands]) * skills_.effect(use, Effect::CarryMult);
}

float Survival::worn_noise() const {
    float db = 0.0f;
    for (int p = 0; p < kWearSlots; ++p)
        if (worn(p) >= 0) db += (*table_)[worn(p)].wear.noise_db;
    return db;
}

float Survival::armor_reduce(float dmg, float armor) {
    if (dmg <= 0.0f) return 0.0f;
    if (armor <= 0.0f) return dmg;
    if (armor < 0.5f * dmg) return dmg - armor;
    return dmg * dmg / (4.0f * armor);
}

DamageTakes Survival::takes() const {
    DamageTakes t;
    for (int p = 0; p < kWearSlots; ++p) {
        if (worn(p) < 0 || broken(worn(p), worn_wear_[p])) continue;
        const DamageTakes& g = (*table_)[worn(p)].wear.takes;
        for (int i = 0; i < kDamageTypes; ++i) t.by[i] += table_->wear.body[p] * (g.by[i] - 1.0f);
    }
    return t;
}

float Survival::hit(float dmg, const DamageMix& types) {
    const float taken = armor_reduce(dmg * damage_through(types, takes()), armor());
    damage(taken);
    if (dmg > 0.0f) {
        struck();
        // Where it lands, from a count of the blows, so a test can reproduce it.
        uint32_t h = ++blows_ * 2654435761u;
        h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
        float u = float(h >> 8) / 16777216.0f;
        int part = 0;
        while (part + 1 < kWearCloth && u >= table_->wear.body[part]) u -= table_->wear.body[part++];
        wear_garment(part, dmg);
    }
    return taken;
}

float Survival::condition(int item, float wear) const {
    return table_->valid(item) ? condition_of((*table_)[item], wear) : 1.0f;
}

std::string Survival::needs_mending(int item) const {
    std::string st = repair_rule(item).station;
    for (char& c : st) if (c == '_') c = ' ';
    return " is broken" + (st.empty() ? std::string() : ": mend it at a " + st);
}

void Survival::wear_hand(float points) {
    if (points <= 0.0f || !Inventory::valid(equipped_) || inv_.at(equipped_).empty()) return;
    Slot& s = inv_.at(equipped_);
    const ItemDef& d = (*table_)[s.item];
    if (d.durability <= 0.0f) return;
    const float was = condition(s.item, s.wear);
    s.wear = std::min(1.0f, s.wear + points / d.durability);
    const float now = condition(s.item, s.wear), warn = table_->wear.warn_at;
    if (now <= 0.0f) {
        s.wear = 1.0f;
        say("Your " + lower(d.name) + needs_mending(s.item));
        equipped_ = -1;
        broke_ = true;
    } else if (was > warn && now <= warn) {
        say("Your " + lower(d.name) + " is nearly broken");
    }
}

void Survival::wear_garment(int part, float points) {
    const int it = worn(part);
    if (it < 0 || points <= 0.0f || broken(it, worn_wear_[part])) return;
    const ItemDef& d = (*table_)[it];
    if (d.durability <= 0.0f) return;
    const float was = condition(it, worn_wear_[part]);
    worn_wear_[part] = std::min(1.0f, worn_wear_[part] + points / d.durability);
    const float now = condition(it, worn_wear_[part]), warn = table_->wear.warn_at;
    if (now <= 0.0f) {
        worn_wear_[part] = 1.0f;
        broke_ = true;
        say("Your " + lower(d.name) + needs_mending(it));
        if (inv_.add(it, 1, 1.0f) == 0) {
            worn_[part] = -1;
            worn_wear_[part] = 0.0f;
        }
    } else if (was > warn && now <= warn) {
        say("Your " + lower(d.name) + " is nearly worn through");
    }
}

Survival::RepairRule Survival::repair_rule(int item) const {
    RepairRule r;
    if (!table_->valid(item) || (*table_)[item].durability <= 0.0f) return r;
    const ItemDef& d = (*table_)[item];
    r.units = table_->wear.repair_units;
    r.station = table_->wear.station;
    for (int i = 0; recipes_ && i < recipes_->size(); ++i) {
        const RecipeDef& c = (*recipes_)[i];
        if (c.item != d.id || c.cost.empty()) continue;
        // Of what went into it, not the thing it was made over from.
        const Ingredient* most = nullptr;
        for (const Ingredient& g : c.cost)
            if (g.item != c.upgrade_of && (!most || g.count > most->count)) most = &g;
        if (most) {
            r.item = table_->find(most->item);
            r.units = std::min(r.units, most->count);
        }
        if (!c.station.empty()) r.station = c.station;
        break;
    }
    if (!d.repair_item.empty()) r.item = table_->find(d.repair_item);
    if (d.repair_units > 0) r.units = d.repair_units;
    if (!d.repair_station.empty()) r.station = d.repair_station;
    return r;
}

bool Survival::mends_here() const {
    if (at_station_.empty()) return false;
    for (int i = 0; i < table_->size(); ++i) {
        const RepairRule r = repair_rule(i);
        if (r.item >= 0 && r.station == at_station_) return true;
    }
    return false;
}

std::vector<Survival::Repair> Survival::repairs() const {
    std::vector<Repair> out;
    if (at_station_.empty()) return out;
    // What is worn first, then the bag in its order: a row must not move under
    // the mouse because the one above it was mended a little.
    for (int k = 0; k < kWearSlots + Inventory::kSlots; ++k) {
        const bool on = k < kWearSlots;
        const int place = on ? Inventory::kSlots + k : k - kWearSlots;
        const int item = on ? worn(k) : inv_.at(place).empty() ? -1 : inv_.at(place).item;
        const float wear = on ? worn_wear_[k] : inv_.at(place).wear;
        if (item < 0 || condition(item, wear) >= 1.0f) continue;
        const RepairRule r = repair_rule(item);
        if (r.item < 0 || r.station != at_station_) continue;
        Repair p;
        p.place = place;
        p.item = item;
        p.condition = condition(item, wear);
        p.material = r.item;
        p.need = std::max(1, int(std::ceil(wear * float(r.units) - 1e-3f)));
        p.have = free_materials_ ? p.need : at_hand(r.item);
        const int n = std::min(p.need, p.have);
        p.after = n >= p.need ? 1.0f : p.condition + float(n) / float(r.units);
        out.push_back(p);
    }
    return out;
}

namespace {
int part_of(const Survival::Holding& h, int item) {
    int n = 0;
    for (const std::pair<int, int>& p : h) if (p.first == item) n += p.second;
    return n;
}
}  // namespace

Survival::Holding Survival::short_for_repair(int place) const {
    Holding out;
    if (free_materials_) return out;
    for (const Repair& p : repairs()) {
        const int n = std::min(p.need, p.have) - inv_.count_of(p.material);
        if (p.place == place && n > 0) out.push_back(std::make_pair(p.material, n));
    }
    return out;
}

CraftResult Survival::repair(int place, const Holding& drawn) {
    if (dead_) return CraftResult::Dead;
    for (const Repair& p : repairs()) {
        if (p.place != place) continue;
        const int fetched = part_of(drawn, p.material);
        const int have = free_materials_ ? p.need : inv_.count_of(p.material) + fetched, n = std::min(p.need, have);
        if (n < 1) return CraftResult::Missing;
        if (!free_materials_) {
            inv_.remove(p.material, std::max(0, n - fetched));
            if (fetched > n) give(p.material, fetched - n);
        }
        const float after = n >= p.need ? 1.0f : p.condition + float(n) / float(repair_rule(p.item).units);
        const float wear = after >= 1.0f ? 0.0f : 1.0f - after;
        if (place < Inventory::kSlots) inv_.at(place).wear = wear;
        else worn_wear_[place - Inventory::kSlots] = wear;
        const std::string name = lower((*table_)[p.item].name);
        say(wear <= 0.0f ? "Mended the " + name
                         : "Mended the " + name + " to " + std::to_string(int(after * 100.0f + 0.5f)) + "%");
        return CraftResult::Ok;
    }
    return CraftResult::NothingToMend;
}

void Survival::fix_slots() {
    if (Inventory::valid(equipped_) &&
        (inv_.at(equipped_).empty() || (*table_)[inv_.at(equipped_).item].kind != ItemKind::Tool ||
         broken(inv_.at(equipped_).item, inv_.at(equipped_).wear)))
        equipped_ = -1;
    for (int p = 0; p < kWearSlots; ++p)
        if (worn(p) < 0) worn_[p] = -1;
}

void Survival::update(float dt, const Motion& m) {
    if (dt <= 0.0f) return;
    const PlayerTuning& t = tuning();

    // Foods run down; one whose time is out is gone.
    for (ActiveFood& f : foods_) f.time_left -= dt;
    for (size_t i = 0; i < foods_.size();) {
        if (foods_[i].time_left <= 0.0f) {
            say((*table_)[foods_[i].item].name + " wore off");
            foods_.erase(foods_.begin() + std::ptrdiff_t(i));
        } else {
            ++i;
        }
    }
    if (dead_) return;

    // Regeneration in ticks.
    regen_timer_ += dt;
    while (regen_timer_ >= t.regen_interval_s) {
        regen_timer_ -= t.regen_interval_s;
        float r = t.regen_base;
        for (const ActiveFood& f : foods_) r += (*table_)[f.item].food.regen;
        health_ += r;
    }
    if (remedy_.item >= 0) {
        const ItemDef& d = (*table_)[remedy_.item];
        health_ += d.remedy.heal_s * std::min(dt, remedy_.time_left);
        remedy_.time_left -= dt;
        if (remedy_.time_left <= 1e-4f) {
            say("The " + lower(d.name) + " is spent");
            remedy_ = ActiveRemedy();
        }
    }

    // The body: drains, drowning and falls. Flying spends nothing.
    since_use_ += dt;
    if (m.body) {
        float drain = 0.0f;
        // Each drain through its own skill (ADR-019): sprinting and
        // swimming cost less as they are trained, and train as they cost.
        const SkillTable* st = skills_.table();
        const int sk_sprint = skill_for(Action::Sprint), sk_swim = skill_for(Action::Swim);
        if (m.sprinting && m.moving && !m.swimming) {
            drain += t.sprint_drain * skills_.effect(sk_sprint, Effect::StaminaMult);
            if (st && stamina_ > 0.0f) train(sk_sprint, st->xp_sprint_s * dt);
        }
        if (m.swimming && m.moving) {
            drain += t.swim_drain * skills_.effect(sk_swim, Effect::StaminaMult);
            if (st && stamina_ > 0.0f) train(sk_swim, st->xp_swim_s * dt);
        }
        if (st && m.crouching && m.moving && !m.swimming && m.grounded)
            train(skill_for(Action::Sneak), st->xp_sneak_s * dt * (m.creature_near ? st->sneak_near_mult : 1.0f));
        if (drain > 0.0f) {
            stamina_ = std::max(0.0f, stamina_ - drain * dt);
            since_use_ = 0.0f;
        }
        // Breath: spent while the head is under, refilled faster above.
        // Out of it -- or swimming with no stamina left -- they drown, the
        // one rate either way.
        const float mb = max_breath();
        if (m.head_under) {
            const bool had = breath_ > 0.0f;
            breath_ = std::max(0.0f, breath_ - dt);
            if (had && breath_ <= 0.0f) say("Out of breath");
        } else {
            breath_ = std::min(mb, breath_ + t.breath_refill * dt);
        }
        if ((m.swimming && stamina_ <= 0.0f) || (m.head_under && breath_ <= 0.0f)) {
            if (health_ > 0.0f && health_ - t.drown_damage * dt <= 0.0f) say("You drowned");
            damage(t.drown_damage * dt);
        }
        if (m.grounded || m.in_water) {
            if (airborne_ && !m.in_water) {
                last_fall_ = peak_y_ - m.feet_y;
                last_fall_damage_ = 0.0f;
                if (last_fall_ > t.fall_safe_m) {
                    const float k = std::min(1.0f, (last_fall_ - t.fall_safe_m) / (t.fall_lethal_m - t.fall_safe_m));
                    last_fall_damage_ = k * t.fall_max_damage;
                    damage(last_fall_damage_);
                    struck();
                }
            }
            airborne_ = false;
        } else if (!airborne_) {
            airborne_ = true;
            peak_y_ = m.feet_y;
        } else {
            peak_y_ = std::max(peak_y_, m.feet_y);
        }
    } else {
        airborne_ = false;
        breath_ = max_breath();
    }
    if (dead_) return;
    if (since_use_ >= t.stamina_regen_delay_s && !m.swimming)
        stamina_ += t.stamina_regen * load().regen * dt;
    clamp_to_max();
}

EatResult Survival::eat(int item) {
    if (!table_->valid(item) || (*table_)[item].kind != ItemKind::Food) return EatResult::NotFood;
    const FoodStats& fs = (*table_)[item].food;
    const std::string name = lower((*table_)[item].name);
    for (ActiveFood& f : foods_) {
        if (f.item != item) continue;
        if (!can_eat_again(f)) {
            say("You can't eat any more " + name + " yet");
            return EatResult::SameFood;
        }
        const float before = food_value(f);
        f.time_left = fs.duration_s;
        health_ += fs.health * (1.0f - before);
        stamina_ += fs.stamina * (1.0f - before);
        clamp_to_max();
        say("Ate " + name);
        return EatResult::Refreshed;
    }
    EatResult r = EatResult::Eaten;
    if (int(foods_.size()) >= tuning().food_slots) {
        // Replace the one with least time left among those below half.
        int best = -1;
        for (int i = 0; i < int(foods_.size()); ++i) {
            if (!can_eat_again(foods_[size_t(i)])) continue;
            if (best < 0 || food_share(foods_[size_t(i)]) < food_share(foods_[size_t(best)])) best = i;
        }
        if (best < 0) {
            say("You are too full to eat");
            return EatResult::TooFull;
        }
        foods_.erase(foods_.begin() + best);
        r = EatResult::Replaced;
    }
    ActiveFood f;
    f.item = item;
    f.time_left = fs.duration_s;
    foods_.push_back(f);
    health_ += fs.health;
    stamina_ += fs.stamina;
    clamp_to_max();
    say("Ate " + name);
    return r;
}

std::string Survival::use_slot(int slot) {
    if (!Inventory::valid(slot)) return "";
    const Slot s = inv_.at(slot);
    if (s.empty()) {
        if (equipped_ >= 0) { equipped_ = -1; return "Hands empty"; }
        return "";
    }
    const ItemDef& d = (*table_)[s.item];
    if (d.kind == ItemKind::Food) {
        if (dead_) return "";
        const EatResult r = eat(s.item);
        if (r == EatResult::Eaten || r == EatResult::Refreshed || r == EatResult::Replaced) inv_.take(slot, 1);
        return "";
    }
    if (d.kind == ItemKind::Remedy) {
        if (dead_) return "";
        if (remedy_.item >= 0) return "The " + lower((*table_)[remedy_.item].name) + " is still at work";
        if (health_ >= max_health() - 0.01f) return "You are not hurt";
        if (inv_.take(slot, 1) < 1) return "";      // spoken for
        remedy_.item = s.item;
        remedy_.time_left = d.remedy.duration_s;
        return "Used the " + lower(d.name);
    }
    if (broken(s.item, s.wear) && equipped_ != slot) return "The " + lower(d.name) + needs_mending(s.item);
    if (d.kind == ItemKind::Wear) {
        const int part = d.wear.slot;
        const std::string was = load().name;
        const int old = worn(part);
        if (inv_.take(slot, 1) < 1) return "";      // spoken for; else, as garments do not stack, the slot is empty now
        if (old >= 0) inv_.add_at(slot, old, 1, worn_wear_[part]);
        worn_[part] = s.item;
        worn_wear_[part] = s.wear;
        std::string m = "Put on the " + lower(d.name);
        if (load().name != was) m += " -- a " + load().name + " load";
        return m;
    }
    if (d.kind == ItemKind::Tool) {
        if (equipped_ == slot) {
            equipped_ = -1;
            return "Put away the " + lower(d.name);
        }
        equipped_ = slot;
        return "Equipped the " + lower(d.name);
    }
    return d.name + " can't be used";
}

bool Survival::move_slot(int from, int to) {
    if (!inv_.move(from, to)) return false;
    // The equipped tool follows its slot through a swap (tools never merge).
    if (equipped_ == from) equipped_ = to;
    else if (equipped_ == to) equipped_ = inv_.at(from).empty() ? -1 : from;
    fix_slots();
    return true;
}

bool Survival::split_slot(int from, int to) {
    return inv_.split(from, to);
}

int Survival::give(int item, int count, float wear, bool again) {
    const int left = inv_.add(item, count, wear);
    const bool find = !again || (table_->valid(item) && !held((*table_)[item].id));
    // Held only if some of it actually arrived: a pick-up that bounced off
    // a full inventory was never in the player's hands.
    if (left < count) note_held(item, true);
    if (left < count && find && on_given_) on_given_(item, count - left);
    return left;
}

bool Survival::give_at(int slot, int item, int count, float wear) {
    if (!Inventory::valid(slot) || !table_->valid(item) || !inv_.at(slot).empty() || count > (*table_)[item].stack) return false;
    const bool find = !held((*table_)[item].id);
    if (inv_.add_at(slot, item, count, wear) > 0) return false;
    note_held(item, true);
    if (find && on_given_) on_given_(item, count);
    return true;
}

bool Survival::take_out(int slot, int n, int& item, int& count, float& wear) {
    if (!Inventory::valid(slot) || inv_.at(slot).empty()) return false;
    const Slot was = inv_.at(slot);
    // What is spoken for stays (Inventory::hold).
    count = inv_.take(slot, n <= 0 ? was.count : n);
    if (count <= 0) return false;
    item = was.item;
    wear = was.wear;
    fix_slots();
    return true;
}

// --- Crafting ---------------------------------------------------------

void Survival::set_recipes(const RecipeTable* r) {
    recipes_ = r;
    known_.assign(size_t(r ? r->size() : 0), 0);
    refresh_known(false, std::string());
}

int Survival::station_level(const std::string& name) const {
    int best = 0;
    for (size_t i = 0; i < stations_.size(); ++i)
        if (stations_[i].first == name && stations_[i].second > best) best = stations_[i].second;
    return best;
}

bool Survival::known(int recipe) const {
    if (!recipes_ || !recipes_->valid(recipe)) return false;
    // Free materials knows everything: discovery is a property of the
    // materials held (ADR-009 decision 3), and in this mode every
    // material is held. An override, not a write -- `known_` keeps the
    // real set underneath.
    if (free_materials_) return true;
    return recipe < int(known_.size()) && known_[size_t(recipe)] != 0;
}

void Survival::note_held(int item, bool announce) {
    if (!table_ || !table_->valid(item)) return;
    const ItemDef& def = (*table_)[item];
    std::vector<std::string> fresh;              // capabilities this brings, new
    if (announce)
        for (const std::string& c : def.grants)
            if (!has_capability(c)) fresh.push_back(c);
    if (!held_.insert(def.id).second) return;    // already known of old
    for (const std::string& c : fresh) {
        std::string what;
        for (const auto& kv : table_->capabilities) if (kv.first == c) what = kv.second;
        journal_.add(now(), JournalCat::Milestone,
                     def.name + " -- " + (what.empty() ? std::string("you can now ") + c : what) + ".", c, true);
    }
    refresh_known(announce, def.name);
}

bool Survival::has_capability(const std::string& c) const {
    if (c.empty()) return true;    // "needs nothing"
    if (!table_) return false;
    for (const std::string& id : held_) {
        const int i = table_->find(id);
        if (i < 0) continue;
        for (const std::string& g : (*table_)[i].grants)
            if (g == c) return true;
    }
    return false;
}

std::vector<std::string> Survival::capabilities() const {
    std::vector<std::string> out;
    if (!table_) return out;
    for (const auto& kv : table_->capabilities)
        if (has_capability(kv.first)) out.push_back(kv.first);
    return out;
}

float Survival::max_breath() const {
    if (!table_) return 25.0f;
    return has_capability("dive") ? tuning().dive_breath_s : tuning().breath_s;
}

void Survival::refresh_known(bool announce, const std::string& because) {
    if (!recipes_) return;
    known_.resize(size_t(recipes_->size()), 0);
    // MADE and BUILT are told apart, because they are reached in
    // different places: one in the inventory's crafting column, the other
    // in the hammer's build menu. A toast that says "you can now make a
    // wall" sends the player looking in the wrong window.
    std::vector<std::string> fresh[2];
    for (int i = 0; i < recipes_->size(); ++i) {
        if (known_[size_t(i)]) continue;
        const RecipeDef& d = (*recipes_)[i];
        bool all = true;
        for (size_t k = 0; k < d.cost.size() && all; ++k) all = held_.count(d.cost[k].item) != 0;
        if (!all || !has_capability(d.needs)) continue;
        known_[size_t(i)] = 1;
        if (d.hidden) continue;                  // granted, not learned
        if (announce) {
            journal_.add(now(), JournalCat::Recipe,
                         std::string("Learned to ") + (d.builds() ? "build " : "make ") + d.name + ".",
                         d.id, false);
            fresh[d.builds() ? 1 : 0].push_back(d.name);
        }
    }
    if (fresh[0].empty() && fresh[1].empty()) return;
    // One toast for the group, however many it unlocked: picking up a
    // material that opens six recipes is one thing happening, not six.
    auto listed = [](const std::vector<std::string>& v) {
        std::string s = v[0];
        for (size_t i = 1; i + 1 < v.size(); ++i) s += ", " + v[i];
        if (v.size() > 1) s += " and " + v.back();
        return s;
    };
    std::string body;
    if (!fresh[0].empty()) body = "make: " + listed(fresh[0]);
    if (!fresh[1].empty()) {
        if (!body.empty()) body += "; and ";
        body += "build: " + listed(fresh[1]);
    }
    const std::string head = because.empty() ? std::string("You can now ") : because + " -- you can now ";
    journal_.add(now(), JournalCat::Recipe, head + body, std::string(), true);
}

// A build recipe's cost on `inv`: on a copy it answers can_build, on the
// real inventory it is take_for_build. One evaluator, as crafting has one,
// so the build menu's greying and the hammer's click can never disagree.
// There is no room check: the output goes into the world, not the bag.
CraftResult Survival::resolve_build(int recipe, Inventory& inv, const Holding& more) const {
    if (dead_) return CraftResult::Dead;
    if (!recipes_ || !recipes_->valid(recipe)) return CraftResult::NoRecipe;
    if (!known(recipe)) return CraftResult::Unknown;
    const RecipeDef& d = (*recipes_)[recipe];
    if (!d.builds()) return CraftResult::NoRecipe;
    if (!d.station.empty() && station_level(d.station) < d.station_level)
        return station_level(d.station) > 0 ? CraftResult::LowStation : CraftResult::NoStation;
    if (free_materials_) return CraftResult::Ok;   // nothing wanted, nothing taken
    for (size_t k = 0; k < d.cost.size(); ++k) {
        const int it = table_->find(d.cost[k].item);
        if (it < 0 || inv.count_of(it) + part_of(more, it) < d.cost[k].count) return CraftResult::Missing;
    }
    for (size_t k = 0; k < d.cost.size(); ++k)
        inv.remove(table_->find(d.cost[k].item), d.cost[k].count - part_of(more, table_->find(d.cost[k].item)));
    return CraftResult::Ok;
}

// What the chests could make up of what the bag is short of.
Survival::Holding Survival::chests_for(int recipe) const {
    Holding out = short_of(recipe);
    for (std::pair<int, int>& p : out) p.second = std::min(p.second, in_chests(p.first));
    return out;
}

Survival::Holding Survival::short_of(int recipe) const {
    Holding out;
    if (free_materials_ || !recipes_ || !recipes_->valid(recipe)) return out;
    for (const Ingredient& g : (*recipes_)[recipe].cost) {
        const int it = table_->find(g.item), n = g.count - inv_.count_of(it) - worn_for(recipe, it);
        if (it >= 0 && n > 0) out.push_back(std::make_pair(it, n));
    }
    return out;
}

int Survival::worn_for(int recipe, int item) const {
    if (!recipes_ || !recipes_->valid(recipe) || !table_->valid(item) || (*recipes_)[recipe].upgrade_of != (*table_)[item].id) return 0;
    return (*table_)[item].kind == ItemKind::Wear && worn((*table_)[item].wear.slot) == item ? 1 : 0;
}

Survival::Upgraded Survival::upgraded(int recipe, const Holding& more) const {
    Upgraded u;
    if (free_materials_ || !recipes_ || !recipes_->valid(recipe) || (*recipes_)[recipe].upgrade_of.empty()) return u;
    const int from = table_->find((*recipes_)[recipe].upgrade_of);
    if (from < 0 || part_of(more, from) > 0) return u;
    if (worn_for(recipe, from) > 0) {
        u.part = (*table_)[from].wear.slot;
        u.wear = worn_wear_[u.part];
    } else if (Inventory::valid(equipped_) && inv_.at(equipped_).item == from) {
        u.slot = equipped_;
    } else {
        for (int i = 0; i < Inventory::kSlots; ++i)
            if (!inv_.at(i).empty() && inv_.at(i).item == from && (u.slot < 0 || inv_.at(i).wear < inv_.at(u.slot).wear)) u.slot = i;
    }
    if (u.slot >= 0) u.wear = inv_.at(u.slot).wear;
    const int made = table_->find((*recipes_)[recipe].item);
    if (made < 0 || (*table_)[made].durability <= 0.0f) u.wear = 0.0f;      // it never wears
    return u;
}

CraftResult Survival::can_build(int recipe) const {
    Inventory copy = inv_;
    return resolve_build(recipe, copy, chests_for(recipe));
}

CraftResult Survival::take_for_build(int recipe) {
    const CraftResult r = resolve_build(recipe, inv_, Holding());
    if (r != CraftResult::Ok) return r;
    // The equipped tool may have just been spent as an ingredient.
    fix_slots();
    return r;
}

CraftResult Survival::hold_for_build(int recipe, Holding& held, Holding* drawn) {
    held.clear();
    const CraftResult r = can_build(recipe);
    if (r != CraftResult::Ok || free_materials_) return r;
    const Holding more = short_of(recipe);
    if (!more.empty() && !drawn) return CraftResult::Missing;
    if (drawn) *drawn = more;
    for (const auto& c : (*recipes_)[recipe].cost) hold(table_->find(c.item), c.count - part_of(more, table_->find(c.item)), held);
    return r;
}

bool Survival::hold(int item, int count, Holding& held) {
    if (item < 0 || count <= 0 || inv_.count_of(item) < count) return false;
    inv_.hold(item, count);
    held.push_back(std::make_pair(item, count));
    return true;
}

void Survival::settle(const Holding& held, bool spent) {
    for (const std::pair<int, int>& h : held) {
        inv_.release(h.first, h.second);
        if (spent) inv_.remove(h.first, h.second);
    }
    // The equipped tool may have just been spent as an ingredient.
    if (spent) fix_slots();
}

void Survival::refund(int recipe) {
    if (!recipes_ || !recipes_->valid(recipe)) return;
    // Nothing was taken, so nothing comes back -- otherwise taking a
    // piece down in this mode would fill the bag with wood that was
    // never spent, which is the slot this exists to keep empty.
    if (free_materials_) return;
    const RecipeDef& d = (*recipes_)[recipe];
    for (size_t k = 0; k < d.cost.size(); ++k) {
        const int it = table_->find(d.cost[k].item);
        if (it >= 0) give(it, d.cost[k].count);
    }
}

const char* Survival::craft_message(CraftResult r) {
    switch (r) {
        case CraftResult::Ok: return "";
        case CraftResult::NoRecipe: return "No such recipe";
        case CraftResult::Unknown: return "You do not know how to make that";
        case CraftResult::NoStation: return "You need a workbench for that";
        case CraftResult::LowStation: return "It wants more than is here";
        case CraftResult::AtStation: return "Made at its station: use it with E";
        case CraftResult::Missing: return "Not enough materials";
        case CraftResult::NoRoom: return "No room for it";
        case CraftResult::NeedsBuilding: return "That is built, not crafted";
        case CraftResult::Dead: return "";
        case CraftResult::NothingToMend: return "Nothing to mend";
    }
    return "";
}

// The whole of the craft, performed on `inv`. Run on a COPY it answers
// can_craft; run on the real inventory it is the craft. Doing it twice over
// -- once to ask, once to do -- is how "is there room?" stays exact: room
// is measured after the cost has come out, and a bag full of nothing but
// wood has room for a hammer the moment three of them leave.
std::string Survival::craft_why(int recipe, CraftResult r) const {
    if ((r == CraftResult::NoStation || r == CraftResult::AtStation) && recipes_ && recipes_->valid(recipe)) {
        std::string st = (*recipes_)[recipe].station;
        for (char& c : st) if (c == '_') c = ' ';
        const char* a = !st.empty() && std::strchr("aeiou", st[0]) ? "an " : "a ";
        return r == CraftResult::NoStation ? "You need " + std::string(a) + st + " for that"
                                           : "Made at " + std::string(a) + st + ": use it with E";
    }
    if (r == CraftResult::LowStation && recipes_ && recipes_->valid(recipe)) {
        std::string st = (*recipes_)[recipe].station;
        for (char& c : st) if (c == '_') c = ' ';
        return "More than this " + st + " can do as it is";
    }
    return craft_message(r);
}

CraftResult Survival::resolve_craft(int recipe, Inventory& inv, const Holding& more) const {
    if (dead_) return CraftResult::Dead;
    if (!recipes_ || !recipes_->valid(recipe)) return CraftResult::NoRecipe;
    if (!known(recipe)) return CraftResult::Unknown;
    const RecipeDef& d = (*recipes_)[recipe];
    // A build recipe is placed with the hammer, not made in a bag. Until
    // the build layer exists (ADR-009 phase 2) nothing can take the output.
    if (d.builds()) return CraftResult::NeedsBuilding;
    if (!d.station.empty() && station_level(d.station) <= 0) return CraftResult::NoStation;
    // MADE AT the station, not merely near it: E on it is using it.
    if (!d.station.empty() && at_station_ != d.station) return CraftResult::AtStation;
    // ... and at one with what the work wants standing beside it.
    if (!d.station.empty() && (at_level_ > 0 ? at_level_ : station_level(d.station)) < d.station_level) return CraftResult::LowStation;
    const int out = table_->find(d.item);
    if (out < 0) return CraftResult::NoRecipe;
    // Free materials waives the cost; the OUTPUT still has to go
    // somewhere, so the room check stays exactly as honest as ever --
    // and with nothing coming out of the bag first, a full bag is full.
    const Upgraded from = upgraded(recipe, more);
    if (!free_materials_) {
        for (size_t k = 0; k < d.cost.size(); ++k) {
            const int it = table_->find(d.cost[k].item);
            const int on = from.part >= 0 && d.cost[k].item == d.upgrade_of ? 1 : 0;
            if (it < 0 || inv.count_of(it) + on + part_of(more, it) < d.cost[k].count) return CraftResult::Missing;
        }
        for (size_t k = 0; k < d.cost.size(); ++k) {
            if (d.cost[k].item == d.upgrade_of && from.part >= 0) continue;     // on them: craft() changes it
            if (d.cost[k].item == d.upgrade_of && from.slot >= 0) { inv.take(from.slot, 1); continue; }
            inv.remove(table_->find(d.cost[k].item), d.cost[k].count - part_of(more, table_->find(d.cost[k].item)));
        }
    }
    if (from.part >= 0) return CraftResult::Ok;         // it goes on, and wants no room
    // One in hand is changed in the hand; any other goes where a new thing goes.
    if (from.slot >= 0 && from.slot == equipped_) return inv.add_at(from.slot, out, 1, from.wear) > 0 ? CraftResult::NoRoom : CraftResult::Ok;
    if (inv.add(out, d.count, from.wear) > 0) return CraftResult::NoRoom;
    return CraftResult::Ok;
}

CraftResult Survival::can_craft(int recipe) const {
    Inventory copy = inv_;
    return resolve_craft(recipe, copy, chests_for(recipe));
}

CraftResult Survival::craft(int recipe, const Holding& drawn) {
    // Ask on a copy first: a craft refused halfway must change nothing, and
    // the only refusal that can arrive late is NoRoom.
    Inventory copy = inv_;
    const CraftResult asked = resolve_craft(recipe, copy, drawn);
    if (asked != CraftResult::Ok) return asked;
    const RecipeDef& d = (*recipes_)[recipe];
    const int made = table_->find(d.item);
    const Upgraded from = upgraded(recipe, drawn);      // asked while it is still there
    const CraftResult done = resolve_craft(recipe, inv_, drawn);
    if (done != CraftResult::Ok) return done;
    const std::string was = load().name;
    if (from.part >= 0) {
        worn_[from.part] = made;
        worn_wear_[from.part] = from.wear;
    }
    // The equipped tool may have just been spent as an ingredient.
    fix_slots();
    note_held(made, true);   // making a thing is holding it
    const std::string what = d.count > 1 ? d.name + " x" + std::to_string(d.count) : d.name;
    journal_.add(now(), JournalCat::Craft, "Made " + what + ".", d.item, false);
    if (d.upgrade_of.empty()) say("Made " + lower(what));
    else say("Made the " + lower((*table_)[made].name) + " from your " + lower((*table_)[table_->find(d.upgrade_of)].name) +
             (load().name != was ? " -- a " + load().name + " load" : std::string()));
    // ... and it ENTERED THE BAG, which the world hears as it hears a find
    // or a Gift (on_item_received). It did not: a pick MADE at a workbench
    // never asked for the eagle's hermit visit, because --guide-test handed
    // its pick over with give() and so tested every path but the player's.
    if (on_given_ && made >= 0) on_given_(made, d.count);
    return CraftResult::Ok;
}

std::vector<std::string> Survival::take_messages() {
    std::vector<std::string> m;
    m.swap(msgs_);
    return m;
}

bool Survival::save(const char* path, std::string& error) const {
    FILE* f = std::fopen(path, "w");
    if (!f) { error = std::string("cannot write ") + path; return false; }
    std::fprintf(f, "player 1\n");
    // No clock: the world's (ADR-015 decision 10). See survival.h.
    std::fprintf(f, "health %.4f\nstamina %.4f\nequipped %d\n", health_, stamina_, equipped_);
    for (int w = 0; w < kWearSlots; ++w)
        if (worn(w) >= 0) std::fprintf(f, "wears %d %s %.5f\n", w, (*table_)[worn(w)].id.c_str(), worn_wear_[w]);
    for (int w = 0; w < kWearSlots; ++w)
        if (!look_[w].empty()) std::fprintf(f, "look %d %s\n", w, look_[w].c_str());
    for (const ActiveFood& a : foods_) std::fprintf(f, "food %s %.3f\n", (*table_)[a.item].id.c_str(), a.time_left);
    if (remedy_.item >= 0) std::fprintf(f, "remedy %s %.3f\n", (*table_)[remedy_.item].id.c_str(), remedy_.time_left);
    for (int i = 0; i < Inventory::kSlots; ++i) {
        const Slot& s = inv_.at(i);
        if (!s.empty()) std::fprintf(f, "slot %d %s %d %.5f\n", i, (*table_)[s.item].id.c_str(), s.count, s.wear);
    }
    // Discovery: what has ever been held. The KNOWN RECIPES are not saved
    // -- they are derived from this, so a recipe added to the table after
    // this save was written is known the moment it loads (ADR-009
    // decision 3).
    for (std::set<std::string>::const_iterator it = held_.begin(); it != held_.end(); ++it)
        std::fprintf(f, "held %s\n", it->c_str());
    // Skills, by id (ADR-019 decision 8): "skill <id> <level> <progress>".
    skills_.save(f);
    // The journal, text, one line each; the message is last so it may hold
    // spaces. A subject of "-" is none.
    for (const JournalEntry& e : journal_.entries())
        std::fprintf(f, "log %.3f %s %d %s %s\n", e.game_seconds, journal_cat_name(e.cat),
                     e.toast ? 1 : 0, e.subject.empty() ? "-" : e.subject.c_str(), e.text.c_str());
    // Per-world records: the world's field id in hex, the place, then the
    // label to the end of the line.
    // "mark2": world, id, kind, owner, site, place, then the label to the
    // end of the line. The old "mark" (world, place, label) still loads.
    for (const MapMark& m : marks_)
        std::fprintf(f, "mark2 %08x %u %s %d %u %.3f %.3f %.3f %s\n", m.world, m.id, m.kind.c_str(), int(m.by),
                     m.site, m.pos[0], m.pos[1], m.pos[2], m.label.c_str());
    for (const std::pair<uint32_t, uint32_t>& d : discovered_) std::fprintf(f, "found %08x %u\n", d.first, d.second);
    for (const auto& p : places_)
        std::fprintf(f, "place %08x %.3f %.3f %.3f %.4f\n", p.first, p.second.pos[0], p.second.pos[1], p.second.pos[2],
                     p.second.yaw);
    for (const auto& b : beds_)
        std::fprintf(f, "bed %08x %.3f %.3f %.3f\n", b.first, b.second.pos[0], b.second.pos[1], b.second.pos[2]);
    // Player state (ADR-022): "pstate <world> <n|b|s> <key> <value>", the
    // string running to the end of the line, as world_state.txt writes it.
    for (const auto& w : pstate_)
        for (const auto& kv : w.second.all()) {
            const progress::WorldState::Value& v = kv.second;
            if (v.type == progress::WorldState::Value::Number)
                std::fprintf(f, "pstate %08x n %s %.17g\n", w.first, kv.first.c_str(), v.num);
            else if (v.type == progress::WorldState::Value::Bool)
                std::fprintf(f, "pstate %08x b %s %d\n", w.first, kv.first.c_str(), v.b ? 1 : 0);
            else
                std::fprintf(f, "pstate %08x s %s %s\n", w.first, kv.first.c_str(), v.str.c_str());
        }
    if (self_) std::fprintf(f, "self %016llx\n", static_cast<unsigned long long>(self_));
    for (const auto& t : told_) std::fprintf(f, "told %016llx %u\n", static_cast<unsigned long long>(t.first), t.second);
    const bool wrote = std::ferror(f) == 0;
    std::fclose(f);
    if (!wrote) { error = std::string("could not finish writing ") + path; return false; }
    return true;
}

namespace {
// A mark's words as its save line can hold them: one line, "-" for none, and
// at most kMarkLabelBytes, cut between characters (UTF-8), never inside one.
constexpr size_t kMarkLabelBytes = 160;
std::string mark_label(const std::string& label) {
    std::string out;
    for (char c : label) out += (c == '\n' || c == '\r') ? ' ' : c;
    if (out.size() > kMarkLabelBytes) {
        size_t n = kMarkLabelBytes;
        while (n > 0 && (static_cast<unsigned char>(out[n]) & 0xC0) == 0x80) --n;
        out.resize(n);
    }
    if (out.find_first_not_of(' ') == std::string::npos) out = "-";
    return out;
}
// The kind is one word in the save.
std::string mark_kind(const std::string& kind) {
    std::string out;
    for (char c : kind) out += (c == ' ' || c == '\t' || c == '\n' || c == '\r') ? '_' : c;
    return out.empty() ? "mark" : out;
}
}  // namespace

uint32_t Survival::add_mark(uint32_t world, const float pos[3], const std::string& label, const std::string& kind,
                            MarkBy by, uint32_t site) {
    MapMark m;
    m.world = world;
    m.id = next_mark_++;
    for (int k = 0; k < 3; ++k) m.pos[k] = pos[k];
    m.label = mark_label(label);
    m.kind = mark_kind(kind);
    m.by = by;
    m.site = site;
    marks_.push_back(m);
    return m.id;
}

bool Survival::edit_player_mark(uint32_t world, uint32_t id, const std::string& label, const std::string& kind) {
    for (MapMark& m : marks_)
        if (m.world == world && m.id == id) {
            if (m.by != MarkBy::Player) return false;
            m.label = mark_label(label);
            m.kind = mark_kind(kind);
            return true;
        }
    return false;
}

bool Survival::remove_player_mark(uint32_t world, uint32_t id) {
    for (size_t i = 0; i < marks_.size(); ++i)
        if (marks_[i].world == world && marks_[i].id == id) {
            if (marks_[i].by != MarkBy::Player) return false;
            marks_.erase(marks_.begin() + long(i));
            return true;
        }
    return false;
}

void Survival::remove_marks(uint32_t world, const std::string& kind, MarkBy by) {
    size_t keep = 0;
    for (size_t i = 0; i < marks_.size(); ++i)
        if (!(marks_[i].world == world && marks_[i].kind == kind && marks_[i].by == by)) marks_[keep++] = marks_[i];
    marks_.resize(keep);
}

bool Survival::site_marked(uint32_t world, uint32_t site) const {
    if (site == 0) return false;
    for (const MapMark& m : marks_)
        if (m.world == world && m.site == site) return true;
    return false;
}

bool Survival::discover(uint32_t world, uint32_t site) { return discovered_.insert(std::make_pair(world, site)).second; }

bool Survival::discovered(uint32_t world, uint32_t site) const {
    return discovered_.count(std::make_pair(world, site)) != 0;
}

std::vector<Survival::MapMark> Survival::marks(uint32_t world) const {
    std::vector<MapMark> out;
    for (const MapMark& m : marks_)
        if (m.world == world) out.push_back(m);
    return out;
}

void Survival::remap_items(const ItemTable& previous) {
    if (!table_) return;
    // By id, through the table it used to be. An index the OLD table did
    // not have either is a bug upstream; it is dropped rather than read.
    auto carry = [&](int old_index) {
        if (!previous.valid(old_index)) return -1;
        return table_->find(previous[old_index].id);
    };
    Inventory moved;
    moved.set_table(table_);
    int equipped = -1;
    for (int i = 0; i < Inventory::kSlots; ++i) {
        const Slot& s = inv_.at(i);
        if (s.empty()) continue;
        const int now = carry(s.item);
        if (now < 0) continue;              // the table no longer has it
        // add_at, not a write: the item's stack size may have changed with
        // it, and a slot holding more than the new stack allows is a bag
        // that cannot be put down and picked up again. What a shrunken
        // stack leaves over goes wherever it fits rather than evaporating.
        const int over = moved.add_at(i, now, s.count, s.wear);
        if (over > 0) moved.add(now, over);
        if (i == equipped_) equipped = i;
    }
    for (int& w : worn_) w = carry(w);   // fix_slots drops what is no garment for its part now
    inv_ = moved;
    equipped_ = equipped;
    std::vector<ActiveFood> foods;
    for (const ActiveFood& a : foods_) {
        const int now = carry(a.item);
        if (now < 0 || (*table_)[now].kind != ItemKind::Food) continue;
        ActiveFood f = a;
        f.item = now;
        foods.push_back(f);
    }
    foods_.swap(foods);
    remedy_.item = carry(remedy_.item);
    if (remedy_.item < 0 || (*table_)[remedy_.item].kind != ItemKind::Remedy) remedy_ = ActiveRemedy();
    fix_slots();
    // The maxima are the foods' and the tuning's, both of which just moved.
    clamp_to_max();
}

bool Survival::load(const char* path, std::string& error, double* legacy_clock) {
    if (legacy_clock) *legacy_clock = -1.0;
    FILE* f = std::fopen(path, "r");
    if (!f) { error = std::string("no ") + path; return false; }
    char line[1024];   // a map mark's label is the player's own words
    if (!std::fgets(line, sizeof line, f) || std::strncmp(line, "player 1", 8) != 0) {
        std::fclose(f);
        error = std::string(path) + " is not a player save";
        return false;
    }
    inv_.clear();
    foods_.clear();
    remedy_ = ActiveRemedy();
    equipped_ = -1;
    for (int& w : worn_) w = -1;
    for (float& w : worn_wear_) w = 0.0f;
    for (std::string& l : look_) l.clear();
    dead_ = false;
    airborne_ = false;
    held_.clear();
    journal_.clear();
    skills_.reset();
    marks_.clear();
    discovered_.clear();
    places_.clear();
    beds_.clear();
    pstate_.clear();
    self_ = 0;
    told_.clear();
    next_mark_ = 1;
    known_.assign(size_t(recipes_ ? recipes_->size() : 0), 0);
    int marked[kWearSlots] = {-1, -1, -1, -1, -1};
    while (std::fgets(line, sizeof line, f)) {
        char key[32] = "", id[96] = "";
        double v = 0.0;
        int a = 0, b = 0;
        if (std::sscanf(line, "%31s", key) != 1) continue;
        const std::string k = key;
        // A pre-split save's clock: reported, never applied (survival.h).
        if (k == "clock" && std::sscanf(line, "%*s %lf", &v) == 1) { if (legacy_clock) *legacy_clock = v; }
        else if (k == "health" && std::sscanf(line, "%*s %lf", &v) == 1) health_ = float(v);
        else if (k == "stamina" && std::sscanf(line, "%*s %lf", &v) == 1) stamina_ = float(v);
        else if (k == "equipped" && std::sscanf(line, "%*s %d", &a) == 1) equipped_ = a;
        else if (k == "wears" && std::sscanf(line, "%*s %d %95s %lf", &a, id, &v) >= 2) {
            if (a >= 0 && a < kWearSlots) { worn_[a] = table_->find(id); worn_wear_[a] = float(v); }
        }
        // An older save's: a bag slot, marked. What is in it moves out below.
        else if (k == "worn" && std::sscanf(line, "%*s %d %d", &a, &b) == 2) {
            if (a >= 0 && a < kWearSlots) marked[a] = b;
        }
        else if (k == "look" && std::sscanf(line, "%*s %d %95s", &a, id) == 2) set_look(a, id);
        else if (k == "food" && std::sscanf(line, "%*s %95s %lf", id, &v) == 2) {
            const int it = table_->find(id);
            if (it >= 0 && (*table_)[it].kind == ItemKind::Food) {
                ActiveFood af;
                af.item = it;
                af.time_left = float(v);
                foods_.push_back(af);
            }
        } else if (k == "remedy" && std::sscanf(line, "%*s %95s %lf", id, &v) == 2) {
            const int it = table_->find(id);
            if (it >= 0 && (*table_)[it].kind == ItemKind::Remedy && v > 0.0) { remedy_.item = it; remedy_.time_left = float(v); }
        } else if (k == "slot" && std::sscanf(line, "%*s %d %95s %d %lf", &a, id, &b, &v) >= 3) {   // no wear: an older save
            const int it = table_->find(id);
            if (it >= 0) inv_.add_at(a, it, b, float(v));
        } else if (k == "skill" && std::sscanf(line, "%*s %95s %d %lf", id, &a, &v) == 3) {
            // A skill the table has not got is dropped, as an item is.
            skills_.load_line(id, a, float(v));
        } else if (k == "held" && std::sscanf(line, "%*s %95s", id) == 1) {
            // Kept even if the item table no longer has it: a material
            // renamed under a save should not silently forget the recipes
            // it taught, and an id nobody asks about costs a string.
            held_.insert(id);
        } else if (k == "mark2") {
            unsigned int wid = 0, mid = 0, site = 0;
            char kind[64] = "";
            int by = 0, used = 0;
            float p[3] = {0, 0, 0};
            if (std::sscanf(line, "%*s %x %u %63s %d %u %f %f %f %n", &wid, &mid, kind, &by, &site, &p[0], &p[1],
                            &p[2], &used) >= 8 &&
                used > 0) {
                std::string label = line + used;
                while (!label.empty() && (label.back() == '\n' || label.back() == '\r')) label.pop_back();
                const uint32_t id = add_mark(uint32_t(wid), p, label, kind,
                                             MarkBy(by < 0 || by > 2 ? 0 : by), uint32_t(site));
                // Keep the saved id, so a pin removed by id after a load is
                // the one the player clicked.
                marks_.back().id = uint32_t(mid);
                (void)id;
                if (uint32_t(mid) >= next_mark_) next_mark_ = uint32_t(mid) + 1;
            }
        } else if (k == "place" || k == "bed") {
            unsigned int wid = 0;
            Place pl;
            const int got = std::sscanf(line, "%*s %x %f %f %f %f", &wid, &pl.pos[0], &pl.pos[1], &pl.pos[2], &pl.yaw);
            if (got >= 4) {
                if (k == "place") set_place(uint32_t(wid), pl.pos, pl.yaw);
                else set_bed(uint32_t(wid), pl.pos);
            }
        } else if (k == "pstate") {
            unsigned int wid = 0;
            char type[4] = "", pkey[128] = "";
            int used = 0;
            if (std::sscanf(line, "%*s %x %3s %127s %n", &wid, type, pkey, &used) >= 3 && used > 0) {
                std::string rest = line + used;
                while (!rest.empty() && (rest.back() == '\n' || rest.back() == '\r')) rest.pop_back();
                progress::WorldState::Value pv;
                bool ok = true;
                if (type[0] == 'n') { pv.type = progress::WorldState::Value::Number; pv.num = std::strtod(rest.c_str(), nullptr); }
                else if (type[0] == 'b') { pv.type = progress::WorldState::Value::Bool; pv.b = std::atoi(rest.c_str()) != 0; }
                else if (type[0] == 's') { pv.type = progress::WorldState::Value::String; pv.str = rest; }
                else ok = false;
                if (ok) pstate_[uint32_t(wid)].set(pkey, pv);
            }
        } else if (k == "self" || k == "told") {
            unsigned long long big = 0;
            unsigned int n = 0;
            const int got = std::sscanf(line, "%*s %llx %u", &big, &n);
            if (k == "self" && got >= 1) self_ = big;
            else if (k == "told" && got == 2) told_[big] = n;
        } else if (k == "found") {
            unsigned int wid = 0, site = 0;
            if (std::sscanf(line, "%*s %x %u", &wid, &site) == 2) discovered_.insert(std::make_pair(uint32_t(wid), uint32_t(site)));
        } else if (k == "mark") {
            unsigned int wid = 0;
            float p[3] = {0, 0, 0};
            int used = 0;
            if (std::sscanf(line, "%*s %x %f %f %f %n", &wid, &p[0], &p[1], &p[2], &used) >= 4 && used > 0) {
                std::string label = line + used;
                while (!label.empty() && (label.back() == '\n' || label.back() == '\r')) label.pop_back();
                add_mark(uint32_t(wid), p, label);
            }
        } else if (k == "log") {
            char cat[32] = "", subj[96] = "";
            int toast = 0, used = 0;
            if (std::sscanf(line, "%*s %lf %31s %d %95s %n", &v, cat, &toast, subj, &used) >= 4 && used > 0) {
                std::string text = line + used;
                while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
                JournalEntry e;
                e.game_seconds = v;
                e.cat = journal_cat_from(cat);
                e.text = text;
                if (std::string(subj) != "-") e.subject = subj;
                e.toast = toast != 0;
                journal_.restore(e);
            }
        }
    }
    // Derived, never stored, and SILENT: a save read back must not fire a
    // toast for every recipe the player learned last session. New rows in
    // the table become known here too, which is the point of the rule.
    refresh_known(false, std::string());
    std::fclose(f);
    for (int p = 0; p < kWearSlots; ++p) {
        if (!Inventory::valid(marked[p]) || inv_.at(marked[p]).empty()) continue;
        worn_[p] = inv_.at(marked[p]).item;
        if (worn(p) >= 0) inv_.take(marked[p], 1);
    }
    fix_slots();
    if (health_ <= 0.0f) respawn();
    clamp_to_max();
    breath_ = max_breath();   // breath is not saved: a character comes up full
    return true;
}

}  // namespace player
}  // namespace engine

namespace engine {
namespace player {

std::vector<Carried> Survival::strip_inventory() {
    std::vector<Carried> out;
    // What is spoken for stays with them: the host may be about to spend it.
    const std::vector<std::pair<int, int> > spoken = inv_.spoken();
    std::vector<std::pair<int, int> > keep = spoken;
    for (int i = 0; i < Inventory::kSlots; ++i) {
        const Slot& sl = inv_.at(i);
        if (sl.empty()) continue;
        int n = sl.count;
        for (std::pair<int, int>& k : keep)
            if (k.first == sl.item) { const int m = std::min(k.second, n); k.second -= m; n -= m; }
        if (n > 0) out.push_back({(*table_)[sl.item].id, n, sl.wear});
    }
    for (int p = 0; p < kWearSlots; ++p)
        if (worn(p) >= 0) out.push_back({(*table_)[worn(p)].id, 1, worn_wear_[p]});
    inv_.clear();
    for (const std::pair<int, int>& k : spoken) { inv_.add(k.first, k.second); inv_.hold(k.first, k.second); }
    equipped_ = -1;
    for (int& w : worn_) w = -1;
    for (float& w : worn_wear_) w = 0.0f;
    return out;
}

static void put_record(std::vector<std::pair<uint32_t, Survival::Place> >& v, uint32_t world,
                       const Survival::Place& p) {
    for (auto& e : v)
        if (e.first == world) { e.second = p; return; }
    v.push_back(std::make_pair(world, p));
}

void Survival::set_place(uint32_t world, const float pos[3], float yaw) {
    Place p;
    for (int i = 0; i < 3; ++i) p.pos[i] = pos[i];
    p.yaw = yaw;
    put_record(places_, world, p);
}

bool Survival::place(uint32_t world, Place& out) const {
    for (const auto& e : places_)
        if (e.first == world) { out = e.second; return true; }
    return false;
}

void Survival::set_bed(uint32_t world, const float pos[3]) {
    Place p;
    for (int i = 0; i < 3; ++i) p.pos[i] = pos[i];
    put_record(beds_, world, p);
}

void Survival::clear_bed(uint32_t world) {
    for (size_t i = 0; i < beds_.size(); ++i)
        if (beds_[i].first == world) { beds_.erase(beds_.begin() + long(i)); return; }
}

bool Survival::bed(uint32_t world, float out[3]) const {
    for (const auto& e : beds_)
        if (e.first == world) {
            for (int i = 0; i < 3; ++i) out[i] = e.second.pos[i];
            return true;
        }
    return false;
}

}  // namespace player
}  // namespace engine
