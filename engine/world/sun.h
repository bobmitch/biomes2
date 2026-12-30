// ---------------------------------------------------------------------------
// WHERE THE SUN AND THE MOON ARE at an hour of the clock, and roughly how light it is
// out of doors by them: no tables and no graphics, so a server can ask. The sky that is
// drawn (render/sky.h) takes its directions from here, so night falls at one moment for
// whoever draws it and for whoever only says that beds can be slept in.
// ---------------------------------------------------------------------------
#ifndef ENGINE_WORLD_SUN_H
#define ENGINE_WORLD_SUN_H

namespace engine {
namespace sun {

const float kLatitude = 0.698131701f, kDeclination = 0.261799388f;   // 40 N, a day of declination +15

// How much longer than it should the sun takes to cross the horizon: 1 the true rate.
void  set_golden_stretch(float k);
float golden_stretch();
// archetypes.json's `sky`, as the game reads it. Without one the default stands.
void  load(const char* archetypes);

// The hour the sun stands as at, at an hour of the clock.
float solar_hour(float clock_hours);
// Unit vectors: +x east, +y up, +z south. The moon is full, opposite the sun.
void  dirs(float clock_hours, float sun[3], float moon[3]);
bool  down(float clock_hours);

// Lux on a body out in the open, under so much cloud (0 none, 1 closed): full sun about
// 100 klx, sunset 400, the moon a quarter of one. The picture's own numbers come of the
// atmosphere; these are for what a creature makes of somebody, which goes by their logarithm.
float daylight(float clock_hours, float cloud);

}  // namespace sun
}  // namespace engine

#endif
