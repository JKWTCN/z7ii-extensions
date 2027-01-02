# Z7II Extensions Benchmark & Coverage Report

- **Baseline:** `7465934` (`release: prepare v0.49.0`)
- **Candidate:** `fix/firmware-bugs-power-tests` (post hot-TU `-O3` tuning, based on `2eacaae`)
- **Toolchain:** `Ubuntu clang version 20.1.2 (0ubuntu1~24.04.3)` (`LLVM_BIN=/usr/lib/llvm-20/bin`), Python `3.12.16`, `unicorn==2.1.4`
- **Post-tuning full suite (`make bench`):** `186/186` records across `11` modules in `192.62s` (`engine=unicorn-armv7`, `check_regression_passed=True`, `0` CRC32 mismatches, `0` failures)
- **Pre-tuning full / quick / MCA runs (`build/bench_w3/`):** `212/212` in `229.36s` (full, 22 hot TUs) | `113/113` in `46.83s` (`--quick`) | `88/88` in `24.70s` (`--no-unicorn`)

> [!NOTE]
> **Measurement Methodology:** Every baseline-vs-candidate metric below is produced by compiling and executing real source files from `7465934` and the current worktree (`extensions/`, `host/`, `build_modules.py`, `build_ad_card_host.py`). All Unicorn ARMv7, `llvm-mca`, `elf-size`, and deterministic-counter rows are bit-exact verified (identical CRC32 where applicable). Wall-clock `host-c` rows (`ns`, `MB/s`) are explicitly separated as host-timing measurements sensitive to CPU load.
> `bench_power_and_memory.py` automatically fingerprints `extensions/`, `host/`, and `tools/build_ad_card_host.py` into `candidate_bins-<short_sha>-<fingerprint>` so uncommitted edits never reuse stale card BINs.

---

## 1. Headline Baseline (`7465934`) vs Post-Tuning HEAD

### 1.1 ARMv7 Kernels (Unicorn Dynamic Instructions, `llvm-mca`, `elf-size`)

All rows passed bit-exact CRC32 verification (`verified_bit_exact=True`).

| Area | Metric (`id`) | Engine | Baseline -> HEAD | Delta / Speedup |
| --- | --- | --- | --- | --- |
| `runtime.c` `memclr` | `__aeabi_memclr8` `1K` aligned (`arm_memclr_1k_aligned_insns`) | `unicorn-armv7` | `3,085 -> 124` insns | `-95.98%` (**`24.88x`**) |
| `runtime.c` `memclr` | `__aeabi_memclr8` `64K` aligned (`arm_memclr_64k_aligned_insns`) | `unicorn-armv7` | `196,621 -> 6,172` insns | `-96.86%` (**`31.86x`**) |
| `runtime.c` `memclr` | `__aeabi_memclr8` `64K` stores (`arm_memclr_64k_aligned_stores`) | `unicorn-armv7` | `65,540 -> 16,396` stores | `-74.98%` (**`4.00x`**) |
| `runtime.c` `memclr` | `__aeabi_memclr8` `1M` aligned (`arm_memclr_1m_aligned_insns`) | `unicorn-armv7` | `3,145,741 -> 98,332` insns | `-96.87%` (**`31.99x`**) |
| `runtime.c` `memclr` | `__aeabi_memclr8` `64K` unaligned (`arm_memclr_64k_unaligned_insns`) | `unicorn-armv7` | `196,621 -> 196,626` insns | `+0.00%` (`1.00x`) |
| `host.c` `card_loader` | copy `256K` (`arm_card_loader_copy_256k_insns`) | `unicorn-armv7` | `1,048,590 -> 32,792` insns | `-96.87%` (**`31.98x`**) |
| `host.c` `card_loader` | copy `2M` (`arm_card_loader_copy_2m_insns`) | `unicorn-armv7` | `8,388,622 -> 262,168` insns | `-96.87%` (**`32.00x`**) |
| `host.c` `card_loader` | zero `256K` (`arm_card_loader_zero_256k_insns`) | `unicorn-armv7` | `786,448 -> 24,608` insns | `-96.87%` (**`31.96x`**) |
| `host.c` `card_loader` | zero `6M` (`arm_card_loader_zero_6m_insns`) | `unicorn-armv7` | `18,874,384 -> 589,856` insns | `-96.87%` (**`32.00x`**) |
| `unified_af.c` (`-Os`) | `s8` / `add_relu` / `up2` insns | `unicorn-armv7` | `2,456,521->1,390,510` / `1,216,544->1,105,957` / `989,148->980,592` | **`1.77x`** / **`1.10x`** / `1.01x` |
| `unified_af.c` (`-Os`) | full `384x256` (`arm_unified_af_full_384x256_insns`) | `unicorn-armv7` | `9,438,580 -> 8,309,263` insns | `-11.96%` (**`1.14x`**) |
| `pet_af/head.c` S2 (17->15L) | insns (`arm_pet_af_s2_insns`) / MACs (`arm_pet_af_s2_macs`) | `unicorn-armv7` / `det-counter` | `2,478,352 -> 2,058,226` / `1,156,032 -> 999,360` | **`1.20x`** / `-13.55%` (`1.16x`) |
| `pet_af/head.c` S2 (17->15L) | `.rodata` / `pet_ts_buf` BSS | `elf-size` | `24,744 -> 24,040 B` / `86,400 -> 77,184 B` | `-2.85%` / `-10.67%` |
| `pet_af/head.c` S2 (17->15L) | `llvm-mca` cycles (`arm_pet_af_s2_mca_cycles`) | `llvm-mca` | `97,307 -> 86,107` cycles | `-11.51%` (**`1.13x`**) |
| `skin_softening/filter.c` | 3-face ROI `smooth()` insns (Cortex-A7) | `unicorn-armv7` | `2,771,562 -> 2,797,472` insns | `+0.93%` (`0.99x`) |
| `android_mta` TLS (`64x16K`) | BearSSL AES-GCM key rebuilds / insns | `det-counter` / `unicorn-armv7` | `64 -> 1` / `222,113,453 -> 221,295,195` | **`64.00x`** / `-0.37%` |
| `histogram_horizon/waveform.c` | `sample_frame` insns / `llvm-mca` cycles | `unicorn-armv7` / `llvm-mca` | `453,979 -> 244,160` / `16,515 -> 12,418` | **`1.86x`** / **`1.33x`** |
| `subject_af_visual.h` | cached crop insns / `llvm-mca` cycles | `unicorn-armv7` / `llvm-mca` | `1,922,283 -> 2,023,001` / `16,405 -> 18,106` | `+5.24%` (`0.95x`) / `+10.37%` |

*(Note on `llvm-mca` for burst loops: `arm_card_loader_mca_{copy,zero}` and `arm_memclr_mca_rthroughput` appear slower per static unrolled loop body because the new word/burst routines issue larger multi-register iterations that retire 32x fewer dynamic instructions for equal work.)*

### 1.2 Host C Microbenchmarks (Deterministic Counters + Wall-Clock Timing)

| Benchmark | Deterministic Counter (`Baseline -> HEAD`) | Wall-Clock Timing (`host-c`, `Baseline -> HEAD`) | Notes |
| --- | --- | --- | --- |
| `raw_pcm` | copy `336.4M -> 192.3M B` (**`1.75x`**), shift `144.1M -> 0 B` (**`-100%`**) | `317.16 -> 317.20 ms` (`+0.01%`, `1.00x`) | Eliminates per-frame `memmove` shift overhead |
| `waveform` | stride `4,096,764 -> 32,508 B` (**`126.02x`**), cache inv `0 -> 512` ops | `30.91 -> 19.49 us` (**`1.59x`**, `-36.95%`) | Adds explicit DMA invalidate for coherency |
| `open_gate_preview` | `memcpy` `1,023 -> 0` ops (**`-100%`**), cache inv `16,368 -> 0` ops (**`-100%`**) | `81.85 -> 69.46 us` (**`1.18x`**, `-15.14%`) | Zero-copy preview path |
| `new_horizon` | VRAM `6,128,640 -> 3,087,360 B` (**`1.99x`**), cache ops `600 -> 303` (**`1.98x`**) | `4.66 -> 2.37 ms` (**`1.97x`**, `-49.19%`) | Half VRAM & cache maintenance traffic |
| `still_jpeg_grain` | cache ops `3,665,664 -> 1,981,440` (**`1.85x`**, `-45.95%`) | `324.53 -> 338.22 ms` (`+4.22%`, `0.96x`) | Host timing within normal VM jitter |
| `mta_tls_cache` | key setups `256 -> 1` (**`256.00x`**, `-99.61%`) | `38.11 -> 38.00 MB/s` (`-0.29%`, `1.00x`) | `110.06 -> 110.38 ms` |
| `subject_visual` | src reads `66,688 -> 16,864` (**`3.95x`**, `-74.71%`) | `2.40 -> 2.59 us` (`+7.73%`, `0.93x`) | 32-bit word crop into cached RAM |

*(Host-C `ns` and `MB/s` rows are non-deterministic wall-clock measurements and are excluded from CI regression gating; see Wave 3 `quick.json` vs `results.json` where `host_raw_pcm_ns` varied from `+0.33%` to `+41.9%` under CPU contention while deterministic counters stayed exact.)*

### 1.3 System Power, Wi-Fi Hold, Idle RAM & Boot I/O (Deterministic Simulations)

| Category | Metric (`id`) | Baseline -> HEAD | Delta / Speedup |
| --- | --- | --- | --- |
| 60s standby (26 tasks, mocked ticks) | Total idle wakeups (`pwr_idle_wakeups_total_hz`) | **`450.3334 -> 1.9167 Hz`** | **`-99.57%` (`234.95x`)** |
| Wi-Fi hold (600s sim) | Browser gallery (`pwr_wifi_hold_browser_gallery_s`) | `600.0 -> 180.0 s` | **`-70.00%` (`3.33x`)** |
| Wi-Fi hold (600s sim) | FTP upload (`pwr_wifi_hold_ftp_upload_s`) | `600.0 -> 180.0 s` | **`-70.00%` (`3.33x`)** |
| Idle RAM (`t >= 60s`) | Large 2x4 MiB buffers (`pwr_idle_ram_large_buffers_bytes`) | `8,388,608 -> 0 B` | **`-100.00%`** |
| Boot I/O (post-tuning) | SD reads (`pwr_boot_io_sd_reads`) | `10 -> 10` calls | `+0.00%` (`1.00x`) |
| Boot I/O (post-tuning) | Image staging copy (`pwr_boot_io_staging_copy_bytes`) | **`2,006,976 -> 0 B`** | **`-100.00%`** |
| Boot I/O (post-tuning) | Eager boot I/O deferred tasks (`pwr_boot_io_deferred_tasks`) | `2 -> 0` calls | **`-100.00%`** |

Remaining non-zero standby wakeup sources (all event-driven/low-rate): `android_mta_aux` `100.0 -> 1.0 Hz`, `browser_gallery_aux` `4.0 -> 0.3167 Hz`, `ftp_upload_aux` `2.0 -> 0.3 Hz`, `wireless_aux` `0.0 -> 0.3 Hz`. All other 22 tasks are `0.0 Hz` idle.

### 1.4 4-BIN Card Package & TU Memory Deltas (Post-Tuning 15 Hot TUs)

Reverting 7 regressed/bloated hot TUs from `-O3` back to `-Os` reclaimed **`67,072 B` (`65.5 KiB`)** of file/image footprint across `Z72MAIN.BIN` (`-46,784 B`) and `Z72SMAIN.BIN` (`-20,288 B`).

| Image / TU | Metric | Baseline (`7465934`) | Pre-Tuning (22 Hot TUs) | Post-Tuning (15 Hot TUs) | Tuning Delta | vs Baseline |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `Z72APP.BIN` | file | `24,932 B` | `25,380 B` | `25,380 B` | `0 B` | `+1.80%` |
| `Z72APP.BIN` | image / BSS / RAM | `24,832` / `84,560` / `109,392 B` | `25,280` / `84,560` / `109,840 B` | `25,280` / `84,560` / `109,840 B` | `0 B` | `+0.41%` RAM |
| `Z72MAIN.BIN` | file | `1,922,596 B` | `2,074,024 B` | **`2,027,240 B`** | **`-46,784 B`** | `+5.44%` |
| `Z72MAIN.BIN` | image | `1,902,400 B` | `2,053,760 B` | **`2,006,976 B`** | **`-46,784 B`** | `+5.50%` |
| `Z72MAIN.BIN` | BSS | `9,620,920 B` | `9,654,044 B` | `9,654,108 B` | `+64 B` | `+0.34%` |
| `Z72MAIN.BIN` | total RAM | `11,523,320 B` | `11,707,804 B` | **`11,661,084 B`** | **`-46,720 B`** | `+1.20%` |
| `Z72SLV.BIN` | file | `1,668 B` | `1,732 B` | `1,732 B` | `0 B` | `+3.84%` |
| `Z72SLV.BIN` | image / BSS / RAM | `1,600` / `4` / `1,604 B` | `1,664` / `4` / `1,668 B` | `1,664` / `4` / `1,668 B` | `0 B` | `+3.99%` RAM |
| `Z72SMAIN.BIN` | file | `635,188 B` | `705,584 B` | **`685,296 B`** | **`-20,288 B`** | `+7.89%` |
| `Z72SMAIN.BIN` | image | `633,728 B` | `704,128 B` | **`683,840 B`** | **`-20,288 B`** | `+7.91%` |
| `Z72SMAIN.BIN` | BSS | `7,200,008 B` | `6,190,360 B` | `6,190,424 B` | `+64 B` | `-14.02%` |
| `Z72SMAIN.BIN` | total RAM | `7,833,736 B` | `6,894,488 B` | **`6,874,264 B`** | **`-20,224 B`** | **`-12.25%`** |
| `subject_af.o` | `.bss` (`Z72_BIRD_S4`) | `203,800 B` | `115,544 B` | `115,544 B` | `0 B` | **`-43.31%`** |
| `pet_af/head.o` | `.rodata` / `.bss` | `91,092` / `218,172 B` | `90,388` / `60 B` | `90,388` / `60 B` | `0 B` | `-0.77%` / **`-99.97%`** |

Hard limits remain comfortably satisfied (`Z72MAIN.BIN` `11.12 / 47.00 MiB` RAM; `Z72SMAIN.BIN` `~7.21 / 15.00 MiB` RAM+staging; all 4 files well under `4 MiB`).

---

## 2. Complete 22 Hot-TU `-Os` vs `-mcpu=cortex-a7 -O3` vs `-mcpu=cortex-a9 -O3` Audit & Tuning Decision

Data below comes verbatim from the pre-tuning 22-TU sweep (`build/bench_w3/results.json`), comparing default `-Os` against `-mcpu=cortex-a7 -O3` (and `-mcpu=cortex-a9 -O3`). The **Decision** column records the final Wave 4a action applied in [`extensions/build_modules.py`](../extensions/build_modules.py).

| Side | TU | `.text` `-Os -> A7-O3` (`A9-O3`) | Stack `-Os -> A7` | Unicorn `-Os -> A7-O3` | `llvm-mca` `-Os -> A7` | Final Decision |
| --- | --- | --- | --- | --- | --- | --- |
| MAIN | `plugins/unified_af/unified_af.c` | `7,120 -> 15,096` (`+112.0%`, A9 `15,056` `+111.5%`) | `688 -> 952` (`+264`) | `8,006,457 -> 7,143,991` (**`-10.77%`**) | `8,506 -> 11,407` (`+34.1%`) | **KEEP `-O3`** *(override — see note)* |
| MAIN | `plugins/bird_af/bird_af.c` | `15,352 -> 20,860` (`+35.9%`, A9 `20,936` `+36.4%`) | `328 -> 320` | `1,728,104 -> 1,529,166` (**`-11.51%`**) | `2,780 -> 6,533` (`+135.0%`) | **KEEP `-O3`** |
| MAIN | `plugins/people_af/people.c` | `18,072 -> 30,386` (`+68.1%`, A9 `30,510` `+68.8%`) | `424 -> 408` | `2,571,100 -> 2,282,694` (**`-11.22%`**) | `104,901 -> 97,251` (`-7.3%`) | **KEEP `-O3`** |
| MAIN | `plugins/aircraft_af/detector.c` | `6,996 -> 9,812` (`+40.3%`, A9 `9,804` `+40.1%`) | `328 -> 320` | `12,310,600 -> 11,805,691` (`-4.10%`) | `859 -> 812` (`-5.5%`) | **KEEP `-O3`** |
| MAIN | `plugins/vehicle_af/detect.c` | `6,996 -> 9,772` (`+39.7%`, A9 `9,796` `+40.0%`) | `328 -> 320` | `12,310,120 -> 11,805,585` (`-4.10%`) | `859 -> 812` (`-5.5%`) | **KEEP `-O3`** |
| MAIN | `sdk/core/subject_af.c` | `24,428 -> 32,268` (`+32.1%`, A9 `32,284` `+32.2%`) | `496 -> 488` | `tu_only` | `22,943 -> 72,051` (`+214.0%`) | **REVERT to `-Os`** |
| MAIN | `plugins/pixel_merge/core/ps_merge.c` | `38,558 -> 51,278` (`+33.0%`, A9 `52,300` `+35.6%`) | `968 -> 968` | `517,967 -> 526,552` (**`+1.66%`**) | `12,562 -> 17,463` (`+39.0%`) | **REVERT to `-Os`** |
| MAIN | `plugins/pixel_merge/core/ps_align.c` | `24,696 -> 32,584` (`+31.9%`, A9 `33,666` `+36.3%`) | `592 -> 568` | `18,556 -> 14,580` (**`-21.43%`**) | `69,746 -> 303,701` (`+335.4%`) | **KEEP `-O3`** |
| MAIN | `plugins/pixel_merge/core/ps_dng.c` | `2,956 -> 7,120` (`+140.9%`, A9 `7,420` `+151.0%`) | `120 -> 120` | `tu_only` | `36,867 -> 29,209` (**`-20.8%`**) | **KEEP `-O3`** |
| MAIN | `plugins/pixel_merge/output.c` | `56,008 -> 79,520` (`+42.0%`, A9 `80,648` `+44.0%`) | `928 -> 936` | `tu_only` | `1,515 -> 1,818` (`+20.0%`) | **REVERT to `-Os`** |
| MAIN | `plugins/live_lut/master_grain.c` | `5,612 -> 7,988` (`+42.3%`, A9 `8,024` `+43.0%`) | `320 -> 320` | `1,535,855 -> 1,535,855` (`0.00%*`) | `23,102 -> 23,126` (`+0.1%`) | **REVERT to `-Os`** |
| MAIN | `plugins/skin_softening/filter.c` | `2,288 -> 2,880` (`+25.9%`, A9 `2,872` `+25.5%`) | `328 -> 316` | `628,408 -> 671,428` (**`+6.85%`**) | `68,501 -> 48,101` (`-29.8%`) | **REVERT to `-Os`** |
| MAIN | `plugins/movie_open_gate/movie_open_gate.c` | `55,860 -> 84,756` (`+51.7%`, A9 `84,948` `+52.1%`) | `392 -> 456` | `tu_only` | `33,104 -> 26,679` (**`-19.4%`**) | **KEEP `-O3`** *(+ `-fomit-frame-pointer`)* |
| SLAVE | `plugins/bird_af/slave.c` | `14,256 -> 19,900` (`+39.6%`, A9 `19,972` `+40.1%`) | `328 -> 320` | `1,728,104 -> 1,529,166` (**`-11.51%`**) | `7,056 -> 10,507` (`+48.9%`) | **KEEP `-O3`** |
| SLAVE | `plugins/aircraft_af/detector.c` | `6,960 -> 9,780` (`+40.5%`, A9 `9,772` `+40.4%`) | `328 -> 320` | `12,310,600 -> 11,805,691` (`-4.10%`) | `860 -> 812` (`-5.6%`) | **KEEP `-O3`** |
| SLAVE | `plugins/vehicle_af/detect.c` | `6,960 -> 9,740` (`+39.9%`, A9 `9,764` `+40.3%`) | `328 -> 320` | `12,310,120 -> 11,805,585` (`-4.10%`) | `860 -> 812` (`-5.6%`) | **KEEP `-O3`** |
| SLAVE | `plugins/people_af/slave.c` | `12,556 -> 20,992` (`+67.2%`, A9 `21,172` `+68.6%`) | `488 -> 616` | `2,571,100 -> 2,282,694` (**`-11.22%`**) | `1,781 -> 1,781` (`0.0%`) | **KEEP `-O3`** |
| SLAVE | `plugins/pet_af/head.c` | `12,204 -> 20,160` (`+65.2%`, A9 `20,278` `+66.2%`) | `376 -> 496` | `2,060,251 -> 1,826,263` (**`-11.36%`**) | `2,331 -> 5,933` (`+154.5%`) | **KEEP `-O3`** |
| SLAVE | `plugins/pixel_merge/post_slave.c` | `33,984 -> 43,876` (`+29.1%`, A9 `44,740` `+31.7%`) | `816 -> 840` | `tu_only` | `5,260 -> 5,113` (`-2.8%`) | **KEEP `-O3`** |
| SLAVE | `plugins/live_lut/still_jpeg.c` | `20,916 -> 27,572` (`+31.8%`, A9 `27,640` `+32.1%`) | `352 -> 344` | `1,535,855 -> 1,535,855` (`0.00%*`) | `12,772 -> 17,355` (`+35.9%`) | **REVERT to `-Os`** |
| SLAVE | `plugins/pixel_merge/core/ps_merge.c` | `35,598 -> 49,232` (`+38.3%`, A9 `50,232` `+41.1%`) | `5,776 -> 5,768` | `517,967 -> 526,552` (**`+1.66%`**) | `12,259 -> 13,761` (`+12.3%`) | **REVERT to `-Os`** |
| SLAVE | `plugins/pixel_merge/core/ps_align.c` | `23,428 -> 32,584` (`+39.1%`, A9 `33,666` `+43.7%`) | `592 -> 568` | `18,556 -> 14,580` (**`-21.43%`**) | `242,851 -> 303,701` (`+25.1%`) | **KEEP `-O3`** |

### Tuning Summary & Caveats

- **Summary:** **15 TUs kept at `-O3`** (8 MAIN + 7 SLAVE); **7 TUs reverted to default `-Os`** (5 MAIN + 2 SLAVE). `movie_open_gate/movie_open_gate.c` preserves `-fomit-frame-pointer` for its `r7` register list.
- **Why `unified_af.c` was kept at `-O3`:** The automated heuristic in `bench_arm_hot_tus_o3.py` flagged `unified_af.c` solely because its stack grew `+264 B` (`688 -> 952 B`, exceeding the script's `+256 B` delta threshold) and `.text` grew `+112%`. In absolute terms, `952 B` is well inside the `1,280 B` hot-TU stack budget, `.text` only grew `+7,976 B` (`~7.8 KiB`), and `-O3` delivers a real **`-10.77%` Cortex-A7 Unicorn dynamic instruction speedup** (`8,006,457 -> 7,143,991` insns; **`-11.18%`** on A9, `crc=0xf4a4cf9c`).
- **`*film_grain.h` proxy caveat:** Both `live_lut/master_grain.c` and `live_lut/still_jpeg.c` share the `film_grain.h:film_grain_row()` runnable Unicorn proxy kernel, which measured `0.00%` dynamic instruction gain at `-O3` while bloating `.text` by `+42.3%` and `+31.8%` respectively. Both were reverted to `-Os`.
- **`llvm-mca` static-iteration caveat:** `llvm-mca` executes 50 static iterations of the extracted function body rather than equal total work, so loop unrolling inflates static MCA cycle counts on `bird_af`, `ps_align`, and `pet_af` despite genuine **`-11.4%` to `-21.4%`** equal-work Unicorn wins.
- **Genuine Unicorn regressions reverted:** `skin_softening/filter.c` (`+6.85%` insns, `+25.9%` `.text`) and both `ps_merge.c` builds (`+1.66%` insns, `+33.0%` / `+38.3%` `.text`). `sdk/core/subject_af.c` (`+32.1%` `.text`, MCA `+214.0%`) and `pixel_merge/output.c` (`+42.0%` `.text` / `+23.5 KiB`, MCA `+20.0%`) had no runnable Unicorn win and were reverted.

---

## 3. Coverage Snapshot Summary (Final Verified Run: `build/coverage`)

- **Test suite:** **`66/66 passed, 0 failed`** (`219.09s` under `--coverage`; `106` binaries / `106` profraws)
- **Instrumented repository files:** `270` (up from `91`) | **Ghost temp repo paths:** **`0`** (down from `161`; synthetic temp tests: `170`)
- **Overall repository coverage:** `49.73% (22509/45262)` Lines | `31.21% (12152/38942)` Branches | `42.03% (2044/4863)` Functions
- **PR #95 Diff Line Coverage (`7465934...HEAD`):**
  - Instrumented C/Python: **`88.49% (2907/3285)`** (`>= 85%` gate **PASS**)
  - Effective incl. 19 untested files (`40` code lines): **`87.43% (2907/3325)`** (`>= 85%` gate **PASS**)
- **Python tooling (`python_tooling`):** `80.81% (2401/2971)` Lines across `8` files (Wave 2 pre-CLI-wiring snapshot was `83.0% / 2365/2851`)

### Named High-Risk Targets (all `>= 99.3%`)

| Target | Lines | Branches | Functions |
| --- | --- | --- | --- |
| `extensions/sdk/core/inline_call.c` | **`99.5% (218/219)`** | `86.6% (149/172)` | `100.0% (28/28)` |
| `extensions/sdk/network/wifi_idle.c` | **`100.0% (53/53)`** | `95.5% (42/44)` | `100.0% (7/7)` |
| `extensions/sdk/core/work_buffer.c` | **`100.0% (77/77)`** | `99.0% (101/102)` | `100.0% (7/7)` |
| `extensions/sdk/core/nef_file.c` | **`100.0% (131/131)`** | `84.4% (135/160)` | `100.0% (16/16)` |
| `extensions/sdk/network/tcp_send_ring.h` | **`100.0% (84/84)`** | `100.0% (82/82)` | `21.4% (9/42)` |
| `extensions/tools/module.py` | **`99.3% (147/148)`** | n/a | n/a |
| `extensions/tools/inline_hooks.py` | **`100.0% (60/60)`** | n/a | n/a |

*(Includes post-tuning `extensions/build_modules.py` hot-TU flag table, updated `tests/playback_boot_build/test_build_hot_tus.py`, and CI/Makefile/CLI/docs wiring.)*

---

## 4. Offline Deterministic Metrics vs On-Camera Verification Items

| Verified Deterministically Offline (This Report) | Requires On-Camera Hardware Verification |
| --- | --- |
| ARMv7 dynamic instruction & store counts (Unicorn, CRC32 bit-exact) | EXPEED 6 DDR memory contention & multi-core bus arbitration |
| Static code size (`.text`), `.rodata`, `.data`, `.bss`, 4-BIN RAM budgets | Real EN-EL15c battery draw (`mAh`) and standby runtime |
| Per-function `-fstack-usage` frames (0 dynamic stacks) | Thermal throttling & sustained 4K/Open Gate skin temperature |
| Simulated 60s task wakeup rates, Wi-Fi hold timers, idle buffer teardown | Live Wi-Fi RF coexistence, association latency, real AP/phone transfers |
| Boot staging copy bytes, SD read call counts, DMA cache-op placement | Physical SD/CFexpress card controller throughput & read-chunk latency |
| Host C algorithmic equivalence & memory-traffic counters | I-cache pressure effects of `-O3` vs `-Os` under full EXPEED 6 workloads |

---

## 5. Reproduction Commands

On Linux/macOS/WSL (on bare Windows PowerShell without GNU `make`, substitute `python -B tools/dev_cli.py <target>`):

```bash
# Full pre-PR gate (doctor + package + budget + stack + guard-host + test)
make check LLVM_BIN=/usr/lib/llvm-20/bin

# Run tests with LLVM C + Python trace coverage and enforce PR diff line gate >= 85%
make coverage LLVM_BIN=/usr/lib/llvm-20/bin

# Full baseline-vs-HEAD benchmark suite (writes build/bench/results.json + report.md)
make bench LLVM_BIN=/usr/lib/llvm-20/bin

# Quick deterministic CI benchmark suite with regression gate (< 90s)
make bench-quick LLVM_BIN=/usr/lib/llvm-20/bin

# Zero-dependency fallback without Unicorn (uses llvm-mca + host C + ELF/size counters)
python3 -B benchmarks/run_benchmarks.py --baseline 7465934 --no-unicorn --llvm-bin /usr/lib/llvm-20/bin
```
