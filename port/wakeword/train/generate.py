# Synthetic clips with piper-sample-generator, for every set in a word's config (or the sets named), into
# $WORK/<model>/clips/<set>/<lang>/*.wav. Runs in venv-psg. A folder that already has its clips is skipped, so a run
# that stopped can start again. English uses the multi-speaker generator (en_US-libritts_r-medium.pt); other languages
# use every Piper voice in $WORK/voices that matches the clip's "voices" (default: <lang>_*.onnx).
#   generate.py che_puk.yaml [set ...] [--lang es]      (two --lang runs side by side take the time of the longer one)
import argparse, glob, sys, time
from recipe import WORK, load, clips_dir

sys.path.insert(0, str(WORK / "psg"))
import torch
from piper_sample_generator.__main__ import generate_samples, generate_samples_onnx

GENERATOR = WORK / "psg/models/en_US-libritts_r-medium.pt"

ap = argparse.ArgumentParser()
ap.add_argument("config")
ap.add_argument("sets", nargs="*")
ap.add_argument("--lang")
ap.add_argument("--threads", type=int, default=6, help="torch threads for the English generator")
a = ap.parse_args()
w = load(a.config)
t0 = time.time()
for name, s in w["sets"].items():
    if a.sets and name not in a.sets: continue
    var = {**w["variations"], **s.get("variations", {})}  # length_scales, noise_scales, noise_scale_ws
    for c in s["clips"]:
        if a.lang and c["lang"] != a.lang: continue
        out = clips_dir(w, name) / c["lang"]
        if len(glob.glob(f"{out}/*.wav")) >= c["samples"]:
            print("exists", out, flush=True); continue
        voices = c.get("voices") or ("libritts" if c["lang"] == "en" else f"{c['lang']}_*.onnx")
        if voices == "libritts":
            torch.set_num_threads(a.threads)
            generate_samples(text=c["phrases"], max_samples=c["samples"], output_dir=out, model=str(GENERATOR),
                             batch_size=100, slerp_weights=[0.0, 0.3, 0.5, 0.7, 1.0], max_speakers=700, **var)
        else:
            models = sorted(glob.glob(str(WORK / "voices" / voices)))
            if not models: sys.exit(f"no voices match {WORK / 'voices' / voices} (setup.sh's VOICES)")
            generate_samples_onnx(text=c["phrases"], max_samples=c["samples"], output_dir=out, model=models, **var)
        print(name, c["lang"], round(time.time() - t0), "s", flush=True)
