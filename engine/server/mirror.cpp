#include "engine/server/mirror.h"

#include "engine/build/structures.h"
#include "engine/player/items.h"
#include "engine/world/game_world.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine {
namespace server {

bool Mirror::hear(const Event& e) {
    switch (e.tell) {
    case Tell::Clock: {
        set_clock(e.clock);
        break;
    }
    case Tell::Dig:
        s_.world->dig(e.dig.at[0], e.dig.at[1], e.dig.at[2], e.dig.radius, e.dig.fill ? 4.0f : -4.0f, e.dig.material);
        ++tally.digs;
        break;
    case Tell::Thing:
        if (e.what == What::Brick) brick(e);
        else if (put(s_, e)) {
            ++tally.things;
            Place p;
            bool moving = false;
            if (place_told(e, p, moving)) tracks.told(p, e.when);
            if (e.what == What::Creature) creatures_[e.key] = e.creature;
        } else ++tally.refused;
        break;
    case Tell::Gone:
        take(s_, e.what, e.key);
        if (moves(e.what)) tracks.gone(place_of_kind(e.what), e.key, e.when, e.died);
        ++tally.gone;
        break;
    case Tell::Marks: marks(e); break;
    case Tell::Ready:
        ready_ = true;
        whole_ = e.whole;
        break;
    case Tell::Arrived: case Tell::kCount: return false;
    }
    return true;
}

// A brick's parts come one behind another. One that does not follow on is not a brick.
void Mirror::brick(const Event& e) {
    const BrickPart& b = e.brick;
    if (b.first) {
        std::memset(&part_, 0, sizeof part_);
        part_of_ = e.key;
        part_word_ = 0;
    }
    if (part_word_ < 0 || part_of_ != e.key || b.word != part_word_) { ++tally.refused; part_word_ = -1; return; }
    size_t n = 0;
    for (size_t w = 0; w < b.mask.size(); ++w) {
        const int at = b.word + int(w);
        part_.edited[at] = b.mask[w];
        for (int k = 0; k < 32; ++k) {
            if (!(b.mask[w] & (1u << k))) continue;
            part_.density[at * 32 + k] = b.density[n];
            part_.material[at * 32 + k] = b.material[b.material.size() == 1 ? 0 : n];
            ++n;
        }
    }
    part_word_ += int(b.mask.size());
    if (!b.last) return;
    if (part_word_ == kBrickMaskWords) {
        s_.world->put_brick(brick_at(e.key), &part_);
        ++tally.bricks;
    } else ++tally.refused;
    part_word_ = -1;
}

// What there is here between the two against what there should be: one missing, one
// that is another's, one that should not be.
void Mirror::marks(const Event& e) {
    ++tally.marks;
    std::vector<uint64_t> here, bad;
    things(s_, e.what, here);
    here.erase(std::remove_if(here.begin(), here.end(), [&](uint64_t k) { return k < e.key || k > e.last; }), here.end());
    std::sort(here.begin(), here.end());
    size_t i = 0;
    for (const std::pair<uint64_t, uint32_t>& m : e.marks) {
        for (; i < here.size() && here[i] < m.first; ++i) bad.push_back(here[i]);
        const bool have = i < here.size() && here[i] == m.first;
        if (have) ++i;
        if (m.second != 0 && (!have || mark(s_, e.what, m.first) != m.second)) bad.push_back(m.first);
    }
    for (; i < here.size(); ++i) bad.push_back(here[i]);
    if (bad.empty()) return;
    tally.amiss += bad.size();
    if (amiss) amiss(e.what, bad);
}

// The host's clock, as it was when this set out, which on a bad line was anything
// from a moment to a second or two ago. So ours is only drawn towards it, unless it
// is plain that it has been set.
void Mirror::set_clock(const ClockState& c) {
    Weather::Dial d;
    d.start = c.start;
    d.storm = c.storm;
    d.wind = c.wind;
    d.heading = c.heading;
    d.swell = c.swell;
    s_.world->weather().set_dial(d);
    s_.world->set_rain(c.rain);
    const double off = c.game_s - game_s_, late = c.play_s - play_s_;
    const bool set = c.rate != rate_ || rate_ <= 0.0f || std::fabs(off) > 2.0 * double(rate_) || std::fabs(late) > 2.0;
    game_s_ = set ? c.game_s : game_s_ + 0.25 * off;
    play_s_ = set ? c.play_s : play_s_ + 0.25 * late;
    rate_ = c.rate;
    set_clock();
}

// What goes by the clock, gone by it: the fires burn down and what is over them
// cooks, each moment of it once.
void Mirror::set_clock() {
    const double was = cooked_to_;
    const bool back = game_s_ < was && was - game_s_ < 10.0 * double((std::max)(1.0f, rate_));
    if (!back) cooked_to_ = game_s_;
    s_.world->set_game_time(game_s_);
    s_.world->update_weather(play_s_);
    if (!s_.builds || !s_.builds->table()) return;
    s_.builds->tick_fuel(game_s_);
    if (game_s_ > was && s_.items && s_.items->day_length_s > 0.0f)
        s_.builds->tick_cooking(float((game_s_ - was) * double(s_.items->day_length_s) / 86400.0));
}

const CreatureState* Mirror::creature(uint64_t serial) const {
    const auto it = creatures_.find(serial);
    return it == creatures_.end() ? nullptr : &it->second;
}

void Mirror::update(float dt) {
    if (dt > 0.0f) {
        here_ += double(dt);
        tracks.update(dt);
        Place p;
        double when = 0.0;
        for (auto it = creatures_.begin(); it != creatures_.end();) {
            const bool over = !(s_.creatures && s_.creatures->by_serial(it->first)) && !tracks.newest(Place::Of::Creature, it->first, p, when);
            it = over ? creatures_.erase(it) : std::next(it);
        }
        since_me_ += dt;
        if (have_me_ && say && since_me_ >= kPace[0] - 1.0e-4f) {
            p = me_;
            p.of = Place::Of::Person;
            if (saying_.due(p, since_me_)) {
                Places out;
                out.when = here_;
                as_sent(p);
                out.all.push_back(p);
                say(out);
            }
            since_me_ = 0.0f;
        }
    }
    if (rate_ <= 0.0f || dt <= 0.0f) return;
    game_s_ += double(dt) * double(rate_);
    play_s_ += double(dt);
    set_clock();
}

}  // namespace server
}  // namespace engine
