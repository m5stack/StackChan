# Song-detector training pipeline

Trains the tiny int8 music/speech/other classifier used by the
[song-reactive dance](../../main/stackchan/song/README.md) feature, and exports the C
headers the firmware embeds. Also includes an optional workflow to fine-tune the model on
audio captured by your own robot, which noticeably improves real-world accuracy.

Everything is self-contained in this directory: `data/` and `artifacts/` are created here.

## Requirements

Python 3.11 with:

```
pip install -r requirements.txt
```

(TensorFlow, NumPy, librosa, soundfile; plus pyserial for the optional device capture.)

## 1. Get the dataset

Download [MUSAN](https://www.openslr.org/17/) and extract it to `data/musan/` so you have:

```
data/musan/music/   data/musan/speech/   data/musan/noise/
```

## 2. Extract features

```
python prepare_data_aug.py      # recommended: adds room reverb/band-limit/noise augmentation
# or: python prepare_data.py    # clean features, no augmentation
```

Writes `data/features/train.npz` and `val.npz` (1 s log-mel windows, 49×32, standardized).
The feature parameters in `config.py` are the contract with the device — they are
reproduced bit-for-bit in `main/stackchan/song/song_features.cpp`. **Do not change them**
without regenerating the headers (step 4) and reflashing.

## 3. Train

```
python train.py
```

Trains a small depthwise-separable CNN, full-int8 quantizes it, and writes to `artifacts/`:
`model.keras`, `song_model_int8.tflite`, `song_model_data.h`, `model_meta.json`.

## 4. Export device headers

```
python gen_device_features.py
```

Reproduces the librosa log-mel from primitives, checks it matches librosa (`PARITY_OK`),
and writes `artifacts/song_features_data.h` and `artifacts/song_test_vectors.h` using the
quant scale/zero-point from `model_meta.json`.

## 5. Install into the firmware

Copy the three generated headers into `main/stackchan/song/`:

```
song_model_data.h  song_features_data.h  song_test_vectors.h
```

> **Important:** add `alignas(16)` to the model array declaration in `song_model_data.h`:
> `alignas(16) const unsigned char g_song_model[] = {`.
> TFLite-Micro requires the model buffer to be 16-byte aligned; the generator emits a
> plain declaration.

Rebuild and flash. The boot self-test logs the feature parity and the model's verdict on
the embedded test vectors.

## Optional: adapt the model to your own room

A model trained on MUSAN generalizes only so far — your room acoustics and microphone are
unique. Fine-tuning on a few minutes of your robot's own mic audio takes recall from
"okay" to "great". This is the workflow that was used to validate the feature.

1. Build with `CONFIG_STACKCHAN_SONG_RECORD=y` (and `CONFIG_STACKCHAN_SONG_DETECTOR=y`),
   flash. The robot now prints each window's features as `SFEAT ...` lines over serial.
2. Capture ~3 minutes of **music** playing out loud near the robot:
   ```
   python device_capture/rec_capture.py <PORT> 180 music.txt
   ```
3. Capture ~3 minutes of a **quiet room** (talking/typing, no music):
   ```
   python device_capture/rec_capture.py <PORT> 180 room.txt
   ```
4. Parse to datasets (use the `input_scale`/`input_zero_point` from `model_meta.json`):
   ```
   python device_capture/rec_parse.py music.txt 0 music.npz <scale> <zp>
   python device_capture/rec_parse.py room.txt  2 room.npz  <scale> <zp>
   ```
5. Fine-tune (mixes your device audio with the MUSAN set, upweighted):
   ```
   python finetune_dev.py music.npz room.npz
   ```
   It reports your device music recall before/after and updates `artifacts/`.
6. Run `gen_device_features.py`, install the headers (step 5), rebuild **without**
   `CONFIG_STACKCHAN_SONG_RECORD`, and flash.
7. If it dances in a quiet room, raise `CONFIG_STACKCHAN_SONG_MIN_RMS`; if it ignores
   softer music, lower it.

## License note

MUSAN is distributed under CC BY 4.0. Models you train from it are yours; the corpus
itself is not redistributed here.
