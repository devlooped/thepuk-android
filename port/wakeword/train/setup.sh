#!/usr/bin/env bash
# Tools and data for training a wake word, in $WORK (default ~/wakeword): microWakeWord and piper-sample-generator
# at the commits Che puk and Hey puk were trained with, each in its own venv, the English generator model, the
# Spanish Piper voices, microWakeWord's ready-made negative features, room impulse responses and background audio.
# Safe to run again: it skips what is there. Needs python3 (3.10+; 3.12 here) with venv, git, wget, unzip, ffmpeg:
#   sudo apt install python3-venv git wget unzip ffmpeg
#   bash setup.sh         (or WORK=/data/wakeword bash setup.sh)
# Every source below is one setting: change a list to train with other data. Licenses: README.md, Data and licenses.
set -euo pipefail
WORK=${WORK:-$HOME/wakeword}

# --- Tools ---------------------------------------------------------------------------------------------------------
MWW_REPO=https://github.com/kahrendt/microWakeWord
MWW_COMMIT=4665173cd35f1cff9a61e06fc427f124766c488e   # "Pin dependencies (#98)"
PSG_REPO=https://github.com/rhasspy/piper-sample-generator
PSG_COMMIT=2971426a55072f7d22fec416ca7800df8bd23207   # "Update install instructions"
AUDIO_METADATA="git+https://github.com/whatsnowplaying/audio-metadata@d4ebb238e6a401bb1a5aaaac60c9e2b3cb30929f"
TORCH_INDEX=${TORCH_INDEX:-https://download.pytorch.org/whl/cpu}   # CPU torch; a CUDA index for a GPU

# --- Data ----------------------------------------------------------------------------------------------------------
# English: piper-sample-generator's multi-speaker model (LibriTTS-R voices).
GENERATOR_URL=https://github.com/rhasspy/piper-sample-generator/releases/download/v2.0.0/en_US-libritts_r-medium.pt
# Spanish: Piper voices, paths in huggingface.co/rhasspy/piper-voices. generate.py takes every <lang>_*.onnx here.
VOICES_URL=https://huggingface.co/rhasspy/piper-voices/resolve/main
VOICES=(
    es/es_AR/daniela/high/es_AR-daniela-high
    es/es_ES/carlfm/x_low/es_ES-carlfm-x_low
    es/es_ES/davefx/medium/es_ES-davefx-medium
    es/es_ES/mls_10246/low/es_ES-mls_10246-low
    es/es_ES/mls_9972/low/es_ES-mls_9972-low
    es/es_ES/sharvard/medium/es_ES-sharvard-medium
    es/es_MX/ald/medium/es_MX-ald-medium
    es/es_MX/claude/high/es_MX-claude-high
)
# Negatives: microWakeWord's spectrogram features (speech: VOiCES; dinner_party: CHiME-6; dinner_party_eval: CHiME-6
# dev/eval and DiPCo; no_speech: WHAM, FSD50K, FMA medium), ~26 GB unzipped.
NEGATIVES_URL=https://huggingface.co/datasets/kahrendt/microwakeword/resolve/main
NEGATIVES=(speech dinner_party dinner_party_eval no_speech)
# The part of no_speech the words train with (no fma_medium_mmap), as links in data/no_speech_sub/training.
NO_SPEECH_SUB=(wham_train_mmap fsd50k_no_speech_mmap fsd50k_speech_mmap)
# Reverb: MIT's environmental impulse responses, 16 kHz (270 files).
RIR_REPO=davidscripka/MIT_environmental_impulse_responses
RIR_FILES="16khz/*.wav"
# Background noise mixed into the clips: FMA's small set, a 210-track sample, converted to 16 kHz mono.
BACKGROUND_URL=https://huggingface.co/datasets/mchl914/fma_xsmall/resolve/main/fma_xs.zip

log() { echo "$(date +%H:%M:%S) $*"; }
for c in python3 git wget unzip ffmpeg; do command -v $c > /dev/null || { echo "needs $c" >&2; exit 1; }; done
mkdir -p "$WORK/data" "$WORK/voices"
cd "$WORK"

clone() {  # clone <repo> <dir> <commit>
    [ -d "$2/.git" ] || git clone -q "$1" "$2"
    git -C "$2" fetch -q origin "$3" 2> /dev/null || true
    git -C "$2" checkout -q "$3"
}
log "microWakeWord and piper-sample-generator"
clone "$MWW_REPO" microWakeWord "$MWW_COMMIT"
clone "$PSG_REPO" psg "$PSG_COMMIT"

if [ ! -x venv-mww/bin/python ] || ! venv-mww/bin/python -c "import microwakeword, tflite_micro" 2> /dev/null; then
    log "venv-mww (TensorFlow, microWakeWord; tflite-micro for export.py)"
    python3 -m venv venv-mww
    venv-mww/bin/pip -q install -U pip
    venv-mww/bin/pip -q install "$AUDIO_METADATA"   # a fork that unpins attrs, as microWakeWord's notebook does
    venv-mww/bin/pip -q install -e ./microWakeWord
    venv-mww/bin/pip -q install tflite-micro
fi
venv-mww/bin/python -c "import tensorflow as tf, microwakeword; print('microWakeWord ok, TensorFlow', tf.__version__)"

if [ ! -x venv-psg/bin/python ] || ! venv-psg/bin/python -c "import piper_sample_generator, yaml" 2> /dev/null; then
    log "venv-psg (torch, piper-sample-generator)"
    python3 -m venv venv-psg
    venv-psg/bin/pip -q install -U pip
    venv-psg/bin/pip -q install torch torchaudio --index-url "$TORCH_INDEX"
    venv-psg/bin/pip -q install -e ./psg pyyaml
fi

g=psg/models/$(basename "$GENERATOR_URL")
[ -s "$g" ] || { log "generator model"; wget -q --tries=5 -O "$g.part" "$GENERATOR_URL" && mv "$g.part" "$g"; }

for v in "${VOICES[@]}"; do
    for ext in onnx onnx.json; do
        f=voices/$(basename "$v").$ext
        [ -s "$f" ] || { log "voice $f"; wget -q --tries=5 -O "$f.part" "$VOICES_URL/$v.$ext" && mv "$f.part" "$f"; }
    done
done

mkdir -p data/negative_datasets
for n in "${NEGATIVES[@]}"; do
    [ -d "data/negative_datasets/$n" ] && continue
    log "negatives: $n"
    wget -q --tries=5 -O "data/$n.zip" "$NEGATIVES_URL/$n.zip"
    unzip -q -o "data/$n.zip" -d data/negative_datasets && rm "data/$n.zip"
done
mkdir -p data/no_speech_sub/training
for n in "${NO_SPEECH_SUB[@]}"; do
    ln -sfn "$WORK/data/negative_datasets/no_speech/training/$n" "data/no_speech_sub/training/$n"
done

if [ -z "$(ls -A data/mit_rirs 2> /dev/null)" ]; then
    log "impulse responses"
    mkdir -p data/mit_rirs
    venv-mww/bin/python - "$RIR_REPO" "$RIR_FILES" "$WORK/data" <<'PY'
import glob, os, shutil, sys
from huggingface_hub import snapshot_download
repo, files, data = sys.argv[1:]
p = snapshot_download(repo, repo_type="dataset", allow_patterns=[files], cache_dir=f"{data}/hf_cache")
for f in glob.glob(os.path.join(p, files)): shutil.copy(f, f"{data}/mit_rirs/")
PY
fi
echo "impulse responses: $(ls data/mit_rirs | wc -l)"

if [ -z "$(ls -A data/fma_16k 2> /dev/null)" ]; then
    log "background audio"
    mkdir -p data/fma data/fma_16k
    if [ -z "$(find data/fma -name '*.mp3' | head -1)" ]; then
        wget -q --tries=5 -O data/fma/background.zip "$BACKGROUND_URL"
        unzip -q data/fma/background.zip -d data/fma && rm data/fma/background.zip
    fi
    find data/fma -name '*.mp3' -print0 | xargs -0 -P 8 -I{} sh -c \
        'o=data/fma_16k/$(basename "$1" .mp3).wav; [ -f "$o" ] || ffmpeg -loglevel error -y -i "$1" -ac 1 -ar 16000 -sample_fmt s16 "$o"' _ {}
fi
echo "background clips: $(ls data/fma_16k | wc -l)"
log "Ready."
