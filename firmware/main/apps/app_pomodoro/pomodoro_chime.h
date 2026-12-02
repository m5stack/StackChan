/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <cstddef>
#include <cstdint>

namespace stackchan::pomodoro {

/**
 * @brief Short tones played when a timed phase runs out.
 *
 * FocusDone rises at the end of work. BreakDone climbs a little longer and
 * lands higher when a break ends. SetDone is the three-note chord at the end
 * of the long break.
 */
enum class PhaseChime {
    FocusDone = 0,
    BreakDone,
    SetDone,
};

constexpr int kChimeSampleRate = 48000;

size_t render_phase_chime(PhaseChime chime, int16_t* dest, size_t capacity, int sample_rate = kChimeSampleRate);

struct PhaseChimeOgg {
    const uint8_t* data = nullptr;
    size_t size         = 0;
};

PhaseChimeOgg phase_chime_ogg(PhaseChime chime);

}  // namespace stackchan::pomodoro
