# Song-Reactive Dance

An opt-in feature that makes StackChan **dance when it hears music**. A tiny on-device
neural network listens to the microphone, and when it's confident music is playing,
StackChan breaks into a happy dance with music notes on screen.

No cloud, no extra hardware — ~200 KB of flash (linked TFLite-Micro code + the 26 KB int8
model + feature tables) and a low-priority task on core 1. The optional boot self-test adds
~100 KB of embedded test vectors.

## Enabling

It's **off by default**. Enable it in `menuconfig`:

```
Component config  ->  StackChan Song-Reactive Dance
    [*] Enable song-reactive dance (listen for music and dance)
    (800) Music energy gate (raw int16 RMS)
```

or in `sdkconfig.defaults.local`:

```
CONFIG_STACKCHAN_SONG_DETECTOR=y
CONFIG_STACKCHAN_SONG_MIN_RMS=800
```

When disabled, none of this feature's code is compiled and `esp-tflite-micro` is **not
linked into the firmware** — the public API becomes inline no-ops and the component
contributes no code to the image (it may still be fetched and built as an unused static
library, since the component manager resolves it unconditionally).

An optional development self-test (`CONFIG_STACKCHAN_SONG_SELFTEST`, default off) embeds
~100 KB of test vectors and checks on boot that the on-device feature extractor matches the
PC pipeline bit-for-bit and that the model still classifies music correctly. The one embedded
music sample is a 1-second US Public Domain excerpt from MUSAN; see [`NOTICE`](NOTICE).

## How it works

```
mic PCM (16 kHz mono)
   │  song::Feed()  ← tapped from xiaozhi's audio input task (see patches/)
   ▼
1 s ring buffer ──► log-mel spectrogram (49×32, int8)   [song_features.cpp]
   │                   • bit-matched to the PC training pipeline
   ▼
int8 CNN (TFLite-Micro, ~26 KB)  →  music / speech / other   [song_detector.cpp]
   │
   ▼
energy gate + sliding-window vote  →  dance + happy face + music notes
```

- **Feature extraction** (`song_features.cpp`) reproduces librosa's log-mel exactly
  (512-pt FFT, 32 mels, per-window standardization). Parity with the training pipeline
  is verified bit-for-bit (`gen_device_features.py` reports `PARITY_OK`; the optional boot
  self-test re-checks it on-device against embedded test vectors).
- **Model** (`song_model_data.h`) is a small depthwise-separable CNN, full-int8 quantized
  (26 KB). It runs on core 1 at low priority; all scratch lives in PSRAM so the voice
  assistant's internal RAM (TLS, Opus) is untouched. See [Model & training](#model--training).
- **Never fights the voice assistant** — the detector pauses entirely while a conversation
  is active (xiaozhi not idle) and runs at the lowest task priority, so the FFT + inference
  never contend with Opus decode / audio playback for CPU or PSRAM bandwidth.
- **Energy gate** — per-window standardization amplifies a quiet room's mic noise into a
  music-like spectrum, so a window only counts if its raw RMS clears
  `CONFIG_STACKCHAN_SONG_MIN_RMS` *and* the model scores it as music. This is the single
  most important knob for avoiding false triggers; see its Kconfig help to calibrate.
- **Vote trigger** — music is detected intermittently, so instead of requiring consecutive
  hits, it fires when ≥3 of the last 6 windows (≈3 s) are *music-ish*, then cools down 15 s.
  A window is music-ish only if it clears the energy gate **and** the model scores music
  above the speech class — so loud conversation (which scores high on speech) never counts.

To watch the live per-window verdicts (for tuning), raise the `SongDet` log tag to DEBUG.

## Model & training

The classifier is trained in **TensorFlow / Keras** and converted to **full-integer int8
TFLite**, then run on-device with **TFLite-Micro**.

**Input / feature pipeline** (identical on PC and device — this parity is enforced):

| Stage | Value |
|---|---|
| Sample rate | 16 kHz mono |
| Window | 1 s (16 000 samples), classified every 500 ms from a ring buffer |
| STFT | `n_fft = 512` (32 ms), `hop = 320` (20 ms) → **49 frames** |
| Mel filterbank | 32 mels, `fmin = 20 Hz`, `fmax = 8 kHz` → feature **(49, 32)** |
| Normalization | per-window standardization (subtract mean, divide by std, `eps = 1e-5`) |
| Classes | `music`, `speech`, `other` (mapped from MUSAN music / speech / noise) |

**Architecture** — a MobileNet-style depthwise-separable CNN:
`Conv2D(16, stride 2)` → 4× depthwise-separable blocks (32, 32, 64, 64; strides 2/1/2/1)
→ `GlobalAveragePooling` → `Dropout(0.2)` → `Dense(3, softmax)`. BatchNorm + ReLU throughout.

**Quantization** — `TFLiteConverter` with `Optimize.DEFAULT`, `TFLITE_BUILTINS_INT8`, int8
input *and* output, calibrated on a 400-window representative dataset. Result: **26 312 bytes**.
Input quant `scale = 0.05789, zero_point = 28`; output `scale = 1/256, zero_point = -128`.
On-device inference uses a `MicroMutableOpResolver` with 5 ops (Conv2D, DepthwiseConv2D,
FullyConnected, Mean, Softmax) and a 64 KB PSRAM tensor arena. An optional boot self-test
(`CONFIG_STACKCHAN_SONG_SELFTEST`) re-runs the feature extractor + model against embedded
test vectors to guarantee PC↔device parity.

**Weights** — the shipped model is trained on the [MUSAN](https://www.openslr.org/17/) corpus
with room augmentation (reverb, band-limiting, additive noise). The full training artifacts
(`.keras`, int8 `.tflite`, `model_meta.json`) and a model card are published on Hugging Face:
**[Rahuladitya/stack-chan-song-detector](https://huggingface.co/Rahuladitya/stack-chan-song-detector)**.

### Adapting it to your room

MUSAN + augmentation generalizes reasonably, but every room and microphone differs. For the
best results you can **fine-tune on a couple of minutes of audio captured by your own robot** —
this took recall from ~8 % to ~82 % on the author's unit. The full dataset-prep, training, and
on-device capture + fine-tune workflow lives in
[`firmware/tools/song-detector-training/`](../../../tools/song-detector-training/README.md).

## Files

| File | Purpose |
|---|---|
| `song_detector.cpp/.h` | Interpreter, mic ring buffer, detector task, trigger + dance FX |
| `song_features.cpp/.h` | Log-mel feature extraction (librosa-parity) |
| `song_model_data.h` | Int8 TFLite model (C array) |
| `song_features_data.h` | Hann window + mel filterbank + feature params + quant scale/zp |
| `song_test_vectors.h` | Embedded signals + expected features for the boot self-test |
| `NOTICE` | Attribution for the Public Domain MUSAN audio embedded in the self-test |

The three generated headers are produced by the training tools; do not edit by hand.
