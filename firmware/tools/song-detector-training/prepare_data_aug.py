"""Extract log-mel features from MUSAN WITH room/mic augmentation, to close the
gap between clean MUSAN audio and music played through a speaker into the robot's
mic (reverb, speaker/mic band-limiting, background noise, level variation).

Same output format as prepare_data.py (train.npz / val.npz). The log-mel step is
unchanged (so device feature parity still holds); only the raw waveform is
augmented before features are computed.
"""
import glob
import os
import random
import sys

import librosa
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import config as C

random.seed(C.RANDOM_SEED)
np.random.seed(C.RANDOM_SEED)

_noise_pool = []


def load_noise_pool(n=80):
    fs = glob.glob(os.path.join(C.MUSAN_DIR, "noise", "**", "*.wav"), recursive=True)
    random.shuffle(fs)
    for f in fs[:n]:
        try:
            y, _ = librosa.load(f, sr=C.SAMPLE_RATE, mono=True)
            if len(y) > C.WINDOW_SAMPLES:
                _noise_pool.append(y.astype(np.float32))
        except Exception:
            pass
    print(f"[noise pool] {len(_noise_pool)} clips")


def rand_rir():
    """Cheap synthetic room impulse: direct path + exponentially-decaying tail."""
    T = random.uniform(0.04, 0.22)
    L = max(2, int(T * C.SAMPLE_RATE))
    ir = (np.random.randn(L) * np.exp(-np.arange(L) / (0.3 * L + 1.0))).astype(np.float32)
    ir[0] = 1.0
    ir /= np.sqrt(np.sum(ir ** 2)) + 1e-8
    return ir


def bandlimit(y):
    """Crude band-pass to mimic a small speaker + the robot mic's response."""
    lo = random.uniform(80.0, 180.0)
    hi = random.uniform(5200.0, 7400.0)
    Y = np.fft.rfft(y)
    f = np.fft.rfftfreq(len(y), 1.0 / C.SAMPLE_RATE)
    mask = ((f >= lo) & (f <= hi)).astype(np.float32)
    return np.fft.irfft(Y * mask, n=len(y)).astype(np.float32)


def augment(y):
    x = y.astype(np.float32).copy()
    if random.random() < 0.7:  # reverb
        x = np.convolve(x, rand_rir())[: len(y)].astype(np.float32)
    if random.random() < 0.6:  # speaker/mic coloration
        x = bandlimit(x)
    if _noise_pool and random.random() < 0.7:  # additive room noise at moderate SNR
        nz = random.choice(_noise_pool)
        st = random.randint(0, len(nz) - C.WINDOW_SAMPLES)
        n = nz[st : st + C.WINDOW_SAMPLES]
        sp = np.sqrt(np.mean(x ** 2)) + 1e-8
        npw = np.sqrt(np.mean(n ** 2)) + 1e-8
        snr = random.uniform(6.0, 25.0)  # keep music recognizable
        x = x + (sp / (npw * (10 ** (snr / 20.0)))) * n
    x = x * (10 ** (random.uniform(-1.1, 0.0)))  # random gain -22..0 dB
    return x.astype(np.float32)


def logmel_window(y):
    mel = librosa.feature.melspectrogram(
        y=y, sr=C.SAMPLE_RATE, n_fft=C.N_FFT, hop_length=C.HOP_LENGTH,
        n_mels=C.N_MELS, fmin=C.FMIN, fmax=C.FMAX, power=2.0,
    )
    logm = librosa.power_to_db(mel, ref=1.0, top_db=80.0)
    logm = logm[:, : C.N_FRAMES].T
    if logm.shape[0] < C.N_FRAMES:
        logm = np.pad(logm, ((0, C.N_FRAMES - logm.shape[0]), (0, 0)), mode="edge")
    m, s = logm.mean(), logm.std()
    return ((logm - m) / (s + C.NORM_EPS)).astype(np.float32)


def windows_from_file(path, skip_silence, aug_prob):
    try:
        y, _ = librosa.load(path, sr=C.SAMPLE_RATE, mono=True)
    except Exception as e:
        print("  skip", os.path.basename(path), e)
        return
    for start in range(0, max(1, len(y) - C.WINDOW_SAMPLES + 1), C.HOP_SAMPLES):
        w = y[start : start + C.WINDOW_SAMPLES]
        if len(w) < C.WINDOW_SAMPLES:
            break
        if skip_silence and np.sqrt(np.mean(w ** 2)) < 1e-3:
            continue
        # ~80% augmented (room/mic), ~20% clean so MUSAN accuracy is preserved.
        if random.random() < aug_prob:
            w = augment(w)
        yield logmel_window(w)


def collect_class(folder, cls_idx, cap, aug_prob):
    files = glob.glob(os.path.join(C.MUSAN_DIR, folder, "**", "*.wav"), recursive=True)
    random.shuffle(files)
    skip_silence = folder in ("music", "speech")
    feats = []
    for f in files:
        for feat in windows_from_file(f, skip_silence, aug_prob):
            feats.append(feat)
            if len(feats) >= cap:
                break
        if len(feats) >= cap:
            break
    print(f"[{folder}] files={len(files)} windows={len(feats)} -> class {cls_idx}")
    return feats


def synth_quiet(n):
    out = []
    for _ in range(n):
        amp = 10 ** random.uniform(-4.0, -2.3)
        w = (np.random.randn(C.WINDOW_SAMPLES) * amp).astype(np.float32)
        out.append(logmel_window(w))
    print(f"[synth-quiet] windows={len(out)} -> class 2")
    return out


def main():
    if not os.path.isdir(C.MUSAN_DIR):
        print("MUSAN not found at", C.MUSAN_DIR)
        sys.exit(1)
    os.makedirs(C.FEATURES_DIR, exist_ok=True)
    load_noise_pool()

    X, y = [], []
    for folder, idx in C.MUSAN_FOLDER_TO_CLASS.items():
        # noise ('other') gets lighter augmentation (it's already background audio).
        aug_prob = 0.8 if folder in ("music", "speech") else 0.4
        feats = collect_class(folder, idx, C.MAX_WINDOWS_PER_CLASS, aug_prob)
        X += feats
        y += [idx] * len(feats)
    q = synth_quiet(C.MAX_WINDOWS_PER_CLASS // 5)
    X += q
    y += [2] * len(q)

    X = np.stack(X).astype(np.float32)[..., None]
    y = np.array(y, dtype=np.int32)
    print("total:", X.shape, "labels:", np.bincount(y))

    idx = np.arange(len(y))
    np.random.shuffle(idx)
    X, y = X[idx], y[idx]
    n_val = int(len(y) * C.VAL_FRACTION)
    np.savez_compressed(os.path.join(C.FEATURES_DIR, "val.npz"), X=X[:n_val], y=y[:n_val])
    np.savez_compressed(os.path.join(C.FEATURES_DIR, "train.npz"), X=X[n_val:], y=y[n_val:])
    print("saved train/val:", len(y) - n_val, n_val)


if __name__ == "__main__":
    main()
