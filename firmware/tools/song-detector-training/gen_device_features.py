"""Phase 2: reproduce librosa's log-mel from primitives, verify parity, and export
C constants + device test vectors.

The on-device extractor must match training (prepare_data.logmel_window) exactly.
Training uses librosa.feature.melspectrogram defaults: center=True (reflect pad
n_fft//2), periodic Hann, power=2.0, slaney mel (htk=False, norm='slaney'),
then power_to_db(ref=1.0, top_db=80), take first N_FRAMES, standardize per window.

Strategy: re-implement that pipeline with numpy primitives using ONLY things that
port to C (an explicit Hann window, an explicit mel filterbank matrix, an rFFT).
Assert it matches librosa to a tiny tolerance. Then emit:
  - song_features_data.h : Hann window + mel filterbank as C arrays
  - song_test_vectors.h  : a few input windows + expected int8 feature maps
"""
import json
import os
import sys

import numpy as np
import librosa
import scipy.signal

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import config as C

ART = C.ARTIFACTS_DIR
META = json.load(open(os.path.join(ART, "model_meta.json")))
IN_SCALE = META["input_scale"]
IN_ZP = META["input_zero_point"]

N_BINS = C.N_FFT // 2 + 1  # 257
PAD = C.N_FFT // 2          # 256 (center=True)

# --- Constants we will also embed in C ---
HANN = scipy.signal.get_window("hann", C.N_FFT, fftbins=True).astype(np.float64)  # periodic
MELFB = librosa.filters.mel(
    sr=C.SAMPLE_RATE, n_fft=C.N_FFT, n_mels=C.N_MELS,
    fmin=C.FMIN, fmax=C.FMAX, htk=False, norm="slaney",
).astype(np.float64)  # (N_MELS, N_BINS)


def logmel_ours(y):
    """From-scratch log-mel matching librosa, using only C-portable ops."""
    y = y.astype(np.float64)
    yp = np.pad(y, (PAD, PAD), mode="constant")          # center=True, librosa 0.11 pad_mode='constant'
    n_frames_full = 1 + (len(yp) - C.N_FFT) // C.HOP_LENGTH
    mel = np.empty((C.N_MELS, n_frames_full), dtype=np.float64)
    for t in range(n_frames_full):
        frame = yp[t * C.HOP_LENGTH : t * C.HOP_LENGTH + C.N_FFT] * HANN
        spec = np.fft.rfft(frame, n=C.N_FFT)             # (N_BINS,)
        power = (spec.real ** 2 + spec.imag ** 2)        # power=2.0
        mel[:, t] = MELFB @ power
    # power_to_db(ref=1.0, top_db=80): 10*log10(max(mel,amin)) clamped to max-80
    amin = 1e-10
    logm = 10.0 * np.log10(np.maximum(mel, amin))
    logm = np.maximum(logm, logm.max() - 80.0)
    logm = logm[:, : C.N_FRAMES].T                        # (N_FRAMES, N_MELS)
    m, s = logm.mean(), logm.std()
    return ((logm - m) / (s + C.NORM_EPS)).astype(np.float32)


def logmel_librosa(y):
    """Exactly prepare_data.logmel_window."""
    mel = librosa.feature.melspectrogram(
        y=y.astype(np.float32), sr=C.SAMPLE_RATE, n_fft=C.N_FFT, hop_length=C.HOP_LENGTH,
        n_mels=C.N_MELS, fmin=C.FMIN, fmax=C.FMAX, power=2.0,
    )
    logm = librosa.power_to_db(mel, ref=1.0, top_db=80.0)
    logm = logm[:, : C.N_FRAMES].T
    if logm.shape[0] < C.N_FRAMES:
        logm = np.pad(logm, ((0, C.N_FRAMES - logm.shape[0]), (0, 0)), mode="edge")
    m, s = logm.mean(), logm.std()
    return ((logm - m) / (s + C.NORM_EPS)).astype(np.float32)


def quantize_int8(feat):
    q = np.round(feat / IN_SCALE + IN_ZP)
    return np.clip(q, -128, 127).astype(np.int8)


def c_float_array(name, arr):
    flat = arr.reshape(-1)
    lines = [f"static const float {name}[{flat.size}] = {{"]
    for i in range(0, flat.size, 8):
        chunk = ", ".join(f"{v:.8e}f" for v in flat[i : i + 8])
        lines.append("  " + chunk + ",")
    lines.append("};")
    return "\n".join(lines)


def main():
    rng = np.random.default_rng(0)
    # Parity check on varied signals: noise, tones, silence, a real MUSAN file if present.
    sigs = []
    sigs.append(rng.standard_normal(C.WINDOW_SAMPLES).astype(np.float32) * 0.1)
    t = np.arange(C.WINDOW_SAMPLES) / C.SAMPLE_RATE
    sigs.append((0.3 * np.sin(2 * np.pi * 440 * t)).astype(np.float32))
    sigs.append((0.2 * (np.sin(2 * np.pi * 220 * t) + np.sin(2 * np.pi * 880 * t))).astype(np.float32))
    sigs.append((rng.standard_normal(C.WINDOW_SAMPLES).astype(np.float32) * 1e-4))  # near silence

    music_dir = os.path.join(C.MUSAN_DIR, "music")
    # Embed the test vector from a specific US Public Domain MUSAN track so no
    # copyleft/attribution-encumbered audio is redistributed in the repo or binary
    # (see firmware/main/stackchan/song/NOTICE). Fail rather than silently fall back
    # to arbitrary (possibly non-PD) MUSAN audio.
    pd_track = os.path.join(music_dir, "hd-classical", "music-hd-0044.wav")
    if not os.path.isfile(pd_track):
        raise SystemExit(
            f"Public Domain test track not found: {pd_track}\n"
            "Install MUSAN (https://www.openslr.org/17/) so the self-test vector uses the "
            "Public Domain track documented in song/NOTICE. Refusing to fall back to "
            "arbitrary MUSAN audio for licensing reasons."
        )
    real, best_rms = None, 0.0
    y, _ = librosa.load(pd_track, sr=C.SAMPLE_RATE, mono=True)
    # Pick the LOUDEST 1 s window: a track's first seconds are often silent, so the
    # test vector must be an audibly-playing window (RMS, not position).
    for s in range(0, len(y) - C.WINDOW_SAMPLES + 1, C.HOP_SAMPLES):
        w = y[s : s + C.WINDOW_SAMPLES]
        rms = float(np.sqrt(np.mean(w.astype(np.float64) ** 2)))
        if rms > best_rms:
            best_rms, real = rms, w.astype(np.float32)
    assert real is not None, f"{pd_track} is shorter than one analysis window"
    sigs.append(real)
    print(f"real music test window: float RMS={best_rms:.4f}")

    max_diff = 0.0
    for i, y in enumerate(sigs):
        a = logmel_ours(y)
        b = logmel_librosa(y)
        d = float(np.max(np.abs(a - b)))
        max_diff = max(max_diff, d)
        qa, qb = quantize_int8(a), quantize_int8(b)
        qd = int(np.max(np.abs(qa.astype(int) - qb.astype(int))))
        print(f"sig[{i}] max|ours-librosa|={d:.4e}  int8 max diff={qd}")
    print(f"\nOVERALL max abs diff (standardized) = {max_diff:.4e}")
    assert max_diff < 1e-2, "parity FAILED - ours does not match librosa"
    print("PARITY_OK")

    # --- Export C constants ---
    hdr = os.path.join(ART, "song_features_data.h")
    with open(hdr, "w") as f:
        f.write("// Auto-generated by gen_device_features.py. Hann window + slaney mel\n")
        f.write("// filterbank matching librosa, for on-device log-mel parity.\n")
        f.write("#pragma once\n")
        f.write(f"#define SONG_N_FFT {C.N_FFT}\n")
        f.write(f"#define SONG_N_BINS {N_BINS}\n")
        f.write(f"#define SONG_N_MELS {C.N_MELS}\n")
        f.write(f"#define SONG_HOP {C.HOP_LENGTH}\n")
        f.write(f"#define SONG_N_FRAMES {C.N_FRAMES}\n")
        f.write(f"#define SONG_WINDOW_SAMPLES {C.WINDOW_SAMPLES}\n")
        f.write(f"#define SONG_PAD {PAD}\n")
        f.write(f"#define SONG_IN_SCALE {IN_SCALE:.10e}f\n")
        f.write(f"#define SONG_IN_ZP {IN_ZP}\n\n")
        f.write(c_float_array("g_song_hann", HANN.astype(np.float32)) + "\n\n")
        # mel filterbank, row-major (N_MELS x N_BINS)
        f.write(c_float_array("g_song_melfb", MELFB.astype(np.float32)) + "\n")
    print("wrote", hdr)

    # --- Export test vectors for on-device verification ---
    tv = os.path.join(ART, "song_test_vectors.h")
    picks = [1, 2] + ([len(sigs) - 1] if real is not None else [])  # tone, chord, real music
    with open(tv, "w") as f:
        f.write("// Auto-generated. Input windows + expected int8 feature maps (librosa).\n")
        f.write("#pragma once\n")
        f.write(f"#define SONG_TV_COUNT {len(picks)}\n")
        f.write(f"#define SONG_TV_SAMPLES {C.WINDOW_SAMPLES}\n")
        f.write(f"#define SONG_TV_FEAT {C.N_FRAMES * C.N_MELS}\n")
        # Index of the real-music vector (the self-test asserts it classifies as music),
        # or -1 if no MUSAN music was available at generation time.
        f.write(f"#define SONG_TV_MUSIC_IDX {len(picks) - 1 if real is not None else -1}\n\n")
        for k, idx in enumerate(picks):
            y = sigs[idx]
            pcm = np.clip(np.round(y * 32767.0), -32768, 32767).astype(np.int16)
            feat_q = quantize_int8(logmel_librosa((pcm.astype(np.float32)) / 32768.0))
            f.write(f"static const short g_song_tv_pcm_{k}[{pcm.size}] = {{\n")
            for i in range(0, pcm.size, 16):
                f.write("  " + ", ".join(str(int(v)) for v in pcm[i : i + 16]) + ",\n")
            f.write("};\n")
            ff = feat_q.reshape(-1)
            f.write(f"static const signed char g_song_tv_feat_{k}[{ff.size}] = {{\n")
            for i in range(0, ff.size, 24):
                f.write("  " + ", ".join(str(int(v)) for v in ff[i : i + 24]) + ",\n")
            f.write("};\n\n")
        f.write("static const short* const g_song_tv_pcm[SONG_TV_COUNT] = {"
                + ", ".join(f"g_song_tv_pcm_{k}" for k in range(len(picks))) + "};\n")
        f.write("static const signed char* const g_song_tv_feat[SONG_TV_COUNT] = {"
                + ", ".join(f"g_song_tv_feat_{k}" for k in range(len(picks))) + "};\n")
    print("wrote", tv)


if __name__ == "__main__":
    main()
