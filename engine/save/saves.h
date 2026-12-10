// ---------------------------------------------------------------------------
// Where a save lives (ADR-015 decision 10, Valheim's convention): a
// CHARACTER file that belongs to a person and goes with them into any
// world, and a WORLD folder that belongs to a seed and holds everything
// that happened in it.
//
//   build/saves/characters/<name>.txt     the character (Survival::save)
//   build/saves/worlds/<name>/world.txt   the world's identity and clock
//                            /edits.bin   the edit overlay
//                            /trees.bin   felled trees, stumps and logs
//                            /structures.bin  what has been built
//                            /drops.bin   items lying on the ground
//                            /forage.bin  plants picked
//                            /mobs.bin    the creatures, live and frozen
//                            /world_state.txt  decision 8's record
//
// WHICH SIDE A THING IS ON is one question: does it belong to the person or
// to the place? The held set is the person's -- recipe discovery is derived
// from every item ever held, so a character who has held bronze knows the
// bronze recipes in any world -- and so is the journal, and so are the
// per-world records a person keeps ABOUT a world (map marks, later the bed),
// keyed by its field id. The game CLOCK is the place's: two characters in
// one world share one day. Everything that changes the ground or stands on
// it is the place's.
//
// This header only knows paths and world.txt; it touches no engine system.
// The orchestration -- which system writes which file -- is in main.cpp's
// save_world / load_world / save_character / load_character, and both F6/F9
// and the snapshot path (F8, --snapshot, --write-snapshot) go through it.
// ---------------------------------------------------------------------------
#ifndef ENGINE_SAVE_SAVES_H
#define ENGINE_SAVE_SAVES_H

#include <cstdint>
#include <string>

namespace engine {
namespace saves {

// A name a person typed, made safe as one path component: letters, digits,
// '_' and '-', anything else becomes '_'. Empty is "default".
std::string clean_name(const std::string& name);

std::string characters_dir();                        // build/saves/characters
std::string worlds_dir();                            // build/saves/worlds
std::string character_path(const std::string& name);
std::string world_dir(const std::string& name);

// mkdir -p. True if the directory exists afterwards.
bool make_dirs(const std::string& path);
bool file_exists(const std::string& path);

// world.txt: what makes a folder this world and not another, and the clock.
struct WorldMeta {
    std::string name;
    uint64_t seed = 0;
    int generator = 0;          // worldgen kGeneratorVersion it was made under
    uint32_t field_id = 0;      // the identity every other world file is checked against
    double clock = 0.0;         // game seconds since day 1, 00:00
    bool has_clock = false;
};
bool write_world_meta(const std::string& dir, const WorldMeta& m, std::string& error);
// False if there is no world.txt or it is not one.
bool read_world_meta(const std::string& dir, WorldMeta& m, std::string& error);

}  // namespace saves
}  // namespace engine

#endif
