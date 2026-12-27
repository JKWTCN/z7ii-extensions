# Neural face backup with prototype eyes

This report records the initial backup implementation at [debdf9d](https://github.com/jackControls/z7ii-extensions/tree/debdf9dcd4c2ebbf6b4d421f92be2a64c3843b31). For the current results and a direct comparison, see [Eye surroundings and tracked replay](CONTEXT.md).

In **Photo Shooting Menu → Enhanced face detection**, select **Proto + NN face backup**. This sixth choice is saved as value 5. The default remains **Enable**. Select **Prototype face + eyes** to repeat the same test with all neural inference disabled. Both options ignore Nikon coordinates on valid photo jobs. The short bar by a selected eye identifies a prototype eye. It cannot confirm lens focus.

## First minute with tracking

The new mode recovered **98 more frames with eyes** than independent tracking on the [same silent screen capture](ASYMMETRY.md#first-minute-replay). The gain came from 105 newly positive frames and seven losses. The neural reference still returned eyes more often.

| Detector | Frames with a box | With ≥1 eye | With two eyes | With ≥1 eye at 35–50 s |
|---|---:|---:|---:|---:|
| Independent prototype, tracked | 341 | 321 | 320 | 75 |
| Add neural face backup, original eye windows, tracked | 452 | 403 | 399 | 135 |
| **Proto + NN face backup, tracked** | **452** | **419** | **416** | **141** |
| v0.46.0 neural, full frame every time | 440 | 438 | 426 | 143 |
| Sample count | 616 | 616 | 616 | 156 |

The two tracked backup passes acquired exactly the same boxes. Adjusting how the prototype looks for eyes in those boxes added 16 eye frames. On all 27 frames where only the neural control had eyes relative to the new mode, the new mode had a face. Conversely the new mode returned eyes on eight neural eye misses. The remaining gap on this clip is in eye selection. In the first five seconds the new mode produced 33 eye frames and neural produced 45.

The replay used 616 player captures from 0 to 59.982 s at roughly 10 Hz. Each 16:9 image was reduced to 384 × 216 luma and padded with 20 black rows above and below. This assumes the player fills the image width. Each tracked pass started fresh and reset at both gaps over 180 ms. Without tracking the independent, original-window and new modes returned eyes on 265, 395 and 408 frames. [Aggregate counts](results/fallback.json) include five-second intervals.

These correlated frames have no eye labels. The numbers count worker proposals before camera selection. Normal **Enable** can retain Nikon results and use a separate detail worker. The isolated v0.46.0 reference uses neither. The replay excludes monitor optics, actual camera exposure, focus blur, RTOS scheduling and lens motion. No source frames or fitted parameters are included.

## What runs on the camera

1. Try a bounded template match or the [independent cascade](ASYMMETRY.md). A valid face ends acquisition even if the prototype later rejects both eyes.
2. Only when there is no usable face, request one full-frame neural head or face. Keep Stage 1, the Stage 2 shared features, object score, joint gate and blended box. A raw Stage 1 head proposal alone is insufficient. Skip the two Eye/Vis layers and landmark decoder. The main and companion use the same box-only contract. An unexpected reply tag, expired result, invalid box, rejected raw patch or centre outside the AF area yields no backup target.
3. Seed the tracker from the original pixels. Allow at most three matches before another independent scan. A failed match rescans immediately. A neural box never inherits a cascade peak for verification. Mode, focus, AF area, ROI and time discontinuities invalidate reuse.
4. When the AF job requests eyes, run the prototype again on raw luma. A miss keeps the verified face. Never reuse an old eye coordinate or manufacture a missing second eye.

### Eye windows for head boxes

The neural box often includes more of the head than the cascade box. On a turned head both eyes can lie to one side of the box centre. The search now handles this as a sampling problem. It keeps the original tracking rectangle.

- For a neural box or its track, sample widths of 90%, 70% and 95% of box width, lowering the centres by 0%, 10% and 6% of box width. Keep the existing centred windows for cascade boxes.
- With the pair verifier, first try the ordinary peaks and the existing one-eye anchor. If these fail on a box 24–144 pixels wide, test two 70%-width windows, centred 15% left and right and 8% lower. The existing 24-pixel sampling minimum applies. Each candidate needs measured texture, valid spacing and roll, both points inside the original face and active area, at least 80% of the normal ridge gate and an aligned pair check. If neither pair passes, the original single-eye consensus rule still applies.

The calibration trials included a vertical contrast projection across both eye sockets. It did not consistently beat fixed offsets. The selected version needs no extra image buffer or learned parameters. The 65,536-tree cap applies to the cascade only. Two extra eye windows and a neural search can raise the cost of a difficult frame.

## Labeled checks

These are repeated development comparisons. Each CUHK row starts cold and uses the [same translations and lighting transformations](ASYMMETRY.md) for all four passes. A correct pair requires both estimates within 20% of the labeled eye separation. The second number counts frames with any emitted eye outside that tolerance. A withheld eye can reduce the second count while leaving the first unchanged.

| CUHK condition | Frames | Independent, correct / wrong | Backup with original windows | New backup | Neural |
|---|---:|---:|---:|---:|---:|
| Regular | 3,466 | 2,929 / 128 | 2,994 / 143 | 3,000 / 144 | 2,942 / 197 |
| One side in simulated shadow | 3,466 | 1,799 / 127 | 2,130 / 167 | 2,211 / 163 | 2,140 / 480 |
| Asymmetric subset in shadow | 1,033 | 344 / 59 | 432 / 84 | 460 / 77 | 524 / 203 |
| Resized to 24–31 px | 3,466 | 2,782 / 154 | 2,844 / 173 | 2,852 / 173 | 2,010 / 204 |
| Resized to 24–31 px with shadow | 3,466 | 1,186 / 90 | 1,426 / 126 | 1,487 / 139 | 1,068 / 259 |

In regular light, 175 independent misses led to 118 verified backup boxes, 71 more correct pairs and 16 more frames with a wrong eye. In a separate translation check, those 118 subjects moved three pixels right and two down per step. The tracker reused a borrowed box on 348 of the first 354 steps. All 348 centres stayed within two pixels of the expected translation. The fourth step produced no borrowed reuse. This checks expiry and translation, with no real pose or scale change.

| WIDER, one target per image | Independent | New backup | Neural |
|---|---:|---:|---:|
| Matched a 24–31 px face in 652 scenes | 204 | 282 | 260 |
| Matched that size and returned eyes | 191 | 231 | 256 |
| Unmatched box in those scenes | 10 | 76 | 123 |
| Matched a shaded 24–31 px face in 86 scenes | 5 | 14 | 17 |
| Matched that shaded size and returned eyes | 5 | 9 | 16 |

A WIDER match requires IoU ≥ 0.5 with a valid face. A head box can fail this criterion. An unmatched box overlaps no eligible label and excludes matches to another face. WIDER provides no eye coordinates. The shaded subset uses a dark centre third against a brighter frame. The single-subject resized portraits overstate performance on cluttered small faces.

On 65 COCO128 images without person labels the backup produced one face and zero eyes. On 3,000 cat and dog images it produced 169 boxes and 81 eye frames versus 49 and 34 independently. Some pet images also contain people. These controls warrant testing background lock and subject switches on the camera.

## Cost and checks

The tracked run requested 244 neural searches, accepted 80 boxes and reused those boxes 69 times. It skipped neural inference on 372 frames. Empty scenes can cost both a cascade scan and neural inference on every attempt. **Power and end-to-end latency remain unmeasured.**

| v0.46.0 build, LLVM 20.1.8 | File bytes | Image + BSS | Remaining under 12 MiB |
|---|---:|---:|---:|
| Main with all flags | 1,804,128 | 10,994,736 | 1,588,176 |
| Companion with box-only support | 613,924 | 7,765,192 | 4,817,720 |

Relative to ridge6 the main file grew 1,296 bytes and the companion grew 192. Both loaders stayed identical. Without trial flags all four packaged files matched v0.46.0. Use one matching build for both processors. Older companions cannot honor the box-only request.

The [linked Thumb test](fallback_arm.py) runs both processor paths with a synchronous transport and serial companion halves. It watches reads from both neural eye weight tables. Both were read in each neural control and neither was read on a backup job. It also checks eye-only misses, three reuses, face-only jobs, wrong tags and late replies. The shared SDK uses UDIV, so this combined test uses Unicorn's A7 profile. The independent worker passed 23 strict A9 cases. No camera scheduling or interprocessor timing is simulated.

For body testing compare **Enable**, **Prototype face + eyes** and **Proto + NN face backup** with the same framing. In the last mode, inspect deltas for `model=cascade_ridge_fallback`, `fallback_runs`, `fallback_boxes`, `fallback_tracks` and `ridge_frames`. The existing `eye_runs` counts separate neural eye localization calls only. It should stay flat after previous work drains. Use the [camera test plan](README.md#camera-ab-plan) to compare focus and energy.

## Reproduction

Prepare the [data and model](README.md#reproduce-from-the-repository-root), [face cascade](SEARCH.md#reproduction) and [pair verifier](PAIRS.md#reproduction). Set `u` to a clean [v0.46.0](https://github.com/JKWTCN/z7ii-extensions/tree/0912623e351ef8ea5544fb4469b23a6789803601) extensions directory. Use a fresh build directory. Omit any dataset flag for a subset. The optional screen folder holds local 16:9 JPEGs named by player time in milliseconds, such as `00000.jpg`.

```sh
t=tools/portrait_ridge
u="$r/upstream/extensions"
python -B "$t/fallback_replay.py" "$u" "$r/model4" "$d/facefinder" \
  --data "$d/train.zip" --coco "$d/coco128.zip" --animals "$d/animals.zip" \
  --wider "$d/WIDER_val.zip" --labels "$d/wider_face_split.zip" --screen "$r/screen"
python -B "$t/fallback_arm.py" "$u" "$r/model4" "$d/facefinder" "$d/train.zip"
python -B "$t/ui_check.py" Z7_2_0170.bin
python -B extensions/build_modules.py --people-ridge-weights "$r/model4/ridge_weights.h" \
  --people-face-cascade "$d/facefinder" --people-pair-weights "$r/model4/pair_weights.h" \
  --output "$r/modules/Z72APP.BIN" --slave-output "$r/modules/Z72SLV.BIN"
```

The intermediate feature files require the [card packager](README.md#reproduce-from-the-repository-root). Keep the research data, fitted coefficients and test binaries local.
