#include "engine/world/sun.h"

#include "worldgen/assign/json_lite.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <fstream>
#include <sstream>

namespace engine {
namespace sun {

namespace {
float g_stretch = 4.0f;
const float kDeg = 3.14159265f / 180.0f;
}  // namespace

void set_golden_stretch(float k) { g_stretch = k < 1.0f ? 1.0f : (k > 8.0f ? 8.0f : k); }
float golden_stretch() { return g_stretch; }

void load(const char* archetypes) {
    try {
        const jsonlite::Value root = jsonlite::parse_file(archetypes);
        if (root.has("sky") && root.at("sky").has("golden_stretch")) set_golden_stretch(float(root.at("sky").number("golden_stretch")));
    } catch (const std::exception&) {}
}

float solar_hour(float clock_hours) {
    float h = std::fmod(clock_hours, 24.0f);
    if (h < 0.0f) h += 24.0f;
    if (h > 12.0f) return 24.0f - solar_hour(24.0f - h);   // the evening is the morning's mirror
    // Either side of sunrise, out to midnight and to noon: the rate climbs from
    // 1 / stretch at the horizon to a constant over the first kRamp of the way,
    // the constant being whatever makes the ends meet. So nothing jumps, and
    // the fastest the sun ever goes is under 1.5 times its true rate.
    static const float rise = 12.0f - std::acos(-std::tan(kLatitude) * std::tan(kDeclination)) / (15.0f * kDeg);
    const float kRamp = 0.6f;
    const float side = h < rise ? -1.0f : 1.0f;
    const float span = h < rise ? rise : 12.0f - rise;
    const float y = (h - rise) * side / span;
    const float slow = 1.0f / g_stretch;
    const float extra = (1.0f - slow) / (1.0f - 0.5f * kRamp);
    const float t = y / kRamp;
    const float g = y < kRamp ? kRamp * t * t * t * (1.0f - 0.5f * t) : y - 0.5f * kRamp;
    return rise + side * span * (slow * y + extra * g);
}

void dirs(float hours, float sun[3], float moon[3]) {
    // A sun at latitude 40 N on a day of declination +15. World +x is EAST and
    // +z SOUTH -- the handedness the VIEW has (Camera::basis puts +x on the
    // screen's right facing -z), so the sun rises on the player's right as
    // they face north, and on the map's east side (ADR-016).
    //
    // IT WAS THE MIRROR IMAGE until 2026-12-10: "+x is west", chosen so that
    // 14:00's sun matched the fixed pre-L2 sun (0.466, 0.807, 0.362). In
    // play the sun rose on the LEFT of a player facing north, and nothing
    // noticed until the map had to pick a handedness. 14:00's sun is now
    // (-0.466, 0.807, 0.362), so every measured view in CLAUDE.md that names
    // an hour was lit from the other side of south.
    const float lat = kLatitude, dec = kDeclination;
    const float h = (solar_hour(hours) - 12.0f) * 15.0f * kDeg;
    const float east = -std::cos(dec) * std::sin(h);
    const float north = std::sin(dec) * std::cos(lat) - std::cos(dec) * std::sin(lat) * std::cos(h);
    const float up = std::sin(lat) * std::sin(dec) + std::cos(lat) * std::cos(dec) * std::cos(h);
    const float l = std::sqrt(east * east + north * north + up * up);
    sun[0] = east / l; sun[1] = up / l; sun[2] = -north / l;
    // A full moon, opposite the sun: the simplest moon that lights the night.
    for (int k = 0; k < 3; ++k) moon[k] = -sun[k];
}

bool down(float clock_hours) {
    float sun[3], moon[3];
    dirs(clock_hours, sun, moon);
    return sun[1] <= 0.0f;
}

float daylight(float clock_hours, float cloud) {
    float s[3], m[3];
    dirs(clock_hours, s, m);
    const float deg = std::asin((std::max)(-1.0f, (std::min)(1.0f, s[1]))) / kDeg;
    // Log lux by the sun's height, from clear skies: the usual tables of twilight, and the
    // clear sky's own above it.
    static const float at[][2] = {{-18.0f, -3.0f}, {-12.0f, -2.1f}, {-6.0f, 0.53f}, {-3.0f, 1.7f}, {0.0f, 2.6f},
                                  {5.0f, 3.7f}, {10.0f, 4.1f}, {20.0f, 4.5f}, {40.0f, 4.88f}, {65.0f, 5.05f}};
    const int n = int(sizeof at / sizeof at[0]);
    float lg = at[0][1];
    for (int i = 0; i + 1 < n; ++i) {
        if (deg < at[i][0]) break;
        const float u = (std::min)(1.0f, (deg - at[i][0]) / (at[i + 1][0] - at[i][0]));
        lg = at[i][1] + (at[i + 1][1] - at[i][1]) * u;
    }
    const float moon = 0.25f * (std::max)(0.0f, m[1]);
    const float c = (std::max)(0.0f, (std::min)(1.0f, cloud));
    // A closed sky lets a fifth down.
    return (std::pow(10.0f, lg) + moon) * (1.0f - 0.8f * c * c);
}

}  // namespace sun
}  // namespace engine
