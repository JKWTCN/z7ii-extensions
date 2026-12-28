# Eye surroundings and tracked replay

**Proto + NN face backup** recovered 7 of the 27 face-only misses against the full-frame neural control. The retry added pairs without changing a previous eye coordinate on the tested sequences. It preserves the [face acquisition and fallback rules](FALLBACK.md). **Prototype face + eyes** also gets the retry when built with the pair verifier. The menu, marker, native-face modes and default build are unchanged.

## First minute

Both builds used the [same 616 player captures](ASYMMETRY.md#first-minute-replay) from the [first minute](https://www.youtube.com/watch?v=zpYxxFhX5OA). Each prototype run started cold and reset after both gaps over 180 ms. The neural control ran full-frame on every image. The replay excludes Nikon detections, the separate detail worker, the camera optical path, scheduling and lens movement.

| Pass | Faces | Frames with eyes | Pairs | Eye frames at 35–50 s / 156 |
|---|---:|---:|---:|---:|
| Previous independent, tracked | 341 | 321 | 320 | 75 |
| Current independent, tracked | 341 | 323 | 322 | 76 |
| Previous backup, tracked | 452 | 419 | 416 | 141 |
| **Current backup, tracked** | **452** | **426** | **423** | **143** |
| Neural v0.46.0 | 440 | 438 | 426 | 143 |

The previous backup returned 33 faces without eyes. The neural control returned eyes in 27 of those. Reviewing the original frames and the box source split those 27 into three groups.

| Previous miss | Frames | Added pairs | Still face only |
|---|---:|---:|---:|
| 16 px box, below the 20 px eye minimum | 5 | 0 | 5 |
| Cascade box or its track at least 20 px wide | 9 | 5 | 4 |
| Borrowed box or its track at least 20 px wide | 13 | 2 | 11 |

The seven additions occur at 3.183, 3.983, 5.883, 8.582, 36.863, 39.097 and 52.342 s. Both points in each pair fell within 20% of the neural eye separation from the corresponding neural points. The first two and the 8.582 s capture show closed or nearly closed lids. This measures agreement and eye-region pickup. It cannot establish iris visibility or focus. Ten of the remaining twenty misses occur in the first five seconds, which show a turn, blur and heavily foreshortened eyes. Earlier accepted pairs can still land on an ear during the turn. The retry never replaces an accepted pair or single.

The tracker reused 268 boxes, including 69 borrowed boxes. The independent search requested 244 neural face searches and accepted 80 boxes. These counts and every returned box were identical between backup runs. The prototype still supplied eyes on eight frames without neural eye output. With tracking off, the backup returned eyes on 412 frames.

## How the retry works

The [existing verifier](PAIRS.md) already compares a normalized 29 × 17 patch around the two peaks. This change also checks the shape on **each side separately**. The implementation uses the existing patch, peak slots and fitted parameters.

1. Only try [three final crops](../../extensions/plugins/people_af/face_search.h) after the pair and single-eye paths return nothing. Require a 20–96 px box and at least one initial peak scoring 500. If both sides had peaks scoring 800 or more but failed the earlier checks, leave the disagreement unresolved.
2. For a cascade box, sample 75% of its width, 6% higher, centred and shifted 10% left and right. For a borrowed head box use 65%, 13% lower and 17% shifts. All offsets use box width. The sampling width still has a 24 px minimum. Require two measured peaks in the face and AF area, spacing of 28–42% of face width, limited roll and a midpoint in the upper face.
3. Rotate and scale by the measured eye vector. In [pair_check.h](../../extensions/plugins/people_af/pair_check.h), compare a 5 × 3 strip on each possible lid with equal areas above and below. Each flank must be brighter by at least 15% of that side's local range, averaging at least 20%. Require texture below both eyes and across the nose bridge. A flat area under a dark brow can indicate a covered eye. Require a brighter bridge relative to the two eye regions.
4. Keep the usual texture and aligned-pair tests. Require an extra score margin on both the aligned patch and the combined score. For widths under 32 px, the aligned patch alone must reach the full gate. A miss leaves the verified face available. The code never copies an earlier eye or infers its partner by symmetry.

## Labeled and negative checks

These are development regressions. The same 3,466 CUHK source portraits recur across rows. Each test starts cold. A correct pair requires both points within 20% of labeled eye separation. The wrong-eye count includes any frame with at least one emitted point outside that tolerance.

| CUHK condition | Correct pairs before → after | Wrong-eye frames before → after |
|---|---:|---:|
| Regular | 3,000 → 3,003 | 144 → 144 |
| 24–31 px | 2,852 → 2,855 | 173 → 173 |
| One side in simulated shadow | 2,211 → 2,211 | 163 → 163 |
| 24–31 px with one side in shadow | 1,487 → 1,487 | 139 → 139 |

A second translation seed, different scales and horizontal reflection added six correct regular pairs and four small pairs with zero additional errors. An early version misplaced one small eye and mistook eyebrows for a pair over a masked eye. The peak-disagreement and cheek checks rejected both. These cases informed tuning.

A flat square covering one labeled eye produced **no new pairs** across all four size and reflection settings. Existing covered-side outputs remained at 68, 101, 85 and 75 respectively. The synthetic mask cannot represent every occlusion. In the full [backup suite](fallback_replay.py), 65 COCO128 images without person labels still yielded zero eyes and 3,000 pet images still yielded 81 frames with eyes. Some pet images include people. WIDER still gave 231 eye proposals on 282 matched 24–31 px faces, with nine on 14 matched shaded faces. WIDER lacks eye labels.

## Additional multi-person clips

The following Wikimedia Commons videos mix conversation, interviews, markets, crowds and archival footage. Use the 480p VP9 transcodes under the indicated local names. Times are in seconds from the first video timestamp, with the stop time excluded. Each pass takes the first frame in each 100 ms bucket, resizes luma with BOX filtering to fit 384 × 256, pads with black and resets the tracker at the start of each clip or after a gap over 180 ms. The worker proposes a single subject per frame. No face identity or eye labels are supplied.

| Source and local file | Interval | Frames | Previous backup | Current backup | Neural |
|---|---:|---:|---:|---:|---:|
| [Wikitongues, Brian Zhao · Guiyangese conversation](https://commons.wikimedia.org/wiki/File:WIKITONGUES-_Changjiu_and_Chaofen_speaking_Guiyangese.webm) · `guiyang.webm` | 164–176 | 120 | 105 | 105 | 120 |
| [中国新闻网 · Interviews with couples](https://commons.wikimedia.org/wiki/File:2020%E5%B9%B48%E6%9C%8824%E6%97%A5_%E4%B8%83%E5%A4%95%E5%88%B0%E4%BA%86_%E5%90%AC%E5%90%AC%E9%87%91%E5%A9%9A%E8%80%81%E4%BA%BA%E4%BB%AC%E5%A6%82%E4%BD%95%E8%B0%88%E8%AE%BA%E7%88%B1%E6%83%85.webm) · `couples.webm` | 1–14 | 130 | 107 | 116 | 122 |
| [Виктор Пинчук · Seoul food stall](https://commons.wikimedia.org/wiki/File:Fast_food_in_Seoul.webm) · `seoul.webm` | 0–6 | 60 | 37 | 37 | 53 |
| [Shengli night market, Taichung](https://commons.wikimedia.org/wiki/File:20251106_213507_Shengli_night_market_walk_video2commons.webm) · `taichung.webm` | 53–68 | 150 | 21 | 23 | 46 |
| [Liuxingy · Xi'an crowd](https://commons.wikimedia.org/wiki/File:%E8%A5%BF%E5%AE%89%E5%A4%A7%E5%94%90%E4%B8%8D%E5%A4%9C%E5%9F%8E%E7%9A%84%E4%BA%BA%E5%B1%B1%E4%BA%BA%E6%B5%B7.webm) · `xian.webm` | 22–32 | 100 | 0 | 0 | 29 |
| [Constant Girel · Kyoto family at tea](https://commons.wikimedia.org/wiki/File:Repas_en_famille_%281897%29.webm) · `kyoto.webm` | 0–12 | 120 | 68 | 68 | 109 |
| **Frames with at least one eye** | | **680** | **338** | **349** | **479** |

The nine interview additions cluster on the same turned face. The two night-market additions are dim and small. Only two of the eleven additions met the same two-point neural agreement check used above. Inspection shows substantial differences around the far eye and sometimes a different subject. These counts cannot establish correctness. In the crowd clip, all 29 neural-positive misses had prototype boxes below 20 px. More detail from the same tracked area would be worth testing before lowering that minimum.

## Cost on the camera processor

The [A9 fixture](arm_check.c) runs only the eye stage on all 33 previously face-only screen frames, including the five below the size cutoff. It uses the actual box source and checks both builds against host C.

| Eye stage on those 33 frames | Previous | Current |
|---|---:|---:|
| Total emulated Thumb instructions | 18,739,076 | 28,969,361 |
| Maximum on one frame | 1,081,054 | 1,581,732 |
| Peak stack touched, bytes | 488 | 528 |

This adds 54.6% to eye work **on this subset**. It does not measure total cost per second or battery life. There are no new neural calls or fitted tables. With all flags and LLVM 20.1.8 the main file grew 1,280 bytes to 1,805,408. Image plus BSS occupies 10,996,016 bytes, leaving 1,586,896 under the 12 MiB limit. The companion and both loaders are unchanged. All four default files matched the published v0.46.0 files.

## Reproduction

Use the verifier-only header from the [pair setup](PAIRS.md#reproduction) to isolate the retry. For a header fitted with position correction use the [coordinate comparison](CORRECTION.md#reproduction) instead.

Follow the [backup setup](FALLBACK.md#reproduction). Use a fresh directory for the previous sources. The clip option needs PyAV (tested with 19.1.0). The optional ARM comparison needs Unicorn and the [ARM build tools](README.md#reproduce-from-the-repository-root). The [comparison script](context_replay.py) prints [aggregate results](results/context.json), checks that prior boxes, search statistics and eye results stay intact, and exits with an error on any newly incorrect or covered eye in the labeled comparison. The [full backup replay](fallback_replay.py) supplies the independent, shadow, WIDER, animal and motion controls.

```sh
t=tools/portrait_ridge
mkdir -p "$r/prior"
git archive debdf9dcd4c2ebbf6b4d421f92be2a64c3843b31 extensions/sdk \
  extensions/plugins/people_af extensions/plugins/bird_af | tar -xf - -C "$r/prior"
python -B "$t/context_replay.py" "$u" "$r/prior/extensions" "$r/model4" "$d/facefinder" \
  --data "$d/train.zip" --screen "$r/screen" --clips "$r/clips" --arm
```

Omit inputs you do not have. Use `--arm` only with `--screen`. No video frames, fitted coefficients or camera modules are included.
