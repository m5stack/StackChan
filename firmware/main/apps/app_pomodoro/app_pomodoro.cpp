/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "app_pomodoro.h"
#include "pomodoro_chime.h"
#include <hal/hal.h>
#include <vector>
#include <mooncake.h>
#include <mooncake_log.h>
#include <assets/assets.h>
#include <apps/common/common.h>
#include <stackchan/stackchan.h>
#include <stackchan/modifiers/modifiers.h>

using namespace mooncake;
using namespace stackchan;
using namespace stackchan::pomodoro;
using namespace uitk::lvgl_cpp;

namespace {

// The BMI270 reports specific force. Upright on the desk, a sample from this
// robot was about (0, +g, 0), so +Y is screen up. The recognizer classifies
// the gravity direction, which is the opposite vector.
constexpr int kAxisX   = 0;
constexpr int kAxisY   = 1;
constexpr int kAxisZ   = 2;
constexpr float kSignX = -1.f;
constexpr float kSignY = -1.f;
constexpr float kSignZ = -1.f;
constexpr float kLogStep = 0.15f;

constexpr int kBarWidth = 320;
constexpr int kDotCount = 4;
constexpr int kDotGap   = 18;

AccelSample screen_accel(const ImuSample& sample)
{
    const float axes[3] = {sample.accel_x, sample.accel_y, sample.accel_z};
    return {kSignX * axes[kAxisX], kSignY * axes[kAxisY], kSignZ * axes[kAxisZ]};
}

const char* phase_text(const PomodoroSnapshot& snap, uint32_t now)
{
    if (snap.run == PomodoroRunState::Paused) {
        // A focus round that has not begun waits after a break.
        const bool unstarted = snap.phase == PomodoroPhase::Work && snap.remaining_ms == snap.duration_ms;
        return unstarted ? "Nod to focus" : "Paused";
    }
    if (snap.set_complete && snap.phase == PomodoroPhase::Idle) {
        return "All done";
    }
    if (snap.phase == PomodoroPhase::Idle) {
        static const char* hints[] = {"Nod to start", "Tilt left to skip", "Shake to reset"};
        return hints[(now / 3500u) % 3u];
    }
    if (snap.phase == PomodoroPhase::Work) {
        return "Focus";
    }
    if (snap.phase == PomodoroPhase::ShortBreak) {
        return "Break";
    }
    return "Long break";
}

uint32_t accent_for(PomodoroPhase phase, PomodoroRunState run, bool set_complete)
{
    if (run == PomodoroRunState::Paused) {
        return 0xC8C8C8;
    }
    if (set_complete) {
        return 0x3DDC97;
    }
    switch (phase) {
        case PomodoroPhase::Work:
            return 0xE8892C;
        case PomodoroPhase::ShortBreak:
            return 0x3DDC97;
        case PomodoroPhase::LongBreak:
            return 0x6C93FF;
        case PomodoroPhase::Idle:
            break;
    }
    return 0xFFFFFF;
}

const char* stage_name(GestureStage stage)
{
    switch (stage) {
        case GestureStage::WaitUpright:
            return "wait";
        case GestureStage::Armed:
            return "armed";
        case GestureStage::Holding:
            return "holding";
        case GestureStage::PendingReturn:
            return "return";
        case GestureStage::Cooldown:
            return "cooldown";
    }
    return "wait";
}

const char* pose_name(TiltPose pose)
{
    switch (pose) {
        case TiltPose::Unknown:
            return "unknown";
        case TiltPose::Upright:
            return "upright";
        case TiltPose::Nod:
            return "nod";
        case TiltPose::Left:
            return "left";
    }
    return "unknown";
}

void set_lights(uint8_t r, uint8_t g, uint8_t b)
{
    auto& stackchan = GetStackChan();
    stackchan.leftNeonLight().setDuration(0.35f);
    stackchan.rightNeonLight().setDuration(0.35f);
    stackchan.leftNeonLight().setColor(r, g, b);
    stackchan.rightNeonLight().setColor(r, g, b);
}

}  // namespace

AppPomodoro::AppPomodoro()
{
    setAppInfo().name = "POMODORO";
    static auto icon  = assets::get_image("icon_pomodoro.bin");
    setAppInfo().icon = (void*)&icon;
    static uint32_t theme_color = 0xE8892C;
    setAppInfo().userData       = (void*)&theme_color;
}

void AppPomodoro::onCreate()
{
    mclog::tagInfo(getAppInfo().name, "on create");
}

void AppPomodoro::onOpen()
{
    mclog::tagInfo(getAppInfo().name, "on open");

    const uint32_t now = GetHAL().millis();
    const PomodoroSnapshot snap = _session.tick(now);
    play_phase_chime(snap);
    _gesture.reset();
    _have_imu      = false;
    _have_trace    = false;
    _have_presence = false;
    // A shake or tap during the last close must not reach this session.
    _reset_requested.store(false);
    _toggle_requested.store(false);
    _accept_input.store(true);

    LvglLockGuard lock;

    auto avatar = std::make_unique<avatar::DefaultAvatar>();
    avatar->init(lv_screen_active());
    GetStackChan().attachAvatar(std::move(avatar));
    GetStackChan().avatar().clearSpeech();

    build_view();
    view::create_home_indicator([&]() { close(); }, 0xF6C27A, 0x5A3410);
    view::create_status_bar(0xF6C27A, 0x5A3410);

    _imu_slot = GetHAL().onImuMotionEvent.connect([this](ImuMotionEvent event) {
        if (_accept_input && event == ImuMotionEvent::Shake) {
            _reset_requested.store(true);
        }
    });

    sync_presence(snap);
    refresh_view(snap, now);
    _ui_tick = now;
}

void AppPomodoro::onRunning()
{
    LvglLockGuard lock;

    const uint32_t now = GetHAL().millis();
    // End an expired phase first. A tap at 00:00 then pauses the next phase, not the finished one.
    play_phase_chime(_session.tick(now));
    handle_input(now);
    const PomodoroSnapshot snap = _session.tick(now);
    const bool presence_changed = sync_presence(snap);

    if (snap.phase == PomodoroPhase::ShortBreak && snap.run == PomodoroRunState::Running &&
        now - _sway_tick >= 1800) {
        _sway_tick = now;
        _sway_dir  = -_sway_dir;
        GetStackChan().motion().moveYawWithSpeed(_sway_dir * 80, 140);
    }

    if (presence_changed || now - _ui_tick >= 200) {
        _ui_tick = now;
        refresh_view(snap, now);
    }

    GetStackChan().update();
    view::update_home_indicator();
    view::update_status_bar();
}

void AppPomodoro::onSleeping()
{
    // The deadline keeps moving while the launcher or another app owns the screen.
    play_phase_chime(_session.tick(GetHAL().millis()));
}

void AppPomodoro::onClose()
{
    mclog::tagInfo(getAppInfo().name, "on close");

    _accept_input.store(false);
    _have_presence = false;
    if (_imu_slot != 0) {
        GetHAL().onImuMotionEvent.disconnect(_imu_slot);
        _imu_slot = 0;
    }

    LvglLockGuard lock;

    view::destroy_home_indicator();
    view::destroy_status_bar();
    destroy_view();
    GetStackChan().clearModifiers();
    rest_body();
    GetStackChan().resetAvatar();
}

void AppPomodoro::build_view()
{
    _track = std::make_unique<Container>(lv_screen_active());
    _track->setSize(kBarWidth, 6);
    _track->align(LV_ALIGN_TOP_MID, 0, 0);
    _track->setRadius(0);
    _track->setBorderWidth(0);
    _track->setBgColor(lv_color_hex(0x2C2C2C));
    _track->removeFlag(LV_OBJ_FLAG_SCROLLABLE);
    _track->removeFlag(LV_OBJ_FLAG_CLICKABLE);

    _fill = std::make_unique<Container>(_track->get());
    _fill->align(LV_ALIGN_LEFT_MID, 0, 0);
    _fill->setSize(0, 6);
    _fill->setRadius(0);
    _fill->setBorderWidth(0);
    _fill->setBgColor(lv_color_hex(0xE8892C));
    _fill->removeFlag(LV_OBJ_FLAG_SCROLLABLE);
    _fill->removeFlag(LV_OBJ_FLAG_CLICKABLE);

    _time = std::make_unique<Label>(lv_screen_active());
    _time->setTextFont(&MontserratSemiBold26);
    _time->setTextColor(lv_color_hex(0xFFFFFF));
    _time->setTextAlign(LV_TEXT_ALIGN_CENTER);
    _time->align(LV_ALIGN_CENTER, 0, -70);
    _time->setWidth(300);
    _time->setText("25:00");

    _phase_label = std::make_unique<Label>(lv_screen_active());
    _phase_label->setTextFont(&lv_font_montserrat_14);
    _phase_label->setTextColor(lv_color_hex(0xE8892C));
    _phase_label->setTextAlign(LV_TEXT_ALIGN_CENTER);
    _phase_label->align(LV_ALIGN_CENTER, 0, -46);
    _phase_label->setWidth(300);
    _phase_label->setText("Nod to start");

    const int dot_count = _session.config().rounds_per_set > 0 ? _session.config().rounds_per_set : kDotCount;
    const int span      = (dot_count - 1) * kDotGap;
    for (int i = 0; i < dot_count; i++) {
        _dots.push_back(std::make_unique<Container>(lv_screen_active()));
        _dots.back()->setSize(8, 8);
        _dots.back()->setRadius(LV_RADIUS_CIRCLE);
        _dots.back()->setBorderWidth(0);
        _dots.back()->setBgColor(lv_color_hex(0x4A4A4A));
        _dots.back()->align(LV_ALIGN_CENTER, i * kDotGap - span / 2, 88);
        _dots.back()->removeFlag(LV_OBJ_FLAG_SCROLLABLE);
        _dots.back()->removeFlag(LV_OBJ_FLAG_CLICKABLE);
    }

    _tap = std::make_unique<Container>(lv_screen_active());
    _tap->setSize(200, 110);
    _tap->align(LV_ALIGN_CENTER, 0, 10);
    _tap->setBgOpa(0);
    _tap->setBorderWidth(0);
    _tap->removeFlag(LV_OBJ_FLAG_SCROLLABLE);
    _tap->onClick().connect([this]() {
        if (_accept_input) {
            _toggle_requested.store(true);
        }
    });
}

void AppPomodoro::destroy_view()
{
    _tap.reset();
    _dots.clear();
    _phase_label.reset();
    _time.reset();
    _fill.reset();
    _track.reset();
}

void AppPomodoro::handle_input(uint32_t now)
{
    bool skip = false;
    const ImuSample sample = GetHAL().getImuSample();
    if (sample.valid && (!_have_imu || sample.millis != _last_imu_ms)) {
        _have_imu    = true;
        _last_imu_ms = sample.millis;
        const PomodoroGesture gesture = _gesture.update(screen_accel(sample), sample.millis);
        log_trace(_gesture.trace());
        if (gesture == PomodoroGesture::StartPause) {
            _toggle_requested.store(true);
        } else if (gesture == PomodoroGesture::Skip) {
            skip = true;
        }
    }

    if (_reset_requested.exchange(false)) {
        _session.reset(now);
        _toggle_requested.store(false);
        return;
    }
    if (skip) {
        _session.skip(now);
        _toggle_requested.store(false);
        return;
    }
    if (_toggle_requested.exchange(false)) {
        _session.toggle(now);
    }
}

void AppPomodoro::play_phase_chime(const PomodoroSnapshot& snap)
{
    if (!snap.phase_ended) {
        return;
    }
    PhaseChime chime = PhaseChime::FocusDone;
    if (snap.set_complete && snap.phase == PomodoroPhase::Idle) {
        chime = PhaseChime::SetDone;
    } else if (snap.phase == PomodoroPhase::Work) {
        chime = PhaseChime::BreakDone;
    }
    // The launcher runs before the AI agent's audio service exists, so write PCM to the codec directly.
    const int rate = GetHAL().getSpeakerSampleRate();
    std::vector<int16_t> pcm(render_phase_chime(chime, nullptr, 0, rate));
    if (pcm.empty()) {
        return;
    }
    pcm.resize(render_phase_chime(chime, pcm.data(), pcm.size(), rate));
    mclog::tagInfo(getAppInfo().name, "phase chime");
    GetHAL().playPcm(std::move(pcm));
}

void AppPomodoro::log_trace(const GestureTrace& trace)
{
    bool moved = false;
    if (_have_trace) {
        const float dx = trace.nx - _logged_nx;
        const float dy = trace.ny - _logged_ny;
        const float dz = trace.nz - _logged_nz;
        moved           = dx * dx + dy * dy + dz * dz >= kLogStep * kLogStep;
    }
    if (_have_trace && trace.stage == _logged_stage && trace.pose == _logged_pose && !moved) {
        return;
    }
    _have_trace   = true;
    _logged_stage = trace.stage;
    _logged_pose  = trace.pose;
    _logged_nx    = trace.nx;
    _logged_ny    = trace.ny;
    _logged_nz    = trace.nz;

    const char* action = "";
    if (trace.gesture == PomodoroGesture::StartPause) {
        action = " start";
    } else if (trace.gesture == PomodoroGesture::Skip) {
        action = " skip";
    }
    mclog::tagInfo(getAppInfo().name, "{} {} nx={:.2f} ny={:.2f} nz={:.2f}{}", stage_name(trace.stage), pose_name(trace.pose),
                   trace.nx, trace.ny, trace.nz, action);
}

bool AppPomodoro::sync_presence(const PomodoroSnapshot& snap)
{
    const Presence next{snap.phase, snap.run, snap.set_complete};
    if (_have_presence && next == _presence) {
        return false;
    }
    _presence      = next;
    _have_presence = true;
    _accent        = accent_for(next.phase, next.run, next.set_complete);
    apply_presence(snap);
    return true;
}

void AppPomodoro::apply_presence(const PomodoroSnapshot& snap)
{
    auto& stackchan    = GetStackChan();
    const bool running = snap.run == PomodoroRunState::Running;
    avatar::Emotion emotion = avatar::Emotion::Neutral;
    uint32_t blink_open     = 5200;
    uint32_t blink_close    = 200;
    bool breathe            = false;
    bool sway               = false;
    uint8_t red             = 0;
    uint8_t green           = 0;
    uint8_t blue            = 0;

    if (running && snap.phase == PomodoroPhase::Work) {
        emotion = avatar::Emotion::Doubt;
        red     = 180;
        green   = 90;
        blue    = 20;
    } else if (running && snap.phase == PomodoroPhase::ShortBreak) {
        emotion = avatar::Emotion::Happy;
        breathe = true;
        sway    = true;
        red     = 20;
        green   = 140;
        blue    = 60;
    } else if (running && snap.phase == PomodoroPhase::LongBreak) {
        emotion     = avatar::Emotion::Sleepy;
        blink_open  = 7000;
        blink_close = 500;
        red         = 30;
        green       = 60;
        blue        = 160;
    } else if (snap.run == PomodoroRunState::Paused) {
        red = green = blue = 40;
    } else if (snap.set_complete) {
        emotion = avatar::Emotion::Happy;
        red     = 20;
        green   = 140;
        blue    = 60;
    }

    stackchan.clearModifiers();
    if (stackchan.hasAvatar()) {
        stackchan.avatar().setEmotion(emotion);
        stackchan.addModifier(std::make_unique<BlinkModifier>(0, blink_open, blink_close));
        if (breathe) {
            stackchan.addModifier(std::make_unique<BreathModifier>());
        }
    }
    set_lights(red, green, blue);
    if (sway) {
        _sway_dir  = 1;
        _sway_tick = GetHAL().millis();
        stackchan.motion().moveYawWithSpeed(80, 140);
    } else {
        stackchan.motion().goHome(220);
    }
}

void AppPomodoro::refresh_view(const PomodoroSnapshot& snap, uint32_t now)
{
    if (!_time || !_phase_label || !_fill) {
        return;
    }

    char clock[8];
    format_pomodoro_clock(snap.remaining_ms, clock, sizeof(clock));
    _time->setText(clock);
    _phase_label->setText(phase_text(snap, now));

    const lv_color_t accent = lv_color_hex(_accent);
    _phase_label->setTextColor(accent);
    _fill->setBgColor(accent);

    int width = 0;
    if (snap.duration_ms > 0 && snap.remaining_ms < snap.duration_ms) {
        width = static_cast<int>((static_cast<uint64_t>(kBarWidth) * (snap.duration_ms - snap.remaining_ms)) /
                                 snap.duration_ms);
    }
    if (width <= 0) {
        _fill->setHidden(true);
    } else {
        _fill->setHidden(false);
        _fill->setSize(width, 6);
    }

    for (size_t i = 0; i < _dots.size(); i++) {
        const bool done    = i < snap.completed_rounds;
        const bool current = snap.phase == PomodoroPhase::Work && snap.run != PomodoroRunState::Idle &&
                             i == snap.completed_rounds;
        _dots[i]->setBgColor((done || current) ? accent : lv_color_hex(0x4A4A4A));
        _dots[i]->setBgOpa((done || current) ? LV_OPA_COVER : LV_OPA_50);
        const int size = current ? 10 : 8;
        _dots[i]->setSize(size, size);
    }
}

void AppPomodoro::rest_body()
{
    set_lights(0, 0, 0);
    GetStackChan().motion().goHome(250);
}
