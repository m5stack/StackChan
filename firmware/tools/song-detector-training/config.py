"""Shared config for the song/music detector.

CRITICAL: these feature parameters must be replicated EXACTLY in the on-device
(ESP32-S3) feature extraction, or the model sees different inputs than it trained on.
"""

# --- Audio ---
SAMPLE_RATE = 16000          # Hz, matches the device mic capture
WINDOW_SEC = 1.0             # classify on 1-second windows
WINDOW_SAMPLES = int(SAMPLE_RATE * WINDOW_SEC)  # 16000
HOP_SEC = 0.5                # stride between training windows (overlap for more samples)
HOP_SAMPLES = int(SAMPLE_RATE * HOP_SEC)

# --- Log-mel spectrogram ---
N_FFT = 512                  # 32 ms frame
HOP_LENGTH = 320             # 20 ms hop  -> 49 frames per 1 s window
N_MELS = 32
FMIN = 20
FMAX = 8000                  # Nyquist at 16 kHz
# frames = 1 + floor((WINDOW_SAMPLES - N_FFT) / HOP_LENGTH)
N_FRAMES = 1 + (WINDOW_SAMPLES - N_FFT) // HOP_LENGTH   # 49

# --- Classes ---
CLASSES = ["music", "speech", "other"]   # 0, 1, 2
N_CLASSES = len(CLASSES)
# MUSAN top-level folders -> our class index
MUSAN_FOLDER_TO_CLASS = {"music": 0, "speech": 1, "noise": 2}

# --- Dataset sizing (balance + keep it manageable) ---
MAX_WINDOWS_PER_CLASS = 20000
VAL_FRACTION = 0.15
RANDOM_SEED = 1337

# --- Normalization ---
# Per-window standardization (subtract mean, divide by std) is trivial to replicate
# on-device and is robust to mic gain differences.
NORM_EPS = 1e-5

# --- Paths ---
import os
# This tool is self-contained: data/ and artifacts/ live next to these scripts.
PROJECT_DIR = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(PROJECT_DIR, "data")
MUSAN_DIR = os.path.join(DATA_DIR, "musan")
FEATURES_DIR = os.path.join(DATA_DIR, "features")
ARTIFACTS_DIR = os.path.join(PROJECT_DIR, "artifacts")
