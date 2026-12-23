"""Extract log-mel features from MUSAN into train/val arrays.

Walks musan/{music,speech,noise}, slices each file into 1 s windows, computes a
log-mel spectrogram, standardizes per window, and saves compressed .npz splits.
Also synthesizes quiet/low-noise windows into the 'other' class so the model
learns that a silent room is NOT music.
"""
import os, glob, random, sys
import numpy as np
import librosa
import config as C

random.seed(C.RANDOM_SEED)
np.random.seed(C.RANDOM_SEED)


def logmel_window(y):
    """y: float32 mono @16k, length WINDOW_SAMPLES -> (N_FRAMES, N_MELS) standardized."""
    mel = librosa.feature.melspectrogram(
        y=y, sr=C.SAMPLE_RATE, n_fft=C.N_FFT, hop_length=C.HOP_LENGTH,
        n_mels=C.N_MELS, fmin=C.FMIN, fmax=C.FMAX, power=2.0,
    )
    logm = librosa.power_to_db(mel, ref=1.0, top_db=80.0)   # (N_MELS, frames)
    logm = logm[:, :C.N_FRAMES].T                            # (N_FRAMES, N_MELS)
    if logm.shape[0] < C.N_FRAMES:                           # pad short tail
        logm = np.pad(logm, ((0, C.N_FRAMES - logm.shape[0]), (0, 0)), mode="edge")
    # per-window standardization (replicated on-device)
    m, s = logm.mean(), logm.std()
    return ((logm - m) / (s + C.NORM_EPS)).astype(np.float32)


def windows_from_file(path, skip_silence):
    try:
        y, _ = librosa.load(path, sr=C.SAMPLE_RATE, mono=True)
    except Exception as e:
        print("  skip", os.path.basename(path), e); return
    for start in range(0, max(1, len(y) - C.WINDOW_SAMPLES + 1), C.HOP_SAMPLES):
        w = y[start:start + C.WINDOW_SAMPLES]
        if len(w) < C.WINDOW_SAMPLES:
            break
        if skip_silence and np.sqrt(np.mean(w ** 2)) < 1e-3:
            continue  # drop silent chunks from music/speech so they aren't mislabeled
        yield logmel_window(w)


def collect_class(folder, cls_idx, cap):
    files = glob.glob(os.path.join(C.MUSAN_DIR, folder, "**", "*.wav"), recursive=True)
    random.shuffle(files)
    skip_silence = folder in ("music", "speech")
    feats = []
    for f in files:
        for feat in windows_from_file(f, skip_silence):
            feats.append(feat)
            if len(feats) >= cap:
                break
        if len(feats) >= cap:
            break
    print(f"[{folder}] files={len(files)} windows={len(feats)} -> class {cls_idx}")
    return feats


def synth_quiet(n):
    """Low-amplitude noise/near-silence windows for the 'other' class."""
    out = []
    for _ in range(n):
        amp = 10 ** random.uniform(-4.0, -2.3)       # very quiet
        w = (np.random.randn(C.WINDOW_SAMPLES) * amp).astype(np.float32)
        out.append(logmel_window(w))
    print(f"[synth-quiet] windows={len(out)} -> class 2")
    return out


def main():
    if not os.path.isdir(C.MUSAN_DIR):
        print("MUSAN not found at", C.MUSAN_DIR); sys.exit(1)
    os.makedirs(C.FEATURES_DIR, exist_ok=True)

    X, y = [], []
    # music (0), speech (1), noise (2)
    for folder, idx in C.MUSAN_FOLDER_TO_CLASS.items():
        feats = collect_class(folder, idx, C.MAX_WINDOWS_PER_CLASS)
        X += feats; y += [idx] * len(feats)
    # top up 'other' with quiet windows (~20% of the class cap)
    q = synth_quiet(C.MAX_WINDOWS_PER_CLASS // 5)
    X += q; y += [2] * len(q)

    X = np.stack(X).astype(np.float32)[..., None]   # (N, N_FRAMES, N_MELS, 1)
    y = np.array(y, dtype=np.int32)
    print("total:", X.shape, "labels:", np.bincount(y))

    idx = np.arange(len(y)); np.random.shuffle(idx)
    X, y = X[idx], y[idx]
    n_val = int(len(y) * C.VAL_FRACTION)
    np.savez_compressed(os.path.join(C.FEATURES_DIR, "val.npz"), X=X[:n_val], y=y[:n_val])
    np.savez_compressed(os.path.join(C.FEATURES_DIR, "train.npz"), X=X[n_val:], y=y[n_val:])
    print("saved train/val to", C.FEATURES_DIR, "val:", n_val, "train:", len(y) - n_val)


if __name__ == "__main__":
    main()
