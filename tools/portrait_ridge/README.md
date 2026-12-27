# A small eye finder for Z 7II People AF

**Experimental, for research use.** This test covers a single frame in which Nikon has found one face and neither eye. On 3,466 held-out face crops the fraction with two correct eye proposals rose from **68.52% to 82.37%**. The test used face boxes from another detector. There are no camera measurements of focus, tracking, power or battery life for this change.

The [optional patch](people.patch) targets [upstream v0.45.0 at 9aaa0af](https://github.com/JKWTCN/z7ii-extensions/tree/9aaa0af20945df3386811500343e7251e611c2ee). The default build does not use the experiment. Older branches with `portrait_fpn16_full_dim_refit` have a different eye model and worker. Build this experiment in a separate copy of the pinned source.

See the raw [replay counts](results/replay.json) and [ARM measurements](results/arm.json). The results contain aggregate numbers only.

## What runs on the camera

[Jiayi's experiment](https://trinkle23897.github.io/beating-neural-nets/) uses hand-designed image features, a directly solved ridge model and empirical selection. Its multi-scale ImageNet classifier uses about 62 MiB of weights. For this much smaller problem, [ridge.h](ridge.h) uses **784 signed bytes** of weights and **1,252 bytes** of caller-owned scratch space.

1. The worker checks the raw face patch, native eye state and active area. It tries the shortcut only for a 24–128 px wide box with enough margin for sampling. It runs before full-frame brightness correction.
2. It samples each eye region on a mirrored 25 × 27 grid in the 384 × 256 luma frame. A four-bit local binary pattern at each interior point describes which neighbours are brighter. The same table scores both sides.
3. At each of 11 × 13 positions, 49 lookups and additions evaluate the one-hot ridge model. A 3 × 3 binomial filter rewards peaks supported by adjacent locations. The two searches use at most 14,014 table lookups. Sampling, feature extraction, filtering and gates also cost instructions.
4. Both eyes need local contrast, plausible separation and tilt, in-box coordinates and membership in the active area. The score gives the weaker eye triple weight. A confident pair skips the neural pass and its gain correction. Other eligible faces continue to the original Stage 2 on the same frame.
5. With a native eye already present the worker takes the original path. If a native eye arrives after a fast result, the stored raw mask is zero so the pair is discarded. The existing 180 ms expiry, image matching, mode, area and stock-eye checks still apply. The 65 ms capture interval, full-frame search, peer protocol, wakeups, animal AF and lens control are unchanged.

The ridge scorer uses integer arithmetic, no heap, no division by a variable and no neural training or pretrained features. The combined camera path still uses the upstream network for fallback. One worker owns the scratch buffer. The scratch union reuses the luma space for the score map after encoding.

## Hardware and reference data

- [nie-yuki's PR #49](https://github.com/JKWTCN/z7ii-extensions/pull/49) reports 68,096 B of Stage 1 weights, 14,824 B for Stage 2, 393,216 B shared static workspace, and a 432 B largest function frame. The contributor counted 13.04 M instructions on A7 for a full detection with refinement, 11.37 M for an empty frame and 1.67 M for eyes only. Their A9 eye count was 1.69 M. Their search target was 15 fps. These are reference figures for a different build.
- The [camera log](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/docs/enhanced-face-detection.md) reports a **51 ms average and 120 ms peak** over 353 detection attempts on the two-stage model. Full-frame detection can run on the second EXPEED 6. The native-face eye path runs on the main processor. The 51 ms is a search measurement and cannot be multiplied by the savings below.
- The [module builder](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/extensions/tools/module.py) targets Thumb, soft-float Cortex-A9 on main and Cortex-A7 on companion. Each feature image has a 4 MiB file cap and a 12 MiB image-plus-BSS cap. The [AF task](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/extensions/sdk/core/subject_af.c) has an 8,192 B stack. The project [discusses uncertainty about the physical core type](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/docs/advanced-pixel-shift/DESIGN.md).
- [PR #65](https://github.com/JKWTCN/z7ii-extensions/pull/65) supplies [people](https://github.com/JKWTCN/z7ii-extensions/tree/9aaa0af/tools/people_twostage) and [bird](https://github.com/JKWTCN/z7ii-extensions/tree/9aaa0af/tools/bird_twostage) training and export tools. The upstream repository includes inference weights. Training images need separate downloads. WIDER FACE with RetinaFace supplies eye labels. CrowdHuman supplies head boxes. COCO, CUB, FGVC and Cars supply cross-class negatives. The [pet guide](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/tools/pet_af/README.md) also lists Oxford-IIIT Pet, CatFLW, DogFLW, AnimalWeb and Tsinghua Dogs for earlier models. The current Gen4 weights come from [ADTouGou's PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61).

## Offline comparison

The input was the research-only [CUHK facial point training archive](https://mmlab.ie.cuhk.edu.hk/archive/CNN/). Credit to Y. Sun, X. Wang and X. Tang, *Deep Convolutional Network Cascade for Facial Point Detection*, CVPR 2013. Its detector boxes serve as proxies for a single Nikon face. The training pool excludes four matching JPEG CRCs from the validation list and five further duplicate entries. This removes exact duplicates by checksum. Identity and near-duplicate separation have not been verified. The baseline's original training corpus may also overlap other public data.

Of the remaining training faces, 9,010 fit the table and 981 calibrated the gate. Each side contributed 16 candidates, six sampled near the eye. The regression target is a Gaussian of squared distance to the label. [fit.py](fit.py) accumulates normal equations in batches, solves once with L2 regularization, then quantizes the coefficients. Model selection used calibration images. Smoothing and a local texture check improved coverage and rejected flat occluders. Gate 3,166 accepted 1,106 of 1,962 calibration views with five incorrect pairs before the stock patch guard. The 0.5% target is a calibration choice. It gives no guarantee on other data.

Only after choosing the gate did we replay the 3,466 entries from `testImageList.txt`. Each image was resized once to a box width of 32, 48, 64, 96 or 112 px, centred by detector box and edge padded or cropped. Both C paths received the same image and box. Following [the project's eye trainer](../portrait_af/train_eyes.py), each point must fall within 20% of the labelled inter-eye distance of its corresponding eye. A wrong frame has at least one emitted point outside this tolerance. A rejected frame contributes no correct pair. The rows are transformations of the same images.

| Input | Both correct, upstream | Both correct, combined | Frames with a wrong eye, upstream → combined | Stage 2 passes skipped |
|---|---:|---:|---:|---:|
| Original luma | 2,375 (68.52%) | 2,855 (82.37%) | 323 → 201 | 2,040 |
| Quarter luma | 1,901 (54.85%) | 2,245 (64.77%) | 290 → 206 | 1,514 |
| Box jitter | 2,088 (60.24%) | 2,569 (74.12%) | 340 → 266 | 1,653 |
| Taller boxes | 3,044 (87.82%) | 3,145 (90.74%) | 196 → 173 | 2,031 |

The ridge scorer alone supplied 2,022 correct pairs among 2,040 accepted originals and 1,505 among 1,514 accepted quarter-luma inputs. The original raw patch guard rejected 665 quarter-luma frames in both arms. The dim simulation omits sensor noise and defocus. Jitter moves the centre by up to 10% per axis and scales the box by 0.8–1.2. The taller-box test shifts the centre up by 0.13 box widths and sets the height to 1.32 widths. The smaller gain on taller boxes shows how strongly results depend on Nikon's actual box convention.

**Regressions and controls**

- Covering the image-left eye with a flat patch increased proposals on that side from 1,097 to 1,107 out of 3,466. The fast path accepted 16 of these frames. This synthetic occlusion is a stress test.
- One artificial centre box on each of 3,000 [cat and dog images](https://github.com/MLBasic/cats_and_dogs_filtered) yielded 303 → 305 frames with eye proposals and 72 → 77 pairs. Some scenes may include people. These probes force a face box and do not measure how often Nikon would detect a face.
- The [COCO128](https://github.com/ultralytics/ultralytics/blob/main/ultralytics/cfg/datasets/coco128.yaml) development check used 18 boxes on each of 65 images with labels but no person label. Both paths produced eyes on 50 of 1,170 probes, including eight pairs. Boxes from one image are correlated.
- Real faces with both native eyes missing may be harder than these samples. Profiles, glasses, back views, blur, moving subjects, focus accuracy and actual camera power still need on-body testing.

## Compute and memory

[arm_check.py](arm_check.py) builds [a wrapper](arm_check.c) around the actual original and patched `portrait_refresh`. It stubs the clock and traps any full-frame peer attempt. A deterministic reservoir of 40 held-out frames was replayed twice. Instruction counts include the patch check, gain path and any fallback, and exclude frame capture, RTOS, result application, display and lens activity.

| Compile target | Input | Baseline mean instructions | Combined mean | Reduction | Fast accepts |
|---|---|---:|---:|---:|---:|
| Main A9 | Original | 1,866,334 | 980,701 | 47.45% | 23/40 |
| Main A9 | Quarter | 1,961,686 | 929,029 | 52.64% | 19/40 |
| A7 | Original | 1,862,789 | 968,280 | 48.02% | 23/40 |
| A7 | Quarter | 1,958,593 | 918,750 | 53.09% | 19/40 |

Both targets passed 80 host comparisons and five fallback controls per target. The main-target fast accepts averaged 163,904 instructions on originals. Unsuccessful attempts can add cost, up to 192,540 extra instructions in this sample. The existing SDK's gain correction uses `UDIV`, unsupported by Unicorn's strict A9 CPU profile. Both complete builds ran on the A7 profile. All 42 accepted main-target cases also matched on the A9 profile. The largest observed stack region touched by the A/B harness on the combined path was 776 B. This is a sample of the wrapper's call chain. The whole camera task also has other calls.

| Local build | Feature file | Image + BSS | Remaining under 12 MiB |
|---|---:|---:|---:|
| v0.45.0 main | 1,520,516 B | 9,744,560 B | 2,838,352 B |
| v0.45.0-ridge1 main | 1,523,140 B | 9,748,464 B | 2,834,448 B |
| Companion, both builds | 603,440 B | 7,754,760 B | 4,828,152 B |

The main feature file grew by 2,624 B and BSS by 1,280 B. Both loaders and the companion feature file matched byte for byte. A standalone Thumb compile of the scorer had no unresolved runtime helpers or floating-point instructions. All instruction counts are emulator results. Energy per shot and body temperature cannot be derived from them.

## Reproduce from the repository root

The run used Python 3.12, NumPy 2.5.5, Pillow 13.0.0, Unicorn 2.1.4 and pyelftools 0.33. Use LLVM Clang and `ld.lld` on PATH. The upstream contributor used LLVM 20.1.8. This local A/B build used Apple Clang 21 and LLD 22.1.2. Both card builds disabled Clang 21's `-Wunterminated-string-initialization` diagnostic for existing fixed-width menu settings. The main feature link used `--defsym=__aeabi_memclr=__aeabi_memclr4` for a compiler-generated call in the existing Flexible Color menu. The SDK implements that symbol with a byte loop in `extensions/sdk/core/runtime.c`. No SDK implementation changed.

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
git archive 9aaa0af20945df3386811500343e7251e611c2ee extensions host \
  tools/build_ad_card_host.py NOTICE docs/card-installation.md releases/latest |
  tar -xf - -C "$r/upstream"

# The bounds and arithmetic test needs no data or camera.
clang -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -fno-sanitize-recover=all -Iextensions/sdk/core "$t/check.c" -o "$r/check"
"$r/check"

python -B "$t/fit.py" "$d/train.zip" "$r/model"
python -B "$t/replay.py" "$d/train.zip" "$r/model" "$r/upstream/extensions" \
  --coco "$d/coco128.zip" --pets "$d/animals.zip" > "$r/results.json"

cp -R "$r/upstream" "$r/trial"
patch -p1 -d "$r/trial" < "$t/people.patch"
cp "$t/ridge.h" "$r/model/ridge_weights.h" "$r/trial/extensions/plugins/people_af/"
python -B "$t/arm_check.py" "$d/train.zip" "$r/model" \
  "$r/upstream/extensions" "$r/trial/extensions" --count 40 > "$r/arm.json"
```

For project data, `fit.py` also accepts a directory of NumPy arrays produced by upstream `tools/people_twostage/prepare.py`. It uses two-visible-eye rows from `train_pos`, reserving every tenth frame for calibration. Replay can use an independent labelled archive or the directory's `val_wf` arrays when eye coordinates are present. Box-only WIDER validation annotations cannot score eye locations. This option was checked on a small fixture. The labelled human-eye metrics above all use CUHK.

The [upstream packager](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/tools/build_ad_card_host.py) produces separate card directories for the control and trial builds.

```sh
for variant in upstream trial; do
  src="$r/$variant"
  python -B "$src/extensions/build_modules.py" \
    --output "$src/modules/Z72APP.BIN" --slave-output "$src/modules/Z72SLV.BIN" || exit 1
  python -B "$src/tools/build_ad_card_host.py" --baseline "$src/releases/latest" \
    --modules-dir "$src/modules" --output-dir "$src/card" || exit 1
  (cd "$src/card" && shasum -a 256 -c SHA256SUMS) || exit 1
done
```

## Camera A/B plan

Use a Z 7II already running the [1.70-r5 host](https://github.com/JKWTCN/z7ii-extensions/blob/9aaa0af/docs/quick-start.md#copy-the-module). Back up the card files first. Use the four final card BINs together, never the intermediate feature images. Follow the project instructions for shutdown, card changes and restoring the original files. No camera, card or host firmware was modified during this experiment.

1. Confirm the displayed version and loading card. The trial displays `v0.45.0-ridge1`. Enable Enhanced face detection in a supported People area. Compare the same lens, light, AF settings, display brightness and scene in control → trial → trial → control order.
2. Include a stationary portrait with no native eye, motion, a single eye behind glasses, a turn away, edge crossings and pets. Also include a no-face interval. Record first correct eye acquisition, wrong-side locks, lost frames and focused-eye sharpness. Avoid relying on displayed boxes alone.
3. Export the camera log after each run. Under `[people_af]` the trial reports `model=people_twostage_ridge`, `ridge_runs`, `ridge_hits`, `ridge_total_ms` and `ridge_max_ms`. Use counter deltas. A hit means the worker skipped Stage 2. The camera may still discard that result. Existing `eye_runs` and `eye_avg_ms` describe remaining neural eye calls. Count `eye_frames` separately.
4. Compare energy in Wh during equal-duration repeated runs using a suitable external power meter. Keep the power source, temperature, stabilization, EVF/LCD, recording state and scene schedule fixed. Report variance and the fraction of time the shortcut ran. When Nikon supplies both eyes or no face at all, this test offers no saving from the new scorer.
