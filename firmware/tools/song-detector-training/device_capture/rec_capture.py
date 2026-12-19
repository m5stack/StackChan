import sys, time, serial

port = sys.argv[1] if len(sys.argv) > 1 else "COM10"
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 60.0
out  = sys.argv[3] if len(sys.argv) > 3 else "rec_out.txt"
target = int(sys.argv[4]) if len(sys.argv) > 4 else 150   # stop early once we have this many SFEAT rows

t0 = time.time()
n_sfeat = 0
reconnects = 0
with open(out, "w", encoding="utf-8", errors="replace") as f:
    while time.time() - t0 < secs and n_sfeat < target:
        try:
            ser = serial.Serial(port, 115200, timeout=0.2)
        except Exception:
            time.sleep(1.0)          # port gone (device re-enumerating); wait and retry
            continue
        try:
            while time.time() - t0 < secs and n_sfeat < target:
                line = ser.readline().decode("utf-8", errors="replace")
                if not line:
                    continue
                f.write(line); f.flush()
                if "SFEAT" in line:
                    n_sfeat += 1
        except Exception:
            reconnects += 1          # mid-capture drop; loop reopens the port
            time.sleep(1.0)
        finally:
            try: ser.close()
            except Exception: pass
print(f"captured {time.time()-t0:.0f}s -> {out}  SFEAT_lines={n_sfeat}  reconnects={reconnects}")
