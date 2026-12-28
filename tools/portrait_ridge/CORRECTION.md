# Eye position correction and small faces

**Prototype face + eyes** and **Proto + NN face backup** can refine a pair that has already passed the [eye checks](CONTEXT.md). The corrected points feed the usual AF and marker paths. The step cannot create an eye, replace a single, change the selected face or update the tracking seed. The native-face modes, default build and menu are unchanged.

## How it works

1. [Fit four displacements](fit_pairs.py) on the original CUHK fitting split. Perturb the labeled eye positions, vary the scale and simulate side lighting on every third portrait. The targets are the two offsets for each eye in a coordinate system with the eyes 16 pixels apart. A separate linear fit uses 61,968 valid patches. The original verifier still uses 80,121.
2. Reuse the 29 × 17 aligned patch on a strong first match. After ranking several alternatives, resample the winner because the last patch may belong to another candidate. The [verifier and displacement fit](../../extensions/plugins/people_af/pair_check.h) share centered luma, absolute horizontal and vertical differences and L1 normalization.
3. [Rotate and scale](../../extensions/plugins/people_af/face_search.h) the four outputs into the current 384 × 256 image. Move one pixel along an axis only if the predicted error exceeds one pixel on that axis. A diagonal adjustment can move an eye by √2 pixels. There is one attempt per pair.
4. Require both points strictly inside the face and in the active AF area. Repeat the patch bounds, separation, tilt, texture and contrast checks. The new normalized verifier score must reach 1,000 and exceed the previous score by more than 150. On failure retain both original points. All arithmetic on the worker is integer, with 64-bit products for rotation and score comparisons.

The design draws on [supervised descent for face alignment](https://openaccess.thecvf.com/content_cvpr_2013/papers/Xiong_Supervised_Descent_Method_2013_CVPR_paper.pdf). This implementation uses a single step with the features already available in the worker.

## Labeled results

The [comparison](results/correction.json) uses the same 3,466 CUHK validation portraits for each condition. These are development tests with repeated identities. Each frame starts cold with neural face backup. Both eyes must be within 20% of the labeled eye separation. Mean error averages the two Euclidean distances on every emitted pair, in AF pixels. A wrong-eye frame includes any out-of-tolerance output, including singles.

| Condition | Correct pairs before → after | Wrong-eye frames | Mean error in px | Pairs closer / farther |
|---|---:|---:|---:|---:|
| Regular | 3,003 → 3,018 | 144 → 129 | 2.443 → 2.251 | 1,068 / 142 |
| 24–31 px | 2,855 → 2,874 | 173 → 154 | 1.141 → 1.072 | 574 / 98 |
| Simulated side shadow | 2,211 → 2,215 | 163 → 159 | 3.701 → 3.633 | 343 / 58 |
| 24–31 px with side shadow | 1,487 → 1,489 | 139 → 137 | 1.705 → 1.688 | 86 / 16 |

Forty pair results crossed into tolerance and none crossed out. Some coordinates still got worse. With reflection, different scales and a different translation seed, correct pairs rose from 2,954 to 2,972 and from 2,831 to 2,851 on small faces. On the asymmetric subset with side shadow the regular count stayed at 460 / 1,033. The previous covered-side errors remain, including 68 regular and 101 small. The tests check that every eye mask, single coordinate, box and search statistic stays identical.

Without neural backup, regular pairs rose from 2,932 to 2,946 and small pairs from 2,785 to 2,804. On 354 labeled translation steps after a neural rescue, correct pairs rose from 213 to 216. The tracker reused 348 borrowed boxes, all within two pixels of the expected shift. WIDER small-face matches stayed at 282 / 652 with backup, including 14 / 86 shaded targets. Acquisition is still the main limitation for those scenes.

## Tracking enabled

The [first minute](https://www.youtube.com/watch?v=zpYxxFhX5OA) uses the [same player captures](ASYMMETRY.md#first-minute-replay) and two resets for gaps over 180 ms. Both trials use the same 384 × 256 input. The v0.46.0 control ran full-frame on every capture and produced eyes in 438 / 616 frames. The videos have no eye labels. Agreement means both points fall within 20% of the neural eye separation on frames with two pairs.

| Pass | Eyes before and after | Pairs adjusted | Neural agreement before → after | Mean motion before → after |
|---|---:|---:|---:|---:|
| Independent | 323 / 616 | 114 / 322 | 280 → 282 of 316 | 1.096 → 1.035 px |
| Neural face backup | 426 / 616 | 149 / 423 | 359 → 363 of 411 | 1.361 → 1.313 px |
| [Six other clips](CONTEXT.md#additional-multi-person-clips), backup | 349 / 680 | 102 / 344 | 201 → 204 of 311 | Varies by clip |

Motion subtracts the face center from each point before measuring the step between consecutive pairs on a continued track. There were 249 such transitions with backup on the first minute. Motion includes real head movement. It rose slightly on Guiyang and Kyoto. The detectors sometimes choose different people. None of these comparisons measures lens focus, latency or battery use.

## Higher-resolution luminance

The [C 1.70 AF input contract](../../extensions/sdk/core/subject_af_face_frame.h) checks a 384 × 256 plane with 384-byte rows, the owning job, sequence and ring slot. The [live-view callback](../../extensions/sdk/display/live_frame.c) can separately read a Y plane while the display owns its descriptor. The [manual focus meter](../../extensions/plugins/non_cpu_focus/meter.c) maps a panel rectangle into that source using the visible crop, pitch and viewport. The [screenshot display sizes](../../extensions/plugins/screenshots/viewport.c) alone cannot establish the source resolution.

With the full-frame experiment built, the [waveform](../../extensions/plugins/histogram_horizon/waveform.c) records each output's most recent valid photo sample width and height before rotation. This adds no image reads or hooks. No plane pointer leaves the callback and no display result goes to AF.

1. In photo live view at normal magnification, choose **Custom photo DISP → Exposure graph → Waveform** for a monitor page and a viewfinder page. [Display setup](../../docs/histogram-horizon.md#english)
2. Show each page until the graph updates. Choose **Setup Menu → Export log** before power-off. In `[photo_luma]`, check `lcd_width`, `lcd_height`, `evf_width` and `evf_height`. Zero means no valid sample for that output since startup. The values persist across page switches. Repeat separately for other crops.
3. Even with larger dimensions, check actual detail, zoom, orientation, viewport mapping and frame age on a moving subject. A future test should copy only a bounded eye region during descriptor ownership, reject mismatched frames and keep the AF-only result on any uncertainty. The repository establishes no shared frame identifier between these paths.

To quantify the potential benefit, the replay keeps 527 detections under 20 px wide fixed. It doubles the density either by enlarging the low-resolution image or by resampling the original portrait. Both use identical boxes and rounding back to AF pixels.

| Input | Frames with eyes | Correct pairs | Frames with a wrong eye |
|---|---:|---:|---:|
| Current camera policy | 0 | 0 | 0 |
| Bilinear enlargement | 477 | 412 | 54 |
| Original portrait sampled at 2× density | 492 | 466 | 25 |

These crops simulate perfect synchronization. The latter result still includes 25 errors. The camera retains face-only tracking below 20 px. No live-view dimensions or higher-resolution AF performance have been measured on a body.

## Compute and size

The A9 eye fixture compared the same 452 boxes using the actual cascade or borrowed-box path. Both builds matched host coordinates. Total eye work rose from 218,032,171 to 248,743,197 emulated instructions (+14.1%). Peak touched stack in this fixture rose from 528 to 568 bytes. On the 443 boxes at least 20 px wide, the mean rose from 0.492M to 0.561M instructions. These counts exclude face acquisition, scheduling and display work.

The additional signed table uses 4,860 bytes. With LLVM 20.1.8 and all prototype options the main file grew 6,668 bytes to 1,812,076. Image and BSS occupy 11,002,672 bytes, leaving 1,580,240 under 12 MiB. The companion and loaders were unchanged. All four default card files matched the published v0.46.0 release.

## Reproduction

Follow the [backup setup](FALLBACK.md#reproduction) for the v0.46.0 reference, data and base ridge fit. Use a fresh output directory and the [same clip intervals](CONTEXT.md#additional-multi-person-clips). Old verifier headers still work without correction. Use `--verifier-only` for the previous fit.

```sh
t=tools/portrait_ridge
mkdir -p "$r/prior8" "$r/model9"
git archive 16e25660d6b6ab26f82893fc9997fdc69802b1bf extensions/sdk \
  extensions/plugins/people_af extensions/plugins/bird_af | tar -xf - -C "$r/prior8"
cp "$r/model/ridge_weights.h" "$r/model/weights.npz" "$r/model9/"
python -B "$t/fit_pairs.py" "$d/train.zip" "$r/model9"
python -B "$t/correction_replay.py" "$u" "$r/prior8/extensions" "$r/model9" "$d/facefinder" \
  --data "$d/train.zip" --screen "$r/screen" --clips "$r/clips" --arm
python -B "$t/ui_check.py" Z7_2_0170.bin
```

The [replay](correction_replay.py) accepts any subset of the three inputs. `--arm` needs `--screen` and counts every instruction on the two eye paths. Use the [full backup replay and build commands](FALLBACK.md#reproduction) with `model9` for the remaining controls and card build. The UI test supplies synthetic display descriptors. Keep the images, fit and test modules local.
