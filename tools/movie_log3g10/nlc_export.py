#!/usr/bin/env python3
"""Helper GUI/CLI tool to inspect NLC8/NLA1 clips and export 30p NLC clips via ztools + FFmpeg."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

NLC8_MAGIC = b"NLC8"
NLA1_MAGIC = b"NLA1"
HEADER_SIZE = 64
DEFAULT_ZTOOLS_DIR = Path(r"C:\Users\adam1\Downloads\ztools-windows-x64")


@dataclass
class NlcInfo:
    path: Path
    width: int
    height: int
    fps_num: int
    fps_den: int
    video_frames: int
    audio_packets: int
    total_bytes: int
    seq_gaps: int


def inspect_nlc(path: Path) -> NlcInfo:
    """Scan NLC8/NLA1 packet headers without loading payloads into memory."""
    width = height = fps_num = fps_den = 0
    video_frames = audio_packets = seq_gaps = 0
    prev_seq: int | None = None
    offset = 0

    with path.open("rb") as handle:
        while True:
            handle.seek(offset)
            hdr = handle.read(HEADER_SIZE)
            if not hdr:
                break
            if len(hdr) < HEADER_SIZE:
                raise ValueError(f"Truncated header at offset {offset}")
            vals = struct.unpack("<16I", hdr)
            magic = hdr[:4]
            span = vals[1]
            if span < HEADER_SIZE:
                raise ValueError(f"Invalid packet span {span} at offset {offset}")
            if magic == NLC8_MAGIC:
                if video_frames == 0:
                    width, height, fps_num, fps_den = vals[4], vals[5], vals[6], vals[7]
                if prev_seq is not None and vals[2] != prev_seq + 1:
                    seq_gaps += 1
                prev_seq = vals[2]
                video_frames += 1
            elif magic == NLA1_MAGIC:
                audio_packets += 1
            else:
                raise ValueError(f"Unknown packet magic {magic!r} at offset {offset}")
            offset += span

    if video_frames == 0:
        raise ValueError("No NLC8 video frames found")
    return NlcInfo(
        path=path,
        width=width,
        height=height,
        fps_num=fps_num,
        fps_den=fps_den,
        video_frames=video_frames,
        audio_packets=audio_packets,
        total_bytes=offset,
        seq_gaps=seq_gaps,
    )


def create_25p_compat_nlc(src: Path, dst: Path) -> NlcInfo:
    """Copy src to dst, patching NLC8 fps_num/fps_den to 25/1 for ztools import."""
    info = inspect_nlc(src)
    dst.parent.mkdir(parents=True, exist_ok=True)
    buf_size = 4 * 1024 * 1024
    offset = 0

    with src.open("rb") as fin, dst.open("wb") as fout:
        while True:
            fin.seek(offset)
            hdr = fin.read(HEADER_SIZE)
            if not hdr:
                break
            if len(hdr) < HEADER_SIZE:
                raise ValueError(f"Truncated header at offset {offset}")
            vals = list(struct.unpack("<16I", hdr))
            magic = hdr[:4]
            span = vals[1]
            if magic == NLC8_MAGIC:
                vals[6] = 25
                vals[7] = 1
                fout.write(struct.pack("<16I", *vals))
            else:
                fout.write(hdr)

            remaining = span - HEADER_SIZE
            while remaining > 0:
                chunk = fin.read(min(buf_size, remaining))
                if not chunk:
                    raise ValueError(f"Unexpected EOF at offset {offset}")
                fout.write(chunk)
                remaining -= len(chunk)
            offset += span
    return info


def restore_mkv_fps(
    ffmpeg_path: Path,
    src_mkv: Path,
    dst_mkv: Path,
    fps_num: int,
    fps_den: int = 1,
) -> None:
    """Losslessly scale video PTS from 25fps back to fps_num/fps_den while keeping audio intact."""
    if fps_num <= 0 or fps_den <= 0:
        raise ValueError(f"Invalid target FPS: {fps_num}/{fps_den}")
    dst_mkv.parent.mkdir(parents=True, exist_ok=True)
    scale = (25.0 * fps_den) / fps_num
    cmd = [
        str(ffmpeg_path),
        "-hide_banner",
        "-loglevel",
        "error",
        "-itsscale",
        f"{scale:.12f}",
        "-i",
        str(src_mkv),
        "-i",
        str(src_mkv),
        "-map",
        "0:v:0",
        "-map",
        "1:a?",
        "-c",
        "copy",
        "-y",
        str(dst_mkv),
    ]
    subprocess.run(cmd, check=True)


def find_default_tool(name: str) -> str:
    candidate = DEFAULT_ZTOOLS_DIR / name
    if candidate.is_file():
        return str(candidate)
    found = shutil.which(name)
    return found or ""


class NlcExportApp:
    def __init__(self, root: tk.Tk) -> None:
        self.root = root
        self.root.title("NLC 30p/25p 无损导出助手 (ztools + FFmpeg)")
        self.root.geometry("760x430")
        self.root.resizable(True, False)

        self.src_var = tk.StringVar()
        self.dst_var = tk.StringVar()
        self.ztools_var = tk.StringVar(value=find_default_tool("ztools.exe"))
        self.ffmpeg_var = tk.StringVar(value=find_default_tool("ffmpeg.exe"))
        self.info_var = tk.StringVar(value="请选择任意位置的 .NLC 文件...")
        self.compat_nlc_path: Path | None = None
        self.current_info: NlcInfo | None = None

        self._build_ui()

    def _build_ui(self) -> None:
        pad = {"padx": 10, "pady": 6}
        frame = ttk.Frame(self.root, padding=12)
        frame.pack(fill=tk.BOTH, expand=True)
        frame.columnconfigure(1, weight=1)

        rows = [
            ("源 .NLC 文件：", self.src_var, self._browse_src),
            ("保存 MKV 到：", self.dst_var, self._browse_dst),
            ("ztools.exe：", self.ztools_var, self._browse_ztools),
            ("ffmpeg.exe：", self.ffmpeg_var, self._browse_ffmpeg),
        ]
        for idx, (label, var, cmd) in enumerate(rows):
            ttk.Label(frame, text=label).grid(row=idx, column=0, sticky=tk.W, **pad)
            ttk.Entry(frame, textvariable=var).grid(row=idx, column=1, sticky=tk.EW, **pad)
            ttk.Button(frame, text="浏览...", command=cmd).grid(row=idx, column=2, **pad)

        info_box = ttk.LabelFrame(frame, text="文件信息", padding=10)
        info_box.grid(row=4, column=0, columnspan=3, sticky=tk.EW, padx=10, pady=10)
        ttk.Label(info_box, textvariable=self.info_var, justify=tk.LEFT).pack(anchor=tk.W)

        btns = ttk.Frame(frame)
        btns.grid(row=5, column=0, columnspan=3, sticky=tk.EW, padx=10, pady=10)
        ttk.Button(btns, text="1. 生成 25p 兼容包并打开 ztools", command=self._step1_prepare).pack(
            side=tk.LEFT, padx=(0, 10)
        )
        ttk.Button(btns, text="2. 选择 ztools 导出的 MKV 并恢复真实帧率", command=self._step2_restore).pack(
            side=tk.LEFT
        )

        tip = (
            "说明：\n"
            "• 若源 .NLC 为 25fps，可直接用 ztools 打开源文件导出，无需转换。\n"
            "• 若源 .NLC 为 30fps，点第 1 步会在目标目录旁生成临时 *_25p_compat.nlc 供 ztools 导出；\n"
            "  导出后再点第 2 步，FFmpeg 会无损将视频时间轴恢复为 30fps 并保持 48kHz 音轨同步。"
        )
        ttk.Label(frame, text=tip, foreground="#444444", justify=tk.LEFT).grid(
            row=6, column=0, columnspan=3, sticky=tk.W, padx=10, pady=4
        )

    def _browse_src(self) -> None:
        path = filedialog.askopenfilename(
            title="选择 .NLC 源文件",
            filetypes=[("NLC files", "*.nlc *.NLC"), ("All files", "*.*")],
        )
        if not path:
            return
        src = Path(path)
        self.src_var.set(str(src))
        if not self.dst_var.get():
            self.dst_var.set(str(src.with_suffix(".mkv")))
        self._refresh_info(src)

    def _browse_dst(self) -> None:
        initial = Path(self.dst_var.get()) if self.dst_var.get() else Path.home() / "output.mkv"
        path = filedialog.asksaveasfilename(
            title="选择保存 MKV 的位置",
            initialdir=str(initial.parent),
            initialfile=initial.name,
            defaultextension=".mkv",
            filetypes=[("Matroska Video", "*.mkv"), ("All files", "*.*")],
        )
        if path:
            self.dst_var.set(path)

    def _browse_ztools(self) -> None:
        path = filedialog.askopenfilename(
            title="选择 ztools.exe",
            filetypes=[("Executable", "*.exe"), ("All files", "*.*")],
        )
        if path:
            self.ztools_var.set(path)

    def _browse_ffmpeg(self) -> None:
        path = filedialog.askopenfilename(
            title="选择 ffmpeg.exe",
            filetypes=[("Executable", "*.exe"), ("All files", "*.*")],
        )
        if path:
            self.ffmpeg_var.set(path)

    def _refresh_info(self, src: Path) -> None:
        try:
            info = inspect_nlc(src)
        except Exception as exc:
            self.current_info = None
            self.info_var.set(f"读取失败：{exc}")
            return
        self.current_info = info
        fps_str = f"{info.fps_num}/{info.fps_den}" if info.fps_den != 1 else f"{info.fps_num} fps"
        size_mb = info.total_bytes / (1024 * 1024)
        self.info_var.set(
            f"分辨率：{info.width}×{info.height}  |  帧率：{fps_str}  |  "
            f"视频帧：{info.video_frames}  |  音频包：{info.audio_packets}  |  "
            f"序列跳变：{info.seq_gaps}  |  大小：{size_mb:.1f} MiB"
        )

    def _step1_prepare(self) -> None:
        src_text = self.src_var.get().strip()
        dst_text = self.dst_var.get().strip()
        if not src_text:
            messagebox.showwarning("提示", "请先选择源 .NLC 文件。")
            return
        src = Path(src_text)
        if not src.is_file():
            messagebox.showerror("错误", f"找不到源文件：\n{src}")
            return
        self._refresh_info(src)
        if not self.current_info:
            return
        if self.current_info.fps_num == 25 and self.current_info.fps_den == 1:
            messagebox.showinfo("提示", "该文件本身就是 25fps，可直接用 ztools 打开源文件导出。")
            return

        out_dir = Path(dst_text).parent if dst_text else Path(tempfile.gettempdir())
        compat = out_dir / f"{src.stem}_25p_compat.nlc"
        try:
            self.root.config(cursor="wait")
            self.root.update()
            create_25p_compat_nlc(src, compat)
            self.compat_nlc_path = compat
        except Exception as exc:
            messagebox.showerror("生成失败", str(exc))
            return
        finally:
            self.root.config(cursor="")

        ztools = Path(self.ztools_var.get().strip())
        if ztools.is_file():
            subprocess.Popen([str(ztools)], cwd=str(ztools.parent))
        messagebox.showinfo(
            "第 1 步完成",
            f"已生成 25p 兼容文件：\n{compat}\n\n"
            "请在 ztools 中拖入该兼容文件并导出临时 MKV，\n"
            "然后回到本工具点击第 2 步恢复真实帧率并保存到目标路径。",
        )

    def _step2_restore(self) -> None:
        if not self.current_info and self.src_var.get().strip():
            self._refresh_info(Path(self.src_var.get().strip()))
        if not self.current_info:
            messagebox.showwarning("提示", "请先选择源 .NLC 文件以获取真实帧率。")
            return
        dst_text = self.dst_var.get().strip()
        if not dst_text:
            messagebox.showwarning("提示", "请先选择要保存的 MKV 目标路径。")
            return
        ffmpeg = Path(self.ffmpeg_var.get().strip())
        if not ffmpeg.is_file():
            messagebox.showerror("错误", "未找到 ffmpeg.exe，请先指定路径。")
            return

        ztools_mkv = filedialog.askopenfilename(
            title="选择 ztools 导出的临时 MKV",
            initialdir=str(Path(dst_text).parent),
            filetypes=[("Matroska Video", "*.mkv"), ("All files", "*.*")],
        )
        if not ztools_mkv:
            return

        try:
            self.root.config(cursor="wait")
            self.root.update()
            restore_mkv_fps(
                ffmpeg,
                Path(ztools_mkv),
                Path(dst_text),
                self.current_info.fps_num,
                self.current_info.fps_den,
            )
        except Exception as exc:
            messagebox.showerror("导出失败", str(exc))
            return
        finally:
            self.root.config(cursor="")

        if self.compat_nlc_path and self.compat_nlc_path.is_file():
            if messagebox.askyesno("清理临时文件", f"导出完成！是否删除临时兼容文件？\n{self.compat_nlc_path}"):
                self.compat_nlc_path.unlink(missing_ok=True)
        messagebox.showinfo("完成", f"已无损导出真实帧率 MKV：\n{dst_text}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inspect", type=Path, help="Inspect an NLC file and exit")
    parser.add_argument("--prepare-25p", nargs=2, metavar=("SRC_NLC", "DST_NLC"),
                        help="Write a 25fps-header copy for ztools without modifying SRC_NLC")
    parser.add_argument("--restore-fps", nargs=4, metavar=("SRC_MKV", "DST_MKV", "FPS_NUM", "FPS_DEN"),
                        help="Losslessly restore video timestamps from 25fps MKV to FPS_NUM/FPS_DEN")
    parser.add_argument("--ffmpeg", type=Path, default=Path(find_default_tool("ffmpeg.exe") or "ffmpeg"))
    args = parser.parse_args()

    if args.inspect:
        info = inspect_nlc(args.inspect)
        print(
            f"{info.path}: {info.width}x{info.height} {info.fps_num}/{info.fps_den} "
            f"frames={info.video_frames} audio={info.audio_packets} gaps={info.seq_gaps} bytes={info.total_bytes}"
        )
        return 0
    if args.prepare_25p:
        info = create_25p_compat_nlc(Path(args.prepare_25p[0]), Path(args.prepare_25p[1]))
        print(f"Prepared 25p compat copy for {info.fps_num}/{info.fps_den}: {args.prepare_25p[1]}")
        return 0
    if args.restore_fps:
        src_mkv, dst_mkv, fps_num, fps_den = args.restore_fps
        restore_mkv_fps(args.ffmpeg, Path(src_mkv), Path(dst_mkv), int(fps_num), int(fps_den))
        print(f"Restored {fps_num}/{fps_den} MKV: {dst_mkv}")
        return 0

    root = tk.Tk()
    NlcExportApp(root)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
