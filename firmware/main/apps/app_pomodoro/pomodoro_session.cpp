/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "pomodoro_session.h"
#include <cstdio>

namespace stackchan::pomodoro {

namespace {

uint32_t at_least_one(uint32_t value)
{
    return value == 0 ? 1u : value;
}

bool time_reached(uint32_t now, uint32_t deadline)
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

}  // namespace

PomodoroSession::PomodoroSession(PomodoroConfig config) : _config(config)
{
    _config.work_ms        = at_least_one(_config.work_ms);
    _config.short_break_ms = at_least_one(_config.short_break_ms);
    _config.long_break_ms  = at_least_one(_config.long_break_ms);
    if (_config.rounds_per_set == 0) {
        _config.rounds_per_set = 1;
    }
    _duration_ms  = _config.work_ms;
    _remaining_ms = _config.work_ms;
}

uint32_t PomodoroSession::duration_for(PomodoroPhase phase) const
{
    switch (phase) {
        case PomodoroPhase::Work:
            return _config.work_ms;
        case PomodoroPhase::ShortBreak:
            return _config.short_break_ms;
        case PomodoroPhase::LongBreak:
            return _config.long_break_ms;
        case PomodoroPhase::Idle:
            break;
    }
    return _config.work_ms;
}

void PomodoroSession::begin(PomodoroPhase phase, uint32_t start_ms)
{
    _phase         = phase;
    _run           = PomodoroRunState::Running;
    _duration_ms   = duration_for(phase);
    _remaining_ms  = _duration_ms;
    _deadline_ms   = start_ms + _duration_ms;
}

void PomodoroSession::advance()
{
    const uint32_t boundary = _deadline_ms;
    if (_phase == PomodoroPhase::Work) {
        _completed_rounds++;
        if (_completed_rounds >= _config.rounds_per_set) {
            begin(PomodoroPhase::LongBreak, boundary);
        } else {
            begin(PomodoroPhase::ShortBreak, boundary);
        }
        return;
    }
    if (_phase == PomodoroPhase::ShortBreak) {
        // The next focus round waits for a nod or tap, in case nobody is at the desk.
        _phase        = PomodoroPhase::Work;
        _run          = PomodoroRunState::Paused;
        _duration_ms  = _config.work_ms;
        _remaining_ms = _config.work_ms;
        _deadline_ms  = boundary;
        return;
    }
    if (_phase == PomodoroPhase::LongBreak) {
        _phase             = PomodoroPhase::Idle;
        _run               = PomodoroRunState::Idle;
        _set_complete      = true;
        _completed_rounds  = 0;
        _duration_ms       = _config.work_ms;
        _remaining_ms      = _config.work_ms;
        _deadline_ms       = boundary;
    }
}

uint32_t PomodoroSession::remaining_until(uint32_t now) const
{
    if (time_reached(now, _deadline_ms)) {
        return 0;
    }
    return _deadline_ms - now;
}

PomodoroSnapshot PomodoroSession::snapshot(uint32_t now) const
{
    PomodoroSnapshot snap;
    snap.phase            = _phase;
    snap.run              = _run;
    snap.duration_ms      = _duration_ms;
    snap.completed_rounds = _completed_rounds;
    snap.rounds_per_set   = _config.rounds_per_set;
    snap.set_complete     = _set_complete;
    snap.phase_ended      = _phase_ended;
    snap.remaining_ms     = (_run == PomodoroRunState::Running) ? remaining_until(now) : _remaining_ms;
    return snap;
}

void PomodoroSession::start(uint32_t now)
{
    _set_complete     = false;
    _completed_rounds = 0;
    begin(PomodoroPhase::Work, now);
}

void PomodoroSession::pause(uint32_t now)
{
    if (_run != PomodoroRunState::Running) {
        return;
    }
    _remaining_ms = remaining_until(now);
    _run          = PomodoroRunState::Paused;
}

void PomodoroSession::resume(uint32_t now)
{
    if (_run != PomodoroRunState::Paused) {
        return;
    }
    _deadline_ms = now + _remaining_ms;
    _run         = PomodoroRunState::Running;
}

void PomodoroSession::toggle(uint32_t now)
{
    if (_run == PomodoroRunState::Running) {
        pause(now);
    } else if (_run == PomodoroRunState::Paused) {
        resume(now);
    } else {
        start(now);
    }
}

void PomodoroSession::skip(uint32_t now)
{
    if (_run == PomodoroRunState::Idle || _phase == PomodoroPhase::Idle) {
        return;
    }
    // A dot is a finished work round, so skipping work earns none.
    if (_phase == PomodoroPhase::Work) {
        begin(PomodoroPhase::ShortBreak, now);
        return;
    }
    // Skipping a break means someone is here, so focus starts at once.
    if (_phase == PomodoroPhase::ShortBreak) {
        begin(PomodoroPhase::Work, now);
        return;
    }
    _deadline_ms = now;
    _run         = PomodoroRunState::Running;
    advance();
}

void PomodoroSession::reset(uint32_t now)
{
    _phase            = PomodoroPhase::Idle;
    _run              = PomodoroRunState::Idle;
    _completed_rounds = 0;
    _set_complete     = false;
    _duration_ms      = _config.work_ms;
    _remaining_ms     = _config.work_ms;
    _deadline_ms      = now;
    _phase_ended      = false;
}

PomodoroSnapshot PomodoroSession::tick(uint32_t now)
{
    int steps     = 0;
    _phase_ended  = false;
    while (_run == PomodoroRunState::Running && time_reached(now, _deadline_ms)) {
        const uint32_t previous_deadline = _deadline_ms;
        advance();
        _phase_ended = true;
        if (_run != PomodoroRunState::Running || _deadline_ms == previous_deadline) {
            break;
        }
        // A day of real phases is well under this. Tiny test durations cannot spin forever.
        if (++steps >= 512) {
            _phase            = PomodoroPhase::Idle;
            _run              = PomodoroRunState::Idle;
            _set_complete     = true;
            _completed_rounds = 0;
            _duration_ms      = _config.work_ms;
            _remaining_ms     = _config.work_ms;
            break;
        }
    }
    return snapshot(now);
}

void format_pomodoro_clock(uint32_t remaining_ms, char* out, size_t out_len)
{
    if (out == nullptr || out_len == 0) {
        return;
    }
    uint32_t seconds = (remaining_ms + 999u) / 1000u;
    uint32_t minutes = seconds / 60u;
    seconds          = seconds % 60u;
    if (minutes > 99u) {
        minutes = 99u;
    }
    std::snprintf(out, out_len, "%02u:%02u", static_cast<unsigned>(minutes), static_cast<unsigned>(seconds));
}

}  // namespace stackchan::pomodoro
