/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include <cstdint>

namespace stackchan::pomodoro {

/**
 * @brief Acceleration in the CoreS3 screen frame, meters per second squared.
 *
 * +X is screen right, +Y is screen up, +Z comes out of the display toward the viewer.
 * The BMI270 on CoreS3 already publishes this frame. The chip sits in the head, so a
 * large servo move changes the reading.
 */
struct AccelSample {
    float x = 0;
    float y = 0;
    float z = 0;
};

enum class PomodoroGesture {
    None = 0,
    StartPause,
    Skip,
};

enum class TiltPose {
    Unknown = 0,
    Upright,
    Nod,
    Left,
};

TiltPose classify_tilt(const AccelSample& sample, float gravity = 9.80665f);

/**
 * @brief Nod to start or pause. Tilt onto the left side, then stand it back up, to skip.
 *
 * A gesture commits only after the pose is held and the robot returns upright, so the
 * face is readable again when the action happens. Fast motion is ignored because its
 * magnitude is no longer one gravity.
 */
class PomodoroGestureRecognizer {
public:
    explicit PomodoroGestureRecognizer(float gravity = 9.80665f);

    PomodoroGesture update(const AccelSample& sample, uint32_t now_ms);
    void reset();

private:
    enum class Stage {
        WaitUpright,
        Armed,
        Holding,
        PendingReturn,
        Cooldown,
    };

    float _gravity;
    Stage _stage           = Stage::WaitUpright;
    TiltPose _hold_pose    = TiltPose::Unknown;
    PomodoroGesture _pending = PomodoroGesture::None;
    bool _timing           = false;
    uint32_t _since        = 0;
    bool _unknown_timing   = false;
    uint32_t _unknown_since = 0;
    uint32_t _cooldown_until = 0;

    void start_timer(uint32_t now);
    void clear_timer();
    bool held(uint32_t now, uint32_t duration_ms) const;
    bool unknown_within(uint32_t now, uint32_t grace_ms);
};

}  // namespace stackchan::pomodoro
