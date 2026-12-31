// On-device song-reactive dance: taps the mic PCM feed, computes a log-mel spectrogram
// (bit-matched to the training pipeline), runs a tiny int8 TFLite-Micro classifier, and
// fires a dance (plus a happy face and on-screen music notes) when it hears music.
//
// The whole module compiles to nothing unless CONFIG_STACKCHAN_SONG_DETECTOR is enabled
// (see main/Kconfig.projbuild); the header provides no-op stubs when it is off.
#include "stackchan/song/song_detector.h"

#if CONFIG_STACKCHAN_SONG_DETECTOR

#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>

#if CONFIG_STACKCHAN_SONG_RECORD
#include <cstdio>
#endif

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <lvgl.h>

#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/micro/schema/schema_generated.h"

#include <stackchan/modifiers/dance.h>
#include <stackchan/modifiers/timed.h>
#include <stackchan/stackchan.h>

#include "stackchan/song/song_features.h"
#include "stackchan/song/song_features_data.h"
#include "stackchan/song/song_model_data.h"
#if CONFIG_STACKCHAN_SONG_SELFTEST
#include "stackchan/song/song_test_vectors.h"
#endif

namespace song {

static const char* TAG = "SongDet";

static constexpr int kNumClasses = 3;
enum { CLS_MUSIC = 0, CLS_SPEECH = 1, CLS_OTHER = 2 };
static const char* kClassNames[kNumClasses] = {"music", "speech", "other"};

// --- Trigger tuning ---
// Real-room music is detected only intermittently (lots of windows read "other"), so we
// vote on the MUSIC class *score* over a sliding window rather than requiring argmax=music
// on consecutive windows. A window is "music-ish" if its music score clears kMusicScore.
static constexpr int kMusicScore = 120;       // music class score (0..256) for a music-ish window
static constexpr int kVoteWin = 6;            // sliding window length (6 * 500ms = 3s)
static constexpr int kVotesToFire = 3;        // music-ish windows within the sliding window -> dance
// Energy gate: per-window standardization amplifies a quiet room's mic noise into a
// full-scale spectrum the model can mistake for music. A window below this RMS (raw int16
// level) can't be real music, so it never counts toward a trigger. This level is mic-gain
// specific, so it is exposed via Kconfig (CONFIG_STACKCHAN_SONG_MIN_RMS).
static constexpr int kMinRms = CONFIG_STACKCHAN_SONG_MIN_RMS;
static constexpr int kPeriodMs = 500;         // how often we classify
static constexpr int kCooldownMs = 15000;     // min gap between auto-dances
static constexpr uint32_t kDanceMs = 8000;    // dance + happy face + notes duration

// --- TFLite Micro ---
static constexpr size_t kArenaSize = 64 * 1024;
static uint8_t* s_arena = nullptr;
static const tflite::Model* s_model = nullptr;
static tflite::MicroInterpreter* s_interpreter = nullptr;
static TfLiteTensor* s_input = nullptr;
static TfLiteTensor* s_output = nullptr;
static tflite::MicroMutableOpResolver<5> s_resolver;

// --- Mic ring buffer (int16 mono @16kHz), 1 s capacity, in PSRAM ---
static constexpr int kRingCap = SONG_WINDOW_SAMPLES;  // 16000
// A vote must be backed by genuinely new audio. If fewer than this many fresh samples
// arrived since the last classified window, the ring is just replaying stale audio
// (Feed stopped), so the window is skipped and the vote history is cleared instead of
// re-triggering the same dance every cooldown.
static constexpr uint32_t kMinFreshSamples = SONG_WINDOW_SAMPLES / 4;  // 250 ms
static int16_t* s_ring = nullptr;
static int s_ring_wpos = 0;
static int s_ring_count = 0;
static uint32_t s_ring_total = 0;  // monotonic count of samples ever Fed (mutex-guarded)
static SemaphoreHandle_t s_ring_mux = nullptr;
static int16_t* s_window = nullptr;  // linearized snapshot (PSRAM)
static int8_t* s_feat = nullptr;     // feature scratch (PSRAM)

// --- Dance hand-off to the main task ---
static std::atomic<bool> s_want_dance{false};
static std::atomic<bool> s_active{true};  // false while a voice conversation is active
static uint32_t s_notes_until = 0;   // ms deadline to remove the on-screen notes

// --- On-screen music-notes overlay (created on lv_layer_top, over the avatar) ---
static constexpr int kNotes = 6;
static lv_obj_t* s_note_objs[kNotes] = {nullptr};
static bool s_notes_shown = false;

static void ShowMusicNotes(bool on) {
    // Caller (the stackchan update task) already holds the LVGL lock.
    if (on) {
        if (s_notes_shown) return;
        static const int pos[kNotes][2] = {{28, 44}, {250, 30}, {150, 18},
                                           {58, 168}, {268, 158}, {150, 196}};
        static const uint32_t col[kNotes] = {0x00E5FF, 0xFF4FD8, 0xFFE14F,
                                             0x7CFF4F, 0x4F9CFF, 0xFF7A4F};
        lv_obj_t* top = lv_layer_top();
        for (int i = 0; i < kNotes; ++i) {
            lv_obj_t* l = lv_label_create(top);
            lv_label_set_text(l, LV_SYMBOL_AUDIO);
            lv_obj_set_style_text_color(l, lv_color_hex(col[i]), 0);
            lv_obj_set_pos(l, pos[i][0], pos[i][1]);
            s_note_objs[i] = l;
        }
        s_notes_shown = true;
    } else {
        if (!s_notes_shown) return;
        for (int i = 0; i < kNotes; ++i) {
            if (s_note_objs[i]) {
                lv_obj_del(s_note_objs[i]);
                s_note_objs[i] = nullptr;
            }
        }
        s_notes_shown = false;
    }
}

static bool BuildInterpreter() {
    if (s_interpreter != nullptr) return true;
    s_model = tflite::GetModel(g_song_model);
    if (s_model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG, "schema %lu != %d", (unsigned long)s_model->version(), TFLITE_SCHEMA_VERSION);
        return false;
    }
    s_resolver.AddConv2D();
    s_resolver.AddDepthwiseConv2D();
    s_resolver.AddFullyConnected();
    s_resolver.AddMean();
    s_resolver.AddSoftmax();

    s_arena = (uint8_t*)heap_caps_malloc(kArenaSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_arena) { ESP_LOGE(TAG, "arena alloc failed"); return false; }

    static tflite::MicroInterpreter interp(s_model, s_resolver, s_arena, kArenaSize);
    s_interpreter = &interp;
    if (s_interpreter->AllocateTensors() != kTfLiteOk) {
        ESP_LOGE(TAG, "AllocateTensors failed");
        s_interpreter = nullptr;
        return false;
    }
    s_input = s_interpreter->input(0);
    s_output = s_interpreter->output(0);
    ESP_LOGI(TAG, "interpreter ready: arena used=%u B", (unsigned)s_interpreter->arena_used_bytes());
    return true;
}

// Returns the argmax class; fills conf (0..256) of that class.
static int Classify(const int8_t* feat, int* conf_out) {
    for (int i = 0; i < (int)s_input->bytes; ++i) s_input->data.int8[i] = feat[i];
    if (s_interpreter->Invoke() != kTfLiteOk) { ESP_LOGW(TAG, "Invoke failed"); return -1; }
    int best = 0;
    for (int i = 1; i < kNumClasses; ++i)
        if (s_output->data.int8[i] > s_output->data.int8[best]) best = i;
    if (conf_out) *conf_out = (int)s_output->data.int8[best] + 128;
    return best;
}

#if CONFIG_STACKCHAN_SONG_SELFTEST
bool RunSelfTest() {
    if (!BuildInterpreter()) return false;

    // Validate the on-device feature extractor matches the PC pipeline bit-for-bit, then
    // that the model still works, using the embedded test vectors (tone, chord, music).
    bool ok = true;
    for (int v = 0; v < SONG_TV_COUNT; ++v) {
        if (!ExtractFeatures(g_song_tv_pcm[v], s_feat)) { ESP_LOGE(TAG, "extract failed"); return false; }
        int maxdiff = 0, ndiff = 0;
        for (int i = 0; i < SONG_TV_FEAT; ++i) {
            int d = s_feat[i] - g_song_tv_feat[v][i];
            if (d < 0) d = -d;
            if (d > maxdiff) maxdiff = d;
            if (d) ndiff++;
        }
        int conf = 0, cls = Classify(s_feat, &conf);
        ESP_LOGI(TAG, "TV[%d] feat int8 maxdiff=%d ndiff=%d/%d -> %s (conf %d/256)", v, maxdiff,
                 ndiff, SONG_TV_FEAT, cls >= 0 ? kClassNames[cls] : "?", conf);
        // Feature parity must be exact.
        if (maxdiff != 0) { ESP_LOGE(TAG, "TV[%d] feature parity FAILED (maxdiff=%d)", v, maxdiff); ok = false; }
        // The real-music vector must classify as music, or the model/feature path is broken.
        if (v == SONG_TV_MUSIC_IDX && cls != CLS_MUSIC) {
            ESP_LOGE(TAG, "TV[%d] music vector classified as %s, expected music", v,
                     cls >= 0 ? kClassNames[cls] : "?");
            ok = false;
        }
    }
    return ok;
}
#else
bool RunSelfTest() { return true; }  // self-test + embedded vectors compiled out
#endif

void Feed(const int16_t* samples, size_t count, int channels) {
    if (!s_ring || !s_ring_mux) return;
    if (channels < 1) channels = 1;
    // The source may be interleaved (e.g. CoreS3 captures mic + AEC reference, so
    // input_channels()==2). Keep only channel 0 (the mic) so the ring is always 16 kHz
    // mono, matching the training pipeline. No allocation; runs on the audio task.
    const size_t n = count / (size_t)channels;
    if (xSemaphoreTake(s_ring_mux, 0) != pdTRUE) return;  // never block the audio task
    for (size_t i = 0; i < n; ++i) {
        s_ring[s_ring_wpos] = samples[i * (size_t)channels];
        s_ring_wpos = (s_ring_wpos + 1) % kRingCap;
        if (s_ring_count < kRingCap) s_ring_count++;
    }
    s_ring_total += (uint32_t)n;  // lets the detector tell fresh audio from a stalled feed
    xSemaphoreGive(s_ring_mux);
}

// Capture the actual resume boundary under the same lock as Feed(). A pause and
// resume can both occur between two detector polls.
static uint32_t s_session = 0;
static uint32_t s_resume_total = 0;

void SetActive(bool active) {
    if (active == s_active.load()) return;
    if (!s_ring_mux) { s_active.store(active); return; }
    xSemaphoreTake(s_ring_mux, portMAX_DELAY);
    if (active) {
        ++s_session;
        s_resume_total = s_ring_total;
    } else {
        s_want_dance.store(false);
    }
    s_active.store(active);
    xSemaphoreGive(s_ring_mux);
}

// Copy the latest 1 s of audio (oldest..newest) into s_window. Returns false if <1s buffered.
// Also reports the running total of samples ever Fed, so the caller can require fresh audio.
static bool SnapshotWindow(uint32_t* total_out, uint32_t* session = nullptr, uint32_t* resume = nullptr) {
    bool ok = false;
    xSemaphoreTake(s_ring_mux, portMAX_DELAY);
    if (s_active.load() && s_ring_count >= kRingCap) {
        int start = s_ring_wpos;  // oldest sample
        int first = kRingCap - start;
        memcpy(s_window, &s_ring[start], first * sizeof(int16_t));
        memcpy(&s_window[first], &s_ring[0], start * sizeof(int16_t));
        ok = true;
    }
    if (total_out) *total_out = s_ring_total;
    if (session) *session = s_session;
    if (resume) *resume = s_resume_total;
    xSemaphoreGive(s_ring_mux);
    return ok;
}

static void DetectorTask(void*) {
    int votes_ring[kVoteWin] = {0};
    int vi = 0;
    int64_t last_dance_ms = -kCooldownMs;
    // s_ring_total as of the last window we let vote (or the last resume). A window votes only
    // once at least kMinFreshSamples of new audio have arrived past this mark, so a stalled
    // feed and the first poll after a resume can't vote on buffered or replayed samples.
    uint32_t last_total = 0;
    uint32_t last_session = 0;
    auto clear_votes = [&]() { for (int i = 0; i < kVoteWin; ++i) votes_ring[i] = 0; vi = 0; };
    ESP_LOGI(TAG, "detector task running on core %d", xPortGetCoreID());
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(kPeriodMs));
        if (!s_active.load()) continue;
        uint32_t total, session, resume;
        if (!SnapshotWindow(&total, &session, &resume)) continue;
        if (session != last_session) {
            clear_votes();
            last_total = resume;
            last_session = session;
        }
        // A vote must be backed by genuinely new audio. If fewer than kMinFreshSamples arrived
        // since the last counted window, the ring is just replaying buffered samples (stalled
        // feed, or the first poll after a resume), so skip the window and clear the history.
        if ((total - last_total) < kMinFreshSamples) { clear_votes(); continue; }
        last_total = total;
        if (!ExtractFeatures(s_window, s_feat)) continue;

#if CONFIG_STACKCHAN_SONG_RECORD
        // Stream the feature map for training-data capture (see Kconfig help).
        {
            const int n = SONG_N_FRAMES * SONG_N_MELS;
            printf("SFEAT ");
            for (int i = 0; i < n; ++i) printf("%d,", (int)s_feat[i]);
            printf("\n");
        }
#endif

        // Window RMS (raw int16 level) for the energy gate.
        int64_t acc = 0;
        for (int i = 0; i < SONG_WINDOW_SAMPLES; ++i) {
            int32_t v = s_window[i];
            acc += (int64_t)v * v;
        }
        int rms = (int)sqrt((double)acc / SONG_WINDOW_SAMPLES);
        bool loud = rms >= kMinRms;

        int conf = 0;
        int cls = Classify(s_feat, &conf);
        // A failed Invoke leaves the output tensor holding the PREVIOUS window's
        // scores; skip the vote entirely so a dropped inference can't re-count it.
        if (cls < 0) continue;
        int cm = (int)s_output->data.int8[CLS_MUSIC] + 128;   // music score 0..256
        int cs = (int)s_output->data.int8[CLS_SPEECH] + 128;  // speech score 0..256

        // Music-ish = loud enough AND scores as music above the speech class (so loud
        // conversation, which scores high on speech, never counts as music).
        votes_ring[vi] = (loud && cm >= kMusicScore && cm > cs) ? 1 : 0;
        vi = (vi + 1) % kVoteWin;
        int votes = 0;
        for (int i = 0; i < kVoteWin; ++i) votes += votes_ring[i];

        // Per-window verdict at debug level (enable the "SongDet" tag to tune thresholds).
        ESP_LOGD(TAG, "win=%-6s music=%3d rms=%4d%s votes=%d/%d",
                 cls >= 0 ? kClassNames[cls] : "?", cm, rms, loud ? " " : "(q)", votes, kVoteWin);

        int64_t now = esp_timer_get_time() / 1000;
        if (votes >= kVotesToFire && (now - last_dance_ms) >= kCooldownMs) {
            // An inference may have crossed a pause. Publish only for the same session.
            xSemaphoreTake(s_ring_mux, portMAX_DELAY);
            const bool valid = s_active.load() && session == s_session;
            if (valid) s_want_dance.store(true);
            xSemaphoreGive(s_ring_mux);
            if (!valid) continue;
            ESP_LOGI(TAG, "music detected (%d/%d windows) -> dance", votes, kVoteWin);
            last_dance_ms = now;
            for (int i = 0; i < kVoteWin; ++i) votes_ring[i] = 0;  // reset after firing
        }
    }
}

void PollDanceTrigger() {
    using namespace stackchan;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);

    // Remove the notes overlay once the dance window elapses.
    if (s_notes_until && now >= s_notes_until) {
        ShowMusicNotes(false);
        s_notes_until = 0;
    }

    if (!s_want_dance.exchange(false)) return;

    // Build a lively routine and launch it.
    animation::KeyframeSequence seq;
    auto add = [&](const animation::KeyframeSequence& s) {
        seq.insert(seq.end(), s.begin(), s.end());
    };
    add(DanceModifier::Happy);
    add(DanceModifier::Happy);
    auto& stackchan = GetStackChan();
    // DanceModifier calls requestDestroy() when its timeline finishes, and the cooldown is
    // longer than a dance, so there is never an overlapping dance to cancel. Do NOT persist
    // the pool slot id: ObjectPool reuses ids after cleanup, so a stored id could later
    // remove an unrelated modifier (e.g. Blink/Speaking) that took the slot.
    stackchan.addModifier(std::make_unique<DanceModifier>(std::move(seq)));

    // Grin for the whole dance (auto-reverts), and pop up music notes on screen.
    stackchan.addModifier(std::make_unique<TimedEmotionModifier>(avatar::Emotion::Happy, kDanceMs));
    ShowMusicNotes(true);
    s_notes_until = now + kDanceMs;
}

void Start() {
    ESP_LOGI(TAG, "starting song detector (min_rms=%d)", kMinRms);
    if (!BuildInterpreter()) { ESP_LOGE(TAG, "interpreter init failed; detector disabled"); return; }

    s_ring_mux = xSemaphoreCreateMutex();
    s_ring = (int16_t*)heap_caps_malloc(kRingCap * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_window = (int16_t*)heap_caps_malloc(kRingCap * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_feat = (int8_t*)heap_caps_malloc(SONG_N_FRAMES * SONG_N_MELS, MALLOC_CAP_SPIRAM);
    if (!s_ring_mux || !s_ring || !s_window || !s_feat) {
        ESP_LOGE(TAG, "buffer alloc failed; detector disabled");
        return;
    }

    if (!RunSelfTest()) {
        ESP_LOGE(TAG, "self-test FAILED: feature extractor or model mismatch; detector disabled");
        return;
    }

    // Low priority, pinned to core 1 (APP_CPU) so it never starves audio/main.
    // Small internal stack (all scratch is PSRAM) to minimize internal-RAM pressure.
    xTaskCreatePinnedToCore(DetectorTask, "song_det", 4096, nullptr, 1, nullptr, 1);
}

}  // namespace song

#endif  // CONFIG_STACKCHAN_SONG_DETECTOR
