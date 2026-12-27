# Finding eyes on unevenly lit and off-centre faces

**Photo Shooting Menu → Enhanced face detection → Prototype face + eyes** searches the active 384 × 256 image without Nikon proposals or either neural stage. The bar above or below a selected eye indicates its source. Nikon still runs its own recognition and controls the lens. This experiment has no on-body focus, timing or power measurements.

This branch builds against v0.46.0 and keeps its separate search and detail workers. The independent option stays on the search worker. A distinct scratch buffer for each job type protects overlapping work during mode changes. The comparisons below run the [v0.46.0 full-frame neural detector](https://github.com/JKWTCN/z7ii-extensions/tree/0912623e351ef8ea5544fb4469b23a6789803601/extensions/plugins/people_af) on the same luma images. Earlier [ridge5 results](ACQUISITION.md) used the older neural model. Both independent builds use the same fitted coefficients and Pico trees.

## First minute replay

A silent capture sampled a 16:9 stage performance from 0 to 59.982 seconds. The replay uses 616 player images at approximately 10 Hz, averaged down to 384 × 216 with 20 black rows above and below. The source fills the assumed sensor width. The tracked passes start fresh after a gap over 180 ms. These are correlated samples from one clip used during development. There are no eye labels for this clip.

| Detector | Frames with a box | Frames with ≥1 eye | Pairs | Eye frames at 35–50 s |
|---|---:|---:|---:|---:|
| v0.46.0 neural, fresh search | 440 | 438 | 426 | 143 |
| ridge5, fresh search | 239 | 195 | 195 | 27 |
| ridge6, fresh search | 287 | 265 | 265 | 49 |
| ridge5, tracking | 271 | 218 | 218 | 40 |
| ridge6, tracking | 341 | 321 | 320 | 75 |

[Five-second counts](results/asymmetry.json) show that tracked ridge6 gained 109 eye frames and lost six against ridge5. In the 123 frames with eyes from the neural detector alone relative to ridge6, ridge6 returned **no box on 107** and a face alone on 16. From 40 to 45 seconds, ridge6 supplied 18 eye frames versus 46 for neural. Backlight and pose coincide with misses. This comparison cannot isolate their effects.

These are proposals before AF selection. A camera pointed at a screen sees different scaling, exposure, moiré, shutter timing and defocus. **Enable** also preserves available Nikon points and can supplement a native face in a separate worker. The [v0.46.0 worker](https://github.com/JKWTCN/z7ii-extensions/blob/0912623e351ef8ea5544fb4469b23a6789803601/extensions/plugins/people_af/people.c) uses 48 ms search and 32 ms detail intervals. Neither the sampling rate nor this isolated neural pass reproduces that scheduling.

## Face acquisition at 24–31 pixels

The [WIDER validation replay](results/ridge6_faces.json) selects one target per scene. For a match, the returned box must overlap a valid label by IoU ≥ 0.5. Both label dimensions must reach eight pixels. A head box can miss a face label, and the one chosen subject can be outside the requested width band. WIDER has no eye labels in this test.

| Cold search | ridge5 | ridge6 | v0.46.0 neural |
|---|---:|---:|---:|
| Matched scene, 3,000 eligible | 1,224 | 1,285 | 1,322 |
| Unmatched proposal in eligible scenes | 39 | 46 | 710 |
| Matched a 24 to <32 px label, 652 scenes | 190 | 204 | 260 |
| Same match with an eye proposal | 161 | 191 | 256 |
| Chose another face in these scenes | 136 | 142 | 123 |
| Unmatched box in these scenes | 9 | 10 | 123 |
| No box in these scenes | 317 | 296 | 146 |
| Matched shaded 24 to <32 px label, 86 scenes | 5 | 5 | 17 |
| Matched shaded 24–128 px label, 144 scenes | 13 | 14 | 30 |

On the 127 frames in the 24–31 px band where neural matched and ridge5 missed, 90 had no prototype box, 34 matched another face and three had an unmatched box. The small-face screen could reject a window when the forehead was dark despite strong eye-to-cheek contrast. A grid can also straddle a target. The [revised detector](../../extensions/plugins/people_af/face_search.h) accepts bilateral cheek contrast as an alternative at 34 and 40 px square windows. It requires two fresh neighbouring votes on a local retry through 58 px. After a miss, subsequent frames shift the grid by half a stride horizontally, vertically, then both. A fresh search always starts at the original grid.

Ridge6 regained 14 target matches without losing a previous match in this band, exceeding ridge4's 202. The grid shifts affect sequences only. The real shaded subset remains difficult. Its proxy requires mean luma below 68 in the label's middle third and at least 68 across the frame. Clothing, hair and skin tone can also affect that test.

## Asymmetry and eye selection

- When a window of at least 28 px fails, compare three raw samples on each side. For a strong imbalance, retry the cascade with one of three fixed horizontal gain curves, mirrored as needed. This uses the same tree budget. Motion matching and eye scoring always see raw luma.
- Test texture separately around each eye. One bright cheek can no longer set the minimum detail on the opposite side. Keep the original three crops. If no pair passes and the face width is at least 28 px, one strong peak can suggest a shifted centre for a final narrow crop. The estimated half-spacing of 18% approximates the fitting portraits' eye spacing after conversion between crop conventions. Only measured points inside the face that pass the pair verifier can be returned from that crop.
- If a pair still fails, two distinct original crops must place a strong peak on the same side within 5% of face width. The stronger peak must be 14–32% of face width from the centreline and 10–30% above centre. Return the strongest qualifying side alone. A single peak never creates a reflected eye. A miss keeps the verified face.
- With the verifier, the 24 px minimum sampling window can extend beyond a 20–23 px box. The frame and ROI checks still apply. Smaller detections stay face-only. Builds without the verifier retain a 24 px minimum and pair-only results. The two modes using Nikon face boxes keep their previous eye rules.

## Labeled portraits

[CUHK replay](results/asymmetry.json) uses translated portraits and the same criterion as the earlier tests. Each eye must be within 20% of the labeled eye separation. Each entry below gives **correct pairs / frames with any wrong eye**. The asymmetric subset uses a nose projection along the eye line more than 18% of the eye separation away from its midpoint. It is a proxy for a turn. The one-sided shadow ramps from quarter to full luma across the central third, alternating sides. These are development checks on reused portraits with no simulated sensor noise.

| Portrait condition | Frames | ridge5 | ridge6 | v0.46.0 neural |
|---|---:|---:|---:|---:|
| 32–112 px | 3,466 | 2,770 / 105 | 2,929 / 128 | 2,942 / 197 |
| Asymmetric | 1,033 | 638 / 62 | 712 / 85 | 786 / 110 |
| One-sided shadow | 3,466 | 1,217 / 117 | 1,799 / 127 | 2,140 / 480 |
| Asymmetric and shadow | 1,033 | 201 / 46 | 344 / 59 | 524 / 203 |
| 24–31 px | 3,466 | 2,549 / 109 | 2,782 / 154 | 2,010 / 204 |
| 24–31 px with shadow | 3,466 | 644 / 52 | 1,186 / 90 | 1,068 / 259 |

The smaller portraits come from the same images rescaled to five widths. Unlike WIDER, each has a single intended subject and little surrounding scene. The result does not establish better real-world small-face acquisition. In a separate [covered-eye check](results/ridge6_pairs.json), a flat patch obscured the left eye. The verifier build returned 1,515 singles and 56 pairs. It still populated the covered slot 61 times. These misses matter for AF.

## Cost and controls

[Full replay](results/ridge6.json) on 3,226 WIDER images averaged 42,650 trees versus 39,469 for ridge5. Budget stops rose from 365 to 592. A complete scan still has a 65,536-tree limit. The additional metering, retries and eye work cost CPU time. On 3,000 pet images the search returned 49 boxes versus 42 before. It returned zero on the 65 COCO128 backgrounds. Some animal images may include people.

[23 strict Thumb A9 probes](results/ridge6_arm.json) cover loss, reacquisition, expiry, ROI and mode changes, individual eyes, pairs, face-only responses and tracking. The small face took 10.21 million instructions to find and 196,728 to track. One budget-limited scan including eyes took 11.60 million. Peak observed stack use for this probe was 3,188 bytes. The [AF task](../../extensions/sdk/core/subject_af.c) receives 8,192 bytes. These samples exclude the complete task and interrupt context and cannot bound latency or stack use.

[Separate native-face checks](results/ridge6_native.json) compared 24 portraits and their quarter-luma counterparts on A9 and A7 builds. Regular Enable matched the unmodified worker. The harness forces the local eye route. On the A9 build, the hybrid option skipped the network on 14 original portraits and reduced mean instructions by 50.25%. This result applies only to supplied faces. It excludes peer dispatch and gives no estimate of battery savings.

LLVM 20.1.8 built the optional v0.46.0 main module at 1,802,832 bytes, up 221,492 bytes from the standard build. Image plus BSS totals 10,993,200 bytes versus 10,765,680. The [47 MiB area](../../docs/card-installation.md) also holds SDK work buffers. With no prototype flags all four files matched the published v0.46.0 release byte for byte. With all three flags only the main feature file changed.

## Reproduction

Prepare the [original inputs](README.md#reproduce-from-the-repository-root), [Pico and WIDER files](SEARCH.md#reproduction) and [fitted pair verifier](PAIRS.md#reproduction). Use a clean upstream checkout containing v0.46.0. Keep the data and resulting binaries local. From this branch run the following with the same model in both builds.

```sh
t=tools/portrait_ridge
mkdir -p "$r/ridge5"
git archive 4914ba217ac930f9d7524ac14d09b8d57225770c extensions/plugins/people_af | tar -xf - -C "$r/ridge5"
u="$r/upstream/extensions"
python -B "$t/side_replay.py" "$u" "$r/ridge5/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/WIDER_val.zip" "$d/wider_face_split.zip"
python -B "$t/acquisition_replay.py" "$u" "$r/ridge5/extensions" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/WIDER_val.zip" "$d/wider_face_split.zip"
python -B "$t/search_replay.py" "$u" "$r/model4" "$d/facefinder" "$d/train.zip" \
  "$d/WIDER_val.zip" "$d/wider_face_split.zip" --coco "$d/coco128.zip" --animals "$d/animals.zip"
python -B "$t/pair_replay.py" "$u" "$r/model4" "$d/facefinder" "$d/train.zip"
python -B "$t/arm_check.py" "$d/train.zip" "$r/model4" "$u" "$PWD/extensions" --count 24 > "$r/ridge6_native.json"
python -B "$t/search_arm.py" "$u" "$r/model4" "$d/facefinder" \
  "$d/train.zip" "$d/coco128.zip" --wider "$d/WIDER_val.zip" --labels "$d/wider_face_split.zip"
```

To include your own screen sequence, append `--screen /path/to/frames` to the first Python command. Supply a minute of 16:9 player images named by elapsed milliseconds, such as `00000.jpg` and `00098.jpg`. Only aggregate results are included here. For on-body work use the [camera comparison plan](README.md#camera-ab-plan) and record the viewfinder separately from the source.
