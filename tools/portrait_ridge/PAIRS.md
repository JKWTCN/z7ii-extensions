# Verifying an eye pair on the Z 7II

For the results on this page use [the ridge4 revision](https://github.com/jackControls/z7ii-extensions/tree/fdfc9e0c916d468182b56e70d3f9d10c24b45c32). The [ridge5 search](ACQUISITION.md) changes which faces reach the verifier. [Ridge6](ASYMMETRY.md) also supports a single eye.

Select **Photo Shooting Menu → Enhanced face detection → Prototype face + eyes**. The ridge4 trial changes only the eye stage in that mode. It keeps the [ridge3 face search, local light metering and tracker](SEARCH.md). Both builds use the 384 × 256 luma frame directly, ignore Nikon's face and eye coordinates on valid jobs and bypass the project's neural stages. Nikon still runs its recognition before the hook. **Prototype eyes only** requires Nikon's face box.

## Normal light

Of 3,466 CUHK test portraits, ridge3 found a usable face on 3,085 and withheld eyes on 823 of those. A second check of the eye pair addressed the larger source of misses. The face detector and its thresholds stayed fixed.

| Original luma | ridge3 | ridge4 | Neural |
|---|---:|---:|---:|
| Correct eye pairs | 2,212 (63.82%) | 2,678 (77.26%) | 2,681 (77.35%) |
| Frames with any wrong eye | 50 | 94 | 323 |
| Face or head without eyes | 823 | 313 | 27 |
| No box | 381 | 381 | 364 |

The neural model can return one eye. Each correct point must be within 20% of the labelled inter-eye distance. A pair needs two correct points. The proposal counts include all 3,466 images. This is an offline comparison on repeatedly used development data. The three-frame difference does not establish equivalence or predict lens focus.

[Paired replay](results/pair_delta.json) confirmed identical face boxes and search statistics. Of the 823 earlier face-only frames, 474 gained correct pairs, 60 gained a wrong eye and 289 stayed face-only. Ten wrong pairs became correct. Eighteen correct pairs became face-only, and none became wrong. The net gain was 466 correct pairs with 44 more frames containing a wrong eye.

| Input box width used to resize the portrait | Images | Correct pairs, ridge3 → ridge4 | Wrong frames, ridge3 → ridge4 |
|---|---:|---:|---:|
| 32 px | 673 | 432 → 503 | 14 → 15 |
| 48 px | 691 | 462 → 552 | 7 → 11 |
| 64 px | 717 | 458 → 567 | 11 → 29 |
| 96 px | 704 | 450 → 547 | 5 → 21 |
| 112 px | 681 | 410 → 509 | 13 → 18 |

## Other conditions and limitations

[Full-frame replay](results/pairs.json) uses the [same protocol and image transformations](SEARCH.md#full-frame-results). No path received the ground-truth face coordinates. Each lighting row reuses the same portraits.

| Input | Correct, ridge3 → ridge4 | Correct, neural | Wrong frames, ridge3 → ridge4 | Wrong frames, neural |
|---|---:|---:|---:|---:|
| Quarter luma | 1,717 → 2,090 | 2,310 | 28 → 39 | 302 |
| Shaded subject in a bright scene | 1,339 → 1,528 | 876 | 22 → 27 | 87 |
| Bright subject in a dark scene | 2,322 → 2,758 | 1,134 | 48 → 63 | 223 |

- With the left eye covered by a synthetic flat patch, 45 frames still produced pairs, up from 39. An earlier verifier without the extra texture check produced 118. This regression prompted the texture check. The final count is a development result.
- On 3,000 pet images, pair proposals increased from 17 to 24. Some contain people. Both versions returned zero boxes on the 65 COCO128 controls without person labels.
- WIDER FACE hits stayed at 954 of 3,000 eligible frames versus 1,242 neural hits. The shaded subset stayed at 11 of 144 versus 21. WIDER validation boxes cannot score eye placement. Face acquisition remains a limitation.
- Motion replay starts on the 2,354 matched boxes. Correct pairs on the 37,664 translated frames rose from 27,008 to 32,662. These are correlated synthetic translations. Test real motion, glasses, occlusion, profiles, false locks, focus sharpness, latency and power on the camera before considering a default change.

## Implementation and cost

[fit_pairs.py](fit_pairs.py) uses only the original 9,010 fitting portraits. It samples small offsets, common shifts, one-sided errors and covered eyes, including quarter luma on every fourth portrait. An example is positive when both offsets are under 16% of the eye spacing and neither eye is artificially covered. The L2 fit used 80,121 valid patches and yielded 1,215 signed bytes of weights. The 981 calibration portraits guided the scoring rules. The test portraits were excluded from the fit.

1. The existing 784-byte ridge table proposes pairs from up to three crop widths. Geometry, per-eye texture and active-area checks still apply. A pair scoring at least 114% of the original gate skips further crops and the second regression, subject to the final texture check.
2. For remaining candidates scoring at least half the original gate, [pair_check.h](../../extensions/plugins/people_af/pair_check.h) rotates and scales the sampling grid so the proposed eyes land 16 samples apart. A 29 × 17 patch covers both eyes and the bridge of the nose. Its 27 × 15 interior supplies centred luma and absolute horizontal and vertical differences. The dot product is normalized by total absolute feature magnitude. The combined score must reach two thirds of the original gate. Integer cross products compare candidates without dividing by a variable.
3. A grid of 4 × 4 tiles around each eye must retain at least 2.5% of the patch's luma span. If the winning pair fails, only the verified face remains. The verifier shares the 1,252-byte ridge workspace. There is no additional frame copy, heap allocation or peer request.

[Strict Thumb A9 checks](results/pairs_arm.json) passed 18 worker cases. For a separate eye-stage comparison, a deterministic reservoir selected 48 shared face detections before considering eye success. The mean fell from 481,825 to 470,152 instructions (2.42%). The maximum rose from 487,212 to 589,422. Eye-stage stack usage reached 424 bytes. The ridge4 main file grew by 2,240 bytes over ridge3 with unchanged BSS. These measurements exclude actual camera scheduling, display and lens activity. No battery saving has been established.

## Reproduction

Start with the [original ridge fit](README.md#reproduce-from-the-repository-root) and [Pico and WIDER inputs](SEARCH.md#reproduction). Use a fresh model directory for ridge4. Keep the fitted headers and binaries local under the CUHK research terms. The replay scripts use the verifier when `pair_weights.h` is present in the specified model directory. The camera builder requires the explicit third flag.

```sh
mkdir -p "$r/model4"
cp "$r/model/ridge_weights.h" "$r/model/weights.npz" "$r/model4/"
python -B "$t/fit_pairs.py" "$d/train.zip" "$r/model4" --verifier-only
python -B "$t/pair_replay.py" "$r/upstream/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" > "$r/pair_delta.json"
python -B "$t/search_replay.py" "$r/upstream/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/WIDER_val.zip" "$d/wider_face_split.zip" \
  --coco "$d/coco128.zip" --animals "$d/animals.zip" > "$r/pairs.json"
python -B "$t/search_arm.py" "$r/upstream/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/coco128.zip" --pair-cost 48 > "$r/pairs_arm.json"
clang -std=c11 -O1 -g -Wall -Wextra -Werror -Wno-unused-function \
  -fsanitize=address,undefined -fno-sanitize-recover=all -DTEST_SEARCH -DZ72_PEOPLE_PAIR \
  -Iextensions/sdk/core -Iextensions/plugins/people_af -I"$r" -I"$r/model4" \
  "$t/check.c" -o "$r/check-pairs"
"$r/check-pairs"
```

For the [local card build](README.md#reproduce-from-the-repository-root), use a fresh trial copy with the version suffix `ridge4`. Replace the trial build command with the following.

```sh
build_card "$r/trial" --people-ridge-weights "$r/model4/ridge_weights.h" \
  --people-face-cascade "$d/facefinder" --people-pair-weights "$r/model4/pair_weights.h"
```

For the on-body comparison use ridge3 and ridge4 with the same menu choice, scene and camera settings. Confirm the displayed version for each run. In both builds `model=cascade_ridge` should be active, and `head_runs` and `eye_runs` should stay flat once pending work drains. The display bar marks submitted prototype eyes. It does not confirm focus.
