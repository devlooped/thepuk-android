# The recipe's shared parts: where everything is ($WORK, default ~/wakeword) and a word's config (che_puk.yaml).
#   recipe.py config che_puk.yaml      writes $WORK/che_puk/training_parameters.yaml (microWakeWord's), prints its path
#   recipe.py negatives che_puk.yaml   prints the ready-made negative sets the word trains with, one per line
import os, sys
from pathlib import Path
import yaml

WORK = Path(os.environ.get("WORK") or Path.home() / "wakeword").expanduser().resolve()
DATA = WORK / "data"
# microWakeWord's ready-made negative features (setup.sh), and how training cuts them.
NEGATIVES = {
    "speech": (DATA / "negative_datasets/speech", "random"),
    "dinner_party": (DATA / "negative_datasets/dinner_party", "random"),
    "no_speech": (DATA / "negative_datasets/no_speech", "random"),
    "no_speech_sub": (DATA / "no_speech_sub", "random"),  # no_speech without fma_medium (setup.sh)
    "dinner_party_eval": (DATA / "negative_datasets/dinner_party_eval", "split"),  # the false accepts per hour
}


def load(path):
    w = yaml.safe_load(open(path, encoding="utf-8"))
    w["dir"] = WORK / w["model"]
    return w


def clips_dir(w, s): return w["dir"] / "clips" / s
def train_dir(w): return w["dir"] / "model"


def features_dir(w, ref):
    """A set of this word ("adversarial") or of another word trained before it ("hey_puk/positives")."""
    word, s = ref.split("/", 1) if "/" in ref else (w["model"], ref)
    return WORK / word / "features" / s


def training_config(w):
    t = w["train"]
    feats = []
    for f in t["features"]:
        if "negatives" in f:
            d, trunc, truth = *NEGATIVES[f["negatives"]], False
        else:
            d, trunc = features_dir(w, f["set"]), "truncate_start"
            truth = f.get("truth", w["sets"].get(f["set"], {}).get("truth", False))
        if not d.is_dir():
            sys.exit(f"{d} isn't there: run setup.sh, or generate.py and features.py for that set")
        feats.append({"features_dir": str(d), "sampling_weight": float(f["weight"]),
                      "penalty_weight": float(f.get("penalty", 1.0)), "truth": bool(truth),
                      "truncation_strategy": trunc, "type": "mmap"})
    cfg = {"window_step_ms": 10, "train_dir": str(train_dir(w)), "features": feats}
    cfg.update({k: v for k, v in t.items() if k != "features"})
    return cfg


if __name__ == "__main__":
    cmd, w = sys.argv[1], load(sys.argv[2])
    if cmd == "config":
        out = w["dir"] / "training_parameters.yaml"
        out.parent.mkdir(parents=True, exist_ok=True)
        cfg = training_config(w)
        with open(out, "w", newline="\n") as f:
            yaml.safe_dump(cfg, f, sort_keys=False, default_flow_style=None, width=200)
        print(out)
    elif cmd == "negatives":
        for f in w["train"]["features"]:
            if "negatives" in f: print(NEGATIVES[f["negatives"]][0])
    else:
        sys.exit(f"unknown command {cmd}: config or negatives")
