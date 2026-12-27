# Independent acquisition of small and shaded faces

This page describes [the ridge5 revision](https://github.com/jackControls/z7ii-extensions/tree/4914ba217ac930f9d7524ac14d09b8d57225770c). For the current detector and the v0.46.0 reference see [ridge6](ASYMMETRY.md).

In **Photo Shooting Menu → Enhanced face detection → Prototype face + eyes**, ridge5 searches for one face from the 384 × 256 luma image. It takes no Nikon coordinates and uses neither neural stage. Nikon still runs recognition and controls the lens. This is an experimental build. Use **Enable** for ordinary shooting.

The search matched **1,224 of 3,000** eligible WIDER scenes, up from 954 with ridge4. The project's neural path matched 1,242. Small faces account for most of the gain. The new search still misses many shaded faces, and its unmatched proposals rose from 27 to 39. No camera timing, focus or power measurements are available.

## What changed

The [face search](../../extensions/plugins/people_af/face_search.h) has a fixed budget of 65,536 tree evaluations. The previous scan often spent it before reaching small subjects. Two more square windows, 22 and 18 px, now follow the 28 px scale. The 48 px window advances by seven pixels instead of eight. The detector can return a 16 px face box. **Returned boxes under 24 px stay face-only.** The existing eye locator needs a crop at least 24 px wide. Forcing that crop onto a smaller subject would sample surrounding pixels.

### A test for facial proportions

In 9,010 CUHK fitting portraits the 5th, 50th and 95th percentiles of horizontal eye separation divided by the supplied face width were 0.375, 0.472 and 0.556. The eye midpoint was typically 0.248 widths above the crop centre. At a width of 16 px this leaves roughly 6–9 px between eye centres. Individual eyelid curvature and iris shape are poorly sampled. These ratios depend on the crop convention, pose and dataset.

[Viola and Jones, Fig. 5](https://pages.cs.wisc.edu/~dyer/cs534/papers/face-detection-viola-jones.pdf#page=8) describes local eye and cheek contrasts. Here we use seven luma samples from a square window of side `s`. The existing conversion from square to face width is about `0.8s`. A separation near `0.47 × 0.8s` is close to `6s/16`. The vertical and outer offsets use the observed contrast pattern on the development windows. Offsets are rounded in pixels, with positive y down.

| Samples | x relative to centre | y relative to centre |
|---|---:|---:|
| Forehead F | 0 | −5s/16 |
| Temples T₁, T₂ | ±6s/16 | −4s/16 |
| Eye regions E₁, E₂ | ±3s/16 | −2s/16 |
| Upper cheeks C₁, C₂ | ±3s/16 | +s/16 |

For scan windows up to 48 px, let `E = E₁ + E₂`, `L = 2F + C₁ + C₂` and `D = E + T₁ + T₂`. Run the cascade when `L > 2E` and `L − D > 4 + floor(D / k)`. Use `k = 4` up to 28 px and `k = 8` above that. A shift implements the division. Pooling both sides tolerates uneven lighting. The small floor rejects flat regions. This filter can reject real faces, especially in profile or under strong directional light. It never supplies an eye coordinate or approves a detection itself.

For each surviving window, discard the brightest and darkest of nine local luma samples. The trimmed mean selects 4× contrast gain below 48, 2× below 96 and 1× otherwise. The motion template, patch guard and eye input still use raw pixels. A bright background cannot set the gain for the entire frame.

If the scan has a positive peak but fails the usual acceptance rule, try at most 26 nearby windows on three scales. The original point cannot count again. At least two fresh responses must reach margin 3 and the best must reach 5. Each test reserves enough budget to finish the cascade. The [tracker](SEARCH.md#what-runs-in-the-worker) verifies the winning window every fourth interval. The [eye verifier](PAIRS.md) and both fitted tables are unchanged.

## Where the neural model still leads

[Paired results](results/face_groups.json) use the same WIDER validation images and the same v0.45.0 [neural worker logic](../../extensions/plugins/people_af/people_twostage_infer.h) as the [earlier comparison](SEARCH.md#full-frame-results). One cold proposal per frame must overlap a valid face of at least 8 × 8 px at IoU ≥ 0.50. A neural head box can overlap a real face poorly. Unmatched proposals include localization differences. This is a single-target AF comparison, distinct from official WIDER AP.

The first table groups each image once by its **largest eligible face width**. A match on any eligible face counts.

| Largest face | Frames | Neural | ridge4 | ridge5 |
|---|---:|---:|---:|---:|
| 8 to <16 px | 663 | 67 | 1 | 88 |
| 16 to <24 px | 733 | 228 | 148 | 279 |
| 24 to <32 px | 460 | 243 | 208 | 215 |
| 32 to <48 px | 548 | 303 | 267 | 287 |
| 48 to <96 px | 476 | 330 | 281 | 303 |
| 96 to <129 px | 79 | 55 | 41 | 43 |
| 129 px and over | 41 | 16 | 8 | 9 |
| All | 3,000 | 1,242 | 954 | 1,224 |

Ridge5 gained 304 frames and lost 34 versus ridge4. The neural and ridge5 totals are close, yet 353 frames matched only with neural and 335 only with ridge5. We used every third WIDER frame starting at index zero to explore variants. On the other 1,993 eligible frames, neural, ridge4 and ridge5 scored 838, 646 and 802. Earlier versions have already used these validation sets. Treat all numbers as development results.

The next table counts a hit only on a **label in the stated group**. Frames with multiple faces may appear in several rows. For shade, the label's central third must average below 68 while the frame averages at least 68. This measures brightness, which can also reflect hair, pose or occlusion.

| Target face | Frames | Neural | ridge4 | ridge5 |
|---|---:|---:|---:|---:|
| 8 to <16 px | 1,344 | 105 | 2 | 173 |
| 16 to <24 px | 1,126 | 260 | 205 | 288 |
| 24 to <32 px | 652 | 230 | 202 | 190 |
| 32 to <48 px | 627 | 272 | 240 | 247 |
| 48 to <96 px | 485 | 310 | 259 | 278 |
| Shaded, 8 to <24 px | 545 | 14 | 1 | 7 |
| Shaded, 24–128 px | 144 | 21 | 11 | 13 |

For 24 to <32 px targets, ridge5 gained 15 and lost 27. On 144 scenes with a shaded 24–128 px face, ridge5 found the shaded face 13 times, another labelled face 37 times, an unmatched box twice and no box 92 times. The two extra hits over ridge4 are too few to establish a reliable change. On the 545 scenes with smaller shaded faces, the neural and ridge5 hits were disjoint.

## Cost and controls

The [full replay](results/acquisition.json) includes 3,226 original WIDER frames. The first column of counts below scores the 3,000 eligible frames. Work statistics cover all 3,226. Each control changes just the named part of ridge5 and keeps the same tree limit.

| Search | Matches | Unmatched | Budget stops | Mean trees |
|---|---:|---:|---:|---:|
| [ridge4](results/pairs.json) | 954 | 27 | 1,269 | 52,660 |
| Skip the seven-sample filter | 989 | 26 | 2,686 | 57,288 |
| Skip nearby retries | 1,130 | 34 | 321 | 38,788 |
| Restore the 34 and 68 gain thresholds | 1,221 | 37 | 305 | 38,517 |
| ridge5 | 1,224 | 39 | 365 | 39,469 |

The geometry check frees enough work to reach small faces. Restoring the earlier gain cutoffs scored 14 on the 144 shaded scenes, one more than ridge5. In the simulated shaded portraits, the new cutoffs raised correct pairs from 1,787 to 1,999 and wrong frames from 33 to 47. On the original portraits the same change moved correct pairs from 2,774 to 2,770.

The original WIDER replay produced 777 eye pairs versus 868 previously. WIDER box labels cannot verify where those eyes landed. The 3,000 pet images yielded 42 boxes and 27 pairs, up from 37 and 24. Some contain people. Neither independent version proposed a box on the 65 COCO128 backgrounds.

**Motion.** From 361 matched face-only boxes under 24 px wide, translate the image by (±3, ±2) pixels toward the centre for eight intervals and reverse for eight. The original label still matched on 5,532 of 5,776 steps. These include 4,231 patch tracks, 1,065 local verifications and 480 searches. The test conditions on successful starts and simulates only translation.

**Eyes.** Each row uses the same 3,466 shifted CUHK test portraits. Each correct point must be within 20% of the labelled inter-eye distance. A wrong frame has at least one wrong point. Mixed light relights a region around the face using the [previous protocol](SEARCH.md#full-frame-results). These simulations omit sensor noise, flare and defocus.

| Scene | Neural correct pairs | ridge4 | ridge5 | Wrong frames, neural / ridge4 / ridge5 |
|---|---:|---:|---:|---:|
| Original | 2,681 | 2,678 | 2,770 | 323 / 94 / 105 |
| Quarter luma | 2,310 | 2,090 | 2,245 | 302 / 39 / 51 |
| Quarter-luma subject, bright background | 876 | 1,528 | 1,999 | 87 / 27 / 47 |
| Original subject, dark background | 1,134 | 2,758 | 2,815 | 223 / 63 / 81 |

[Strict Thumb A9 emulation](results/acquisition_arm.json) passed 21 worker probes. A selected small face took 8.56 million instructions to acquire and 195,091 to track. One scene reaching the tree limit and still returning eyes took 11.75 million instructions. The maximum observed stack region was 652 B. Tree counts omit the new filter, and these probes give neither worst-case latency nor energy. The [trainer's A7 count](https://github.com/JKWTCN/z7ii-extensions/pull/49) used different inputs and a different processor. The main file grows by 768 B over ridge4. BSS is unchanged. Both loaders and the companion match the control.

## Reproduction

Prepare the [upstream checkout, CUHK archive and first table](README.md#reproduce-from-the-repository-root), [Pico and WIDER inputs](SEARCH.md#reproduction) and [ridge4 pair weights](PAIRS.md#reproduction). Run from the repository root. Keep the training data, weights and card binaries local under the research terms.

```sh
mkdir -p "$r/previous"
git archive fdfc9e0c916d468182b56e70d3f9d10c24b45c32 extensions/plugins/people_af | tar -xf - -C "$r/previous"
python -B "$t/acquisition_replay.py" "$r/upstream/extensions" "$r/previous/extensions" \
  "$r/model4" "$d/facefinder" "$d/train.zip" "$d/WIDER_val.zip" "$d/wider_face_split.zip" > "$r/face_groups.json"
python -B "$t/search_replay.py" "$r/upstream/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/WIDER_val.zip" "$d/wider_face_split.zip" \
  --coco "$d/coco128.zip" --animals "$d/animals.zip" > "$r/acquisition.json"
python -B "$t/search_arm.py" "$r/upstream/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/coco128.zip" --wider "$d/WIDER_val.zip" \
  --labels "$d/wider_face_split.zip" > "$r/acquisition_arm.json"
```

For the three controls rerun the original WIDER replay in separate local copies. Remove the `search_shape` rejection in `search_scan`, omit `|| search_refine(s,frame,roi,box)`, or restore only the two `search_shift` cutoffs. The [ridge4 sanitizer and card commands](PAIRS.md#reproduction) work with the same three build flags and the local suffix `ridge5`. Check the [camera A/B plan](README.md#camera-ab-plan) before testing. Include a small moving subject crossing into shade, backlighting, profiles, a competing face and a blank interval. Check the face box separately from the eye marker and focused-eye sharpness.
