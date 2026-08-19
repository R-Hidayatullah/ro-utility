// Playback for the archive's .wav entries.
//
// The client stores plain RIFF/WAVE files, almost all 22.05 kHz 16-bit mono PCM,
// which PlaySound can take straight from memory. The buffer has to outlive the
// call, so this keeps its own copy until playback is replaced or stopped.

#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace util {

// Describes a RIFF/WAVE header: "PCM 16-bit mono, 22,050 Hz, 0.53 s". Returns
// an explanatory line instead when the payload is not a WAVE this can read.
std::wstring describe_wav(std::span<const std::uint8_t> data);

// True when `data` starts a RIFF/WAVE file.
bool is_wav(std::span<const std::uint8_t> data);

// Starts asynchronous playback, replacing whatever was already playing.
bool play_wav(std::span<const std::uint8_t> data);

void stop_audio();

} // namespace util
