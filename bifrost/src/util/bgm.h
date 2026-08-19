// Which music track belongs to a map.
//
// The client keeps the mapping in data\mp3nametable.txt inside the archive, one
// record per line:
//
//   prontera.rsw#bgm\08.mp3#
//
// with // starting a comment. The tracks themselves are *not* in the archive --
// only one .mp3 is -- they sit loose in the BGM folder beside the executable,
// which is why the table stores a relative path rather than an archive one.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace util {

// Looks `map` up in the table's bytes and returns its track relative to the
// game directory, e.g. "bgm\08.mp3". `map` may be given with or without the
// .rsw suffix. Returns an empty string when the table does not name it.
std::string bgm_for_map(std::span<const std::uint8_t> table, std::string_view map);

} // namespace util
