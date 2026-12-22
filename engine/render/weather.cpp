#include "engine/render/weather.h"

#include "worldgen/assign/json_lite.h"
#include "worldgen/world.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace engine {

namespace {
const double kTwoPi = 6.283185307179586;
const float kG = 9.81f;

}  // namespace

// The raw storm noise is (a + 0.35 b) / 1.35 of two eased value noises, and
// sampled at a uniformly random time each is an eased blend of two uniform
// hashes at a uniform fraction. Its distribution does not depend on the seed,
// so it is sampled once here, from the hash, and kept as quantiles.
Weather::Weather() {
    const int n = 65536;
    std::vector<float> v(n);
    auto u01 = [](uint64_t k) { return float(worldgen::hash64(k) >> 40) / 16777216.0f; };
    for (int i = 0; i < n; ++i) {
        const uint64_t k = 0xC11A7Eull * 1000003ull + uint64_t(i) * 8ull;
        auto eased = [&](uint64_t j) {
            const float a = u01(k + j), b = u01(k + j + 1), f = u01(k + j + 2);
            return a + (b - a) * (f * f * (3.0f - 2.0f * f));
        };
        v[i] = (eased(0) + 0.35f * eased(3)) / 1.35f;
    }
    std::sort(v.begin(), v.end());
    for (int q = 0; q <= kCdf; ++q) quantile_[q] = v[size_t(double(q) / kCdf * (n - 1))];
}

float Weather::uniform_of(float x) const {
    if (x <= quantile_[0]) return 0.0f;
    if (x >= quantile_[kCdf]) return 1.0f;
    const float* hi = std::upper_bound(quantile_, quantile_ + kCdf + 1, x);
    const int j = int(hi - quantile_);  // quantile_[j - 1] <= x < quantile_[j]
    const float a = quantile_[j - 1], b = quantile_[j];
    const float f = b > a ? (x - a) / (b - a) : 0.0f;
    return (float(j - 1) + f) / float(kCdf);
}

// A uniform u to the dial, through the climate's knots: (0, 0), (clear,
// kClearStorm), (1 - rain, rain_storm[0]), (1 - thunder, thunder_storm),
// (1, 1). The loader has checked they rise.
float Weather::climate_curve(float u) const {
    const WeatherSettings& s = settings_;
    const float ux[5] = {0.0f, s.clear, 1.0f - s.rain, 1.0f - s.thunder, 1.0f};
    const float sy[5] = {0.0f, kClearStorm, s.rain_storm[0], s.thunder_storm, 1.0f};
    for (int k = 1; k < 5; ++k) {
        if (u <= ux[k] || k == 4) {
            const float w = ux[k] - ux[k - 1];
            const float f = w > 0.0f ? (u - ux[k - 1]) / w : 1.0f;
            return sy[k - 1] + (sy[k] - sy[k - 1]) * (f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f));
        }
    }
    return 1.0f;
}

bool Weather::load(const char* archetypes_path, std::string& error) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(archetypes_path);
        if (!root.has("weather")) return true;
        const jsonlite::Value& w = root.at("weather");
        WeatherSettings& s = settings_;
        if (w.has("period_s")) s.period_s = float(w.number("period_s"));
        if (w.has("wind_min")) s.wind_min = float(w.number("wind_min"));
        if (w.has("wind_max")) s.wind_max = float(w.number("wind_max"));
        for (int k = 0; k < 2; ++k) {
            if (w.has("veer_every_s")) s.veer_every_s[k] = float(w.array("veer_every_s").at(k).num);
            if (w.has("veer_by_deg")) s.veer_by_deg[k] = float(w.array("veer_by_deg").at(k).num);
        }
        if (w.has("veer_turn_s")) s.veer_turn_s = float(w.number("veer_turn_s"));
        if (w.has("swell_veer_period_s")) s.swell_veer_period_s = float(w.number("swell_veer_period_s"));
        if (w.has("sea_lag_s")) s.sea_lag_s = float(w.number("sea_lag_s"));
        if (w.has("fetch_km")) s.fetch_m = float(w.number("fetch_km")) * 1000.0f;
        if (w.has("peak_shift")) s.peak_shift = float(w.number("peak_shift"));
        if (w.has("swell_max")) s.swell_max = float(w.number("swell_max"));
        if (w.has("swell_min")) s.swell_min = float(w.number("swell_min"));
        if (w.has("swell_wavelength")) s.swell_wavelength = float(w.number("swell_wavelength"));
        if (w.has("swell_lag_s")) s.swell_lag_s = float(w.number("swell_lag_s"));
        if (w.has("mist_drift")) s.mist_drift = float(w.number("mist_drift"));
        if (w.has("rain_storm")) {
            s.rain_storm[0] = float(w.array("rain_storm").at(0).num);
            s.rain_storm[1] = float(w.array("rain_storm").at(1).num);
        }
        if (w.has("dry_s")) s.dry_s = float(w.number("dry_s"));
        if (w.has("leaf_dry_s")) s.leaf_dry_s = float(w.number("leaf_dry_s"));
        if (w.has("soak_s")) s.soak_s = float(w.number("soak_s"));
        if (w.has("puddle_s")) {
            s.puddle_s[0] = float(w.array("puddle_s").at(0).num);
            s.puddle_s[1] = float(w.array("puddle_s").at(1).num);
        }
        if (w.has("lightning") && w.at("lightning").has("storm"))
            s.thunder_storm = float(w.at("lightning").array("storm").at(0).num);
        if (w.has("climate")) {
            const jsonlite::Value& c = w.at("climate");
            if (c.has("clear")) s.clear = float(c.number("clear"));
            if (c.has("rain")) s.rain = float(c.number("rain"));
            if (c.has("thunder")) s.thunder = float(c.number("thunder"));
        }
        if (!(s.veer_turn_s > 0.0f && s.veer_turn_s <= s.veer_every_s[0] && s.veer_every_s[0] <= s.veer_every_s[1]))
            throw std::runtime_error("needs 0 < veer_turn_s <= veer_every_s[0] <= veer_every_s[1]");
        // The knots must rise in both share and dial, or the curve folds.
        if (!(s.clear >= 0.0f && s.thunder >= 0.0f && s.rain >= s.thunder && s.clear + s.rain <= 1.0f))
            throw std::runtime_error("climate needs 0 <= thunder <= rain and clear + rain <= 1");
        if (!(kClearStorm < s.rain_storm[0] && s.rain_storm[0] < s.thunder_storm && s.thunder_storm < 1.0f))
            throw std::runtime_error("needs 0.3 < rain_storm[0] < lightning.storm[0] < 1");
        // The biomes' own odds, off their rows as `ambient` and `fog` are.
        biome_climate_.clear();
        for (const jsonlite::Value& b : root.array("biomes")) {
            Climate c{s.clear, s.rain, s.thunder};
            if (b.has("climate")) {
                const jsonlite::Value& v = b.at("climate");
                c = {float(v.number("clear")), float(v.number("rain")), float(v.number("thunder"))};
                if (!(c.clear >= 0.0f && c.thunder >= 0.0f && c.rain >= c.thunder && c.clear + c.rain <= 1.0f))
                    throw std::runtime_error("a biome's climate needs 0 <= thunder <= rain and clear + rain <= 1");
            }
            biome_climate_.push_back(c);
        }
    } catch (const std::exception& e) {
        error = std::string("archetypes.json weather: ") + e.what();
        return false;
    }
    return true;
}

// 1D value noise in [0, 1]: a hashed value at every integer, eased between
// them (C1). `stream` keeps the storm, the heading and the swell independent.
float Weather::noise(uint32_t stream, double x) const {
    const double fl = std::floor(x);
    const float f = float(x - fl);
    const int64_t i = int64_t(fl);
    const uint64_t base = (uint64_t(seed_) << 32) ^ (uint64_t(stream) * 0x9E3779B97F4A7C15ull);
    const float a = float(worldgen::hash64(base ^ uint64_t(i)) >> 40) / 16777216.0f;
    const float b = float(worldgen::hash64(base ^ uint64_t(i + 1)) >> 40) / 16777216.0f;
    const float e = f * f * (3.0f - 2.0f * f);
    return a + (b - a) * e;
}

Weather::Sky Weather::sky_of(float storm) const {
    if (storm > settings_.thunder_storm) return kThunder;
    if (storm > settings_.rain_storm[0]) return kRain;
    return storm < kClearStorm ? kClear : kCloudy;
}

const char* Weather::sky_name(Sky s) {
    return s == kClear ? "clear" : s == kCloudy ? "cloudy" : s == kRain ? "rain" : "thunder";
}

Climate Weather::climate_of(const int* biome, const float* weight, int n) const {
    Climate c;
    float left = 1.0f;
    auto add = [&](const Climate& b, float w) {
        c.clear += b.clear * w;
        c.rain += b.rain * w;
        c.thunder += b.thunder * w;
        left -= w;
    };
    for (int i = 0; i < n; ++i)
        if (biome[i] >= 0 && biome[i] < int(biome_climate_.size())) add(biome_climate_[biome[i]], weight[i]);
    if (left > 0.0f) add({settings_.clear, settings_.rain, settings_.thunder}, left);
    return c;
}

// The sky first, from the odds; then random moments of a day of this seed's
// weather until one has that sky. So how the sky then develops is the
// ordinary weather, and only which moment is chosen is the biome's.
Weather::Sky Weather::draw_start(const Climate& c, double now, uint64_t random) {
    auto u01 = [&](uint64_t i) { return double(worldgen::hash64(random + i) >> 11) / 9007199254740992.0; };
    const double u = u01(0);
    const Sky want = u < c.thunder ? kThunder : u < c.rain ? kRain : u < double(c.rain) + c.clear ? kClear : kCloudy;
    // The rarest sky is one moment in 25; 4000 tries do not miss it. A fixed
    // dial (--sea-state) has one sky, and any moment does.
    for (uint64_t i = 1; i <= 4000; ++i) {
        start_ = u01(i) * 86400.0 - now;
        if (sky_of(storm_at(now)) == want) break;
    }
    return sky_of(storm_at(now));
}

float Weather::storm_at(double t) const {
    if (storm_fixed_ >= 0.0f) return storm_fixed_ > 1.0f ? 1.0f : storm_fixed_;
    if (wind_fixed_ >= 0.0f) {
        const float r = (wind_fixed_ - settings_.wind_min) / (settings_.wind_max - settings_.wind_min);
        return std::sqrt(r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r));
    }
    t += start_;
    const double p = settings_.period_s;
    // Two octaves, the second a third of the weight, made uniform by their
    // own distribution and then shaped by the climate, so the shares in the
    // data are shares of time. --sea-report measures them.
    const float n = (noise(1, t / p) + 0.35f * noise(2, t / (p * 0.37))) / 1.35f;
    return climate_curve(uniform_of(n));
}

float Weather::rain_for(float storm) const {
    const float a = settings_.rain_storm[0], b = settings_.rain_storm[1];
    float x = (storm - a) / (b - a);
    x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
    return x * x * (3.0f - 2.0f * x);
}

double Weather::steady_soak(float rain) const {
    // The window below integrates three time constants: 1 - e^-3 of the
    // infinite integral.
    return double(rain) * settings_.dry_s * (1.0 - std::exp(-3.0));
}

void Weather::wet_for(double soak, float& wet, float& puddle) const {
    wet = float(1.0 - std::exp(-soak / settings_.soak_s));
    const float p = float((soak - settings_.puddle_s[0]) / settings_.puddle_s[1]);
    puddle = p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p);
}

float Weather::speed_for(float storm) const {
    if (wind_fixed_ >= 0.0f && storm_fixed_ < 0.0f) return wind_fixed_;
    return settings_.wind_min + (settings_.wind_max - settings_.wind_min) * storm * storm;
}

float Weather::heading_at(double t) const {
    if (heading_set_) return heading_fixed_;
    t += start_;
    const float base = float(worldgen::hash64(uint64_t(seed_) ^ 0x57494E44ull) >> 40) / 16777216.0f * float(kTwoPi);
    // Shift k starts at k P + jitter, the jitter within a quarter of the
    // range either way: two in a row are then P +- half the range apart,
    // which is exactly [least, most], with nothing stored between calls.
    const double lo = settings_.veer_every_s[0], hi = settings_.veer_every_s[1];
    const double period = 0.5 * (lo + hi), jitter = 0.25 * (hi - lo);
    const uint64_t key = (uint64_t(seed_) << 32) ^ (3ull * 0x9E3779B97F4A7C15ull);
    double turned = 0.0;  // degrees; every shift so far, a few dozen an hour
    for (int64_t k = 1; double(k) * period - jitter < t; ++k) {
        const uint64_t h = worldgen::hash64(key ^ uint64_t(k));
        const double start = double(k) * period + jitter * (2.0 * double(h & 0xFFFFF) / 1048576.0 - 1.0);
        if (t <= start) break;
        const double by = settings_.veer_by_deg[0] + (settings_.veer_by_deg[1] - settings_.veer_by_deg[0]) *
                                                         (double((h >> 20) & 0xFFFFF) / 1048576.0);
        double f = (t - start) / settings_.veer_turn_s;
        f = f > 1.0 ? 1.0 : f;
        turned += ((h >> 40) & 1 ? by : -by) * (f * f * (3.0 - 2.0 * f));
    }
    return base + float(turned * (kTwoPi / 360.0));
}

void Weather::wind_vector(double t, float& x, float& z) const {
    const float h = heading_at(t);
    const float u = speed_for(storm_at(t));
    x = std::cos(h) * u;
    z = std::sin(h) * u;
}

WeatherState Weather::at(double t) {
    WeatherState w;
    w.storm = storm_at(t);
    w.wind_speed = speed_for(w.storm);
    const float h = heading_at(t);
    w.wind_dir[0] = std::cos(h);
    w.wind_dir[1] = std::sin(h);
    w.gust = 0.3f + 0.35f * w.storm;

    // The sea answers the wind over the last few sea_lag: an exponential
    // average of the speed and of the heading (an unwrapped angle, so it
    // averages through a turn the way the wind went), sampled back three time constants. A pure
    // function of t, so a still and a long run agree about the waves.
    {
        const int n = 16;
        const double tau = settings_.sea_lag_s;
        double sum = 0.0, wsum = 0.0, hsum = 0.0;
        for (int i = 0; i < n; ++i) {
            const double back = 3.0 * tau * (double(i) + 0.5) / n;
            const double wt = std::exp(-back / tau);
            sum += wt * speed_for(storm_at(t - back));
            hsum += wt * heading_at(t - back);
            wsum += wt;
        }
        w.sea_wind = float(sum / wsum);
        w.sea_dir[0] = float(std::cos(hsum / wsum));
        w.sea_dir[1] = float(std::sin(hsum / wsum));
    }
    // Aloft the heading comes round far more slowly. The clouds lean a
    // kilometre and more along it, so taking a 40 s shift of the surface wind
    // swung their tops over the land at 100 m/s and more.
    {
        const int n = 36;
        const double tau = 240.0;
        double wsum = 0.0, hsum = 0.0;
        for (int i = 0; i < n; ++i) {
            const double back = 3.0 * tau * (double(i) + 0.5) / n;
            const double wt = std::exp(-back / tau);
            hsum += wt * heading_at(t - back);
            wsum += wt;
        }
        w.aloft_dir[0] = float(std::cos(hsum / wsum));
        w.aloft_dir[1] = float(std::sin(hsum / wsum));
    }
    // The swell: a storm's worth averaged over a much longer window, from a
    // heading of its own that wanders slowly.
    {
        float s;
        if (swell_fixed_ >= 0.0f) {
            s = -1.0f;
            w.swell_hs = swell_fixed_;
        } else {
            const int n = 24;
            const double tau = settings_.swell_lag_s;
            double sum = 0.0, wsum = 0.0;
            for (int i = 0; i < n; ++i) {
                const double back = 3.0 * tau * (double(i) + 0.5) / n;
                const double wt = std::exp(-back / tau);
                const float st = storm_at(t - back);
                sum += wt * st * st;
                wsum += wt;
            }
            s = float(sum / wsum);
            w.swell_hs = settings_.swell_min + (settings_.swell_max - settings_.swell_min) * s;
        }
        const float base = float(worldgen::hash64(uint64_t(seed_) ^ 0x5357454Cull) >> 40) / 16777216.0f * float(kTwoPi);
        const float hs = base + 1.2f * (noise(4, (t + start_) / (settings_.swell_veer_period_s)) - 0.5f);
        w.swell_dir[0] = std::cos(hs);
        w.swell_dir[1] = std::sin(hs);
    }

    // Rain now, and the wet it has left (C4): the rain of the last three
    // dry_s, each sample weighted by how long ago it fell. A pure function of
    // t like the sea's lag, so a still and a long run agree; 48 samples, a
    // minute apart at the default 900 s.
    w.rain = rain_for(w.storm);
    {
        const int n = 48;
        const double tau = settings_.dry_s;
        const double step = 3.0 * tau / n;
        const double tau_l = settings_.leaf_dry_s;
        double soak = 0.0, leaf = 0.0;
        for (int i = 0; i < n; ++i) {
            const double back = step * (double(i) + 0.5);
            const double r = double(rain_for(storm_at(t - back)));
            soak += r * std::exp(-back / tau) * step;
            leaf += r * std::exp(-back / tau_l) * step;
        }
        wet_for(soak, w.wet, w.puddle);
        w.drip = drip_for(leaf);
    }

    // Drift: the integral of the wind, advanced from the cached point in
    // steps of at most half a second.
    if (t < drift_t_ - 1e-6) {
        drift_t_ = 0.0;
        drift_[0] = drift_[1] = 0.0;
    }
    if (t > drift_t_) {
        const double span = t - drift_t_;
        const int steps = int(std::ceil(span / 0.5));
        const double dt = span / steps;
        for (int i = 0; i < steps; ++i) {
            float vx, vz;
            wind_vector(drift_t_ + (double(i) + 0.5) * dt, vx, vz);
            drift_[0] += vx * dt;
            drift_[1] += vz * dt;
        }
        drift_t_ = t;
    }
    w.drift[0] = float(drift_[0]);
    w.drift[1] = float(drift_[1]);
    return w;
}

// The wind sea is a Pierson-Moskowitz spectrum, capped by fetch-limited
// (JONSWAP) growth: over an archipelago the wind rarely has the open ocean
// a fully developed sea needs, so a gale raises ~3 m, not 12. Its energy is
// shared over the thirty-two trains by the spectrum at each train's frequency
// and a cos^2 spread about the wind (a little floor, so no heading is dead
// still), then scaled so the whole holds the significant height exactly:
// with a train at every 137.5 degrees the share that points downwind varies
// with the heading, and the height must not.
//
// The swell is a narrow lump round its own wavelength and a cos^4 spread
// round its heading, scaled the same way. Energies add.
WwSea Weather::sea(const WeatherState& w) const {
    WwSea s;
    float e_wind[WW_WAVES], e_swell[WW_WAVES];

    const float U = w.sea_wind > 1.0f ? w.sea_wind : 1.0f;
    const float hs_pm = 0.21f * U * U / kG;
    const float hs_fetch = 1.6e-3f * U * std::sqrt(settings_.fetch_m / kG);
    float hs, wp;
    if (hs_fetch < hs_pm) {
        hs = hs_fetch;
        const float fp = 3.5f * kG / U * std::pow(kG * settings_.fetch_m / (U * U), -0.33f);
        wp = float(kTwoPi) * fp;
    } else {
        hs = hs_pm;
        wp = 0.877f * kG / U;
    }
    // A gale's real peak is ~120 m long and only 1 in 30 steep, which reads
    // on screen as a slow heave, not a storm. Moving the peak shorter keeps
    // the height and makes the sea a young one -- steeper, more broken --
    // which is what a storm is expected to look like up close.
    wp *= settings_.peak_shift;

    const float ks = float(kTwoPi) / settings_.swell_wavelength;
    double sum_w = 0.0, sum_s = 0.0;
    for (int i = 0; i < WW_WAVES; ++i) {
        const ww_float2 d = ww_direction(i);
        const float k = float(kTwoPi) / ww_wavelength(i);
        const float om = std::sqrt(kG * k);
        // S(w) dw with dw proportional to w on a log-spaced set.
        const float r = wp / om;
        const float spec = std::pow(om, -5.0f) * std::exp(-1.25f * r * r * r * r) * om;
        const float cw = d.x * w.sea_dir[0] + d.y * w.sea_dir[1];
        const float dw = (cw > 0.0f ? cw * cw : 0.0f) + 0.03f;
        e_wind[i] = spec * dw;
        sum_w += e_wind[i];

        const float lk = std::log(k / ks) / 0.3f;
        const float cs = d.x * w.swell_dir[0] + d.y * w.swell_dir[1];
        // cos^4, and 0.3 in log k: with cos^8 and 0.2 the swell sat on one
        // or two trains and a calm sea read as corrugated iron.
        const float c2 = cs > 0.0f ? cs * cs : 0.0f;
        const float ds = c2 * c2;
        e_swell[i] = std::exp(-0.5f * lk * lk) * ds;
        sum_s += e_swell[i];
    }
    // m0 = Hs^2 / 16 is the variance; a train of amplitude a carries a^2 / 2.
    const double m0w = double(hs) * hs / 16.0;
    const double m0s = double(w.swell_hs) * w.swell_hs / 16.0;
    for (int i = 0; i < WW_WAVES; ++i) {
        const double e = (sum_w > 0.0 ? e_wind[i] / sum_w * m0w : 0.0) +
                         (sum_s > 0.0 ? e_swell[i] / sum_s * m0s : 0.0);
        s.amp[i] = float(std::sqrt(2.0 * e));
    }
    // Trains carrying under 1% of the biggest height AND under 2% of the
    // steepest slope are dropped (amplitude 0, which water_wave.h skips): in
    // light air most of the thirty-two are ripples no camera resolves, and
    // each costs a sine and a cosine at every pixel of sea.
    {
        float amax = 0.0f, smax = 0.0f;
        for (int i = 0; i < WW_WAVES; ++i) {
            const float k = float(kTwoPi) / ww_wavelength(i);
            if (s.amp[i] > amax) amax = s.amp[i];
            if (k * s.amp[i] > smax) smax = k * s.amp[i];
        }
        for (int i = 0; i < WW_WAVES; ++i) {
            const float k = float(kTwoPi) / ww_wavelength(i);
            if (s.amp[i] < 0.01f * amax && k * s.amp[i] < 0.02f * smax) s.amp[i] = 0.0f;
        }
    }
    // Crests sharpen with the wind: the target for the summed k a Q.
    const float st = 0.35f + 0.45f * w.storm;
    s.steep = st > 0.85f ? 0.85f : st;
    return s;
}

}  // namespace engine
