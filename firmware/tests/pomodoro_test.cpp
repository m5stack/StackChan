/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include <apps/app_pomodoro/pomodoro_chime.h>
#include <apps/app_pomodoro/pomodoro_gesture.h>
#include <apps/app_pomodoro/pomodoro_session.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

namespace {

using stackchan::pomodoro::AccelSample;
using stackchan::pomodoro::PomodoroConfig;
using stackchan::pomodoro::PomodoroGesture;
using stackchan::pomodoro::GestureStage;
using stackchan::pomodoro::PhaseChime;
using stackchan::pomodoro::PomodoroGestureRecognizer;
using stackchan::pomodoro::kChimeSampleRate;
using stackchan::pomodoro::render_phase_chime;
using stackchan::pomodoro::PomodoroPhase;
using stackchan::pomodoro::PomodoroRunState;
using stackchan::pomodoro::PomodoroSession;
using stackchan::pomodoro::TiltPose;
using stackchan::pomodoro::classify_tilt;
using stackchan::pomodoro::format_pomodoro_clock;

constexpr float kG = 9.80665f;

void fail(const std::string& message)
{
    std::cerr << message << '\n';
    std::exit(1);
}

void expect(bool condition, const char* label)
{
    if (!condition) {
        fail(label);
    }
}

AccelSample upright()
{
    return {0.f, -kG, 0.f};
}

AccelSample bow(float degrees)
{
    const float rad = degrees * 3.14159265f / 180.f;
    return {0.f, -kG * std::cos(rad), kG * std::sin(rad)};
}

AccelSample lean_left(float degrees)
{
    const float rad = degrees * 3.14159265f / 180.f;
    return {-kG * std::sin(rad), -kG * std::cos(rad), 0.f};
}

PomodoroGesture play(PomodoroGestureRecognizer& recognizer, AccelSample sample, uint32_t from, uint32_t to)
{
    PomodoroGesture fired = PomodoroGesture::None;
    for (uint32_t t = from; t <= to; t += 50) {
        const PomodoroGesture gesture = recognizer.update(sample, t);
        if (gesture != PomodoroGesture::None) {
            fired = gesture;
        }
    }
    return fired;
}

PomodoroConfig fast_config()
{
    PomodoroConfig config;
    config.work_ms        = 1000;
    config.short_break_ms = 100;
    config.long_break_ms  = 500;
    config.rounds_per_set = 4;
    return config;
}

void test_clock_format()
{
    char text[8] = {};
    format_pomodoro_clock(0, text, sizeof(text));
    expect(std::strcmp(text, "00:00") == 0, "zero formats as 00:00");
    format_pomodoro_clock(1, text, sizeof(text));
    expect(std::strcmp(text, "00:01") == 0, "1 ms still shows one second");
    format_pomodoro_clock(1000, text, sizeof(text));
    expect(std::strcmp(text, "00:01") == 0, "1000 ms is 00:01");
    format_pomodoro_clock(25u * 60u * 1000u, text, sizeof(text));
    expect(std::strcmp(text, "25:00") == 0, "25 minutes");
    format_pomodoro_clock(90u * 60u * 1000u, text, sizeof(text));
    expect(std::strcmp(text, "90:00") == 0, "90 minutes stays two digits");
}

void test_defaults_and_full_set()
{
    PomodoroSession session;
    expect(session.config().work_ms == 25u * 60u * 1000u, "work is 25 minutes");
    expect(session.config().short_break_ms == 5u * 60u * 1000u, "short break is 5 minutes");
    expect(session.config().long_break_ms == 15u * 60u * 1000u, "long break is 15 minutes");
    expect(session.config().rounds_per_set == 4, "long break follows 4 work rounds");

    PomodoroSession fast(fast_config());
    auto snap = fast.tick(0);
    expect(snap.phase == PomodoroPhase::Idle, "starts idle");
    expect(snap.remaining_ms == 1000, "idle shows the next work duration");

    fast.start(0);
    snap = fast.tick(999);
    expect(snap.phase == PomodoroPhase::Work && snap.run == PomodoroRunState::Running, "work is running");
    expect(snap.remaining_ms == 1, "1 ms remains at t=999");
    expect(snap.completed_rounds == 0, "the open round is not complete");

    snap = fast.tick(1100);
    expect(snap.phase == PomodoroPhase::Work && snap.run == PomodoroRunState::Paused, "focus waits after a short break");
    expect(snap.remaining_ms == 1000 && snap.phase_ended, "the waiting round is whole and the break end chimes");
    snap = fast.tick(60000);
    expect(snap.run == PomodoroRunState::Paused && snap.remaining_ms == 1000, "nothing runs until someone is back");

    uint32_t now = 60000;
    for (int round = 0; round < 2; ++round) {
        fast.toggle(now);
        now += 1100;  // 1000 ms of focus, then a 100 ms break
        snap = fast.tick(now);
    }
    expect(snap.completed_rounds == 3 && snap.run == PomodoroRunState::Paused, "each later round waits too");
    fast.toggle(now);
    snap = fast.tick(now + 1000);
    expect(snap.phase == PomodoroPhase::LongBreak && snap.completed_rounds == 4, "the fourth round opens the long break");

    snap = fast.tick(now + 1500);
    expect(snap.phase == PomodoroPhase::Idle, "a full set returns to idle");
    expect(snap.run == PomodoroRunState::Idle, "the set stops after the long break");
    expect(snap.set_complete, "finishing the long break marks the set complete");
    expect(snap.completed_rounds == 0, "the next set starts from zero");
    expect(snap.remaining_ms == 1000, "the next work duration is armed");
}

void test_pause_resume_and_skip()
{
    PomodoroSession session(fast_config());
    session.start(0);
    session.pause(400);
    auto snap = session.tick(5000);
    expect(snap.run == PomodoroRunState::Paused, "pause survives a long gap");
    expect(snap.phase == PomodoroPhase::Work, "pause keeps the phase");
    expect(snap.remaining_ms == 600, "pause freezes the remaining time");

    session.resume(5000);
    snap = session.tick(5599);
    expect(snap.phase == PomodoroPhase::Work && snap.remaining_ms == 1, "resume continues the frozen time");
    snap = session.tick(5600);
    expect(snap.phase == PomodoroPhase::ShortBreak, "work ends after the resumed remainder");
    expect(snap.phase_ended, "a finished work phase asks for a chime");
    expect(snap.completed_rounds == 1, "one round is complete");
    snap = session.tick(5601);
    expect(!snap.phase_ended, "the chime is requested once");

    session.skip(5601);
    snap = session.tick(5601);
    expect(snap.phase == PomodoroPhase::Work && snap.run == PomodoroRunState::Running, "skip leaves the break");
    expect(!snap.phase_ended, "skip does not chime");

    session.pause(5700);
    session.skip(5800);
    snap = session.tick(5800);
    expect(snap.phase == PomodoroPhase::ShortBreak && snap.run == PomodoroRunState::Running,
           "skip from pause starts the next phase");

    // The app ticks before it handles input, so a tap at 00:00 lands on the next phase.
    PomodoroSession expiring(fast_config());
    expiring.start(0);
    expiring.tick(1000);
    expiring.toggle(1000);
    snap = expiring.tick(1000);
    expect(snap.phase == PomodoroPhase::ShortBreak && snap.run == PomodoroRunState::Paused,
           "a tap as focus expires pauses the break");
    expect(snap.remaining_ms == 100 && snap.completed_rounds == 1, "the finished round counts and the break is whole");
}

void test_fourth_round_is_the_long_break()
{
    PomodoroSession session(fast_config());
    session.start(0);
    session.skip(10);
    auto snap = session.tick(10);
    expect(snap.phase == PomodoroPhase::ShortBreak && snap.completed_rounds == 0, "a skipped work round earns no dot");

    // Start each round once its break is over: 1000 ms of focus, then a 100 ms break.
    uint32_t now = 110;
    for (int round = 0; round < 3; ++round) {
        session.tick(now);
        session.toggle(now);
        now += 1100;
    }
    snap = session.tick(now);
    expect(snap.phase == PomodoroPhase::Work && snap.completed_rounds == 3, "three finished rounds reach the fourth work");
    session.skip(3500);
    snap = session.tick(3500);
    expect(snap.phase == PomodoroPhase::ShortBreak && snap.completed_rounds == 3,
           "skipping the fourth work does not open the long break");
    session.tick(3600);
    session.toggle(3600);
    snap = session.tick(4600);
    expect(snap.phase == PomodoroPhase::LongBreak && snap.completed_rounds == 4, "the fourth finished work opens the long break");
    session.reset(4700);
    snap = session.tick(4700);
    expect(snap.phase == PomodoroPhase::Idle && !snap.set_complete, "reset abandons the set");
}

void test_clock_wrap()
{
    PomodoroConfig config = fast_config();
    config.work_ms        = 1000;
    PomodoroSession session(config);
    const uint32_t start  = 0xFFFFFED0u;
    session.start(start);
    auto snap = session.tick(start + 32u);
    expect(snap.phase == PomodoroPhase::Work, "work survives a millisecond wrap");
    expect(snap.remaining_ms == 968, "remaining time uses wrapping subtraction");
    snap = session.tick(start + 1000u);
    expect(snap.phase == PomodoroPhase::ShortBreak, "the phase ends on the wrapped deadline");
}

void test_tilt_classes()
{
    expect(classify_tilt(upright()) == TiltPose::Upright, "still and level is upright");
    expect(classify_tilt(bow(15.f)) == TiltPose::Upright, "a small bow stays upright");
    expect(classify_tilt(bow(35.f)) == TiltPose::Nod, "a deliberate bow is a nod");
    expect(classify_tilt(lean_left(40.f)) == TiltPose::Left, "left ear down is a left lean");
    expect(classify_tilt({0.f, -kG, 30.f}) == TiltPose::Unknown, "a shake is not a pose");
    expect(classify_tilt({0.f, kG, 0.f}) == TiltPose::Unknown, "upside down is not a command");
}

void test_chime_shape()
{
    int16_t focus[kChimeSampleRate];
    int16_t rest[kChimeSampleRate];
    const size_t focus_n = render_phase_chime(PhaseChime::FocusDone, focus, kChimeSampleRate);
    const size_t rest_n  = render_phase_chime(PhaseChime::BreakDone, rest, kChimeSampleRate);
    expect(focus_n > kChimeSampleRate / 3 && focus_n < kChimeSampleRate, "the focus chime is under a second");
    expect(rest_n > focus_n + 4800 && rest_n < kChimeSampleRate, "the break chime runs a little longer");
    int32_t peak = 0;
    for (size_t i = 0; i < focus_n; ++i) {
        const int32_t mag = std::abs(static_cast<int32_t>(focus[i]));
        if (mag > peak) {
            peak = mag;
        }
    }
    expect(peak > 2000 && peak < 20000, "the focus chime is audible and not clipped");
    int32_t rest_peak = 0;
    for (size_t i = 0; i < rest_n; ++i) {
        const int32_t mag = std::abs(static_cast<int32_t>(rest[i]));
        if (mag > rest_peak) {
            rest_peak = mag;
        }
    }
    expect(rest_peak > 2000 && rest_peak < 20000, "the break chime is audible and not clipped");
    const size_t shared = focus_n < rest_n ? focus_n : rest_n;
    expect(std::memcmp(focus, rest, shared * sizeof(int16_t)) != 0, "focus and break chimes differ");
}

void test_gestures()
{
    PomodoroGestureRecognizer recognizer;
    expect(play(recognizer, bow(35.f), 0, 1000) == PomodoroGesture::None, "a nod does nothing before it is armed");

    recognizer.reset();
    expect(play(recognizer, upright(), 0, 300) == PomodoroGesture::None, "standing still only arms the recognizer");
    expect(play(recognizer, bow(35.f), 350, 550) == PomodoroGesture::None, "a short bow does not commit");
    expect(play(recognizer, upright(), 600, 900) == PomodoroGesture::None, "releasing early does not start");

    recognizer.reset();
    expect(play(recognizer, upright(), 0, 300) == PomodoroGesture::None, "arm again");
    expect(play(recognizer, bow(35.f), 350, 700) == PomodoroGesture::None, "hold the bow");
    expect(recognizer.trace().pose == TiltPose::Nod, "the held bow is a nod");
    expect(recognizer.trace().stage == GestureStage::PendingReturn, "a long enough bow waits for the return");
    expect(recognizer.trace().nz > 0.5f, "a bow toward the viewer is +Z");
    expect(play(recognizer, upright(), 750, 950) == PomodoroGesture::StartPause, "standing back up starts or pauses");

    expect(play(recognizer, bow(35.f), 1000, 1550) == PomodoroGesture::None, "cooldown ignores the next bow");
    expect(play(recognizer, upright(), 1600, 1900) == PomodoroGesture::None, "cooldown ends while upright");
    expect(play(recognizer, bow(35.f), 1950, 2400) == PomodoroGesture::None, "second bow is held");
    expect(play(recognizer, upright(), 2450, 2700) == PomodoroGesture::StartPause, "a second nod is accepted");

    recognizer.reset();
    expect(play(recognizer, upright(), 0, 300) == PomodoroGesture::None, "arm for skip");
    expect(play(recognizer, lean_left(40.f), 350, 750) == PomodoroGesture::None, "hold the left lean");
    expect(play(recognizer, upright(), 800, 1000) == PomodoroGesture::Skip, "standing back up skips");

    recognizer.reset();
    expect(play(recognizer, upright(), 0, 300) == PomodoroGesture::None, "arm for a right lean");
    AccelSample right = lean_left(40.f);
    right.x           = -right.x;
    expect(play(recognizer, right, 350, 900) == PomodoroGesture::None, "a right lean is not a command");
}

}  // namespace

int main()
{
    test_clock_format();
    test_defaults_and_full_set();
    test_pause_resume_and_skip();
    test_fourth_round_is_the_long_break();
    test_clock_wrap();
    test_chime_shape();
    test_tilt_classes();
    test_gestures();
    return 0;
}
