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
#include <vector>

namespace engine {
namespace saves {

// A name a person typed, made safe as one path component: letters, digits,
// '_' and '-', anything else becomes '_'. Empty is "default".
std::string clean_name(const std::string& name);

// Where saves live: build/saves unless a test points it elsewhere, so a test
// never touches a player's own saves.
void set_root(const std::string& dir);
const std::string& root();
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

// --- The main menu's view of build/saves/ ---------------------------------
// A world folder as the menu lists it: what world.txt says, whether it can
// be PLAYED by this build, and when it was last written. A world made by
// another generator version is never loaded -- its edits are anchored to a
// base terrain this build does not produce (CLAUDE.md's gotcha: "saves store
// edits anchored to the base terrain, and a silent change corrupts them") --
// so it is listed, refused, and can be REGENERATED: a fresh world from the
// same seed, the old folder kept under a versioned name.
struct WorldEntry {
    std::string name;            // the folder's name
    WorldMeta meta;
    bool readable = false;       // world.txt was there and was a world
    bool current = false;        // made by THIS generator version
    std::string why;             // when not playable: what to say
    int64_t modified = 0;        // world.txt's mtime, seconds since 1970
};
struct CharacterEntry {
    std::string name;            // the file's name less .txt
    int64_t modified = 0;
};
// Newest first. Folders and files with a '.' in the name are a save in
// progress or a kept backup (clean_name never makes one), and are skipped.
std::vector<WorldEntry> list_worlds(int generator_now);
std::vector<CharacterEntry> list_characters();

// The world and character the last session played, for "Continue".
struct LastSession { std::string world, character; };
LastSession read_last_session();
void write_last_session(const LastSession& s);

// Whose world was last joined, as it was typed, and with whom.
struct LastJoin { std::string address, character, password; };
LastJoin read_last_join();
void write_last_join(const LastJoin& s);

// Writing a save without ever leaving a half-written one behind: the world is
// written into `<dir>.saving/` and swapped in, the previous folder kept as
// `<dir>.old/` (one generation). The character the same way, a file at a time.
std::string saving_dir(const std::string& dir);
bool commit_dir(const std::string& tmp, const std::string& dir, std::string& error);
bool commit_file(const std::string& tmp, const std::string& path, std::string& error);

// Out of the way, never deleted: into build/saves/trash/<stamp>-<what>.
bool trash_path(const std::string& path, std::string& error);
// Renames a file or a folder; refuses if `to` is there already.
bool rename_path(const std::string& from, const std::string& to, std::string& error);
bool path_exists(const std::string& path);
// WHERE PROGRAMS WRITE DOWN what went wrong, "build" unless told otherwise, and a line in
// one of those files. Past a megabyte it is begun again, the last one kept as <name>.old:
// what is written may be a stranger's doing.
void set_log_dir(const std::string& dir);
std::string log_path(const std::string& name);
void log_line(const std::string& name, const std::string& line);
// "2026-12-13 14:05", local time.
std::string format_time(int64_t t);

}  // namespace saves
}  // namespace engine

#endif
