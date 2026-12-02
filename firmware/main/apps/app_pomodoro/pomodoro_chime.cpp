/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "pomodoro_chime.h"
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace stackchan::pomodoro {
namespace {

struct Note {
    float hz;
    float start;
    float duration;
};

constexpr float kPi = 3.14159265f;

size_t fill_notes(PhaseChime chime, Note* notes, size_t capacity)
{
    if (capacity < 4) {
        return 0;
    }
    switch (chime) {
        case PhaseChime::FocusDone:
            notes[0] = {698.46f, 0.f, 0.15f};
            notes[1] = {1046.50f, 0.16f, 0.30f};
            return 2;
        case PhaseChime::BreakDone:
            // F-A-C-E, a rising send-off: three short steps, then a brighter hold.
            notes[0] = {698.46f, 0.f, 0.11f};
            notes[1] = {880.00f, 0.12f, 0.12f};
            notes[2] = {1046.50f, 0.25f, 0.14f};
            notes[3] = {1318.51f, 0.40f, 0.32f};
            return 4;
        case PhaseChime::SetDone:
            notes[0] = {523.25f, 0.f, 0.16f};
            notes[1] = {659.25f, 0.14f, 0.16f};
            notes[2] = {783.99f, 0.28f, 0.26f};
            return 3;
    }
    return 0;
}

float note_end(const Note* notes, size_t count)
{
    float end = 0.f;
    for (size_t i = 0; i < count; ++i) {
        const float edge = notes[i].start + notes[i].duration;
        if (edge > end) {
            end = edge;
        }
    }
    return end;
}

float bell(const Note& note, float time)
{
    const float local = time - note.start;
    if (local < 0.f || local >= note.duration) {
        return 0.f;
    }
    const float attack = local < 0.006f ? local / 0.006f : 1.f;
    const float life   = 1.f - (local / note.duration);
    const float env    = attack * life * life;
    const float angle  = 2.f * kPi * note.hz * local;
    const float body   = std::sin(angle) + 0.28f * std::sin(angle * 2.f);
    return body * env;
}

}  // namespace

size_t render_phase_chime(PhaseChime chime, int16_t* dest, size_t capacity, int sample_rate)
{
    Note notes[4];
    const size_t note_count = fill_notes(chime, notes, 4);
    if (note_count == 0 || sample_rate <= 0) {
        return 0;
    }
    const size_t needed = static_cast<size_t>(note_end(notes, note_count) * static_cast<float>(sample_rate));
    if (dest == nullptr || capacity == 0) {
        return needed;
    }
    const size_t count = needed < capacity ? needed : capacity;
    for (size_t i = 0; i < count; ++i) {
        const float time = static_cast<float>(i) / static_cast<float>(sample_rate);
        float mixed      = 0.f;
        for (size_t n = 0; n < note_count; ++n) {
            mixed += bell(notes[n], time);
        }
        const float scaled = mixed * 7000.f;
        if (scaled > 32767.f) {
            dest[i] = 32767;
        } else if (scaled < -32768.f) {
            dest[i] = -32768;
        } else {
            dest[i] = static_cast<int16_t>(scaled);
        }
    }
    return count;
}

#include "pomodoro_chime_ogg.inc"

PhaseChimeOgg phase_chime_ogg(PhaseChime chime)
{
    switch (chime) {
        case PhaseChime::FocusDone:
            return {kFocusDoneOgg, sizeof(kFocusDoneOgg)};
        case PhaseChime::BreakDone:
            return {kBreakDoneOgg, sizeof(kBreakDoneOgg)};
        case PhaseChime::SetDone:
            return {kSetDoneOgg, sizeof(kSetDoneOgg)};
    }
    return {};
}

}  // namespace stackchan::pomodoro
