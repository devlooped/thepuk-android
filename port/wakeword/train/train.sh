#!/usr/bin/env bash
# Trains a word with microWakeWord: writes its training config from the word's YAML, reads the negatives once so the
# page cache has them, then trains and tests the streaming quantized model (the mixednet Che puk and Hey puk use).
# An interrupted run picks up from its last checkpoint. Log: $WORK/<model>/train.log; model: $WORK/<model>/model.
#   bash train.sh che_puk.yaml
set -euo pipefail
[ $# -eq 1 ] || { echo "usage: train.sh <word>.yaml" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
export WORK=${WORK:-$HOME/wakeword}
py=$WORK/venv-mww/bin/python
cfg=$("$py" "$here/recipe.py" config "$1")
dir=$(dirname "$cfg")
log() { echo "$(date +%H:%M:%S) $*"; }

log "warming the page cache"
"$py" "$here/recipe.py" negatives "$1" | while read -r d; do
    find -L "$d" -name data.ninja -exec cat {} + > /dev/null
done

log "training ($cfg), log in $dir/train.log"
cd "$dir"
"$py" -m microwakeword.model_train_eval --training_config="$cfg" --train 1 --restore_checkpoint 1 \
    --test_tf_nonstreaming 0 --test_tflite_nonstreaming 0 --test_tflite_nonstreaming_quantized 0 --test_tflite_streaming 0 \
    --test_tflite_streaming_quantized 1 --use_weights best_weights mixednet --pointwise_filters "64,64,64,64" \
    --repeat_in_block "1, 1, 1, 1" --mixconv_kernel_sizes "[5], [7,11], [9,15], [23]" --residual_connection "0,0,0,0" \
    --first_conv_filters 32 --first_conv_kernel_size 5 --stride 3 > "$dir/train.log" 2>&1
log "done"
cat "$dir/model/tflite_stream_state_internal_quant/tflite_streaming_roc.txt"
