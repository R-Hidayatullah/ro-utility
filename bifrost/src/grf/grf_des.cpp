#include "grf/grf_des.h"

#include <array>
#include <cstring>

namespace grf {
namespace {

// Bit 0 is the most significant bit of a byte, matching the client's tables.
constexpr std::array<std::uint8_t, 8> kBitMask{0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01};

constexpr std::array<std::uint8_t, 64> kIP{
    58, 50, 42, 34, 26, 18, 10,  2, 60, 52, 44, 36, 28, 20, 12,  4,
    62, 54, 46, 38, 30, 22, 14,  6, 64, 56, 48, 40, 32, 24, 16,  8,
    57, 49, 41, 33, 25, 17,  9,  1, 59, 51, 43, 35, 27, 19, 11,  3,
    61, 53, 45, 37, 29, 21, 13,  5, 63, 55, 47, 39, 31, 23, 15,  7};

constexpr std::array<std::uint8_t, 64> kFP{
    40,  8, 48, 16, 56, 24, 64, 32, 39,  7, 47, 15, 55, 23, 63, 31,
    38,  6, 46, 14, 54, 22, 62, 30, 37,  5, 45, 13, 53, 21, 61, 29,
    36,  4, 44, 12, 52, 20, 60, 28, 35,  3, 43, 11, 51, 19, 59, 27,
    34,  2, 42, 10, 50, 18, 58, 26, 33,  1, 41,  9, 49, 17, 57, 25};

constexpr std::array<std::uint8_t, 48> kE{
    32,  1,  2,  3,  4,  5,  4,  5,  6,  7,  8,  9,
     8,  9, 10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
    16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25,
    24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32,  1};

constexpr std::array<std::uint8_t, 32> kP{
    16,  7, 20, 21, 29, 12, 28, 17,  1, 15, 23, 26,  5, 18, 31, 10,
     2,  8, 24, 14, 32, 27,  3,  9, 19, 13, 30,  6, 22, 11,  4, 25};

// Eight S-boxes of 64 entries, laid out so the raw 6-bit group indexes them
// directly (row bits already folded into the index).
constexpr std::array<std::uint8_t, 512> kSBox{
    14,  0,  4, 15, 13,  7,  1,  4,  2, 14, 15,  2, 11, 13,  8,  1,
     3, 10, 10,  6,  6, 12, 12, 11,  5,  9,  9,  5,  0,  3,  7,  8,
     4, 15,  1, 12, 14,  8,  8,  2, 13,  4,  6,  9,  2,  1, 11,  7,
    15,  5, 12, 11,  9,  3,  7, 14,  3, 10, 10,  0,  5,  6,  0, 13,
    15,  3,  1, 13,  8,  4, 14,  7,  6, 15, 11,  2,  3,  8,  4, 14,
     9, 12,  7,  0,  2,  1, 13, 10, 12,  6,  0,  9,  5, 11, 10,  5,
     0, 13, 14,  8,  7, 10, 11,  1, 10,  3,  4, 15, 13,  4,  1,  2,
     5, 11,  8,  6, 12,  7,  6, 12,  9,  0,  3,  5,  2, 14, 15,  9,
    10, 13,  0,  7,  9,  0, 14,  9,  6,  3,  3,  4, 15,  6,  5, 10,
     1,  2, 13,  8, 12,  5,  7, 14, 11, 12,  4, 11,  2, 15,  8,  1,
    13,  1,  6, 10,  4, 13,  9,  0,  8,  6, 15,  9,  3,  8,  0,  7,
    11,  4,  1, 15,  2, 14, 12,  3,  5, 11, 10,  5, 14,  2,  7, 12,
     7, 13, 13,  8, 14, 11,  3,  5,  0,  6,  6, 15,  9,  0, 10,  3,
     1,  4,  2,  7,  8,  2,  5, 12, 11,  1, 12, 10,  4, 14, 15,  9,
    10,  3,  6, 15,  9,  0,  0,  6, 12, 10, 11,  1,  7, 13, 13,  8,
    15,  9,  1,  4,  3,  5, 14, 11,  5, 12,  2,  7,  8,  2,  4, 14,
     2, 14, 12, 11,  4,  2,  1, 12,  7,  4, 10,  7, 11, 13,  6,  1,
     8,  5,  5,  0,  3, 15, 15, 10, 13,  3,  0,  9, 14,  8,  9,  6,
     4, 11,  2,  8,  1, 12, 11,  7, 10,  1, 13, 14,  7,  2,  8, 13,
    15,  6,  9, 15, 12,  0,  5,  9,  6, 10,  3,  4,  0,  5, 14,  3,
    12, 10,  1, 15, 10,  4, 15,  2,  9,  7,  2, 12,  6,  9,  8,  5,
     0,  6, 13,  1,  3, 13,  4, 14, 14,  0,  7, 11,  5,  3, 11,  8,
     9,  4, 14,  3, 15,  2,  5, 12,  2,  9,  8,  5, 12, 15,  3, 10,
     7, 11,  0, 14,  4,  1, 10,  7,  1,  6, 13,  0, 11,  8,  6, 13,
     4, 13, 11,  0,  2, 11, 14,  7, 15,  4,  0,  9,  8,  1, 13, 10,
     3, 14, 12,  3,  9,  5,  7, 12,  5,  2, 10, 15,  6,  8,  1,  6,
     1,  6,  4, 11, 11, 13, 13,  8, 12,  1,  3,  4,  7, 10, 14,  7,
    10,  9, 15,  5,  6,  0,  8, 15,  0, 14,  5,  2,  9,  3,  2, 12,
    13,  1,  2, 15,  8, 13,  4,  8,  6, 10, 15,  3, 11,  7,  1,  4,
    10, 12,  9,  5,  3,  6, 14, 11,  5,  0,  0, 14, 12,  9,  7,  2,
     7,  2, 11,  1,  4, 14,  1,  7,  9,  4, 12, 10, 14,  8,  2, 13,
     0, 15,  6, 12, 10,  9, 13,  0, 15,  3,  3,  5,  5,  6,  8, 11};

// Permute 64 bits through `table`.
inline void permute64(const std::uint8_t* in, std::uint8_t* out,
                      const std::array<std::uint8_t, 64>& table) noexcept {
    std::memset(out, 0, 8);
    for (std::size_t i = 0; i < 64; ++i) {
        const unsigned p = table[i] - 1u;
        if (in[p >> 3] & kBitMask[p & 7]) out[i >> 3] |= kBitMask[i & 7];
    }
}

// f(R) with an all-zero round key: expand, S-box, permute.
inline void feistel(const std::uint8_t* right, std::uint8_t* out) noexcept {
    // Expansion: 48 bits as eight groups packed into the top six bits of a byte.
    std::uint8_t expanded[8] = {};
    for (std::size_t i = 0; i < 48; ++i) {
        const unsigned p = kE[i] - 1u;
        if (right[p >> 3] & kBitMask[p & 7]) expanded[i / 6] |= kBitMask[i % 6];
    }
    // The round key is zero, so the XOR step is a no-op and is elided here.
    std::uint8_t substituted[4] = {};
    for (std::size_t i = 0; i < 8; ++i) {
        const std::uint8_t v = kSBox[i * 64 + (expanded[i] >> 2)];
        if (i & 1) substituted[i >> 1] = static_cast<std::uint8_t>(substituted[i >> 1] + v);
        else       substituted[i >> 1] = static_cast<std::uint8_t>(v << 4);
    }
    std::memset(out, 0, 4);
    for (std::size_t i = 0; i < 32; ++i) {
        const unsigned p = kP[i] - 1u;
        if (substituted[p >> 3] & kBitMask[p & 7]) out[i >> 3] |= kBitMask[i & 7];
    }
}

} // namespace

void des_decrypt_block(std::uint8_t* block) noexcept {
    std::uint8_t permuted[8];
    permute64(block, permuted, kIP);

    std::uint8_t left[4], right[4], f[4];
    std::memcpy(left, permuted, 4);
    std::memcpy(right, permuted + 4, 4);

    // Exactly one Feistel round. The preoutput is (L ^ f(R)) || R -- the halves
    // come back in DES's usual swapped order, matching CGPak's single-round call
    // in GPakDes::DecodeHeaderOnly (`v33 ^= f; Permute_FP(&v33)` with the right
    // half left in place).
    feistel(right, f);
    std::uint8_t merged[8];
    for (std::size_t i = 0; i < 4; ++i)
        merged[i] = static_cast<std::uint8_t>(left[i] ^ f[i]);
    std::memcpy(merged + 4, right, 4);

    permute64(merged, block, kFP);
}

void shuffle_decode_block(std::uint8_t* b) noexcept {
    std::uint8_t out[8];
    out[0] = b[3];
    out[1] = b[4];
    out[2] = b[6];
    out[3] = b[0];
    out[4] = b[1];
    out[5] = b[2];
    out[6] = b[5];
    switch (b[7]) {
        case 0x00: out[7] = 0x2B; break;
        case 0x2B: out[7] = 0x00; break;
        case 0x01: out[7] = 0x68; break;
        case 0x68: out[7] = 0x01; break;
        case 0x48: out[7] = 0x77; break;
        case 0x77: out[7] = 0x48; break;
        case 0x60: out[7] = 0xFF; break;
        case 0xFF: out[7] = 0x60; break;
        case 0x6C: out[7] = 0x80; break;
        case 0x80: out[7] = 0x6C; break;
        case 0xB9: out[7] = 0xC0; break;
        case 0xC0: out[7] = 0xB9; break;
        case 0xEB: out[7] = 0xFE; break;
        case 0xFE: out[7] = 0xEB; break;
        default:   out[7] = b[7]; break;
    }
    std::memcpy(b, out, 8);
}

int mixed_cycle_for(std::uint32_t compressed_size) noexcept {
    int digits = 1;
    for (std::uint32_t v = compressed_size; v >= 10; v /= 10) ++digits;
    if (digits < 3)  return 1;
    if (digits < 5)  return digits + 1;
    if (digits < 7)  return digits + 9;
    return digits + 15;
}

void decode_entry(std::span<std::uint8_t> buffer,
                  std::uint8_t flags,
                  std::uint32_t compressed_size) noexcept {
    const std::size_t blocks = buffer.size() / 8;
    if (blocks == 0) return;

    if (flags & kFlagDesHeader) {
        const std::size_t n = blocks < 20 ? blocks : 20;
        for (std::size_t j = 0; j < n; ++j) des_decrypt_block(buffer.data() + j * 8);
        return;
    }

    if (flags & kFlagDesMixed) {
        const int cycle = mixed_cycle_for(compressed_size);
        int shuffle_counter = 0;
        for (std::size_t j = 0; j < blocks; ++j) {
            std::uint8_t* blk = buffer.data() + j * 8;
            if (j < 20 || (j % static_cast<std::size_t>(cycle)) == 0) {
                des_decrypt_block(blk);
            } else {
                if (shuffle_counter == 7) {
                    shuffle_decode_block(blk);
                    shuffle_counter = 0;
                }
                ++shuffle_counter;
            }
        }
    }
}

} // namespace grf
