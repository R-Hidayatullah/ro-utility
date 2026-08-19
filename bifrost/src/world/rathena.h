// Reader for rAthena's placement scripts.
//
// The client archive knows what every NPC looks like but never where any of
// them stands -- that lives in the server's scripts. For a world viewer they
// can simply be read off disk; nothing here talks to a server.
//
// Placement lines are tab separated, under npc\**\*.txt:
//
//   prontera,101,288,3<TAB>script<TAB>Shuger#pront<TAB>98,{
//   airplane,243,29,0<TAB>duplicate(#AirshipWarp-1)<TAB>#AirshipWarp-2<TAB>45,1,1
//   prt_fild00,0,0<TAB>monster<TAB>Roda Frog<TAB>1012,169,5000
//
// Two traps, both of which silently match nothing rather than failing: monster
// lines carry only three coordinates, and `duplicate` is followed by "(" rather
// than a tab.
//
// Coordinates are GAT cells. GAT is exactly twice GND on both axes and GND's
// zoom is 10, so one cell is 5 world units -- verified across prontera, geffen,
// yuno and payon.

#pragma once

#include <string>
#include <vector>

namespace rathena {

// One world unit per GAT cell edge.
inline constexpr float kUnitsPerCell = 5.0f;

enum class Kind { Npc, Warp, Monster };

struct Placement {
    Kind kind = Kind::Npc;
    std::string map;
    int x = 0, y = 0;          // GAT cells
    int facing = 0;            // 0..7, unused for monsters
    std::string name;          // display name, before any '#' tag
    int sprite_id = -1;        // job id; -1 means deliberately invisible
    std::string sprite_name;   // when the script named it instead of numbering it
    int amount = 1;            // monster spawns only
};

// Walks `npc_dir` recursively and collects every placement for `map`. Pass an
// empty `map` to take the lot. Returns false only when the directory cannot be
// read; a script it cannot make sense of is skipped, not fatal.
bool load_placements(const std::wstring& npc_dir, const std::string& map,
                     std::vector<Placement>& out, std::wstring& error);

// Sprite base name for a job id, e.g. 117 -> "4_F_KAFRA1". Empty when the id is
// not in the table. Names are returned as stored; callers lowercase them to
// build an archive path.
std::string job_sprite_name(int sprite_id);

// True for the ids and names the scripts use to place something on purpose
// invisible -- warp portals, hidden triggers and the like.
bool is_invisible(int sprite_id, const std::string& sprite_name);

} // namespace rathena
