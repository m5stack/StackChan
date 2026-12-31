"""Fine-tune the trained classifier on REAL device-captured feature windows.

Mixes the augmented MUSAN training set with the robot's own mic features (upweighted,
with light noise), fine-tunes from artifacts/model.keras, and re-exports the int8 model.
Device .npz files are produced by scratchpad/rec_parse.py (X = standardized log-mel float).

Usage: python finetune_dev.py <music_dev.npz> <room_dev.npz> [more.npz ...]
"""
import os, sys, json
import numpy as np
import tensorflow as tf
import config as C

tf.random.set_seed(C.RANDOM_SEED)
rng = np.random.default_rng(C.RANDOM_SEED)

DEV_UPWEIGHT = 40      # replicate device samples to give them real weight vs 54k MUSAN
DEV_VAL_FRAC = 0.2     # hold out some device windows to measure real-domain accuracy
NOISE_STD = 0.05       # light feature noise on replicated device copies (regularization)
EPOCHS = 25
LR = 3e-4


def to_c_array(data, var):
    lines = [f"const unsigned char {var}[] = {{"]
    for i in range(0, len(data), 12):
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i:i+12]) + ",")
    lines.append("};")
    lines.append(f"const unsigned int {var}_len = {len(data)};")
    return "\n".join(lines)


def load_dev(paths):
    Xs, ys = [], []
    for p in paths:
        d = np.load(p)
        X = d["X"].astype(np.float32)
        if X.ndim == 3:
            X = X[..., None]            # (N,49,32) -> (N,49,32,1)
        Xs.append(X); ys.append(d["y"].astype(np.int64))
        print(f"  dev {os.path.basename(p)}: {X.shape} label(s) {np.unique(d['y'])}")
    return np.concatenate(Xs), np.concatenate(ys)


def main():
    dev_paths = sys.argv[1:]
    assert dev_paths, "pass device .npz files"

    Xtr = np.load(os.path.join(C.FEATURES_DIR, "train.npz"))["X"].astype(np.float32)
    ytr = np.load(os.path.join(C.FEATURES_DIR, "train.npz"))["y"].astype(np.int64)
    Xva = np.load(os.path.join(C.FEATURES_DIR, "val.npz"))["X"].astype(np.float32)
    yva = np.load(os.path.join(C.FEATURES_DIR, "val.npz"))["y"].astype(np.int64)
    print("MUSAN train", Xtr.shape, np.bincount(ytr), "val", Xva.shape, np.bincount(yva))

    print("device data:")
    Xdev, ydev = load_dev(dev_paths)
    # stratified device train/val split
    idx = rng.permutation(len(Xdev))
    Xdev, ydev = Xdev[idx], ydev[idx]
    nval = max(1, int(len(Xdev) * DEV_VAL_FRAC))
    Xdv, ydv = Xdev[:nval], ydev[:nval]            # device val
    Xdt, ydt = Xdev[nval:], ydev[nval:]            # device train
    print(f"device total {len(Xdev)} -> train {len(Xdt)} val {len(Xdv)}  "
          f"(music={int((ydev==0).sum())} other={int((ydev==2).sum())} speech={int((ydev==1).sum())})")

    # upweight device train with light noise on copies
    Xdt_up = np.repeat(Xdt, DEV_UPWEIGHT, axis=0)
    ydt_up = np.repeat(ydt, DEV_UPWEIGHT, axis=0)
    Xdt_up = Xdt_up + rng.normal(0, NOISE_STD, Xdt_up.shape).astype(np.float32)

    Xtr_mix = np.concatenate([Xtr, Xdt_up])
    ytr_mix = np.concatenate([ytr, ydt_up])
    p = rng.permutation(len(Xtr_mix))
    Xtr_mix, ytr_mix = Xtr_mix[p], ytr_mix[p]
    print("mixed train", Xtr_mix.shape, np.bincount(ytr_mix), f"(device upweighted x{DEV_UPWEIGHT})")

    # validation: MUSAN val + device val (device replicated so it influences monitoring)
    Xva_mix = np.concatenate([Xva, np.repeat(Xdv, 20, axis=0)])
    yva_mix = np.concatenate([yva, np.repeat(ydv, 20, axis=0)])

    model = tf.keras.models.load_model(os.path.join(C.ARTIFACTS_DIR, "model.keras"))
    model.compile(optimizer=tf.keras.optimizers.Adam(LR),
                  loss="sparse_categorical_crossentropy", metrics=["accuracy"])
    cbs = [
        tf.keras.callbacks.EarlyStopping(patience=6, restore_best_weights=True, monitor="val_accuracy"),
        tf.keras.callbacks.ReduceLROnPlateau(patience=3, factor=0.5, monitor="val_loss"),
    ]
    model.fit(Xtr_mix, ytr_mix, validation_data=(Xva_mix, yva_mix),
              epochs=EPOCHS, batch_size=128, callbacks=cbs, verbose=2)

    # --- report on each domain separately ---
    musan_acc = model.evaluate(Xva, yva, verbose=0)[1]
    print(f"\nMUSAN val accuracy: {musan_acc:.4f}")
    dpred = model.predict(Xdv, verbose=0).argmax(1)
    dcm = tf.math.confusion_matrix(ydv, dpred, num_classes=C.N_CLASSES).numpy()
    print("DEVICE val confusion (rows=true music/speech/other):\n", dcm)
    mrec = dcm[0, 0] / max(1, dcm[0].sum())
    print(f"DEVICE music recall: {mrec:.3f}  (n_music_val={int(dcm[0].sum())})")

    model.save(os.path.join(C.ARTIFACTS_DIR, "model.keras"))

    # ---- int8 quantization; representative set INCLUDES device windows ----
    rep_pool = np.concatenate([Xtr[rng.choice(len(Xtr), 300, replace=False)], Xdev])
    def rep():
        for x in rep_pool:
            yield [x[None].astype(np.float32)]
    conv = tf.lite.TFLiteConverter.from_keras_model(model)
    conv.optimizations = [tf.lite.Optimize.DEFAULT]
    conv.representative_dataset = rep
    conv.target_spec.supported_ops = [tf.lite.OpsSet.TFLITE_BUILTINS_INT8]
    conv.inference_input_type = tf.int8
    conv.inference_output_type = tf.int8
    tfl = conv.convert()
    open(os.path.join(C.ARTIFACTS_DIR, "song_model_int8.tflite"), "wb").write(tfl)
    print("int8 tflite bytes:", len(tfl))

    interp = tf.lite.Interpreter(model_content=tfl); interp.allocate_tensors()
    ind, outd = interp.get_input_details()[0], interp.get_output_details()[0]
    in_scale, in_zp = ind["quantization"]; out_scale, out_zp = outd["quantization"]

    def run_int8(x):
        xi = np.clip(np.round(x / in_scale + in_zp), -128, 127).astype(np.int8)
        interp.set_tensor(ind["index"], xi[None]); interp.invoke()
        return interp.get_tensor(outd["index"])[0].argmax()
    # int8 device recall
    dc = sum(run_int8(Xdv[i]) == ydv[i] for i in range(len(Xdv)))
    print(f"int8 DEVICE val accuracy: {dc/len(Xdv):.4f}")
    mc = sum(run_int8(Xva[i]) == yva[i] for i in range(min(2000, len(yva))))
    print(f"int8 MUSAN val accuracy (first 2000): {mc/min(2000,len(yva)):.4f}")

    meta = {
        "classes": C.CLASSES, "sample_rate": C.SAMPLE_RATE,
        "window_samples": C.WINDOW_SAMPLES, "n_fft": C.N_FFT, "hop_length": C.HOP_LENGTH,
        "n_mels": C.N_MELS, "fmin": C.FMIN, "fmax": C.FMAX, "n_frames": C.N_FRAMES,
        "input_scale": float(in_scale), "input_zero_point": int(in_zp),
        "output_scale": float(out_scale), "output_zero_point": int(out_zp),
        "tflite_bytes": len(tfl),
    }
    json.dump(meta, open(os.path.join(C.ARTIFACTS_DIR, "model_meta.json"), "w"), indent=2)
    hdr = ("// Auto-generated by finetune_dev.py. int8 music/speech/other classifier.\n"
           "#pragma once\n" + to_c_array(tfl, "g_song_model"))
    open(os.path.join(C.ARTIFACTS_DIR, "song_model_data.h"), "w").write(hdr)
    print("wrote song_model_data.h + model_meta.json  (in_scale=%.6g zp=%d)" % (in_scale, in_zp))
    print("FT_DONE")


if __name__ == "__main__":
    main()
