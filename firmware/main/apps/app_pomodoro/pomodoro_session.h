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
 * @brief Classic 25/5 focus cycle. A long break follows each completed set.
 */
struct PomodoroConfig {
    uint32_t work_ms         = 25u * 60u * 1000u;
    uint32_t short_break_ms  = 5u * 60u * 1000u;
    uint32_t long_break_ms   = 15u * 60u * 1000u;
    uint8_t rounds_per_set   = 4;
};

enum class PomodoroPhase {
    Idle = 0,
    Work,
    ShortBreak,
    LongBreak,
};

enum class PomodoroRunState {
    Idle = 0,
    Running,
    Paused,
};

struct PomodoroSnapshot {
    PomodoroPhase phase       = PomodoroPhase::Idle;
    PomodoroRunState run      = PomodoroRunState::Idle;
    uint32_t remaining_ms     = 0;
    uint32_t duration_ms      = 0;
    uint8_t completed_rounds  = 0;
    uint8_t rounds_per_set    = 4;
    bool set_complete         = false;
    bool phase_ended          = false;
};

/**
 * @brief Wall-clock Pomodoro. Call tick() with the current millisecond time.
 *
 * The session does not touch hardware. A caller that is not on screen can keep
 * ticking it, then render the snapshot when the app is opened again.
 */
class PomodoroSession {
public:
    explicit PomodoroSession(PomodoroConfig config = {});

    const PomodoroConfig& config() const
    {
        return _config;
    }

    void start(uint32_t now);
    void pause(uint32_t now);
    void resume(uint32_t now);
    void toggle(uint32_t now);
    void skip(uint32_t now);
    void reset(uint32_t now);
    PomodoroSnapshot tick(uint32_t now);

private:
    PomodoroConfig _config;
    PomodoroPhase _phase       = PomodoroPhase::Idle;
    PomodoroRunState _run      = PomodoroRunState::Idle;
    uint32_t _deadline_ms      = 0;
    uint32_t _duration_ms      = 0;
    uint32_t _remaining_ms     = 0;
    uint8_t _completed_rounds  = 0;
    bool _set_complete         = false;
    bool _phase_ended          = false;

    uint32_t duration_for(PomodoroPhase phase) const;
    void begin(PomodoroPhase phase, uint32_t start_ms);
    void advance();
    uint32_t remaining_until(uint32_t now) const;
    PomodoroSnapshot snapshot(uint32_t now) const;
};

void format_pomodoro_clock(uint32_t remaining_ms, char* out, size_t out_len);

}  // namespace stackchan::pomodoro
