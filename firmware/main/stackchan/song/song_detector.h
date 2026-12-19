// On-device song-reactive dance.
// Taps the mic PCM feed, computes a log-mel spectrogram matching the PC training
// pipeline, runs a tiny int8 TFLite-Micro model, and fires a dance when it hears music.
//
// When CONFIG_STACKCHAN_SONG_DETECTOR is disabled these are inline no-ops, so callers
// (the HAL and the xiaozhi audio tap) need no #ifdefs and nothing heavy is pulled in.
#pragma once
#include <cstddef>
#include <cstdint>

#include "sdkconfig.h"

namespace song {

#if CONFIG_STACKCHAN_SONG_DETECTOR

// Create the TFLite-Micro interpreter and start the detector task (core 1).
// Safe to call once at boot after PSRAM is up.
void Start();

// Push raw mic samples (int16 @16kHz) into the detector ring buffer. `count` is the total
// sample count; if the source is interleaved, pass `channels` (e.g. 2 for mic + AEC
// reference) and only channel 0 (the mic) is kept, so the ring stays 16 kHz mono.
// Called from the audio input task; must be cheap and non-blocking.
void Feed(const int16_t* samples, size_t count, int channels = 1);

// Validates the feature extractor + model against embedded test vectors. Called by Start().
bool RunSelfTest();

// Pause/resume the (CPU + PSRAM heavy) detector. Call with false while a voice
// conversation is active so it never contends with the audio pipeline; true when idle.
void SetActive(bool active);

// Call from the main task's update loop: if the detector asked for a dance, start it
// (runs on the main task so modifier mutation is single-threaded).
void PollDanceTrigger();

#else  // feature disabled -> no-op stubs

inline void Start() {}
inline void Feed(const int16_t*, size_t, int = 1) {}
inline bool RunSelfTest() { return true; }
inline void SetActive(bool) {}
inline void PollDanceTrigger() {}

#endif  // CONFIG_STACKCHAN_SONG_DETECTOR

}  // namespace song
