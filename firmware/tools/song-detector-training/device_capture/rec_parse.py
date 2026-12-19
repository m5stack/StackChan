import sys, re, numpy as np

infile  = sys.argv[1]
label   = int(sys.argv[2])                       # 0=music 1=speech 2=other
outfile = sys.argv[3]
# Defaults match the shipped model header (song_features_data.h). If you retrain,
# pass the new scale/zp as argv[4]/argv[5] or read them from artifacts/model_meta.json.
scale   = float(sys.argv[4]) if len(sys.argv) > 4 else 0.057892151176929474  # SONG_IN_SCALE
zp      = int(sys.argv[5])   if len(sys.argv) > 5 else 28                     # SONG_IN_ZP

N_FRAMES, N_MELS = 49, 32
rows = []
with open(infile, "r", encoding="utf-8", errors="replace") as f:
    for line in f:
        if "SFEAT" not in line:
            continue
        csv = line.split("SFEAT", 1)[1].strip().rstrip(",")
        try:
            vals = [int(x) for x in csv.split(",") if x != ""]
        except ValueError:
            continue
        if len(vals) != N_FRAMES * N_MELS:
            continue
        rows.append(vals)

if not rows:
    print("NO VALID SFEAT ROWS in", infile); sys.exit(1)

q = np.asarray(rows, dtype=np.int8).reshape(-1, N_FRAMES, N_MELS)
# dequantize int8 -> standardized float log-mel (what the model trains on)
X = (q.astype(np.float32) - zp) * scale
y = np.full((X.shape[0],), label, dtype=np.int64)
np.savez(outfile, X=X, y=y)
print(f"{infile}: {X.shape[0]} windows  label={label}  -> {outfile}")
print(f"  X stats: min={X.min():.2f} max={X.max():.2f} mean={X.mean():.2f}")
