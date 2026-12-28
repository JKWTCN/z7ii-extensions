# Face tracking and eye location for Z 7II People AF

**Experimental, for research use.** The [ridge6 independent search](ASYMMETRY.md) retries unevenly lit faces, adjusts the eye crop for an off-centre face and can return a single visible eye. On 3,466 normally lit portraits correct pairs rose from 2,770 to 2,929 and frames with a wrong eye rose from 105 to 128. The **v0.46.0** neural reference produced 2,942 correct pairs and 197 frames with a wrong eye. Use **Enable** for normal operation.

**[Proto + NN face backup](FALLBACK.md)** adds a sixth photo option. It runs the neural face detector only when the independent tracker and search have no usable face. Every eye comes from the prototype.

**[One-pixel correction and live-view resolution](CORRECTION.md)** covers the latest build. A new fit of `pair_weights.h` lets both full-frame prototype modes refine accepted eye pairs. With face backup, correct pairs rose from 2,855 to 2,874 on 3,466 small portraits. The camera log can now report the source dimensions of each photo waveform. AF still uses 384 × 256.

**[Eye surroundings and tracked replay](CONTEXT.md)** covers the previous build. Both full-frame prototype modes can check the lid, cheek and nose bridge when a face lacks eyes. With backup and tracking, eye proposals rose from 419 to 426 of 616 frames. The full-frame neural reference returned eyes on 438. The correction leaves these counts unchanged.

The [original independent tracker](SEARCH.md), [pair verifier](PAIRS.md) and [ridge5 acquisition](ACQUISITION.md) reports use the earlier v0.45.0 reference. The [ridge6 replay](ASYMMETRY.md#first-minute-replay) shows where the independent detector loses backlit faces. A proposal alone cannot establish focus.

The earlier v0.45.0 **Enable + eye prototype** test covers a single frame in which Nikon has found one face and neither eye. On 3,466 held-out face crops the fraction with two correct eye proposals rose from **68.52% to 82.37%**. The test used face boxes from another detector. There are no camera measurements of focus, tracking, power or battery life for this change.

The prototype is integrated into the [People AF worker](../../extensions/plugins/people_af/people.c) based on [v0.46.0 at 0912623](https://github.com/JKWTCN/z7ii-extensions/tree/0912623e351ef8ea5544fb4469b23a6789803601). A build with `--people-ridge-weights` includes the scorer and two extra choices. Adding `--people-face-cascade` enables choices five and six. Adding `--people-pair-weights` enables the pair verifier in both. Build and install the matching companion module for the new box-only request. The ordinary build retains the original two choices. Older branches with `portrait_fpn16_full_dim_refit` have a different eye model and worker.

See the original v0.45.0 [replay counts](results/replay.json) and [ARM measurements](results/arm.json). The results contain aggregate numbers only.

## Choose the face and eye sources

In photo AF-S or AF-C, select a [People AF area](../../docs/enhanced-face-detection.md#english) and open **Photo Shooting Menu → Enhanced face detection**. The trial uses the [same settings profile](../../extensions/plugins/people_af/menu.c) and saves one word in `PEOPLEAF.CFG`. Changing the choice invalidates old results, even when switching between enabled modes.

| Choice | Saved value | Behaviour |
|---|---:|---|
| Enable (default) | 1 | Keep Nikon eyes. With one native face, Stage 2 can supply missing eyes. Without a face, Stage 1 searches the frame. |
| Disable | 0 | Leave People AF to Nikon. |
| Enable + eye prototype | 2 | Try ridge on a single face lacking both eyes. Keep Nikon's eyes and use the regular neural path on misses. |
| Prototype eyes only (Prototype only in the four-choice build) | 3 | Use Nikon's single face box as a moving crop. Clear both native eye slots and skip both neural stages. A rejected pair leaves the face without eye points. With zero or multiple faces, submit no candidates. |
| Prototype face + eyes | 4 | Ignore native detections on valid jobs. Search the active area for one face. With the verifier, try one or both eyes from 20 pixels wide. Otherwise try a pair from 24 pixels. Keep the face on a miss. Skip both neural stages, including after a face miss. |
| Proto + NN face backup | 5 | Start with the same independent search. On a face miss, request a verified neural head or face box and try the prototype on the original pixels. Suppress Nikon coordinates and skip neural eye inference. Keep a verified face when no eyes qualify. |

**Prototype eyes only** isolates the eye locator. **Prototype face + eyes** also isolates the face detector. Nikon still runs its face detector and controls tracking and the lens. The three options that use prototype eyes exclusively suppress native eyes even when they were correct. Select **Enable** after testing. The parent row shows ON for all enabled modes. Reopen it to check the selected mode.

On the LCD or EVF, a short **12 × 4 bar** above the selected eye box marks a prototype eye. Near the top edge the bar moves below the box. It uses the [existing subject-box overlay](../../extensions/plugins/subject_boxes/display.c) and leaves the focus colour and selection arrows unchanged. The worker must have written the eye to the AF job. The selected eye must match within two luma pixels in the same AF area and settings generation, within 180 ms of capture. A new job clears the previous indication. If the match fails, the bar would clip or the rectangle list is full, the overlay omits it. The bar indicates the eye source only. It does not confirm focus.

## Eye location on a supplied face

[Jiayi's experiment](https://trinkle23897.github.io/beating-neural-nets/) uses hand-designed image features, a directly solved ridge model and empirical selection. Its multi-scale ImageNet classifier uses about 62 MiB of weights. For this much smaller problem, [ridge.h](../../extensions/plugins/people_af/ridge.h) uses **784 signed bytes** of weights and **1,252 bytes** of caller-owned scratch space.

1. The worker checks the raw face patch, native eye state and active area. It tries the shortcut only for a 24–128 px wide box with enough margin for sampling. It runs before full-frame brightness correction.
2. It samples each eye region on a mirrored 25 × 27 grid in the 384 × 256 luma frame. A four-bit local binary pattern at each interior point describes which neighbours are brighter. The same table scores both sides.
3. At each of 11 × 13 positions, 49 lookups and additions evaluate the one-hot ridge model. A 3 × 3 binomial filter rewards peaks supported by adjacent locations. The two searches use at most 14,014 table lookups. Sampling, feature extraction, filtering and gates also cost instructions.
4. Both eyes need local contrast, plausible separation and tilt, in-box coordinates and membership in the active area. The score gives the weaker eye triple weight. A confident pair skips the neural pass and its gain correction. In the combined mode other eligible faces continue to the original Stage 2 on the same frame.
5. The combined mode preserves existing native eyes. If a native eye arrives after a fast result, the stored raw mask is zero so the pair is discarded. The isolation mode removes native eyes before the worker sees the crop. Both modes use the same 180 ms expiry, image matching, mode and area checks. The v0.46.0 capture intervals remain 48 ms for full-frame search and 32 ms for native-face detail. The peer protocol, animal AF and lens control are unchanged.

The ridge scorer uses integer arithmetic, no heap, no division by a variable and no neural training or pretrained features. The combined camera path still uses the upstream network for fallback. The two workers have separate scratch buffers for full-frame and native-face work. The scratch union reuses the luma space for the score map after encoding.

## Hardware and reference data

The [current build and ARM results](ASYMMETRY.md#cost-and-controls) use v0.46.0. Its main module shares a 47 MiB region with SDK work buffers. The v0.46.0 neural path can dispatch native-face eye work to the second processor. The figures below describe the earlier v0.45.0 evaluation and its contributors’ reference builds.

- [nie-yuki's PR #49](https://github.com/JKWTCN/z7ii-extensions/pull/49) reports 68,096 B of Stage 1 weights, 14,824 B for Stage 2, 393,216 B shared static workspace, and a 432 B largest function frame. The contributor counted 13.04 M instructions on A7 for a full detection with refinement, 11.37 M for an empty frame and 1.67 M for eyes only. Their A9 eye count was 1.69 M. Their search target was 15 fps. These are reference figures for a different build.
- The [camera log](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/docs/enhanced-face-detection.md) reports a **51 ms average and 120 ms peak** over 353 detection attempts on the two-stage model. Full-frame detection can run on the second EXPEED 6. The native-face eye path runs on the main processor. The 51 ms is a search measurement and cannot be multiplied by the savings below.
- The [module builder](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/extensions/tools/module.py) targets Thumb, soft-float Cortex-A9 on main and Cortex-A7 on companion. Each feature image has a 4 MiB file cap and a 12 MiB image-plus-BSS cap. The [AF task](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/extensions/sdk/core/subject_af.c) has an 8,192 B stack. The project [discusses uncertainty about the physical core type](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/docs/advanced-pixel-shift/DESIGN.md).
- [PR #65](https://github.com/JKWTCN/z7ii-extensions/pull/65) supplies [people](https://github.com/JKWTCN/z7ii-extensions/tree/9aaa0af/tools/people_twostage) and [bird](https://github.com/JKWTCN/z7ii-extensions/tree/9aaa0af/tools/bird_twostage) training and export tools. The upstream repository includes inference weights. Training images need separate downloads. WIDER FACE with RetinaFace supplies eye labels. CrowdHuman supplies head boxes. COCO, CUB, FGVC and Cars supply cross-class negatives. The [pet guide](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/tools/pet_af/README.md) also lists Oxford-IIIT Pet, CatFLW, DogFLW, AnimalWeb and Tsinghua Dogs for earlier models. The current Gen4 weights come from [ADTouGou's PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61).

## v0.45.0 offline comparison with a supplied face

The input was the research-only [CUHK facial point training archive](https://mmlab.ie.cuhk.edu.hk/archive/CNN/). Credit to Y. Sun, X. Wang and X. Tang, *Deep Convolutional Network Cascade for Facial Point Detection*, CVPR 2013. Its detector boxes serve as proxies for a single Nikon face. The training pool excludes four matching JPEG CRCs from the validation list and five further duplicate entries. This removes exact duplicates by checksum. Identity and near-duplicate separation have not been verified. The baseline's original training corpus may also overlap other public data.

Of the remaining training faces, 9,010 fit the table and 981 calibrated the gate. Each side contributed 16 candidates, six sampled near the eye. The regression target is a Gaussian of squared distance to the label. [fit.py](fit.py) accumulates normal equations in batches, solves once with L2 regularization, then quantizes the coefficients. Model selection used calibration images. Smoothing and a local texture check improved coverage and rejected flat occluders. Gate 3,166 accepted 1,106 of 1,962 calibration views with five incorrect pairs before the stock patch guard. The 0.5% target is a calibration choice. It gives no guarantee on other data.

Only after choosing the gate did we replay the 3,466 entries from `testImageList.txt`. Each image was resized once to a box width of 32, 48, 64, 96 or 112 px, centred by detector box and edge padded or cropped. Both C paths received the same image and box. Following [the project's eye trainer](../portrait_af/train_eyes.py), each point must fall within 20% of the labelled inter-eye distance of its corresponding eye. A wrong frame has at least one emitted point outside this tolerance. A rejected frame contributes no correct pair. The rows are transformations of the same images.

| Input | Both correct, upstream | Both correct, combined | Both correct, prototype only | Frames with a wrong eye, upstream → combined | Stage 2 passes skipped in combined mode |
|---|---:|---:|---:|---:|---:|
| Original luma | 2,375 (68.52%) | 2,855 (82.37%) | 2,022 (58.34%) | 323 → 201 | 2,040 |
| Quarter luma | 1,901 (54.85%) | 2,245 (64.77%) | 1,505 (43.42%) | 290 → 206 | 1,514 |
| Box jitter | 2,088 (60.24%) | 2,569 (74.12%) | 1,615 (46.60%) | 340 → 266 | 1,653 |
| Taller boxes | 3,044 (87.82%) | 3,145 (90.74%) | 2,011 (58.02%) | 196 → 173 | 2,031 |

The ridge scorer alone supplied 2,022 correct pairs among 2,040 accepted originals and 1,505 among 1,514 accepted quarter-luma inputs. The original raw patch guard rejected 665 quarter-luma frames in both arms. The dim simulation omits sensor noise and defocus. Jitter moves the centre by up to 10% per axis and scales the box by 0.8–1.2. The taller-box test shifts the centre up by 0.13 box widths and sets the height to 1.32 widths. The smaller gain on taller boxes shows how strongly results depend on Nikon's actual box convention.

**Regressions and controls**

- Covering the image-left eye with a flat patch increased proposals on that side from 1,097 to 1,107 out of 3,466. The fast path accepted 16 of these frames. This synthetic occlusion is a stress test.
- One artificial centre box on each of 3,000 [cat and dog images](https://github.com/MLBasic/cats_and_dogs_filtered) yielded 303 → 305 frames with eye proposals and 72 → 77 pairs. Some scenes may include people. These probes force a face box and do not measure how often Nikon would detect a face.
- The [COCO128](https://github.com/ultralytics/ultralytics/blob/main/ultralytics/cfg/datasets/coco128.yaml) development check used 18 boxes on each of 65 images with labels but no person label. Both paths produced eyes on 50 of 1,170 probes, including eight pairs. Boxes from one image are correlated.
- Real faces with both native eyes missing may be harder than these samples. Profiles, glasses, back views, blur, moving subjects, focus accuracy and actual camera power still need on-body testing.

## v0.45.0 compute with a supplied face and module memory

[arm_check.py](arm_check.py) builds [a wrapper](arm_check.c) around the original and experimental `portrait_refresh`. It stubs the clock and traps any full-frame peer attempt. A deterministic reservoir of 40 held-out frames was replayed at two brightness levels. Instruction counts include the patch check, gain path and any fallback, and exclude frame capture, RTOS, result application, display and lens activity.

| Compile target | Input | Baseline mean instructions | Combined mean | Combined reduction | Prototype only mean | Fast accepts |
|---|---|---:|---:|---:|---:|---:|
| Main A9 | Original | 1,866,336 | 980,341 | 47.47% | 162,602 | 23/40 |
| Main A9 | Quarter | 1,961,688 | 928,730 | 52.66% | 133,334 | 19/40 |
| A7 | Original | 1,862,791 | 971,111 | 47.87% | 159,968 | 23/40 |
| A7 | Quarter | 1,958,595 | 921,087 | 52.97% | 131,174 | 19/40 |

Each target passed 80 comparisons in each of the three enabled modes of the four-choice build and five combined-mode fallback controls. Regular **Enable** matched upstream. **Prototype only** returned no eyes on all 38 misses. Its lower mean includes those misses. The main-target combined fast accepts averaged 166,785 instructions on originals. Unsuccessful attempts can add cost, up to 187,960 extra instructions in this sample. The existing SDK's gain correction uses `UDIV`, unsupported by Unicorn's strict A9 CPU profile. Both complete builds ran on the A7 profile. All 42 accepted main-target combined cases and 80 isolation cases also passed on the A9 profile. The largest observed stack region touched by the trial harness was 776 B. This is a sample of the wrapper's call chain. The whole camera task also has other calls.

| Local build | Feature file | Image + BSS | Remaining under 12 MiB |
|---|---:|---:|---:|
| v0.45.0 main | 1,520,516 B | 9,744,560 B | 2,838,352 B |
| v0.45.0-ridge2 main | 1,524,712 B | 9,750,704 B | 2,832,208 B |
| v0.45.0-ridge3 main | 1,737,528 B | 9,966,128 B | 2,616,784 B |
| v0.45.0-ridge4 main | 1,739,768 B | 9,968,368 B | 2,614,544 B |
| v0.45.0-ridge5 main | 1,740,536 B | 9,969,136 B | 2,613,776 B |
| v0.45.0-ridge6 main | 1,742,136 B | 9,970,736 B | 2,612,176 B |
| Companion, all builds | 603,440 B | 7,754,760 B | 4,828,152 B |

The ridge2 main feature file grew by 4,196 B, including 4,160 B of image growth. BSS grew by 1,984 B. With independent search enabled, ridge3 adds 217,012 B of file size and 4,608 B of BSS over the control. Both loaders and the companion feature file matched byte for byte. Building this branch without the trial flag reproduced all four local v0.45.0 binaries byte for byte. A standalone Thumb compile of the scorer had no unresolved runtime helpers or floating-point instructions. All instruction counts are emulator results. Energy per shot and body temperature cannot be derived from them.

## Reproduce from the repository root

For the six-choice build, follow the [face fallback instructions](FALLBACK.md#reproduction) after preparing the inputs below.

The run used Python 3.12, NumPy 2.5.5, Pillow 13.0.0, Unicorn 2.1.4 and pyelftools 0.33. Use LLVM Clang and `ld.lld` on PATH. The upstream contributor used LLVM 20.1.8. The v0.46.0 build used LLVM 20.1.8. The earlier v0.45.0 A/B build used Apple Clang 21 and LLD 22.1.2. Both earlier card builds disabled Clang 21's `-Wunterminated-string-initialization` diagnostic for existing fixed-width menu settings. The main feature link used `--defsym=__aeabi_memclr=__aeabi_memclr4` for a compiler-generated call in the existing Flexible Color menu. The SDK implements that symbol with a byte loop in `extensions/sdk/core/runtime.c`. No SDK implementation changed.

Use a new output directory. The CUHK archive is for research only. Keep the images, fitted weights and resulting card binaries local. The two optional control archives are only used by the replay. No code here downloads data.

| Local name | Source | SHA-256 of the archive used |
|---|---|---|
| `train.zip` | [CUHK training and validation](https://mmlab.ie.cuhk.edu.hk/archive/CNN/data/train.zip) | `ff77865e0391aed233090ba35ac77a4b3c85256ec359704a80bb1ee7bd261fc4` |
| `coco128.zip` | [COCO128](https://github.com/ultralytics/assets/releases/download/v0.0.0/coco128.zip) | `61e5e3028863d8ffc3b81d6a514603954889f0edd5e4b44c4ce60b2da99aeb8e` |
| `animals.zip` | [Cat and dog sample, Git LFS object](https://media.githubusercontent.com/media/MLBasic/cats_and_dogs_filtered/master/cats_and_dogs_filtered.zip) | `67df704071ed59239cbea8d3d2faed788abcf44644910341580660af57a59e8c` |

```sh
python -m pip install numpy pillow unicorn pyelftools
t="$PWD/tools/portrait_ridge"
d="$PWD/artifacts/portrait-ridge"
r="$PWD/artifacts/ridge-repeat"
mkdir -p "$r/upstream"
git archive 0912623e351ef8ea5544fb4469b23a6789803601 extensions host \
  tools/build_ad_card_host.py NOTICE docs/card-installation.md releases/latest |
  tar -xf - -C "$r/upstream"

# The bounds and arithmetic test needs no data or camera.
clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -Iextensions/sdk/core -Iextensions/plugins/people_af \
  "$t/check.c" -o "$r/check"
"$r/check"

python -B "$t/fit.py" "$d/train.zip" "$r/model"
python -B "$t/replay.py" "$d/train.zip" "$r/model" "$r/upstream/extensions" \
  --coco "$d/coco128.zip" --pets "$d/animals.zip" > "$r/results.json"

python -B "$t/arm_check.py" "$d/train.zip" "$r/model" \
  "$r/upstream/extensions" "$PWD/extensions" --count 40 > "$r/arm.json"
```

The separate [menu and overlay replay](ui_check.py) reads an original local C 1.70 update with the repository's existing test loader. Run `python -B tools/portrait_ridge/ui_check.py /path/to/Z7_2_0170.bin`. It uses the native menu tables and copy routine. [Synthetic jobs](ui_check.c) exercise the actual menu callbacks, failed saves, setting changes, eye submission, native eye removal, rejection, expiry, rectangle capacity and clipping in Auto and Wide areas. The test stubs storage and the live camera input. It needs no fitted weights and does not install anything.

For project data, `fit.py` also accepts a directory of NumPy arrays produced by upstream `tools/people_twostage/prepare.py`. It uses two-visible-eye rows from `train_pos`, reserving every tenth frame for calibration. Replay can use an independent labelled archive or the directory's `val_wf` arrays when eye coordinates are present. Box-only WIDER validation annotations cannot score eye locations. This option was checked on a small fixture. The labelled human-eye metrics above all use CUHK.

The single-flag example below builds the four-choice test. For all six choices use the [three trial flags](PAIRS.md#reproduction) with the same fitted files as [ridge6](ASYMMETRY.md#reproduction). Use a clean copy of this branch for the trial. Give the copy a distinct version so the displayed version and packaged `VERSION` agree. The build flag takes a trusted C header generated by `fit.py` and copies it to a temporary build directory. Omitting the flag compiles out the experiment. The [packager](../../tools/build_ad_card_host.py) produces separate card directories for the control and trial.

```sh
mkdir -p "$r/trial"
git archive HEAD extensions host tools/build_ad_card_host.py NOTICE \
  docs/card-installation.md releases/latest | tar -xf - -C "$r/trial"
python - "$r/trial/extensions/sdk/core/version.h" <<'PY'
from pathlib import Path
import sys
header = Path(sys.argv[1])
header.write_text(header.read_text().replace('"v0.46.0"', '"v0.46.0-ridge7"'))
PY
build_card() {
  src="$1"
  shift
  python -B "$src/extensions/build_modules.py" "$@" \
    --output "$src/modules/Z72APP.BIN" --slave-output "$src/modules/Z72SLV.BIN" || exit 1
  python -B "$src/tools/build_ad_card_host.py" --baseline "$src/releases/latest" \
    --modules-dir "$src/modules" --output-dir "$src/card" || exit 1
  (cd "$src/card" && shasum -a 256 -c SHA256SUMS) || exit 1
}
build_card "$r/upstream"
build_card "$r/trial" --people-ridge-weights "$r/model/ridge_weights.h"
```

## Camera A/B plan

Use a Z 7II already running the [1.70-r5 host](../../docs/card-installation.md). Back up the card files first. Use the four final card BINs together, never the intermediate feature images. Follow the project instructions for shutdown, card changes and restoring the original files. No camera, card or host firmware was modified during this experiment.

1. Confirm the displayed version and loading card. In either trial build, compare **Enable → Enable + eye prototype → Enable + eye prototype → Enable** with the same lens, light, AF settings, display brightness and scene. Use **Prototype eyes only** separately to isolate the eye locator. Compare **Prototype face + eyes** and **Proto + NN face backup** on the same six-choice build to isolate the fallback. Check the bar and selected eye on both LCD and EVF.
2. Include a stationary portrait with no native eye, motion, a single eye behind glasses, a turn away, edge crossings and pets. Also include a no-face interval. Record first correct eye acquisition, wrong-side locks, lost frames and focused-eye sharpness. Avoid relying on displayed boxes alone.
3. Export the camera log before and after each run. Read deltas under `[people_af]`. The combined mode reports `model=people_twostage_ridge`. Compare `ridge_runs`, `ridge_hits`, `ridge_frames`, `ridge_total_ms` and `ridge_max_ms`. A hit means the scorer accepted at least one eye. A frame means the extension wrote at least one prototype eye to an AF job. A pair can be reused on several jobs. Neither counter measures lens focus.
4. In `model=ridge_only`, `ridge_native_skipped` counts single-face jobs where Nikon eyes were removed. After any previous work drains, `head_runs` and `eye_runs` should stay flat. A rejected crop should have no new eye points. Check transitions back to **Enable** and **Disable**.
5. In **Proto + NN face backup**, look for `model=cascade_ridge_fallback`. Compare changes in `fallback_runs`, `fallback_boxes` and `fallback_tracks`. A verified neural box can contribute up to three successful tracking reuses. After earlier work drains, `eye_runs` should stay flat. Compare the selected eye with the scene.
6. Compare energy in Wh during equal-duration repeated runs using a suitable external power meter. Keep the power source, temperature, stabilization, EVF/LCD, recording state and scene schedule fixed. Report variance and the fraction of time the shortcut ran. When Nikon supplies both eyes or no face at all, the combined mode offers no saving from the new scorer.
