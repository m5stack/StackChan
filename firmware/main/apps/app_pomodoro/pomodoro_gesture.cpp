/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "pomodoro_gesture.h"
#include <cmath>

namespace stackchan::pomodoro {

namespace {

constexpr uint32_t kArmMs          = 300;
constexpr uint32_t kHoldMs         = 350;
constexpr uint32_t kReturnMs       = 120;
constexpr uint32_t kCooldownMs     = 700;
constexpr uint32_t kUnknownGraceMs = 250;

}  // namespace

TiltPose classify_tilt(const AccelSample& sample, float gravity)
{
    if (gravity <= 0.f) {
        return TiltPose::Unknown;
    }
    const float mag = std::sqrt(sample.x * sample.x + sample.y * sample.y + sample.z * sample.z);
    if (mag < gravity * 0.75f || mag > gravity * 1.25f) {
        return TiltPose::Unknown;
    }

    const float nx = sample.x / gravity;
    const float ny = sample.y / gravity;
    const float nz = sample.z / gravity;

    // Upright is checked first so a small servo nod stays inside the dead zone.
    if (ny < -0.72f && std::fabs(nx) < 0.38f && std::fabs(nz) < 0.40f) {
        return TiltPose::Upright;
    }
    // Bow the face toward the viewer, about 30 degrees or more.
    if (nz > 0.50f && ny < -0.15f && std::fabs(nx) < 0.42f) {
        return TiltPose::Nod;
    }
    // Left ear down. A right lean is left unknown so it cannot skip by accident.
    if (nx < -0.50f && std::fabs(nz) < 0.55f && ny < -0.15f) {
        return TiltPose::Left;
    }
    return TiltPose::Unknown;
}

PomodoroGestureRecognizer::PomodoroGestureRecognizer(float gravity) : _gravity(gravity)
{
}

void PomodoroGestureRecognizer::reset()
{
    _stage           = Stage::WaitUpright;
    _hold_pose       = TiltPose::Unknown;
    _pending         = PomodoroGesture::None;
    _timing          = false;
    _unknown_timing  = false;
    _cooldown_until  = 0;
}

void PomodoroGestureRecognizer::start_timer(uint32_t now)
{
    _timing = true;
    _since  = now;
}

void PomodoroGestureRecognizer::clear_timer()
{
    _timing = false;
}

bool PomodoroGestureRecognizer::held(uint32_t now, uint32_t duration_ms) const
{
    return _timing && static_cast<int32_t>(now - _since) >= static_cast<int32_t>(duration_ms);
}

bool PomodoroGestureRecognizer::unknown_within(uint32_t now, uint32_t grace_ms)
{
    if (!_unknown_timing) {
        _unknown_timing = true;
        _unknown_since  = now;
        return true;
    }
    return static_cast<int32_t>(now - _unknown_since) <= static_cast<int32_t>(grace_ms);
}

PomodoroGesture PomodoroGestureRecognizer::update(const AccelSample& sample, uint32_t now)
{
    const TiltPose pose = classify_tilt(sample, _gravity);

    switch (_stage) {
        case Stage::WaitUpright:
            if (pose != TiltPose::Upright) {
                clear_timer();
            } else {
                if (!_timing) {
                    start_timer(now);
                }
                if (held(now, kArmMs)) {
                    _stage = Stage::Armed;
                    clear_timer();
                }
            }
            break;

        case Stage::Armed:
            if (pose == TiltPose::Nod || pose == TiltPose::Left) {
                _stage          = Stage::Holding;
                _hold_pose      = pose;
                _unknown_timing = false;
                start_timer(now);
            }
            break;

        case Stage::Holding:
            if (pose == _hold_pose) {
                _unknown_timing = false;
                if (held(now, kHoldMs)) {
                    _stage   = Stage::PendingReturn;
                    _pending = (_hold_pose == TiltPose::Nod) ? PomodoroGesture::StartPause : PomodoroGesture::Skip;
                    clear_timer();
                }
            } else if (pose == TiltPose::Upright) {
                _stage = Stage::Armed;
                clear_timer();
                _unknown_timing = false;
            } else if (pose == TiltPose::Unknown && unknown_within(now, kUnknownGraceMs)) {
                // A single noisy sample should not cancel a deliberate hold.
            } else {
                _stage          = Stage::WaitUpright;
                _unknown_timing = false;
                clear_timer();
            }
            break;

        case Stage::PendingReturn:
            if (pose == _hold_pose) {
                _unknown_timing = false;
                clear_timer();
                break;
            }
            if (pose == TiltPose::Upright) {
                _unknown_timing = false;
                if (!_timing) {
                    start_timer(now);
                }
                if (held(now, kReturnMs)) {
                    const PomodoroGesture fired = _pending;
                    _pending                    = PomodoroGesture::None;
                    _stage                      = Stage::Cooldown;
                    _cooldown_until             = now + kCooldownMs;
                    clear_timer();
                    return fired;
                }
            } else if (pose == TiltPose::Unknown && unknown_within(now, kUnknownGraceMs)) {
                // Keep the upright-return timer through a short blip.
            } else {
                _stage          = Stage::WaitUpright;
                _pending        = PomodoroGesture::None;
                _unknown_timing = false;
                clear_timer();
            }
            break;

        case Stage::Cooldown:
            if (static_cast<int32_t>(now - _cooldown_until) >= 0) {
                _stage = (pose == TiltPose::Upright) ? Stage::Armed : Stage::WaitUpright;
                clear_timer();
            }
            break;
    }

    return PomodoroGesture::None;
}

}  // namespace stackchan::pomodoro
