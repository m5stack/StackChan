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

struct MeasuredAccel {
    float nx    = 0;
    float ny    = 0;
    float nz    = 0;
    bool steady = false;
};

MeasuredAccel measure_accel(const AccelSample& sample, float gravity)
{
    MeasuredAccel measured;
    if (gravity <= 0.f) {
        return measured;
    }
    measured.nx = sample.x / gravity;
    measured.ny = sample.y / gravity;
    measured.nz = sample.z / gravity;
    const float mag = std::sqrt(sample.x * sample.x + sample.y * sample.y + sample.z * sample.z);
    measured.steady = mag >= gravity * 0.75f && mag <= gravity * 1.25f;
    return measured;
}

TiltPose pose_of(const MeasuredAccel& measured)
{
    if (!measured.steady) {
        return TiltPose::Unknown;
    }
    // Upright is checked first so a small servo nod stays inside the dead zone.
    if (measured.ny < -0.72f && std::fabs(measured.nx) < 0.38f && std::fabs(measured.nz) < 0.40f) {
        return TiltPose::Upright;
    }
    // Bow the face toward the viewer, about 30 degrees or more.
    if (measured.nz > 0.50f && measured.ny < -0.15f && std::fabs(measured.nx) < 0.42f) {
        return TiltPose::Nod;
    }
    // Left ear down. A right lean is left unknown so it cannot skip by accident.
    if (measured.nx < -0.50f && std::fabs(measured.nz) < 0.55f && measured.ny < -0.15f) {
        return TiltPose::Left;
    }
    return TiltPose::Unknown;
}

}  // namespace

TiltPose classify_tilt(const AccelSample& sample, float gravity)
{
    return pose_of(measure_accel(sample, gravity));
}

PomodoroGestureRecognizer::PomodoroGestureRecognizer(float gravity) : _gravity(gravity)
{
}

void PomodoroGestureRecognizer::reset()
{
    _stage           = GestureStage::WaitUpright;
    _hold_pose       = TiltPose::Unknown;
    _pending         = PomodoroGesture::None;
    _timing          = false;
    _unknown_timing  = false;
    _cooldown_until  = 0;
    _trace           = {};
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
    const MeasuredAccel measured = measure_accel(sample, _gravity);
    const TiltPose pose          = pose_of(measured);
    PomodoroGesture fired        = PomodoroGesture::None;

    switch (_stage) {
        case GestureStage::WaitUpright:
            if (pose != TiltPose::Upright) {
                clear_timer();
            } else {
                if (!_timing) {
                    start_timer(now);
                }
                if (held(now, kArmMs)) {
                    _stage = GestureStage::Armed;
                    clear_timer();
                }
            }
            break;

        case GestureStage::Armed:
            if (pose == TiltPose::Nod || pose == TiltPose::Left) {
                _stage          = GestureStage::Holding;
                _hold_pose      = pose;
                _unknown_timing = false;
                start_timer(now);
            }
            break;

        case GestureStage::Holding:
            if (pose == _hold_pose) {
                _unknown_timing = false;
                if (held(now, kHoldMs)) {
                    _stage   = GestureStage::PendingReturn;
                    _pending = (_hold_pose == TiltPose::Nod) ? PomodoroGesture::StartPause : PomodoroGesture::Skip;
                    clear_timer();
                }
            } else if (pose == TiltPose::Upright) {
                _stage = GestureStage::Armed;
                clear_timer();
                _unknown_timing = false;
            } else if (pose == TiltPose::Unknown && unknown_within(now, kUnknownGraceMs)) {
                // A single noisy sample should not cancel a deliberate hold.
            } else {
                _stage          = GestureStage::WaitUpright;
                _unknown_timing = false;
                clear_timer();
            }
            break;

        case GestureStage::PendingReturn:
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
                    fired           = _pending;
                    _pending        = PomodoroGesture::None;
                    _stage          = GestureStage::Cooldown;
                    _cooldown_until = now + kCooldownMs;
                    clear_timer();
                }
            } else if (pose == TiltPose::Unknown && unknown_within(now, kUnknownGraceMs)) {
                // Keep the upright-return timer through a short blip.
            } else {
                _stage          = GestureStage::WaitUpright;
                _pending        = PomodoroGesture::None;
                _unknown_timing = false;
                clear_timer();
            }
            break;

        case GestureStage::Cooldown:
            if (static_cast<int32_t>(now - _cooldown_until) >= 0) {
                _stage = (pose == TiltPose::Upright) ? GestureStage::Armed : GestureStage::WaitUpright;
                clear_timer();
            }
            break;
    }

    _trace.pose    = pose;
    _trace.stage   = _stage;
    _trace.gesture = fired;
    _trace.nx      = measured.nx;
    _trace.ny      = measured.ny;
    _trace.nz      = measured.nz;
    return fired;
}

}  // namespace stackchan::pomodoro
