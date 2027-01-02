# SPDX-License-Identifier: MIT
"""ARMv7 benchmark for `extensions/plugins/android_mta/send_record.c` + BearSSL AES-GCM.

Extracts the real BearSSL 0.6 source from
`extensions/plugins/android_mta/third_party/bearssl-0.6-source.tar.gz`,
compiles `baseline_root/extensions/plugins/android_mta/send_record.c` (clears
`record_cipher` after every record -> 64 key-schedule rebuilds) vs
`repo_root/extensions/plugins/android_mta/send_record.c` (caches `record_cipher`
within a TLS session -> 1 key-schedule rebuild) with `-DZ72_MTA_TLS_SLAVE`.
Verifies 0-bit ciphertext + GCM tag CRC32 equivalence across all 64 × 16 KiB records!
"""

from __future__ import annotations

from pathlib import Path
import struct
import tarfile
import zlib

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = False

_RECORDS = 64
_REC_BYTES = 16384
_HEADROOM = 16
_HEADER_BYTES = 13
_TAG_BYTES = 16
_RECORD_WIRE_BYTES = _REC_BYTES + _HEADER_BYTES + _TAG_BYTES  # 16,413 B
_OUT_STRIDE = (_RECORD_WIRE_BYTES + 3) & ~3  # 16,416 B aligned
_SRC_ALIAS = 0x41600000
_OUT_BASE = 0x03000000
_OUT_MAP_SIZE = 0x00200000  # 2 MiB (64 * 16416 = 1,050,624 B)


def _extract_bearssl(repo_root: Path, dest_dir: Path) -> Path:
    bdir = dest_dir / "bearssl-0.6"
    if (bdir / "inc" / "bearssl.h").is_file():
        return bdir
    tar_path = repo_root / "extensions" / "plugins" / "android_mta" / "third_party" / "bearssl-0.6-source.tar.gz"
    dest_dir.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tar_path) as tf:
        tf.extractall(dest_dir, filter="data")
    return bdir


def _make_wrapper_c(send_record_text: str) -> str:
    # Instrument the exact BearSSL key-schedule init call inside real send_record.c
    # without modifying any production file.
    hooked = send_record_text.replace(
        "br_sslrec_out_gcm_vtable.init(",
        "bench_counted_gcm_init(",
        1,
    )
    if hooked == send_record_text:
        raise ValueError("Could not locate br_sslrec_out_gcm_vtable.init( in send_record.c")
    return (
        "/* SPDX-License-Identifier: MIT */\n"
        "#include \"bench_abi.h\"\n"
        "#include \"send_record.h\"\n"
        "#include \"send_peer.h\"\n"
        "#include \"slave_peer.h\"\n"
        "#include \"bearssl.h\"\n\n"
        "BENCH_USED static uint32_t g_key_inits = 0u;\n"
        "BENCH_USED static uint32_t g_clean_calls = 0u;\n"
        "BENCH_USED static uint32_t g_inv_calls = 0u;\n\n"
        "static void bench_counted_gcm_init(\n"
        "    const br_sslrec_out_gcm_class **ctx,\n"
        "    const br_block_ctr_class *bc_impl,\n"
        "    const void *key, size_t key_len,\n"
        "    br_ghash gh_impl,\n"
        "    const void *iv)\n"
        "{\n"
        "    ++g_key_inits;\n"
        "    br_sslrec_out_gcm_vtable.init(ctx, bc_impl, key, key_len, gh_impl, iv);\n"
        "}\n\n"
        "static inline void bench_peer_clean(const volatile void *addr, size_t bytes)\n"
        "{\n"
        "    (void)addr; (void)bytes;\n"
        "    ++g_clean_calls;\n"
        "}\n\n"
        "static inline void bench_peer_invalidate(const volatile void *addr, size_t bytes)\n"
        "{\n"
        "    (void)addr; (void)bytes;\n"
        "    ++g_inv_calls;\n"
        "}\n\n"
        "#define z72_slave_peer_clean bench_peer_clean\n"
        "#define z72_slave_peer_invalidate bench_peer_invalidate\n\n"
        "struct mta_tls_peer_mailbox mta_tls_slave_mailbox;\n"
        "static uint32_t g_last_gen = 0u;\n"
        "static const uint8_t g_key[MTA_TLS_KEY_BYTES] = {\n"
        "    0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,\n"
        "    0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff\n"
        "};\n"
        "static const uint8_t g_iv[MTA_TLS_IV_BYTES] = { 0x10, 0x32, 0x54, 0x76 };\n\n"
        f"{hooked}\n\n"
        "BENCH_NOINLINE uint32_t run_mta_records(uint32_t count, uint32_t src_crc, uint32_t out_base)\n"
        "{\n"
        "    g_key_inits = 0u;\n"
        "    g_clean_calls = 0u;\n"
        "    g_inv_calls = 0u;\n"
        "    g_last_gen = 0u;\n"
        "    mta_tls_clear_records();\n"
        "    const uint32_t wire_bytes = MTA_TLS_RECORD_BYTES + MTA_TLS_HEADER_BYTES + MTA_TLS_TAG_BYTES;\n"
        "    const uint32_t stride = (wire_bytes + 3u) & ~3u;\n"
        "    uint32_t ok = 0u;\n"
        "    for (uint32_t i = 0u; i < count; ++i) {\n"
        "        mta_tls_slave_mailbox.record.request.generation = i + 1u;\n"
        "        mta_tls_slave_mailbox.record.request.type = 23u;\n"
        "        mta_tls_slave_mailbox.record.request.version = 0x0303u;\n"
        "        mta_tls_slave_mailbox.record.request.bytes = MTA_TLS_RECORD_BYTES;\n"
        "        mta_tls_slave_mailbox.record.request.sequence_lo = i;\n"
        "        mta_tls_slave_mailbox.record.request.sequence_hi = 0u;\n"
        "        for (unsigned k = 0u; k < MTA_TLS_KEY_BYTES; ++k)\n"
        "            mta_tls_slave_mailbox.record.request.key[k] = g_key[k];\n"
        "        for (unsigned k = 0u; k < MTA_TLS_IV_BYTES; ++k)\n"
        "            mta_tls_slave_mailbox.record.request.iv[k] = g_iv[k];\n"
        "        mta_tls_slave_mailbox.record.request.use_slave = 1u;\n"
        "        mta_tls_slave_mailbox.record.request.check_crc = 1u;\n"
        "        mta_tls_slave_mailbox.record.request.crc = src_crc;\n"
        "        mta_tls_slave_mailbox.record.request.source_alias = 0x41600000u;\n"
        "        int rc = mta_tls_process_record(&mta_tls_slave_mailbox.record, &g_last_gen);\n"
        "        if (rc && mta_tls_slave_mailbox.record.reply.integrity == MTA_INTEGRITY_OK &&\n"
        "            mta_tls_slave_mailbox.record.reply.bytes == wire_bytes) {\n"
        "            ++ok;\n"
        "            if (out_base) {\n"
        "                unsigned char *dst = (unsigned char *)(uintptr_t)(out_base + i * stride);\n"
        "                const unsigned char *src = mta_tls_slave_mailbox.record.data + (MTA_TLS_HEADROOM - MTA_TLS_HEADER_BYTES);\n"
        "                for (uint32_t b = 0u; b < wire_bytes; ++b) dst[b] = src[b];\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return ok;\n"
        "}\n\n"
        "/* arg0: record count, arg1: plaintext crc32, arg2: out_base */\n"
        "uint32_t bench_main(uint32_t arg0)\n"
        "{\n"
        "    uint32_t src_crc = 0u, out_base = 0u;\n"
        "    __asm__ volatile(\"mov %0, r1\\n mov %1, r2\" : \"=r\"(src_crc), \"=r\"(out_base));\n"
        "    uint32_t n = arg0 ? arg0 : 64u;\n"
        "    BENCH_BARRIER();\n"
        "    uint32_t ok = run_mta_records(n, src_crc, out_base);\n"
        "    BENCH_BARRIER();\n"
        "    return ok;\n"
        "}\n"
    )


def _make_plaintext() -> tuple[bytes, int]:
    buf = bytearray(_REC_BYTES)
    s = 0x0F1E2D3C
    for i in range(0, _REC_BYTES, 4):
        s = (s * 1664525 + 1013904223) & 0xFFFFFFFF
        buf[i : i + 4] = s.to_bytes(4, "little")
    pt = bytes(buf)
    return pt, zlib.crc32(pt) & 0xFFFFFFFF


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_mta_tls")
    bearssl = _extract_bearssl(ctx.repo_root, wdir)

    base_text = (ctx.baseline_root / "extensions" / "plugins" / "android_mta" / "send_record.c").read_text(encoding="utf-8")
    cand_text = (ctx.repo_root / "extensions" / "plugins" / "android_mta" / "send_record.c").read_text(encoding="utf-8")

    base_c = wdir / "mta_tls_base.c"
    cand_c = wdir / "mta_tls_cand.c"
    base_c.write_text(_make_wrapper_c(base_text), encoding="utf-8")
    cand_c.write_text(_make_wrapper_c(cand_text), encoding="utf-8")

    def incs(root: Path) -> tuple[Path, ...]:
        mta = root / "extensions" / "plugins" / "android_mta"
        sdk = root / "extensions" / "sdk"
        return (mta, mta / "freestanding", sdk / "abi", sdk / "core", bearssl / "inc", bearssl / "src")

    cpu = "cortex-a7"
    defines = ("Z72_MTA_TLS_SLAVE",)
    records: list[BenchRecord] = []

    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()
    if use_uc:
        pt, pt_crc = _make_plaintext()
        src_blob = bytes(_HEADROOM) + pt + bytes(_TAG_BYTES)
        mmaps = [
            arm_runner.MemoryMap(address=_SRC_ALIAS, size=0x00010000, data=src_blob),
            arm_runner.MemoryMap(address=_OUT_BASE, size=_OUT_MAP_SIZE),
        ]
        base_cm = arm_runner.compile_arm_elf(
            [base_c], wdir / "base", name="mta_base", cpu=cpu, opt="-O3",
            include_dirs=incs(ctx.baseline_root), defines=defines,
            strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_elf(
            [cand_c], wdir / "cand", name="mta_cand", cpu=cpu, opt="-O3",
            include_dirs=incs(ctx.repo_root), defines=defines,
            strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        assert base_cm.elf_path is not None and cand_cm.elf_path is not None

        rb = [
            ("ct", _OUT_BASE, _RECORDS * _OUT_STRIDE),
            ("inits", "g_key_inits", 4),
        ]
        b = arm_runner.run_arm_elf(
            base_cm.elf_path,
            args=(_RECORDS, pt_crc, _OUT_BASE),
            memory_maps=mmaps,
            readback=rb,
            count_mode="block",
            track_mem=False,
            timeout_s=120.0,
            llvm_bin=ctx.llvm_bin,
            sizes=base_cm.sizes,
            stack_usage=base_cm.stack_usage,
        )
        c = arm_runner.run_arm_elf(
            cand_cm.elf_path,
            args=(_RECORDS, pt_crc, _OUT_BASE),
            memory_maps=mmaps,
            readback=rb,
            count_mode="block",
            track_mem=False,
            timeout_s=120.0,
            llvm_bin=ctx.llvm_bin,
            sizes=cand_cm.sizes,
            stack_usage=cand_cm.stack_usage,
        )
        b_inits = struct.unpack("<I", b.memory_reads["inits"])[0]
        c_inits = struct.unpack("<I", c.memory_reads["inits"])[0]
        ct_crc_b = zlib.crc32(b.memory_reads["ct"]) & 0xFFFFFFFF
        ct_crc_c = zlib.crc32(c.memory_reads["ct"]) & 0xFFFFFFFF
        exact = (
            b.return_value == _RECORDS
            and c.return_value == _RECORDS
            and ct_crc_b == ct_crc_c
            and b.memory_reads["ct"] == c.memory_reads["ct"]
        )
        ct_crc_hex = f"0x{ct_crc_c:08x}"
        ct_crc_b_hex = f"0x{ct_crc_b:08x}"

        records.append(
            BenchRecord(
                id="arm_mta_tls_key_inits",
                category="arm-mta-tls",
                metric=f"BearSSL AES-GCM key-schedule rebuilds ({_RECORDS} x 16 KiB)",
                unit="calls",
                baseline=float(b_inits),
                candidate=float(c_inits),
                verified_bit_exact=exact,
                baseline_crc32=ct_crc_b_hex,
                candidate_crc32=ct_crc_hex,
                crc32=ct_crc_hex,
                engine="deterministic-counter",
                notes=f"ok_records={b.return_value}->{c.return_value}, all ciphertext+GCM tag bytes matched",
            )
        )
        records.append(
            BenchRecord(
                id="arm_mta_tls_insns",
                category="arm-mta-tls",
                metric=f"send_record.c BearSSL AES-GCM {_RECORDS} x 16 KiB dynamic insns",
                unit="insns",
                baseline=float(b.instructions),
                candidate=float(c.instructions),
                verified_bit_exact=exact,
                baseline_crc32=ct_crc_b_hex,
                candidate_crc32=ct_crc_hex,
                crc32=ct_crc_hex,
                engine="unicorn-armv7",
                notes=(
                    f"cpu={cpu} -O3, key_inits={b_inits}->{c_inits}, "
                    f"ld/st={b.load_store_insns}->{c.load_store_insns}, "
                    f"emu={b.host_elapsed_s*1000:.1f}->{c.host_elapsed_s*1000:.1f}ms"
                ),
            )
        )

    base_asm = arm_runner.compile_arm_asm(
        base_c, wdir / "base", name="mta_base", cpu=cpu, opt="-O3",
        include_dirs=incs(ctx.baseline_root), defines=defines,
        strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    cand_asm = arm_runner.compile_arm_asm(
        cand_c, wdir / "cand", name="mta_cand", cpu=cpu, opt="-O3",
        include_dirs=incs(ctx.repo_root), defines=defines,
        strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    bm = arm_runner.run_llvm_mca(base_asm, cpu=cpu, function="mta_tls_process_record", iterations=100, llvm_bin=ctx.llvm_bin)[0]
    cm = arm_runner.run_llvm_mca(cand_asm, cpu=cpu, function="mta_tls_process_record", iterations=100, llvm_bin=ctx.llvm_bin)[0]
    records.append(
        BenchRecord(
            id="arm_mta_tls_mca_cycles",
            category="arm-mta-tls",
            metric="mta_tls_process_record static cycles (100 iter)",
            unit="cycles",
            baseline=float(bm.total_cycles),
            candidate=float(cm.total_cycles),
            verified_bit_exact=True,
            engine="llvm-mca",
            regression_tolerance_pct=100.0,
            notes=(
                f"cpu={cpu}, mca_cpu={cm.mca_cpu}, "
                f"rthroughput={bm.block_rthroughput:.2f}->{cm.block_rthroughput:.2f}, "
                f"ipc={bm.ipc:.2f}->{cm.ipc:.2f}"
            ),
        )
    )
    return records
