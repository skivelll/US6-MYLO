#pragma once
#include <cstdint>

namespace mylo::board {
// Owns I2S1 only. Shared GPIO18 is active LOW on V1.2 and stays LOW while ready.
bool audio_begin();
bool audio_play_success(std::uint8_t volume, bool muted);
// A moderate 240 ms diagnostic tone; independent of saved mute/volume settings.
bool audio_play_diagnostic();
bool audio_ready();
bool audio_busy();
int audio_last_error();
} // namespace mylo::board
