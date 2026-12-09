#pragma once
#include <cstdint>

namespace mylo::board {
// Owns I2S1 only. GPIO18 remains enabled because it also powers the microphone.
bool audio_begin();
bool audio_play_success(std::uint8_t volume, bool muted);
// A moderate 240 ms diagnostic tone; independent of saved mute/volume settings.
bool audio_play_diagnostic();
bool audio_ready();
bool audio_busy();
int audio_last_error();
} // namespace mylo::board
