#pragma once
// ---------------------------------------------------------------------------
// Weather: the wind, and the sea it raises.
//
// One state, read by everything that moves in the wind -- grass, trees, the
// mist's patches -- and by the sea, whose wave trains it sets
// (water_wave.h). Before this each of those had its own idea of the wind:
// grass and trees blew one fixed way, the mist another, and the waves ran on
// headings no wind chose.
//
// The weather is a PURE FUNCTION of the seed and the clock the frame is drawn
// at (the same clock the waves and the swimmer use), so a save, a replay and
// a headless still all see the same sky without anything being stored. Its
// parts:
//
//   storm     0..1, the dial: a slow, smooth noise of time (period ~8 min)
//             run through the CLIMATE -- the share of time the sky is clear,
//             rains and thunders, authored as shares (archetypes.json
//             weather.climate) rather than as noise thresholds. The noise is
//             turned uniform by its own distribution (a quantile table
//             sampled once) and a piecewise-linear curve through the shares
//             maps it to the dial, so a share in the data IS the share of
//             time. The wind speed is wind_min + (wind_max - wind_min) x
//             storm^2.
//   wind      a heading that holds, then SHIFTS: every 1 to 5 minutes
//             (veer_every_s, start to start) it turns by veer_by_deg, either
//             way, over veer_turn_s. A walk, so in time it blows from
//             anywhere. And gustiness that rises with the storm.
//   sea_wind  the wind speed the sea is developed FOR: the wind averaged over
//             the last sea_lag seconds, so waves build after the wind rises
//             and lie down after it drops. sea_dir is the heading averaged
//             the same way: the waves come round after the wind does.
//   swell     long waves from a storm somewhere else: its own slow heading,
//             and a height from the storm averaged over a much longer window
//             (swell_lag), so a swell keeps running after a gale has passed.
//   rain      0..1, from the storm dial past rain_storm[0] (ADR-005 C3).
//   wet       0..1, how wet the world's surfaces are (C4): the rain of the
//             last hour or so, each minute of it fading with age over
//             dry_s, saturating over soak_s. Puddles come after the ground
//             is soaked and go before it dries.
//   drift     where the air has carried a thing since t = 0, in metres --
//             the integral of the wind. Anything ADVECTED by the wind (the
//             mist's patches, the gust field) moves by this, never by
//             wind x t: once the wind changes, wind x t jumps.
//
// A session starts somewhere else in that history each time (draw_start): a
// random moment whose sky is drawn from the odds of the BIOME the player loads
// into (a biome row's own "climate"). From there on the weather runs on, one
// sky for the whole world, on the world's climate. Headless modes never draw:
// their clock starts where it always did.
//
// Presentation only: nothing here reaches the golden hash or a save. Tuning
// is archetypes.json's "weather" block.
// ---------------------------------------------------------------------------
#include "engine/render/water_wave.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace engine {

struct WeatherSettings {
    float period_s = 480.0f;       // the storm noise's period
    float wind_min = 0.5f;         // m/s at storm 0
    float wind_max = 24.0f;        // m/s at storm 1
    float veer_every_s[2] = {60.0f, 300.0f};  // least and most time between one shift of the wind and the next
    float veer_by_deg[2] = {30.0f, 110.0f};   // how far a shift turns it, either way
    float veer_turn_s = 40.0f;     // how long the turn takes (no longer than the least gap)
    float sea_lag_s = 90.0f;       // how long the wind sea takes to answer the wind
    float fetch_m = 150000.0f;     // open water the wind blows over (fetch-limited growth)
    float peak_shift = 1.4f;       // the spectrum's peak frequency times this: a younger, steeper sea
    float swell_max = 3.0f;        // significant height of the swell at its biggest
    float swell_min = 0.25f;       // ...and at its smallest
    float swell_wavelength = 110.0f;
    float swell_lag_s = 600.0f;
    float swell_veer_period_s = 2430.0f;  // the swell's own slow heading
    float mist_drift = 0.5f;       // share of the wind's speed the mist drifts at
    float rain_storm[2] = {0.55f, 0.9f};  // the storm dial where rain starts, and where it is a downpour
    float dry_s = 900.0f;          // how long rain that has stopped keeps the ground wet (e-folding)
    float soak_s = 120.0f;         // seconds of downpour that wet the ground through
    float puddle_s[2] = {240.0f, 600.0f};  // soak (rain-seconds) where puddles start, and the span to full
    float leaf_dry_s = 300.0f;     // how long the crowns keep dripping after the rain (e-folding)
    // The climate: shares of time. clear is the dial under kClearStorm (a
    // fair-weather sky, cover under ~0.3); rain past rain_storm[0]; thunder
    // past thunder_storm (lightning.storm[0], where strikes start). What is
    // left between clear and rain is a dry, cloudier sky.
    float clear = 0.60f;
    float rain = 0.15f;
    float thunder = 0.04f;
    float thunder_storm = 0.78f;
};

// Shares of time (or odds): clear, rain, and the part of rain with thunder.
// What is left is a dry, cloudier sky.
struct Climate {
    float clear = 0.0f, rain = 0.0f, thunder = 0.0f;
};

struct WeatherState {
    float storm = 0.0f;          // 0..1
    float wind_dir[2] = {1, 0};  // unit, x and z, the way the air MOVES
    float wind_speed = 0.0f;     // m/s, mean at 10 m
    float gust = 0.0f;           // 0..1, how far gusts swing the speed
    float sea_wind = 0.0f;       // m/s the wind sea is developed for
    float sea_dir[2] = {1, 0};   // unit, the heading it runs on
    float swell_dir[2] = {1, 0};
    float swell_hs = 0.0f;       // significant height, m
    float aloft_dir[2] = {1, 0}; // unit, the heading over the last ten minutes or so: what leans the clouds
    float drift[2] = {0, 0};     // metres the air has moved since t = 0
    float rain = 0.0f;           // 0..1, now
    float wet = 0.0f;            // 0..1, the surfaces (C4)
    float puddle = 0.0f;         // 0..1, the puddles
    float drip = 0.0f;           // 0..1, how wet the crowns are: they drip after the rain
};

class Weather {
public:
    // The storm dial at the top of a "clear" sky: the clouds' cover is
    // 0.12 + 0.88 (s / 0.85)^1.3, which is 0.31 here.
    static constexpr float kClearStorm = 0.3f;

    Weather();
    // Reads archetypes.json's "weather" block; missing is fine (defaults).
    bool load(const char* archetypes_path, std::string& error);
    void set_seed(uint32_t seed) { seed_ = seed; drift_t_ = 0.0; drift_[0] = drift_[1] = 0.0; }
    const WeatherSettings& settings() const { return settings_; }

    enum Sky { kClear, kCloudy, kRain, kThunder };
    Sky sky_of(float storm) const;
    static const char* sky_name(Sky s);
    // The odds where `n` biomes blend by `weight`. What the weights leave of
    // 1 (the sea), and a biome with no climate of its own, is the world's.
    Climate climate_of(const int* biome, const float* weight, int n) const;
    int biome_climates() const { return int(biome_climate_.size()); }
    // Moves the weather's history so that the moment `now` has a sky drawn
    // from `c`. `random` is the caller's entropy. Returns what was drawn.
    Sky draw_start(const Climate& c, double now, uint64_t random);

    // Overrides, for A/B and the window's keys. Negative means automatic.
    void set_storm(float s) { storm_fixed_ = s; wind_fixed_ = -1.0f; }
    void set_wind(float mps) { wind_fixed_ = mps; storm_fixed_ = -1.0f; }
    void set_heading(float radians_or_negative_for_auto) { heading_fixed_ = radians_or_negative_for_auto; heading_set_ = radians_or_negative_for_auto >= 0.0f; }
    void set_swell(float hs) { swell_fixed_ = hs; }
    void set_auto() { storm_fixed_ = -1.0f; wind_fixed_ = -1.0f; heading_set_ = false; swell_fixed_ = -1.0f; }
    // All that sets this weather apart from another of the same seed.
    struct Dial { double start = 0.0; float storm = -1.0f, wind = -1.0f, heading = -1.0f, swell = -1.0f; };
    Dial dial() const { return Dial{start_, storm_fixed_, wind_fixed_, heading_set_ ? heading_fixed_ : -1.0f, swell_fixed_}; }
    void set_dial(const Dial& d) {
        if (d.start != start_) { drift_t_ = 0.0; drift_[0] = drift_[1] = 0.0; }
        start_ = d.start; storm_fixed_ = d.storm; wind_fixed_ = d.wind; swell_fixed_ = d.swell;
        heading_fixed_ = d.heading; heading_set_ = d.heading >= 0.0f;
    }
    bool automatic() const { return storm_fixed_ < 0.0f && wind_fixed_ < 0.0f; }

    // The weather at time t, drift included. Advancing the drift integral is
    // the one stateful part: it is cached, so asking for increasing t costs
    // the steps since the last call, and asking for an earlier t starts over.
    WeatherState at(double t);
    // The storm dial and wind heading alone, at time t (no drift, no lag).
    float storm_at(double t) const;
    float heading_at(double t) const;
    float speed_for(float storm) const;
    float rain_for(float storm) const;
    // Wetness and puddles after `soak` rain-seconds (the decayed integral of
    // the rain), so an override can ask for a steady rain's.
    void wet_for(double soak, float& wet, float& puddle) const;
    // The soak a rain held steady at `rain` for ever settles to.
    double steady_soak(float rain) const;
    // The crowns' wetness after `soak` rain-seconds of their own, shorter memory.
    float drip_for(double leaf_soak) const { return float(1.0 - std::exp(-leaf_soak / 60.0)); }
    double steady_leaf_soak(float rain) const { return double(rain) * settings_.leaf_dry_s; }

    // The sea this weather raises: every train's deep-water amplitude.
    WwSea sea(const WeatherState& w) const;
    // A rough 0..1 for the shader's highlight and whitecaps: the local wind
    // speed over 20 m/s. Whitecaps start near Beaufort 4 (~5.5 m/s).
    static float roughness(const WeatherState& w) {
        const float r = w.wind_speed / 20.0f;
        return r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
    }

private:
    float noise(uint32_t stream, double x) const;
    // The raw two-octave noise's own distribution, so the climate's shares
    // are shares of time: kCdf + 1 quantiles, built once.
    static constexpr int kCdf = 256;
    float quantile_[kCdf + 1];
    float uniform_of(float n) const;
    float climate_curve(float u) const;
    void wind_vector(double t, float& x, float& z) const;

    WeatherSettings settings_;
    uint32_t seed_ = 0;
    float storm_fixed_ = -1.0f, wind_fixed_ = -1.0f, heading_fixed_ = -1.0f, swell_fixed_ = -1.0f;
    bool heading_set_ = false;
    double start_ = 0.0;                  // added to every time asked about (draw_start)
    std::vector<Climate> biome_climate_;  // by biome index, the world's where a row has none
    double drift_t_ = 0.0;
    double drift_[2] = {0.0, 0.0};
};

}  // namespace engine
