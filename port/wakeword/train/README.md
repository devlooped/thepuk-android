# Train your own wake word

How the puk's own wake words, «Che puk» and «Hey puk», were trained, as scripts anyone can run for those words or
one of their own. This repository has the recipe, not the puk's models: it ships ESPHome's «Hey Jarvis» instead
(`../hey_jarvis.*`). Train yours and build with it ([Putting it in](#putting-it-in)). It is [microWakeWord](https://github.com/kahrendt/microWakeWord)'s recipe
(its training notebook, as scripts) with synthetic speech only: every clip of the word is made by
[piper-sample-generator](https://github.com/rhasspy/piper-sample-generator) from Piper voices. Nobody's voice is
recorded or collected.

## How the puk's words did

- **Che puk** (Spanish) and **Hey puk** (English) were trained with this recipe, as it is: synthetic Piper speech,
  the voices of `setup.sh`, mixed with background audio and reverb, against microWakeWord's ready-made negatives.
- **Che puk** works at a normal distance on a real photo frame.
- **Hey puk** is weak at a distance: on a real frame it works close to the microphone. It is the second round of
  training (more English hard negatives); a round 1 model needed a cutoff that never fired to reach no false wakes.
- On the synthetic test (`tflite_streaming_roc.txt`): Hey puk missed 11.6% of the test clips at cutoff 0.9 and Che
  puk 21% at 0.49 (used at 0.5), both with no false wakes in 5.3 hours of dinner-party audio. Real voices in a real
  room do worse than that.

## What it needs

- Linux, or WSL on Windows (these were trained in WSL, Ubuntu 24.04). Bash and Python: the venvs here used Python
  3.12.3 (microWakeWord needs 3.10 or newer), with TensorFlow 2.21, torch 2.15 (CPU), piper-tts 1.3.0 and tflite-micro
  0.dev20261124174608.
- `sudo apt install python3-venv git wget unzip ffmpeg`.
- About 40 GB of disk: ~26 GB of negatives, ~5 GB of venvs, and per word ~0.5 GB of clips and ~3.5 GB of features.
  In WSL, `$WORK` on the Linux disk is faster than one on `/mnt/c` (the negatives can live on a Windows drive: link
  `$WORK/data/negative_datasets` there).
- A GPU helps but isn't needed: nothing here used one (WSL with 8 CPUs and 19 GB of RAM). For one, run `setup.sh`
  with `TORCH_INDEX` set to a CUDA index of PyTorch's, and install `tensorflow[and-cuda]` in `venv-mww`.
- The datasets `setup.sh` downloads have licenses of their own. See [Data and licenses](#data-and-licenses).

## The files

| File | What it does |
|---|---|
| `setup.sh` | Clones microWakeWord (4665173) and piper-sample-generator (2971426), makes `venv-mww` and `venv-psg`, downloads the English generator model, the Spanish voices, the negatives, the impulse responses and the background audio. Each source is one setting at its top. |
| `hey_puk.yaml`, `che_puk.yaml` | One word each: its name, the phrases per language and how many clips of each, the adversarial (near-miss) phrases, the voice variations, the sampling weights and steps. Exactly what the puk's own models used. |
| `generate.py` | Makes the clips of a word's sets (`venv-psg`). |
| `features.py` | Augments them (background noise, reverb, EQ, pitch, gain) into spectrogram features (`venv-mww`). |
| `train.sh` | Writes microWakeWord's training config from the word's YAML and trains the model (mixednet, the flags the puk's own models used). |
| `export.py` | Checks the model's tensors (int8 [1,3,40] in, uint8 [1,1] out), measures its arena, picks the cutoff, writes the `.tflite` and the manifest in `port/wakeword`'s format. |
| `recipe.py` | What the others share: where things are, and the word's YAML into microWakeWord's config. |

Everything goes into `$WORK` (default `~/wakeword`): the tools and venvs, `data/`, `voices/`, and a folder per word
(`$WORK/che_puk/clips`, `features`, `model`, `export`).

## Steps

From this folder, in WSL or a Linux shell. Che puk trains with Hey puk's features as negatives, so Hey puk goes first.

```bash
bash setup.sh                                                # once
P=~/wakeword/venv-psg/bin/python; M=~/wakeword/venv-mww/bin/python

# 1. Clips: English and Spanish side by side
$P generate.py hey_puk.yaml --lang en & $P generate.py hey_puk.yaml --lang es & wait
# 2. Features: one set per process
for s in positives adversarial adversarial2; do $M features.py hey_puk.yaml $s & done; wait
# 3. Train (log: ~/wakeword/hey_puk/train.log), then 4. export at 0 false accepts per hour
bash train.sh hey_puk.yaml
$M export.py hey_puk.yaml --faph 0                          # -> ~/wakeword/hey_puk/export

# Che puk, the same way
$P generate.py che_puk.yaml --lang es & $P generate.py che_puk.yaml --lang en & wait
for s in positives adversarial; do $M features.py che_puk.yaml $s & done; wait
bash train.sh che_puk.yaml && $M export.py che_puk.yaml --faph 0
```

Each step skips what is already made, and `train.sh` resumes from its last checkpoint, so a step that stopped can be
run again. To start a word over, delete its folder. Piper's voices are random, so a run makes different clips and a
slightly different model each time.

### A word of your own

Copy `che_puk.yaml` to `<your_word>.yaml` and change `wake_word`, `model` (the file and folder name; the first word
of `wake_word`, lowercase, is its key for `debug.thepuk.wakeword`), `trained_languages`, and the sets:

- **positives:** the word, spelled a few ways per language so the voices say it the way people do (the English
  generator reads English spelling: "hey puck" for «hey puk»). A phrase listed twice gets twice the clips.
- **adversarial:** what it must not fire on: the word's parts alone, words that sound like it, common phrases that
  start or end the same way. Most of a model's false wakes come from what is missing here.
- **train.features:** keep the negatives and their weights to start with. To keep two words apart, train the second
  with the first's sets as negatives (`{set: hey_puk/positives, truth: false, weight: 1.0}`), as Che puk does.

A language other than English and Spanish needs its Piper voices in `setup.sh`'s `VOICES` (generate.py takes every
`<lang>_*.onnx` in `$WORK/voices`).

## How long it took

| Stage | Hey puk, round 1 | Che puk | Hey puk, round 2 |
|---|---|---|---|
| Clips | 31 min (English; Spanish, 25 min, alongside) | 38 min (Spanish; English, 24 min, alongside) | 16 min (the 4,000 new negatives) |
| Features | 6 min | 5.5 min | 3 min (the new set) |
| Page cache warm-up | 2 min | 2.5 min | 6.5 min |
| Training and test | 42 min | 46 min | 88 min |
| Total | about 2 h, with two false starts of training | 1 h 32 | 1 h 54 |

On CPUs only (WSL, 8 CPUs). `setup.sh`'s downloads come first and take as long as the network does (the negatives
are the most of it). Training is 20,000 steps; the same machine took 42 to 88 minutes for the same steps, so expect it
to vary.

## Picking a cutoff

`train.sh` ends with `model/tflite_stream_state_internal_quant/tflite_streaming_roc.txt`, Hey puk's here:

```
AUC 0.12247
Cutoff 0.90: frr=0.1155; faph=0.000
Cutoff 0.70: frr=0.0818; faph=0.187
Cutoff 0.63: frr=0.0718; faph=0.375
...
```

- **faph:** false accepts per hour, from the model running over `dinner_party_eval` (5.3 hours of people talking at a
  dinner table, never trained on). One false wake in it is 0.187.
- **frr:** the share of the word's test clips it misses (10% of the clips, kept out of training).
- **Cutoff:** the word fires when its score (0 to 1, the average of the last 5: the manifest's sliding window) is
  above it. A lower cutoff misses less and fires more.
- **AUC:** the area under frr over faph up to 2 per hour: smaller is better, for comparing two runs.

Take the lowest cutoff at the false accepts per hour you accept: `export.py --faph 0` takes the lowest at none (Hey
puk: 0.9), `--faph 0.2` would take 0.70. `--cutoff 0.5` sets one yourself; Che puk's 0.5 is its 0.49 rounded up. The
test clips are synthetic, so try it on the device and tune it there (below).

## Putting it in

`export.py` writes `<model>.tflite` and `<model>.json` side by side. Then build with them, alone or next to the
default «Hey Jarvis» (a list replaces the default, so name it to keep it):

```powershell
pwsh port\build.ps1 -WakeWord "$PWD\words\my_word.json;$PWD\port\wakeword\hey_jarvis.json"   # or one manifest
.\gradlew :app:assembleDebug "-Pthepuk.wakeword=words/my_word.json;port/wakeword/hey_jarvis.json"   # relative to the root project
```

The words must share the feature step (10 ms here). On a device, tune without rebuilding:
`adb shell setprop debug.thepuk.wakeword "my=0.6"` (the word's key: the first word of its name, lowercase; `off`
turns it off, a lone number sets every word), and `adb logcat -s thepuk | grep wakeword` shows what was heard, with
its score, and the near misses. When a cutoff works, put it in the manifest. More in [the port's
README](../../README.md#wake-word).

## Data and licenses

The scripts are MIT, like the rest of this repository. They download every dataset from its source, under that
source's terms; no audio is in the repository. **A model trained with the recipe as it is is for non-commercial use:**
some of its data says so, which is why this repository doesn't ship the puk's own models. Not legal advice; check for
yourself.

| Data | Used for | License |
|---|---|---|
| [microWakeWord](https://github.com/kahrendt/microWakeWord), [TensorFlow Lite Micro](https://github.com/tensorflow/tflite-micro) | training, the model format | Apache 2.0 |
| [piper-sample-generator](https://github.com/rhasspy/piper-sample-generator) | making the clips | MIT |
| Piper's LibriTTS-R generator ([LibriTTS-R](https://www.openslr.org/141/)) | English voices | CC BY 4.0 |
| Spanish Piper voices: carlfm, davefx, ald, sharvard | Spanish voices | public domain, CC0, Unlicense, CC BY 3.0 |
| Spanish Piper voices: daniela, mls_9972, mls_10246 | Spanish voices | fine-tuned from voices for research or **non-commercial** use only |
| Spanish Piper voice: claude | Spanish voices | Apache 2.0, source of its recordings unstated |
| [kahrendt/microwakeword](https://huggingface.co/datasets/kahrendt/microwakeword) negatives (VOiCES, CHiME-6, DiPCo, WHAM!, FSD50K) | what not to fire on | **CC BY-NC 4.0**; inside it, CHiME-6 is CC BY-SA 4.0 and WHAM! CC BY-NC 4.0 |
| [FMA](https://github.com/mdeff/fma) small, 16 kHz ([mchl914/fma_xsmall](https://huggingface.co/datasets/mchl914/fma_xsmall)) | background music | each track its artist's license, mostly **non-commercial** |
| [MIT IR Survey](https://mcdermottlab.mit.edu/Reverb/IR_Survey.html) impulse responses | reverb | none stated |

For a model you may use commercially, swap them in `setup.sh` (each is one setting at its top) and retrain:

- **Negatives:** make your own features with microWakeWord from speech under CC BY or CC0 (VOiCES, LibriSpeech,
  Multilingual LibriSpeech, Common Voice), noise from [MUSAN](https://www.openslr.org/17/) (CC BY 4.0) and FSD50K's CC0
  and CC BY clips (its clip info lists each clip's license), and DiPCo (CDLA-Permissive) for the evaluation set.
- **Background music:** MUSAN's music, or FMA tracks filtered to CC BY and CC0 by the `license` column of its
  `tracks.csv`.
- **Reverb:** simulated rooms (pyroomacoustics) or [OpenSLR 28](https://www.openslr.org/28/)'s simulated impulse
  responses (Apache 2.0).
- **Spanish voices:** carlfm, davefx, ald and sharvard only.

Credit what you use: LibriTTS-R (Koizumi et al., 2023), VOiCES (Richey et al., 2018), CHiME-6 (Barker et al., 2018;
Watanabe et al., 2020), FSD50K (Fonseca et al., 2022), MUSAN (Snyder, Chen and Povey, 2015), FMA (Defferrard et al.,
2017), the MIT IR Survey (Traer and McDermott, 2016).
