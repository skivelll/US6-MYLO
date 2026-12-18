#pragma once
#include <cstdint>

namespace mylo::board {
// Owns I2S1 only. Shared GPIO18 is active LOW on V1.2 and stays LOW while ready.
bool audio_begin();
bool audio_play_success(std::uint8_t volume, bool muted);
bool audio_play_shutter(std::uint8_t volume, bool muted);
bool audio_play_theme(std::uint8_t id, std::uint8_t volume, bool muted);
bool audio_set_theme(std::uint8_t id);
// A moderate 240 ms diagnostic tone; independent of saved mute/volume settings.
bool audio_play_diagnostic();
bool audio_ready();
bool audio_busy();
int audio_last_error();
// Immediate refusal while work is active/queued or lifecycle is contended.
// On success: worker/queue gone, I2S1 uninstalled, shared amp/mic GPIO18 HIGH.
// audio_begin() restores audio if a later sleep-preparation step is aborted.
bool audio_prepare_sleep();
} // namespace mylo::board
