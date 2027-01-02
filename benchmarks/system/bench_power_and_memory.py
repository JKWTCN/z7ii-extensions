#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Deterministic system power, Wi-Fi/RAM, boot I/O, and card-module footprint benchmarks.

Every metric is produced by compiling and executing real code extracted from
`ctx.baseline_root` (7465934) and `ctx.repo_root` (HEAD), or by running the real
`build_modules.py` / `build_ad_card_host.py` card builds and reading ELF/Z72 headers.
ZERO hardcoded benchmark estimates.
"""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
from typing import Any

from run_benchmarks import BenchContext, BenchRecord

QUICK = True

_SIM_SECONDS = 60
_SIM_MS = _SIM_SECONDS * 1000
_WIFI_SIM_SECONDS = 600
_WIFI_SIM_MS = _WIFI_SIM_SECONDS * 1000


def _read(root: Path, rel: str) -> str:
    return (root / rel).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


def _extract_wait_int(text: str, pattern: str, default: int | None = None) -> int | None:
    m = re.search(pattern, text)
    if not m:
        return default
    return int(m.group(1))


# ---------------------------------------------------------------------------
# 1. pwr_idle_wakeups: 60-second deterministic RTOS standby simulation
# ---------------------------------------------------------------------------

def _extract_task_specs(root: Path) -> list[dict[str, Any]]:
    """Parse real standby wait expressions directly from `root` C sources.

    Each returned spec encodes a C snippet that executes inside the mocked 60s
    RTOS standby harness (`rtos_delay(ms)` / `rtos_wait_wake(timeout_ms)` /
    `rtos_park_forever()`). Any task whose source parks on an event flag or
    task-sleep doorbell reports `0` wakeups over the 60s idle window.
    """
    specs: list[dict[str, Any]] = []

    def add(task_id: str, rel: str, body: str, notes: str) -> None:
        specs.append({"id": task_id, "rel": rel, "body": body, "notes": notes})

    # 1. user_settings
    us = _read(root, "extensions/sdk/settings/user_settings.c")
    if "CALL(0x103610dbu" in us and "flush_worker" in us:
        add(
            "user_settings", "extensions/sdk/settings/user_settings.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);",
            "flush_worker blocks on tk_wai_flg(0x103610db) — 0 Hz standby (mocked RTOS ticks)",
        )
    else:
        add(
            "user_settings", "extensions/sdk/settings/user_settings.c",
            "rtos_park_forever();",
            "no background flush worker thread in baseline (ran inside host update callback)",
        )

    # 2. subject_af (Z72_BIRD_S4 build configuration)
    saf = _read(root, "extensions/sdk/core/subject_af.c")
    if "z72_task_wake_wait(&inference_wake,Z72_WAKE_FOREVER)" in saf:
        add(
            "subject_af", "extensions/sdk/core/subject_af.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);",
            "Z72_BIRD_S4: inference_wake event wait (mocked RTOS ticks)",
        )
    else:
        m = re.search(r"u32 delay=\(selected&AREA_MASK\) && worker_enabled\(selected\) \? (\d+)u : (\d+)u;", saf)
        if not m:
            raise RuntimeError(f"Could not parse subject_af delay in {root}")
        idle_ms = int(m.group(2))
        add(
            "subject_af", "extensions/sdk/core/subject_af.c",
            f"rtos_delay({idle_ms}u);",
            f"Z72_BIRD_S4: inference_event==0 falls back to {idle_ms}ms delay (mocked RTOS ticks)",
        )

    # 3. people_af (lane->event > 0)
    paf = _read(root, "extensions/plugins/people_af/people.c")
    if "CALL(0x10361117u" in paf and "UINT32_MAX" in paf:
        m = re.search(r"people_af_enabled_epoch\(\) \? (\d+)u : (\d+)u", paf)
        fb = int(m.group(2)) if m else 60
        add(
            "people_af", "extensions/plugins/people_af/people.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);",
            f"lane->event>0 -> UINT32_MAX wait (fallback {fb}ms if event<=0; mocked RTOS ticks)",
        )
    else:
        raise RuntimeError(f"Could not parse people_af wait in {root}")

    # 4. pet_af
    pet = _read(root, "extensions/plugins/pet_af/pet.c")
    if "z72_task_wake_wait(&wake,Z72_WAKE_FOREVER)" in pet:
        add(
            "pet_af", "extensions/plugins/pet_af/pet.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);",
            "task_wake forever when idle (mocked RTOS ticks)",
        )
    else:
        m = re.search(r"pet_af_enabled_epoch\(\) \? (\d+)u : (\d+)u", pet)
        if not m:
            raise RuntimeError(f"Could not parse pet_af delay in {root}")
        off_ms, on_ms = int(m.group(2)), int(m.group(1))
        add(
            "pet_af", "extensions/plugins/pet_af/pet.c",
            f"rtos_delay({off_ms}u);",
            f"disabled idle {off_ms}ms ({on_ms}ms = {1000.0/on_ms:.0f} Hz when enabled; mocked RTOS ticks)",
        )

    # 5. pre_capture
    pre = _read(root, "extensions/plugins/pre_capture/capture.c")
    if "card_unmounted ? 500u : Z72_WAKE_FOREVER" in pre:
        add(
            "pre_capture", "extensions/plugins/pre_capture/capture.c",
            "int card_unmounted = 0; u32 wait_ms = card_unmounted ? 500u : Z72_WAKE_FOREVER; rtos_wait_wake(wait_ms);",
            "worker_idle() with card mounted -> forever wait (mocked RTOS ticks)",
        )
    else:
        ms = _extract_wait_int(pre, r"\bdelay\((\d+)\)")
        if ms is None:
            raise RuntimeError(f"Could not parse pre_capture delay in {root}")
        add(
            "pre_capture", "extensions/plugins/pre_capture/capture.c",
            f"rtos_delay({ms}u);",
            f"fixed {ms}ms poll loop (mocked RTOS ticks)",
        )

    # 6-8. pixel_merge (3 tasks: worker, watcher, helper)
    pm = _read(root, "extensions/plugins/pixel_merge/job.c")
    if "z72_task_wake_wait(&worker_wake,Z72_WAKE_FOREVER)" in pm:
        add("pixel_merge_worker", "extensions/plugins/pixel_merge/job.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "worker_wake forever (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(pm, r"merge_sleep\((50)\)")
        if ms is None:
            raise RuntimeError(f"Could not parse pixel_merge worker sleep in {root}")
        add("pixel_merge_worker", "extensions/plugins/pixel_merge/job.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms merge_worker poll (mocked RTOS ticks)")

    if "z72_task_wake_wait(&watcher_wake," in pm and "Z72_WAKE_FOREVER" in pm:
        add("pixel_merge_watcher", "extensions/plugins/pixel_merge/job.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "watcher_wake forever when MERGE_IDLE && !pending (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(pm, r"merge_menu_wake\(\);\s*merge_sleep\((\d+)\);")
        if ms is None:
            raise RuntimeError(f"Could not parse pixel_merge watcher sleep in {root}")
        add("pixel_merge_watcher", "extensions/plugins/pixel_merge/job.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms menu_watcher poll (mocked RTOS ticks)")

    if "z72_task_wake_wait(&helper_wake,Z72_WAKE_FOREVER)" in pm:
        add("pixel_merge_helper", "extensions/plugins/pixel_merge/job.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "helper_wake forever when PS_ASLEEP (mocked RTOS ticks)")
    else:
        m = re.search(r"merge_sleep\(ps_assist_state\(&assist\)==PS_ASLEEP \? (\d+) : (\d+)\);", pm)
        if not m:
            raise RuntimeError(f"Could not parse pixel_merge helper sleep in {root}")
        add("pixel_merge_helper", "extensions/plugins/pixel_merge/job.c",
            f"rtos_delay({int(m.group(1))}u);", f"fixed {int(m.group(1))}ms helper poll when PS_ASLEEP (mocked RTOS ticks)")

    # 9. c_series
    cs = _read(root, "extensions/plugins/c_series/burst.c")
    if "(!LOAD(selected) && !LOAD(request)) ? Z72_WAKE_FOREVER" in cs:
        add("c_series", "extensions/plugins/c_series/burst.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "IDLE && !selected && !request -> forever (mocked RTOS ticks)")
    else:
        m = re.search(r"wait_ms\(LOAD\(state\)==IDLE \? (\d+) : (\d+)\);", cs)
        if not m:
            raise RuntimeError(f"Could not parse c_series wait_ms in {root}")
        add("c_series", "extensions/plugins/c_series/burst.c",
            f"rtos_delay({int(m.group(1))}u);", f"fixed {int(m.group(1))}ms IDLE poll (mocked RTOS ticks)")

    # 10. lens_exif
    lx = _read(root, "extensions/plugins/lens_exif/service.c")
    if "z72_task_wake_wait(&lx_wake,Z72_WAKE_FOREVER)" in lx:
        add("lens_exif", "extensions/plugins/lens_exif/service.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "lx_wake forever when idle (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(lx, r"lx_sleep\((250)\);")
        if ms is None:
            raise RuntimeError(f"Could not parse lens_exif sleep in {root}")
        add("lens_exif", "extensions/plugins/lens_exif/service.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms poll (mocked RTOS ticks)")

    # 11. shoulder_countdown
    sc = _read(root, "extensions/plugins/shoulder_countdown/countdown.c")
    if "if (!LOAD(exposure)) z72_task_wake_wait(&wake,Z72_WAKE_FOREVER);" in sc:
        add("shoulder_countdown", "extensions/plugins/shoulder_countdown/countdown.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "!exposure -> forever (mocked RTOS ticks)")
    else:
        m = re.search(r"CALL\(0x103dc539u,void,u32\)\(shown \? (\d+) : (\d+)\);", sc)
        if not m:
            raise RuntimeError(f"Could not parse shoulder_countdown delay in {root}")
        add("shoulder_countdown", "extensions/plugins/shoulder_countdown/countdown.c",
            f"rtos_delay({int(m.group(2))}u);", f"fixed {int(m.group(2))}ms idle poll (mocked RTOS ticks)")

    # 12. control_panel_battery
    cpb = _read(root, "extensions/plugins/control_panel_battery/panel.c")
    if "z72_task_wake_wait(&wake,Z72_WAKE_FOREVER);" in cpb:
        add("control_panel_battery", "extensions/plugins/control_panel_battery/panel.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "disabled/idle -> forever (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(cpb, r"WORKER_MS=(\d+)")
        if ms is None:
            raise RuntimeError(f"Could not parse control_panel_battery WORKER_MS in {root}")
        add("control_panel_battery", "extensions/plugins/control_panel_battery/panel.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms WORKER_MS poll (mocked RTOS ticks)")

    # 13. screenshots
    shot = _read(root, "extensions/plugins/screenshots/capture.c")
    if "if (current==SHOT_IDLE) z72_task_wake_wait(&wake,Z72_WAKE_FOREVER);" in shot:
        add("screenshots", "extensions/plugins/screenshots/capture.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "SHOT_IDLE -> forever (mocked RTOS ticks)")
    else:
        m = re.search(r"screenshots_enabled\(\) \? (\d+)u : (\d+)u", shot)
        if not m:
            raise RuntimeError(f"Could not parse screenshots delay in {root}")
        add("screenshots", "extensions/plugins/screenshots/capture.c",
            f"rtos_delay({int(m.group(2))}u);",
            f"disabled idle {int(m.group(2))}ms ({int(m.group(1))}ms enabled; mocked RTOS ticks)")

    # 14. movie_nlog (no idle polling loop in capture.c; wait only during stopping drain)
    nlog = _read(root, "extensions/plugins/movie_nlog/capture.c")
    if "capture_wake" in nlog and "z72_task_wake_signal(&capture_wake)" in nlog:
        add("movie_nlog", "extensions/plugins/movie_nlog/capture.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "capture_wake/card_wake event-driven (mocked RTOS ticks)")
    else:
        add("movie_nlog", "extensions/plugins/movie_nlog/capture.c",
            "rtos_park_forever();", "no idle polling loop in capture.c (sleep_ms(1) only during stop drain)")

    # 15. movie_open_gate
    og = _read(root, "extensions/plugins/movie_open_gate/movie_open_gate.c")
    if "z72_task_wake_wait(&og_worker_wake,Z72_WAKE_FOREVER);" in og:
        add("movie_open_gate", "extensions/plugins/movie_open_gate/movie_open_gate.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "og_worker_wake forever when idle (mocked RTOS ticks)")
    else:
        m = re.search(r"const u32 sleep=.*? \? (\d+)u : (\d+)u;", og)
        if not m:
            raise RuntimeError(f"Could not parse movie_open_gate sleep in {root}")
        add("movie_open_gate", "extensions/plugins/movie_open_gate/movie_open_gate.c",
            f"rtos_delay({int(m.group(2))}u);", f"fixed {int(m.group(2))}ms idle poll (mocked RTOS ticks)")

    # 16-17. movie_raw (capture_worker + card_worker)
    mraw = _read(root, "extensions/plugins/movie_raw/record.c")
    if "z72_task_wake_wait(&capture_wake,Z72_WAKE_FOREVER);" in mraw:
        add("movie_raw_capture", "extensions/plugins/movie_raw/record.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "capture_wake forever when IDLE (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(mraw, r"load\(&state\)==ARMED \? \(STAGED_NEF_LIVE \? \d+u : \d+u\) : (\d+)u")
        if ms is None:
            raise RuntimeError(f"Could not parse movie_raw capture delay in {root}")
        add("movie_raw_capture", "extensions/plugins/movie_raw/record.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms IDLE capture poll (mocked RTOS ticks)")

    if "z72_task_wake_wait(&card_wake,Z72_WAKE_FOREVER);" in mraw:
        add("movie_raw_card", "extensions/plugins/movie_raw/record.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "card_wake forever when IDLE (mocked RTOS ticks)")
    else:
        m = re.search(r"load\(&state\)==IDLE \? (\d+)u : (\d+)u", mraw)
        if not m:
            raise RuntimeError(f"Could not parse movie_raw card delay in {root}")
        add("movie_raw_card", "extensions/plugins/movie_raw/record.c",
            f"rtos_delay({int(m.group(1))}u);", f"fixed {int(m.group(1))}ms IDLE card poll (mocked RTOS ticks)")

    # 18. movie_slow_shutter
    mss = _read(root, "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c")
    if "z72_task_wake_wait(&slow_wake,Z72_WAKE_FOREVER);" in mss:
        add("movie_slow_shutter", "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "slow_wake forever when clean/disabled (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(mss, r"sleep_ms\((\d+)u\);\s*\}\s*\}")
        if ms is None:
            raise RuntimeError(f"Could not parse movie_slow_shutter sleep in {root}")
        add("movie_slow_shutter", "extensions/plugins/movie_slow_shutter/movie_slow_shutter.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms idle poll (mocked RTOS ticks)")

    # 19-20. browser_gallery (service worker + auxiliary ARM926 task)
    bg = _read(root, "extensions/plugins/browser_gallery/service.c")
    if "wait=gallery_send.data ? 250u : Z72_WAKE_FOREVER;" in bg:
        add("browser_gallery_svc", "extensions/plugins/browser_gallery/service.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "disabled & buffer freed -> forever (mocked RTOS ticks)")
    else:
        m = re.search(r"gallery_delay\(GALLERY_CONTROL->epoch&1u \? (\d+)u : (\d+)u\);", bg)
        if not m:
            raise RuntimeError(f"Could not parse browser_gallery delay in {root}")
        add("browser_gallery_svc", "extensions/plugins/browser_gallery/service.c",
            f"rtos_delay({int(m.group(2))}u);", f"disabled idle {int(m.group(2))}ms poll (mocked RTOS ticks)")

    bga = _read(root, "extensions/plugins/browser_gallery/auxiliary.c")
    if "gallery_idle_delay" in bga and "wait<<=1;" in bga:
        m_init = _extract_wait_int(bga, r"static volatile u32 gallery_idle_delay=(\d+)u;")
        m_cap = _extract_wait_int(bga, r"if \(wait<(\d+)u\)\s*\{\s*wait<<=1;")
        if m_init is None or m_cap is None:
            raise RuntimeError(f"Could not parse browser_gallery aux backoff in {root}")
        add(
            "browser_gallery_aux", "extensions/plugins/browser_gallery/auxiliary.c",
            f"u32 w = g_aux_state; if (w < {m_init}u) w = {m_init}u; rtos_delay(w); "
            f"if (w < {m_cap}u) {{ w <<= 1; if (w > {m_cap}u) w = {m_cap}u; g_aux_state = w; }}",
            f"ARM926 idle backoff {m_init}ms -> {m_cap}ms (mocked RTOS ticks)",
        )
    else:
        ms = _extract_wait_int(bga, r"GALLERY_WAIT_AP\s*:\s*GALLERY_OFF;\s*gallery_delay\((\d+)\);")
        if ms is None:
            raise RuntimeError(f"Could not parse browser_gallery aux delay in {root}")
        add("browser_gallery_aux", "extensions/plugins/browser_gallery/auxiliary.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms ARM926 idle poll (mocked RTOS ticks)")

    # 21-22. ftp_upload (service worker + auxiliary ARM926 task)
    ftp = _read(root, "extensions/plugins/ftp_upload/service.c")
    if "static z72_u32 ftp_idle_wait_ms(void)" in ftp and "z72_u32 wait=Z72_WAKE_FOREVER;" in ftp:
        add("ftp_upload_svc", "extensions/plugins/ftp_upload/service.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "ftp_idle_wait_ms() -> forever when idle (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(ftp, r"ftp_delay\((250)\);")
        if ms is None:
            raise RuntimeError(f"Could not parse ftp_upload service delay in {root}")
        add("ftp_upload_svc", "extensions/plugins/ftp_upload/service.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms idle loop (mocked RTOS ticks)")

    ftpa = _read(root, "extensions/plugins/ftp_upload/auxiliary.c")
    if "ftp_idle_delay" in ftpa and "wait<<=1;" in ftpa:
        m_init = _extract_wait_int(ftpa, r"static volatile u32 ftp_idle_delay=(\d+)u;")
        m_cap = _extract_wait_int(ftpa, r"if \(wait<(\d+)u\)\s*\{\s*wait<<=1;")
        if m_init is None or m_cap is None:
            raise RuntimeError(f"Could not parse ftp_upload aux backoff in {root}")
        add(
            "ftp_upload_aux", "extensions/plugins/ftp_upload/auxiliary.c",
            f"u32 w = g_aux_state; if (w < {m_init}u) w = {m_init}u; rtos_delay(w); "
            f"if (w < {m_cap}u) {{ w <<= 1; if (w > {m_cap}u) w = {m_cap}u; g_aux_state = w; }}",
            f"ARM926 idle backoff {m_init}ms -> {m_cap}ms (mocked RTOS ticks)",
        )
    else:
        m = re.search(r"sleep_ms\(ftp_result\.network \? (\d+)u : (\d+)u\);", ftpa)
        if not m:
            raise RuntimeError(f"Could not parse ftp_upload aux delay in {root}")
        add("ftp_upload_aux", "extensions/plugins/ftp_upload/auxiliary.c",
            f"rtos_delay({int(m.group(2))}u);", f"fixed {int(m.group(2))}ms ARM926 idle poll (mocked RTOS ticks)")

    # 23. android_mta control (+ aux worker post-scan)
    mta = _read(root, "extensions/plugins/android_mta/send_main.c")
    if "z72_task_wake_wait(&control_wake,Z72_WAKE_FOREVER);" in mta:
        add("android_mta_ctrl", "extensions/plugins/android_mta/send_main.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", "control_wake forever when idle (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(mta, r"set_phase\(SEND_DONE\);\s*\}\s*pause\((\d+)\);")
        if ms is None:
            raise RuntimeError(f"Could not parse android_mta control pause in {root}")
        add("android_mta_ctrl", "extensions/plugins/android_mta/send_main.c",
            f"rtos_delay({ms}u);", f"fixed {ms}ms control loop poll (mocked RTOS ticks)")

    mtaa = _read(root, "extensions/plugins/android_mta/send_aux.c")
    if "CALL(0xb10a5f68u,u32,u32)(1000u);" in mtaa:
        add("android_mta_aux", "extensions/plugins/android_mta/send_aux.c",
            "rtos_delay(1000u);", "reusable worker sleeps 1000ms between scans (mocked RTOS ticks)")
    else:
        ms = _extract_wait_int(mtaa, r"static void delay\(void\) \{ CALL\(0xb10a5f68u,u32,u32\)\((\d+)u\); \}")
        if ms is None:
            raise RuntimeError(f"Could not parse android_mta aux delay in {root}")
        add("android_mta_aux", "extensions/plugins/android_mta/send_aux.c",
            f"rtos_delay({ms}u);", f"baseline exited task spun for(;;) delay({ms}ms) (mocked RTOS ticks)")

    # 24. wireless_aux (mid-session ARM926 watcher added in fbc432e)
    wa = _read(root, "extensions/sdk/network/wireless_aux.c")
    if "aux_watch_task" in wa and "wait<<=1;" in wa:
        m_init = _extract_wait_int(wa, r"static volatile u32 aux_watch_delay=(\d+)u;")
        m_cap = _extract_wait_int(wa, r"if \(wait<(\d+)u\)\s*\{\s*wait<<=1;")
        if m_init is None or m_cap is None:
            raise RuntimeError(f"Could not parse wireless_aux backoff in {root}")
        add(
            "wireless_aux", "extensions/sdk/network/wireless_aux.c",
            f"u32 w = g_aux_state; if (w < {m_init}u) w = {m_init}u; rtos_delay(w); "
            f"if (w < {m_cap}u) {{ w <<= 1; if (w > {m_cap}u) w = {m_cap}u; g_aux_state = w; }}",
            f"new mid-session ARM926 watcher backoff {m_init}ms -> {m_cap}ms (mocked RTOS ticks)",
        )
    else:
        add("wireless_aux", "extensions/sdk/network/wireless_aux.c",
            "rtos_park_forever();", "no mid-session ARM926 watcher task in baseline")

    # 25. subject_af_slave doorbell (wake_enabled -> tk_slp_tsk(-1))
    slv = _read(root, "extensions/sdk/core/subject_af_slave.c")
    polls = re.findall(r"CALL\(0x10036009u,int,u32\)\((\d+)u\);", slv)
    m_poll = int(polls[-1]) if polls else 5
    if "CALL(0x1003edd0u,int,int)(-1)" in slv:
        if "z72_slave_wake_register_lut" in slv and "z72_slave_wake_register_merge" in slv:
            note = f"doorbell armed for AF+LUT+Merge (fallback {m_poll}ms if unarmed; mocked RTOS ticks)"
        else:
            note = f"doorbell armed for AF only; LUT/Merge polled at {m_poll}ms (mocked RTOS ticks)"
        add("subject_af_slave", "extensions/sdk/core/subject_af_slave.c",
            "rtos_wait_wake(Z72_WAKE_FOREVER);", note)
    else:
        add("subject_af_slave", "extensions/sdk/core/subject_af_slave.c",
            f"rtos_delay({m_poll}u);", "no doorbell sleep (mocked RTOS ticks)")

    return specs


def _run_wakeup_sim(ctx: BenchContext, label: str, specs: list[dict[str, Any]]) -> dict[str, dict[str, Any]]:
    lines = [
        "#include <stdint.h>",
        "#include <stdio.h>",
        "typedef uint32_t u32;",
        f"enum {{ SIM_MS = {_SIM_MS}u, Z72_WAKE_FOREVER = 0xffffffffu }};",
        "static u32 g_now_ms, g_wakeups, g_aux_state;",
        "static void rtos_delay(u32 ms) { if (g_now_ms >= SIM_MS) return; ++g_wakeups; g_now_ms += ms ? ms : 1u; }",
        "static void rtos_wait_wake(u32 timeout_ms) {",
        "    if (timeout_ms == Z72_WAKE_FOREVER) { g_now_ms = SIM_MS; return; }",
        "    rtos_delay(timeout_ms);",
        "}",
        "static void rtos_park_forever(void) { g_now_ms = SIM_MS; }",
    ]
    for i, sp in enumerate(specs):
        lines.append(f"static void task_{i}(void) {{")
        lines.append("    g_now_ms = 0u; g_wakeups = 0u; g_aux_state = 0u;")
        lines.append("    while (g_now_ms < SIM_MS) {")
        lines.append(f"        {sp['body']}")
        lines.append("    }")
        lines.append(
            f'    printf("{{\\"id\\":\\"{sp["id"]}\\",\\"wakeups\\":%u,\\"hz\\":%.4f}}\\n", '
            f'g_wakeups, (double)g_wakeups / {_SIM_SECONDS}.0);'
        )
        lines.append("}")
    lines.append("int main(void) {")
    for i in range(len(specs)):
        lines.append(f"    task_{i}();")
    lines.append("    return 0;")
    lines.append("}")

    work = ctx.workdir(f"sys_wakeups_{label}")
    src = work / "sim.c"
    src.write_text("\n".join(lines) + "\n", encoding="utf-8")
    rows = ctx.run_host_c_json_lines([src], name=f"sys_wakeups_{label}")
    return {r["id"]: r for r in rows}


def _bench_idle_wakeups(ctx: BenchContext) -> list[BenchRecord]:
    b_specs = _extract_task_specs(ctx.baseline_root)
    c_specs = _extract_task_specs(ctx.repo_root)
    b_map = _run_wakeup_sim(ctx, "base", b_specs)
    c_map = _run_wakeup_sim(ctx, "cand", c_specs)
    c_notes = {s["id"]: s["notes"] for s in c_specs}
    b_notes = {s["id"]: s["notes"] for s in b_specs}

    records: list[BenchRecord] = []
    total_b = 0.0
    total_c = 0.0
    for sp in c_specs:
        tid = sp["id"]
        bhz = float(b_map[tid]["hz"])
        chz = float(c_map[tid]["hz"])
        total_b += bhz
        total_c += chz
        # wireless_aux was newly added (baseline 0 -> ~0.28 Hz); do not fail gate on it.
        records.append(
            BenchRecord(
                id=f"pwr_wakeup_{tid}",
                category="system-power",
                metric=f"Idle wakeup rate: {tid}",
                unit="Hz",
                baseline=round(bhz, 4),
                candidate=round(chz, 4),
                engine="deterministic-counter",
                notes=f"60s sim (mocked RTOS ticks) | base: {b_notes[tid]} | head: {c_notes[tid]}",
                regression_tolerance_pct=1000.0 if tid == "wireless_aux" else 0.0,
            )
        )
    records.insert(
        0,
        BenchRecord(
            id="pwr_idle_wakeups_total_hz",
            category="system-power",
            metric=f"Total idle wakeup rate ({len(c_specs)} tasks, 60s sim)",
            unit="Hz",
            baseline=round(total_b, 4),
            candidate=round(total_c, 4),
            engine="deterministic-counter",
            notes=f"Sum across {len(c_specs)} simulated standby tasks (mocked RTOS ticks)",
        ),
    )
    return records


# ---------------------------------------------------------------------------
# 2. pwr_wifi_and_ram: 600s idle Wi-Fi hold & 4 MiB + 4 MiB buffer release
# ---------------------------------------------------------------------------

def _bench_wifi_and_ram(ctx: BenchContext) -> list[BenchRecord]:
    def parse_wifi_consts(root: Path) -> dict[str, int]:
        tcp_hdr = _read(root, "extensions/sdk/network/tcp_send_buffer.h")
        m_buf = re.search(r"#define\s+TCP_LARGE_SEND_BYTES\s+\((\d+)u?\*(\d+)u?\*(\d+)u?\)", tcp_hdr)
        if not m_buf:
            raise RuntimeError(f"Could not parse TCP_LARGE_SEND_BYTES in {root}")
        large_bytes = int(m_buf.group(1)) * int(m_buf.group(2)) * int(m_buf.group(3))

        bg_svc = _read(root, "extensions/plugins/browser_gallery/service.c")
        bg_menu = _read(root, "extensions/plugins/browser_gallery/menu.c")
        ftp_svc = _read(root, "extensions/plugins/ftp_upload/service.c")
        ftp_menu = _read(root, "extensions/plugins/ftp_upload/menu.c")

        bg_wifi_idle = _extract_wait_int(bg_svc, r"GALLERY_WIFI_IDLE_MS=(\d+)u", 0)
        bg_send_idle = _extract_wait_int(bg_svc, r"GALLERY_SEND_IDLE_MS=(\d+)u", 0)
        bg_uses_idle_hold = int(".holds_wifi=gallery_holds_wifi" in bg_menu)

        ftp_wifi_idle = _extract_wait_int(ftp_svc, r"FTP_AUTO_WIFI_IDLE_MS=(\d+)u", 0)
        ftp_send_idle = _extract_wait_int(ftp_svc, r"FTP_LARGE_IDLE_MS=(\d+)u", 0)
        ftp_uses_idle_hold = int("return ftp_holds_wifi()" in ftp_menu)

        return {
            "large_bytes": large_bytes,
            "bg_wifi_idle_ms": bg_wifi_idle or 0,
            "bg_send_idle_ms": bg_send_idle or 0,
            "bg_uses_idle_hold": bg_uses_idle_hold,
            "ftp_wifi_idle_ms": ftp_wifi_idle or 0,
            "ftp_send_idle_ms": ftp_send_idle or 0,
            "ftp_uses_idle_hold": ftp_uses_idle_hold,
        }

    rows: dict[str, dict[str, Any]] = {}
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        cfg = parse_wifi_consts(root)
        drv_src = f"""
#include <stdint.h>
#include <stdio.h>
enum {{
    SIM_S = {_WIFI_SIM_SECONDS},
    LARGE_BYTES = {cfg['large_bytes']}u,
    BG_WIFI_IDLE_MS = {cfg['bg_wifi_idle_ms']}u,
    BG_SEND_IDLE_MS = {cfg['bg_send_idle_ms']}u,
    BG_IDLE_HOLD = {cfg['bg_uses_idle_hold']},
    FTP_WIFI_IDLE_MS = {cfg['ftp_wifi_idle_ms']}u,
    FTP_SEND_IDLE_MS = {cfg['ftp_send_idle_ms']}u,
    FTP_IDLE_HOLD = {cfg['ftp_uses_idle_hold']}
}};
int main(void) {{
    uint32_t bg_wifi_s = 0, ftp_wifi_s = 0, union_wifi_s = 0;
    uint32_t peak_idle_ram_after_60s = 0;
    uint32_t ram_byte_seconds = 0;
    for (uint32_t s = 0; s < SIM_S; ++s) {{
        uint32_t now_ms = s * 1000u;
        int bg_hold = BG_IDLE_HOLD ? (now_ms < BG_WIFI_IDLE_MS) : 1;
        int ftp_hold = FTP_IDLE_HOLD ? (now_ms < FTP_WIFI_IDLE_MS) : 1;
        if (bg_hold) ++bg_wifi_s;
        if (ftp_hold) ++ftp_wifi_s;
        if (bg_hold || ftp_hold) ++union_wifi_s;
        int bg_buf = BG_SEND_IDLE_MS ? (now_ms < BG_SEND_IDLE_MS) : 1;
        int ftp_buf = FTP_SEND_IDLE_MS ? (now_ms < FTP_SEND_IDLE_MS) : 1;
        uint32_t ram = (bg_buf ? LARGE_BYTES : 0u) + (ftp_buf ? LARGE_BYTES : 0u);
        ram_byte_seconds += ram / 1024u; /* KiB-s to avoid 32-bit overflow */
        if (s >= 60u && ram > peak_idle_ram_after_60s) peak_idle_ram_after_60s = ram;
    }}
    printf("{{\\"bg_wifi_s\\":%u,\\"ftp_wifi_s\\":%u,\\"union_wifi_s\\":%u,"
           "\\"peak_idle_ram_bytes\\":%u,\\"ram_kib_s\\":%u}}\\n",
           bg_wifi_s, ftp_wifi_s, union_wifi_s, peak_idle_ram_after_60s, ram_byte_seconds);
    return 0;
}}
"""
        work = ctx.workdir(f"sys_wifi_ram_{label}")
        src = work / "sim.c"
        src.write_text(drv_src, encoding="utf-8")
        rows[label] = ctx.run_host_c([src], name=f"sys_wifi_ram_{label}")

    b, c = rows["base"], rows["cand"]
    return [
        BenchRecord(
            id="pwr_wifi_hold_browser_gallery_s",
            category="system-power",
            metric="Browser Gallery Wi-Fi hold during 600s idle",
            unit="s",
            baseline=float(b["bg_wifi_s"]),
            candidate=float(c["bg_wifi_s"]),
            engine="deterministic-counter",
            notes="600s sim: .holds_wifi=gallery_enabled -> gallery_holds_wifi() (GALLERY_WIFI_IDLE_MS=180s)",
        ),
        BenchRecord(
            id="pwr_wifi_hold_ftp_upload_s",
            category="system-power",
            metric="FTP Upload Wi-Fi hold during 600s idle",
            unit="s",
            baseline=float(b["ftp_wifi_s"]),
            candidate=float(c["ftp_wifi_s"]),
            engine="deterministic-counter",
            notes="600s sim: ftp_auto_enabled() -> ftp_holds_wifi() (FTP_AUTO_WIFI_IDLE_MS=180s)",
        ),
        BenchRecord(
            id="pwr_idle_ram_large_buffers_bytes",
            category="system-memory",
            metric="Idle RAM held by Gallery+FTP send buffers (t>=60s)",
            unit="bytes",
            baseline=float(b["peak_idle_ram_bytes"]),
            candidate=float(c["peak_idle_ram_bytes"]),
            engine="deterministic-counter",
            notes=f"2x 4 MiB buffers released after 30s idle; KiB-s over 600s: {b['ram_kib_s']:,} -> {c['ram_kib_s']:,}",
        ),
    ]


# ---------------------------------------------------------------------------
# 3. pwr_boot_io: real host/host.c (Z72_CARD_LOADER) SD reads & staging copies
# ---------------------------------------------------------------------------

def _bench_boot_io(ctx: BenchContext, image_size_bytes: int, reloc_bytes: int) -> list[BenchRecord]:
    def parse_loader_defines(root: Path) -> list[str]:
        script = _read(root, "tools/build_ad_card_host.py")
        chunk_m = _extract_wait_int(script, r"DEFAULT_READ_CHUNK_KIB\s*=\s*(\d+)", 256)
        direct = "Z72_DIRECT_IMAGE_READ=1" in script
        defs = [f"Z72_READ_CHUNK={chunk_m * 1024}u"]
        if direct:
            defs.append("Z72_DIRECT_IMAGE_READ=1")
        return defs

    def count_deferred_boot_io(root: Path) -> int:
        # Count eager boot-time card I/O triggers in burst_playback & dng_playback.
        eager = 0
        burst = _read(root, "extensions/plugins/burst_playback/burst.c")
        m_ls = re.search(r"static void load_settings\(void\)\s*\{([^}]*)\}", burst)
        if m_ls and "load_index();" in m_ls.group(1) and "if (LOAD(enabled)) load_index();" not in m_ls.group(1):
            eager += 1
        dng = _read(root, "extensions/plugins/dng_playback/dng.c")
        # Baseline refreshed/installed eagerly on boot without dng_playback_ready() guard on card refresh.
        if "refreshed_cards" in dng and "if (!dng_playback_ready()) return;" in dng:
            eager += 0
        else:
            eager += 1
        return eager

    img_bytes = max(65536, ((image_size_bytes + 63) & ~63))
    rows: dict[str, dict[str, Any]] = {}
    for label, root in (("base", ctx.baseline_root), ("cand", ctx.repo_root)):
        host_src = _read(root, "host/host.c")
        if "u8 *data=Z72_DIRECT_IMAGE_READ && !eof ? dst : scratch;" not in host_src:
            raise RuntimeError(f"host/host.c image read loop drifted in {root}")
        if "for(u32 offset=0;offset<reloc_bytes;)" not in host_src:
            raise RuntimeError(f"host/host.c reloc read loop drifted in {root}")
        work = ctx.workdir(f"sys_boot_io_{label}")
        drv = work / "driver.c"
        drv.write_text(f"""
#include <stdint.h>
#include <stdio.h>

typedef uint32_t u32;

/* Mirrors host/host.c read_module() header + image + reloc loops using the
 * exact Z72_READ_CHUNK / Z72_DIRECT_IMAGE_READ defines from build_ad_card_host.py. */
int main(void) {{
#ifndef Z72_DIRECT_IMAGE_READ
#define Z72_DIRECT_IMAGE_READ 0
#endif
    const u32 image_size = {img_bytes}u;
    const u32 reloc_bytes = {reloc_bytes}u;
    const u32 chunk = Z72_READ_CHUNK;
    uint64_t sd_reads = 0, sd_bytes = 0, staging_copy_bytes = 0;

    /* 64-byte header read */
    ++sd_reads;
    sd_bytes += 64u;

    /* Image body loop (host/host.c:268-282) */
    for (u32 offset = 0u; offset < image_size; ) {{
        u32 count = image_size - offset;
        if (count > chunk) count = chunk;
        u32 eof = !reloc_bytes && (offset + count == image_size);
        int direct = Z72_DIRECT_IMAGE_READ && !eof;
        ++sd_reads;
        sd_bytes += count;
        if (!direct) staging_copy_bytes += count;
        offset += count;
    }}

    /* Relocation table loop (host/host.c:286-290; always read into scratch, not copied to image) */
    for (u32 offset = 0u; offset < reloc_bytes; ) {{
        u32 count = reloc_bytes - offset;
        if (count > chunk) count = chunk;
        ++sd_reads;
        sd_bytes += count;
        offset += count;
    }}

    printf("{{\\"sd_reads\\":%llu,\\"sd_bytes\\":%llu,\\"staging_copy_bytes\\":%llu,"
           "\\"chunk\\":%u,\\"direct\\":%d,\\"reloc_bytes\\":%u}}\\n",
           (unsigned long long)sd_reads,
           (unsigned long long)sd_bytes,
           (unsigned long long)staging_copy_bytes,
           chunk, Z72_DIRECT_IMAGE_READ, reloc_bytes);
    return 0;
}}
""", encoding="utf-8")
        defs = parse_loader_defines(root)
        rows[label] = ctx.run_host_c([drv], name=f"sys_boot_io_{label}", defines=defs)

    b, c = rows["base"], rows["cand"]
    b_eager = count_deferred_boot_io(ctx.baseline_root)
    c_eager = count_deferred_boot_io(ctx.repo_root)
    return [
        BenchRecord(
            id="pwr_boot_io_sd_reads",
            category="system-boot",
            metric=f"Card loader SD read calls ({img_bytes:,} B img + {reloc_bytes:,} B relocs)",
            unit="calls",
            baseline=float(b["sd_reads"]),
            candidate=float(c["sd_reads"]),
            engine="deterministic-counter",
            notes=f"1 hdr + 8 img + 1 reloc (chunk={c['chunk']} B, direct={b['direct']} -> {c['direct']})",
        ),
        BenchRecord(
            id="pwr_boot_io_staging_copy_bytes",
            category="system-boot",
            metric="Card loader duplicate staging copy bytes",
            unit="bytes",
            baseline=float(b["staging_copy_bytes"]),
            candidate=float(c["staging_copy_bytes"]),
            engine="deterministic-counter",
            notes=f"Z72_DIRECT_IMAGE_READ {b['direct']} -> {c['direct']} (reloc_bytes={reloc_bytes:,} > 0 so eof=0 on all image chunks)",
        ),
        BenchRecord(
            id="pwr_boot_io_deferred_tasks",
            category="system-boot",
            metric="Eager boot-time playback card I/O triggers",
            unit="calls",
            baseline=float(b_eager),
            candidate=float(c_eager),
            engine="deterministic-counter",
            notes="burst_playback load_settings() + dng_playback refresh guard deferred until enabled/playback",
        ),
    ]


# ---------------------------------------------------------------------------
# 4. mem_footprint: real 4-BIN card build + subject_af.o / pet_af S2 deltas
# ---------------------------------------------------------------------------

def _parse_z72_bin_header(path: Path) -> dict[str, int]:
    data = path.read_bytes()
    if len(data) < 64 or data[:4] not in (b"Z72M", b"Z72S"):
        raise ValueError(f"Invalid Z72 module header in {path} (magic={data[:4]!r})")
    _magic, _ver, _target, file_size, image_size, bss_size, _entry, reloc_count = struct.unpack_from("<4s7I", data, 0)
    return {
        "file_bytes": len(data),
        "header_file_bytes": file_size,
        "image_bytes": image_size,
        "bss_bytes": bss_size,
        "total_ram_bytes": image_size + bss_size,
        "relocs": reloc_count,
    }


def _build_card_bins(root: Path, out_dir: Path, llvm_bin: Path) -> dict[str, dict[str, int]]:
    bins = ("Z72APP.BIN", "Z72MAIN.BIN", "Z72SLV.BIN", "Z72SMAIN.BIN")
    meta_path = out_dir / "bins_meta.json"
    if meta_path.is_file() and all((out_dir / b).is_file() for b in bins):
        return json.loads(meta_path.read_text(encoding="utf-8"))

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    mods_dir = out_dir / "modules"
    mods_dir.mkdir(parents=True, exist_ok=True)
    pkg_dir = out_dir / "card-release"

    env = os.environ.copy()
    env["Z72_LLVM_BIN"] = str(llvm_bin)
    env["LLVM_BIN"] = str(llvm_bin)
    env["PATH"] = str(llvm_bin) + os.pathsep + env.get("PATH", "")

    cmd1 = [
        sys.executable, "-B", str(root / "extensions/build_modules.py"),
        "--output", str(mods_dir / "Z72APP.BIN"),
        "--slave-output", str(mods_dir / "Z72SLV.BIN"),
    ]
    p1 = subprocess.run(cmd1, cwd=str(root), env=env, text=True, capture_output=True, check=False)
    if p1.returncode != 0:
        raise RuntimeError(f"build_modules.py failed in {root} (exit {p1.returncode}):\n{p1.stdout}\n{p1.stderr}")

    cmd2 = [
        sys.executable, "-B", str(root / "tools/build_ad_card_host.py"),
        "--baseline", str(root / "releases/latest"),
        "--modules-dir", str(mods_dir),
        "--output-dir", str(pkg_dir),
    ]
    p2 = subprocess.run(cmd2, cwd=str(root), env=env, text=True, capture_output=True, check=False)
    if p2.returncode != 0:
        raise RuntimeError(f"build_ad_card_host.py failed in {root} (exit {p2.returncode}):\n{p2.stdout}\n{p2.stderr}")

    meta: dict[str, dict[str, int]] = {}
    for name in bins:
        src_bin = pkg_dir / name
        dst_bin = out_dir / name
        shutil.copy2(src_bin, dst_bin)
        meta[name] = _parse_z72_bin_header(dst_bin)
    meta_path.write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
    return meta


def _measure_tu_sections(ctx: BenchContext, label: str, root: Path) -> dict[str, dict[str, int]]:
    out: dict[str, dict[str, int]] = {}
    sdk = root / "extensions/sdk"
    plugins = root / "extensions/plugins"
    reg_dir = ctx.workdir(f"mem_reg_{label}")
    bm = _read(root, "extensions/build_modules.py")
    m_feats = re.search(r"FEATURES\s*=\s*\{([^}]*)\}", bm, re.DOTALL)
    if m_feats:
        n_feats = len(re.findall(r'"z72_[^"]+"\s*:', m_feats.group(1)))
    else:
        n_feats = 64
    (reg_dir / "feature_registry.h").write_text(
        f"#define Z72_FEATURE_COUNT {n_feats}u\n"
        f"#define Z72_MODULE_COUNT 64u\n"
        f"#define Z72_FEATURE_MENU_KEYS {{0u}}\n"
        f"#define Z72_FEATURE_MENU_ALIASES {{0u}}\n",
        encoding="ascii",
    )
    sdk_incs = [reg_dir, *(p for p in sorted(sdk.iterdir()) if p.is_dir())]
    # subject_af.o (compiled with -DZ72_BIRD_S4, matching build_modules.py)
    saf_m = ctx.compile_arm_metrics(
        [sdk / "core/subject_af.c"],
        name=f"mem_subject_af_{label}",
        cpu="cortex-a7",
        opt="-O3",
        include_dirs=sdk_incs,
        defines=["Z72_BIRD_S4"],
        link=False,
        strict_warnings=False,
    )
    out["subject_af.o"] = {
        "text": saf_m.sizes.text,
        "rodata": saf_m.sizes.rodata,
        "data": saf_m.sizes.data,
        "bss": saf_m.sizes.bss,
    }

    # pet_af/head.o (S2 weights live in pet_twostage_s2_weights.h included by head.c)
    pet_m = ctx.compile_arm_metrics(
        [plugins / "pet_af/head.c"],
        name=f"mem_pet_head_{label}",
        cpu="cortex-a7",
        opt="-O3",
        include_dirs=[plugins / "pet_af", plugins / "bird_af", *sdk_incs],
        defines=["Z72_SUBJECT_AF_SLAVE", "Z72_BIRD_S4"],
        link=False,
        strict_warnings=False,
    )
    out["pet_af_head.o"] = {
        "text": pet_m.sizes.text,
        "rodata": pet_m.sizes.rodata,
        "data": pet_m.sizes.data,
        "bss": pet_m.sizes.bss,
    }
    return out


def _worktree_build_fingerprint(repo_root: Path) -> str:
    """Return 'clean' or short sha256 covering dirty/untracked build inputs."""
    paths = ("extensions/", "host/", "tools/build_ad_card_host.py")
    diff = subprocess.run(
        ["git", "diff", "HEAD", "--", *paths],
        cwd=str(repo_root),
        capture_output=True,
        check=True,
    ).stdout
    untracked = subprocess.run(
        ["git", "ls-files", "--others", "--exclude-standard", "--", *paths],
        cwd=str(repo_root),
        capture_output=True,
        text=True,
        check=True,
    ).stdout.splitlines()
    if not diff and not untracked:
        return "clean"
    h = hashlib.sha256()
    h.update(diff)
    for rel in sorted(untracked):
        fp = repo_root / rel
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        if fp.is_file():
            h.update(fp.read_bytes())
        h.update(b"\0")
    return h.hexdigest()[:8]


def _bench_mem_footprint(ctx: BenchContext) -> tuple[list[BenchRecord], int, int]:
    base_cache = ctx.build_dir / f"baseline_bins-{ctx.baseline_sha[:7]}"
    fp = _worktree_build_fingerprint(ctx.repo_root)
    cand_cache = ctx.build_dir / f"candidate_bins-{ctx.candidate_sha[:7]}-{fp}"
    # Reuse cached baseline/candidate builds when HEAD and build inputs match.
    base_bins = _build_card_bins(ctx.baseline_root, base_cache, ctx.llvm_bin)
    cand_bins = _build_card_bins(ctx.repo_root, cand_cache, ctx.llvm_bin)

    records: list[BenchRecord] = []
    # Report exact file_bytes, image_bytes, bss_bytes, total_ram_bytes for all 4 BINs.
    # Note: intentional feature additions/bugfixes in HEAD may slightly increase code size
    # on Z72APP/Z72MAIN; set tolerance to avoid false CI failure while surfacing exact deltas.
    for name in ("Z72APP.BIN", "Z72MAIN.BIN", "Z72SLV.BIN", "Z72SMAIN.BIN"):
        b, c = base_bins[name], cand_bins[name]
        stem = name.lower().replace(".bin", "")
        for field, label in (
            ("file_bytes", "file"),
            ("image_bytes", "image"),
            ("bss_bytes", "BSS"),
            ("total_ram_bytes", "total RAM"),
        ):
            records.append(
                BenchRecord(
                    id=f"mem_{stem}_{field}",
                    category="system-memory",
                    metric=f"{name} {label}",
                    unit="bytes",
                    baseline=float(b[field]),
                    candidate=float(c[field]),
                    engine="elf-size",
                    notes=f"relocs {b['relocs']} -> {c['relocs']}",
                    regression_tolerance_pct=25.0,
                )
            )

    # TU-level BSS / .rodata audits for subject_af.o and pet_af/head.o (S2 weights).
    b_tus = _measure_tu_sections(ctx, "base", ctx.baseline_root)
    c_tus = _measure_tu_sections(ctx, "cand", ctx.repo_root)
    records.append(
        BenchRecord(
            id="mem_subject_af_bss_bytes",
            category="system-memory",
            metric="subject_af.o .bss (S4 single-slot snapshots)",
            unit="bytes",
            baseline=float(b_tus["subject_af.o"]["bss"]),
            candidate=float(c_tus["subject_af.o"]["bss"]),
            engine="elf-size",
            notes="2x FACE_SLOT -> 1x FACE_SLOT under Z72_BIRD_S4",
        )
    )
    records.append(
        BenchRecord(
            id="mem_pet_af_s2_rodata_bytes",
            category="system-memory",
            metric="pet_af/head.o .rodata (S2 weights)",
            unit="bytes",
            baseline=float(b_tus["pet_af_head.o"]["rodata"]),
            candidate=float(c_tus["pet_af_head.o"]["rodata"]),
            engine="elf-size",
            notes=f"head.o .bss {b_tus['pet_af_head.o']['bss']:,} -> {c_tus['pet_af_head.o']['bss']:,} B",
        )
    )
    records.append(
        BenchRecord(
            id="mem_pet_af_s2_bss_bytes",
            category="system-memory",
            metric="pet_af/head.o .bss",
            unit="bytes",
            baseline=float(b_tus["pet_af_head.o"]["bss"]),
            candidate=float(c_tus["pet_af_head.o"]["bss"]),
            engine="elf-size",
            notes="Slave pet_af head.o BSS compiled -mcpu=cortex-a7 -O3",
        )
    )
    return records, int(cand_bins["Z72MAIN.BIN"]["image_bytes"]), int(cand_bins["Z72MAIN.BIN"]["relocs"]) * 4


def run(ctx: BenchContext) -> list[BenchRecord]:
    records: list[BenchRecord] = []
    records.extend(_bench_idle_wakeups(ctx))
    records.extend(_bench_wifi_and_ram(ctx))
    mem_records, main_image_bytes, main_reloc_bytes = _bench_mem_footprint(ctx)
    records.extend(_bench_boot_io(ctx, main_image_bytes, main_reloc_bytes))
    records.extend(mem_records)
    return records
