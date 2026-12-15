/* miniaudio's implementation, compiled once and as C (docs/adr-020-audio.md).
 *
 * miniaudio decodes WAV, FLAC and MP3 itself and Ogg Vorbis only through
 * stb_vorbis, which it picks up when stb_vorbis's header has been seen first.
 * Kenney's packs are Ogg, so: stb_vorbis's header, miniaudio's
 * implementation, then stb_vorbis's implementation -- the order miniaudio's
 * own documentation gives. Both are public domain. */
#define STB_VORBIS_HEADER_ONLY
#include "extras/stb_vorbis.c"

#define MA_NO_ENCODING
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#undef STB_VORBIS_HEADER_ONLY
#include "extras/stb_vorbis.c"
