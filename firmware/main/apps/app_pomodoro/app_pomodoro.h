/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once
#include "pomodoro_gesture.h"
#include "pomodoro_session.h"
#include <mooncake.h>
#include <smooth_lvgl.hpp>
#include <uitk/short_namespace.hpp>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

/**
 * @brief Focus timer.
 *
 * Nod the robot toward you and stand it back up to start or pause.
 * Tilt it onto its left side and stand it back up to skip the phase.
 * Shake it to reset. Tap the face to start or pause if the IMU is unavailable.
 * The countdown keeps running while another app is on screen. Servos and LEDs
 * are only driven while this app is open.
 */
class AppPomodoro : public mooncake::AppAbility {
public:
    AppPomodoro();

    void onCreate() override;
    void onOpen() override;
    void onRunning() override;
    void onSleeping() override;
    void onClose() override;

private:
    struct Presence {
        stackchan::pomodoro::PomodoroPhase phase = stackchan::pomodoro::PomodoroPhase::Idle;
        stackchan::pomodoro::PomodoroRunState run = stackchan::pomodoro::PomodoroRunState::Idle;
        bool set_complete                         = false;

        bool operator==(const Presence& other) const
        {
            return phase == other.phase && run == other.run && set_complete == other.set_complete;
        }
    };

    stackchan::pomodoro::PomodoroSession _session;
    stackchan::pomodoro::PomodoroGestureRecognizer _gesture;
    Presence _presence;
    bool _have_presence = false;
    std::atomic<bool> _accept_input{false};
    uint32_t _last_imu_ms = 0;
    bool _have_imu        = false;
    bool _have_trace      = false;
    stackchan::pomodoro::GestureStage _logged_stage = stackchan::pomodoro::GestureStage::WaitUpright;
    stackchan::pomodoro::TiltPose _logged_pose      = stackchan::pomodoro::TiltPose::Unknown;
    float _logged_nx = 0;
    float _logged_ny = 0;
    float _logged_nz = 0;
    uint32_t _ui_tick     = 0;
    uint32_t _sway_tick   = 0;
    int _sway_dir         = 1;
    uint32_t _accent      = 0xFFFFFF;
    size_t _imu_slot      = 0;
    std::atomic<bool> _toggle_requested{false};
    std::atomic<bool> _reset_requested{false};

    std::unique_ptr<uitk::lvgl_cpp::Container> _track;
    std::unique_ptr<uitk::lvgl_cpp::Container> _fill;
    std::unique_ptr<uitk::lvgl_cpp::Container> _tap;
    std::unique_ptr<uitk::lvgl_cpp::Label> _time;
    std::unique_ptr<uitk::lvgl_cpp::Label> _phase_label;
    std::vector<std::unique_ptr<uitk::lvgl_cpp::Container>> _dots;

    void build_view();
    void destroy_view();
    void handle_input(uint32_t now);
    void log_trace(const stackchan::pomodoro::GestureTrace& trace);
    void play_phase_chime(const stackchan::pomodoro::PomodoroSnapshot& snap);
    bool sync_presence(const stackchan::pomodoro::PomodoroSnapshot& snap);
    void apply_presence(const stackchan::pomodoro::PomodoroSnapshot& snap);
    void refresh_view(const stackchan::pomodoro::PomodoroSnapshot& snap, uint32_t now);
    void rest_body();
};
