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
        settle([&] {
            // Theirs are done in their order, so one before it that has been answered
            // and not told of had nothing left to dig.
            for (size_t i = 0; i < guesses_.size(); ++i) {
                const DigState &g = guesses_[i].dig, &d = e.dig;
                if (!(g.at[0] == d.at[0] && g.at[1] == d.at[1] && g.at[2] == d.at[2] && g.radius == d.radius && g.fill == d.fill)) continue;
                guesses_.erase(guesses_.begin(), guesses_.begin() + std::ptrdiff_t(i) + 1);
                ++tally.guessed_right;
                break;
            }
            s_.world->dig(e.dig.at[0], e.dig.at[1], e.dig.at[2], e.dig.radius, e.dig.fill ? 4.0f : -4.0f, e.dig.material);
        });
        ++tally.digs;
        break;
    case Tell::Thing:
        if (e.what == What::Brick) brick(e);
        else if (put(s_, e)) {
            ++tally.things;
            Place p;
            bool moving = false;
            if (place_told(e, p, moving)) {
                tracks.told(p, e.when);
                Kept& k = kept_[int(place_of_kind(e.what))][e.key];
                if (k.gone) k.was.clear();                    // the number given out again
                k.gone = false;
                k.was.push_back(e);
                // Nothing is drawn as long ago as that.
                while (k.was.size() > 1 && (k.was[1].when < e.when - 5.0 || k.was.size() > 64)) k.was.pop_front();
            }
        } else ++tally.refused;
        break;
    case Tell::Gone:
        if (e.what == What::Brick) settle([&] { take(s_, e.what, e.key); });
        else take(s_, e.what, e.key);
        if (moves(e.what)) {
            tracks.gone(place_of_kind(e.what), e.key, e.when, e.died);
            const auto k = kept_[int(place_of_kind(e.what))].find(e.key);
            if (k != kept_[int(place_of_kind(e.what))].end()) k->second.gone = true;
        }
        ++tally.gone;
        break;
    case Tell::Marks: marks(e); break;
    case Tell::Ready:
        ready_ = true;
        whole_ = e.whole;
        break;
    case Tell::Burst:
        bursts_[e.key] = e.when;
        while (bursts_.size() > 256) bursts_.erase(bursts_.begin());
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
        settle([&] { s_.world->put_brick(brick_at(e.key), &part_); });
        ++tally.bricks;
    } else ++tally.refused;
    part_word_ = -1;
}

// --- a guess ---------------------------------------------------------------------

uint32_t Mirror::guess_dig(const float at[3], float radius, bool fill, uint8_t material) {
    Guess g;
    g.id = next_guess_++;
    for (int k = 0; k < 3; ++k) g.dig.at[k] = at[k];
    g.dig.radius = radius;
    g.dig.fill = fill;
    g.dig.material = material;
    guesses_.push_back(std::move(g));
    lay(guesses_.back());
    ++tally.guessed;
    return guesses_.back().id;
}

void Mirror::answered(uint32_t guess, bool dug) {
    for (size_t i = 0; i < guesses_.size(); ++i) {
        if (guesses_[i].id != guess) continue;
        if (dug) guesses_[i].since = 0.0f;
        else settle([&] { guesses_.erase(guesses_.begin() + std::ptrdiff_t(i)); });
        return;
    }
}

void Mirror::lay(Guess& g) {
    g.under.clear();
    const float side = float(kBrickSide) * kEditVoxel, e = g.dig.radius + kEditBand + 2.0f * kEditVoxel;
    int lo[3], hi[3];
    for (int k = 0; k < 3; ++k) {
        lo[k] = int(std::floor((g.dig.at[k] - e) / side));
        hi[k] = int(std::floor((g.dig.at[k] + e) / side));
    }
    for (int x = lo[0]; x <= hi[0]; ++x)
        for (int y = lo[1]; y <= hi[1]; ++y)
            for (int z = lo[2]; z <= hi[2]; ++z) {
                const BrickKey k{x, y, z};
                const Brick* b = s_.world->edits().find(k);
                g.under.push_back(std::make_pair(k, b ? std::make_shared<Brick>(*b) : std::shared_ptr<Brick>()));
            }
    s_.world->dig(g.dig.at[0], g.dig.at[1], g.dig.at[2], g.dig.radius, g.dig.fill ? 4.0f : -4.0f, g.dig.material);
}

// Every guess taken off the ground again, the last one first.
void Mirror::lift() {
    for (auto g = guesses_.rbegin(); g != guesses_.rend(); ++g)
        for (const auto& u : g->under)
            if (u.second || s_.world->edits().find(u.first)) s_.world->put_brick(u.first, u.second.get());
}

void Mirror::settle(const std::function<void()>& word) {
    if (guesses_.empty()) { word(); return; }
    lift();
    word();
    for (Guess& g : guesses_) lay(g);
}

// What there is here between the two against what there should be: one missing, one
// that is another's, one that should not be.
void Mirror::marks(const Event& e) {
    ++tally.marks;
    if (e.what == What::Brick && !guesses_.empty()) return;   // it is not meant to be the host's just now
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
// is plain that it has been set. NEVER BACK: ahead of it, ours goes slower until it is
// not. What runs by this is seen, waves and clouds, and the wind's drift is a sum from the
// start of time that going back would begin again.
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
    game_s_ = set ? c.game_s : game_s_ + (std::max)(0.0, 0.25 * off);
    play_s_ = set ? c.play_s : play_s_ + (std::max)(0.0, 0.25 * late);
    ahead_[0] = set ? 0.0 : (std::max)(0.0, -0.25 * off);
    ahead_[1] = set ? 0.0 : (std::max)(0.0, -0.25 * late);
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
    const auto it = kept_[int(Place::Of::Creature)].find(serial);
    return it == kept_[int(Place::Of::Creature)].end() ? nullptr : &it->second.was.back().creature;
}

const Event* Mirror::as_of(What w, uint64_t key, double when) const {
    if (!moves(w)) return nullptr;
    const auto it = kept_[int(place_of_kind(w))].find(key);
    if (it == kept_[int(place_of_kind(w))].end()) return nullptr;
    const std::deque<Event>& was = it->second.was;
    size_t i = was.size() - 1;
    while (i > 0 && was[i].when > when + 1.0e-6) --i;
    return &was[i];
}

bool Mirror::bursts(uint64_t serial, double& when) const {
    const auto it = bursts_.find(serial);
    if (it == bursts_.end()) return false;
    when = it->second;
    return true;
}

void Mirror::update(float dt) {
    if (dt > 0.0f) {
        here_ += double(dt);
        tracks.update(dt);
        // Done, and the ground came as it left it instead of as a dig: it is in that.
        for (Guess& g : guesses_) if (g.since >= 0.0f) g.since += dt;
        while (!guesses_.empty() && guesses_.front().since > 2.0f) settle([&] { guesses_.pop_front(); });
        Place p;
        double when = 0.0;
        for (int of = 0; of < 3; ++of)
            for (auto it = kept_[of].begin(); it != kept_[of].end();)
                it = it->second.gone && !tracks.newest(Place::Of(of), it->first, p, when) ? kept_[of].erase(it) : std::next(it);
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
    const double on[2] = {double(dt) * double(rate_), double(dt)};
    double less[2];
    for (int k = 0; k < 2; ++k) { less[k] = (std::min)(ahead_[k], 0.5 * on[k]); ahead_[k] -= less[k]; }
    game_s_ += on[0] - less[0];
    play_s_ += on[1] - less[1];
    set_clock();
}

}  // namespace server
}  // namespace engine
