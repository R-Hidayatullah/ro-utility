// The legacy GRF content cipher.
//
// Gravity's client carries a complete DES implementation (IP/FP/PC-1/PC-2/E/P
// and all eight S-boxes) but drives it with an all-zero key for a single round,
// so the tables below are the stock DES ones and the "key schedule" collapses to
// zero. CGPak::ReadFileData does derive an 8-byte key from the entry's basename
// ('n' + first six chars + 'k') and hands it to GPakDes::SetKey, but
// GPakDes::BuildKeySchedule masks the PC-1 halves to zero, so every subkey --
// including subkey[15], the only one a single decrypt round uses -- is zero.
//
// Verified against event.grf: 30 of its 31 entries inflate to exactly their
// recorded size. The odd one out, data\Thumbs.db, is flagged 0x04 but its
// payload is actually mixed-mode; the retail client mis-reads it the same way.
//
// Two content flags select the mode:
//   0x04  first 20 blocks are DES-decrypted, remainder is plaintext
//   0x02  first 20 blocks plus every `cycle`-th block are DES-decrypted, and
//         every 8th of the remaining blocks goes through a byte shuffle

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace grf {

inline constexpr std::uint8_t kFlagCompressed = 0x01;
inline constexpr std::uint8_t kFlagDesMixed   = 0x02;
inline constexpr std::uint8_t kFlagDesHeader  = 0x04;
inline constexpr std::uint8_t kFlagGPakEx     = 0x80;

// Decrypt one 8-byte block in place.
void des_decrypt_block(std::uint8_t* block) noexcept;

// Undo the byte shuffle applied to non-DES blocks in mixed mode.
void shuffle_decode_block(std::uint8_t* block) noexcept;

// Number of blocks between DES-decrypted blocks in mixed mode, derived from the
// decimal digit count of the entry's compressed size.
int mixed_cycle_for(std::uint32_t compressed_size) noexcept;

// Apply whichever mode `flags` selects to `buffer`, in place. Entries with no
// cipher flag are left untouched.
void decode_entry(std::span<std::uint8_t> buffer,
                  std::uint8_t flags,
                  std::uint32_t compressed_size) noexcept;

} // namespace grf
