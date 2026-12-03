# Copies a trained word out with its manifest, in the format build.ps1 -WakeWord takes. Checks the tensors (int8 [1,3,40] in,
# uint8 [1,1] out: what wakeword.cpp feeds and reads), bisects the smallest TFLM arena that runs the model and adds
# 15%, and takes the cutoff from tflite_streaming_roc.txt: the lowest one at the false accepts per hour given.
# Runs in venv-mww. Writes <model>.tflite, <model>.json, the ROC, tensors.json and training_config.yaml (paths as $WORK).
#   export.py che_puk.yaml [--faph 0] [--cutoff 0.5] [--out DIR]       (default out: $WORK/<model>/export)
import argparse, json, math, re, shutil, sys
from pathlib import Path
import numpy as np
import tensorflow as tf
from tflite_micro.python.tflite_micro import runtime
from recipe import WORK, load, train_dir

ap = argparse.ArgumentParser()
ap.add_argument("config")
ap.add_argument("--faph", type=float, default=0.0, help="false accepts per hour to accept (picks the cutoff)")
ap.add_argument("--cutoff", type=float, help="a cutoff of your own instead")
ap.add_argument("--out")
a = ap.parse_args()
w = load(a.config)
q = train_dir(w) / "tflite_stream_state_internal_quant"
src, roc_file = q / "stream_state_internal_quant.tflite", q / "tflite_streaming_roc.txt"
out = Path(a.out) if a.out else w["dir"] / "export"
out.mkdir(parents=True, exist_ok=True)

it = tf.lite.Interpreter(model_path=str(src)); it.allocate_tensors()
io = {}
for kind, ds in (("input", it.get_input_details()), ("output", it.get_output_details())):
    io[kind] = [{"shape": d["shape"].tolist(), "dtype": np.dtype(d["dtype"]).name,
                 "quantization": [float(d["quantization"][0]), int(d["quantization"][1])]} for d in ds]
print(json.dumps(io))
assert io["input"][0]["shape"] == [1, 3, 40] and io["input"][0]["dtype"] == "int8", io["input"]
assert io["output"][0]["shape"] == [1, 1] and io["output"][0]["dtype"] == "uint8", io["output"]


def runs(n):
    try:
        m = runtime.Interpreter.from_file(str(src), arena_size=n)
        x = np.zeros((1, 3, 40), dtype=np.int8)
        for _ in range(3): m.set_input(x, 0); m.invoke()
        m.get_output(0); return True
    except Exception:
        return False


lo, hi = 1024, 262144
assert runs(hi), "the model doesn't run in a 256 KB arena"
while hi - lo > 256:
    mid = (lo + hi) // 2
    if runs(mid): hi = mid
    else: lo = mid
arena = int(math.ceil(hi * 1.15 / 1000) * 1000)
print("smallest arena", hi, "-> manifest", arena)

roc = roc_file.read_text()
print(roc)
if a.cutoff is not None:
    cutoff = a.cutoff
else:
    rows = [(float(c), float(r), float(f)) for c, r, f in re.findall(r"Cutoff ([\d.]+): frr=([\d.]+); faph=([\d.]+)", roc)]
    ok = [row for row in rows if row[2] <= a.faph]
    if not ok: sys.exit(f"no cutoff reaches {a.faph} false accepts per hour: pass --faph or --cutoff")
    cutoff, frr, _ = ok[-1]
    if frr >= 1: sys.exit(f"at {a.faph} false accepts per hour it never fires (frr {frr}): pass a higher --faph")
    print(f"cutoff {cutoff}: misses {frr:.1%} of the test clips at {a.faph} false accepts per hour")

shutil.copy(src, out / f"{w['model']}.tflite")
manifest = {"type": "micro", "wake_word": w["wake_word"], "author": "thepuk",
            "website": "https://github.com/kahrendt/microWakeWord", "model": f"{w['model']}.tflite",
            "trained_languages": w["trained_languages"], "version": 2,
            "micro": {"probability_cutoff": cutoff, "sliding_window_size": 5, "feature_step_size": 10,
                      "tensor_arena_size": arena, "minimum_esphome_version": "2024.7.0"}}
with open(out / f"{w['model']}.json", "w", newline="\n") as f: json.dump(manifest, f, indent=2)
with open(out / "tensors.json", "w", newline="\n") as f: json.dump(io, f, indent=1)
(out / "tflite_streaming_roc.txt").write_text(roc)
# microWakeWord's copy of the config, with this machine's paths as $WORK.
cfg = (train_dir(w) / "training_config.yaml").read_text()
(out / "training_config.yaml").write_text(cfg.replace(str(WORK), "$WORK").replace(str(Path.home()), "~"))
print(json.dumps(manifest, indent=2))
print("in", out)
