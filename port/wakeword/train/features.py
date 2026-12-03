# Augmented spectrogram features of a word's clips (microWakeWord's notebook, steps 5-7), stored as uint16 RaggedMmaps
# like the ready-made negatives, in $WORK/<model>/features/<set>/{training,validation,testing}/<set>_mmap. Runs in
# venv-mww. A split already made is skipped. 10% of the clips go to validation and 10% to testing.
#   features.py che_puk.yaml [set ...] [--background DIR ...]     (one process per set, side by side, is faster)
import argparse, os
import numpy as np
from mmap_ninja.ragged import RaggedMmap
from microwakeword.audio.augmentation import Augmentation
from microwakeword.audio.clips import Clips
from microwakeword.audio.spectrograms import SpectrogramGeneration
from recipe import DATA, load, clips_dir, features_dir

ap = argparse.ArgumentParser()
ap.add_argument("config")
ap.add_argument("sets", nargs="*")
ap.add_argument("--background", nargs="*", default=[str(DATA / "fma_16k")], help="16 kHz mono wav folders")
a = ap.parse_args()
w = load(a.config)
bg = [p for p in a.background if os.path.isdir(p) and os.listdir(p)]
print("background:", bg, flush=True)
aug = Augmentation(augmentation_duration_s=2.4,
                   augmentation_probabilities={"SevenBandParametricEQ": 0.1, "TanhDistortion": 0.1, "PitchShift": 0.1,
                                               "BandStopFilter": 0.1, "AddColorNoise": 0.1, "AddBackgroundNoise": 0.75,
                                               "Gain": 1.0, "RIR": 0.5},
                   impulse_paths=[str(DATA / "mit_rirs")], background_paths=bg,
                   background_min_snr_db=-5, background_max_snr_db=10, min_jitter_s=0.195, max_jitter_s=0.205)

for name, s in w["sets"].items():
    if a.sets and name not in a.sets: continue
    # repeat: augmented copies of each training clip; slide_frames: also the clip shifted by 1..n frames (positives)
    f = {"repeat": 3, "slide_frames": None, "test_slide_frames": None, **s.get("features", {})}
    clips = Clips(input_directory=str(clips_dir(w, name)), file_pattern="**/*.wav", max_clip_duration_s=None,
                  remove_silence=False, random_split_seed=10, split_count=0.1)
    for split, split_name, rep, slide in (("training", "train", f["repeat"], f["slide_frames"]),
                                          ("validation", "validation", 1, f["slide_frames"]),
                                          ("testing", "test", 1, f["test_slide_frames"])):
        out = features_dir(w, name) / split / f"{name}_mmap"
        if out.exists(): print("exists", out, flush=True); continue
        out.parent.mkdir(parents=True, exist_ok=True)
        sg = SpectrogramGeneration(clips=clips, augmenter=aug, slide_frames=slide, step_ms=10)
        gen = (np.rint(x / 0.0390625).astype(np.uint16) for x in sg.spectrogram_generator(split=split_name, repeat=rep))
        RaggedMmap.from_generator(out_dir=str(out), sample_generator=gen, batch_size=100, verbose=True)
        print("done", out, flush=True)
