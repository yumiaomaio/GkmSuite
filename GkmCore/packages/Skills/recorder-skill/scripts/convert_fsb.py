#!/usr/bin/env python3
"""
Convert FMOD SoundBank (.fsb) audio files dumped by gkmhook into uncompressed 32-bit Float WAV.
Prefers bundled vgmstream-cli.exe (_GkmSuite/vgmstream/vgmstream-cli.exe), falling back to pyvgmstream.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path


def find_vgmstream_cli(fsb_path: Path, explicit: Path | None = None) -> Path | None:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"vgmstream-cli.exe not found: {resolved}")
        return resolved

    search_roots = [fsb_path.resolve().parent, Path(__file__).resolve().parent]
    seen: set[Path] = set()
    for root in search_roots:
        for base in (root, *root.parents[:5]):
            if base in seen:
                continue
            seen.add(base)
            for candidate in (
                base / "vgmstream" / "vgmstream-cli.exe",
                base / "_GkmSuite" / "vgmstream" / "vgmstream-cli.exe",
            ):
                if candidate.is_file():
                    return candidate

    which_cli = shutil.which("vgmstream-cli")
    return Path(which_cli) if which_cli else None


def convert_with_cli(cli_path: Path, fsb_path: Path, wav_path: Path) -> bool:
    print(f"[convert_fsb] Decoding via {cli_path.name}: {fsb_path.name} -> {wav_path.name}")
    proc = subprocess.run(
        [str(cli_path), "-W", "4", "-i", "-o", str(wav_path), str(fsb_path)],
        text=True,
        capture_output=True,
        errors="replace",
    )
    if proc.stdout:
        print(proc.stdout.strip())
    if proc.returncode != 0 or not wav_path.is_file() or wav_path.stat().st_size <= 44:
        detail = proc.stderr.strip() or proc.stdout.strip() or "output WAV was not written"
        print(f"[convert_fsb] Conversion failed ({proc.returncode}): {detail}")
        return False
    size_mb = wav_path.stat().st_size / (1024 * 1024)
    print(f"[convert_fsb] SUCCESS! Generated WAV: {wav_path} ({size_mb:.2f} MB)")
    return True


def convert_file(fsb_path: Path, wav_path: Path | None = None, vgmstream_cli: Path | None = None) -> bool:
    if not fsb_path.exists():
        print(f"[convert_fsb] File not found: {fsb_path}")
        return False

    if wav_path is None:
        wav_path = fsb_path.with_suffix(".wav")
    wav_path.parent.mkdir(parents=True, exist_ok=True)

    try:
        cli_path = find_vgmstream_cli(fsb_path, vgmstream_cli)
    except FileNotFoundError as exc:
        print(f"[convert_fsb] ERROR: {exc}")
        return False

    if cli_path is not None:
        return convert_with_cli(cli_path, fsb_path, wav_path)

    try:
        import pyvgmstream
    except ImportError:
        print("[convert_fsb] ERROR: neither vgmstream-cli.exe nor pyvgmstream was found.")
        print("Pass --vgmstream-cli <path/to/vgmstream-cli.exe> or run: python -m pip install pyvgmstream")
        return False

    print(f"[convert_fsb] Decoding via pyvgmstream: {fsb_path.name} -> {wav_path.name}")
    try:
        with open(fsb_path, "rb") as f:
            data = f.read()

        info = pyvgmstream.probe_buffer(data, filename_hint=fsb_path.name)
        print(f"    Format:     {info.codec_name} ({info.meta_name})")
        print(f"    SampleRate: {info.sample_rate} Hz")
        print(f"    Channels:   {info.channels}")
        print(f"    Samples:    {info.stream_samples}")
        print(f"    Duration:   {info.duration_seconds:.2f} s")

        res = pyvgmstream.decode_buffer_to_wav_file(data, str(wav_path), filename_hint=fsb_path.name)
        print(f"[convert_fsb] SUCCESS! Generated WAV: {wav_path}")
        print(f"    Bytes: {res.byte_count} ({res.byte_count / (1024 * 1024):.2f} MB)")
        return True
    except Exception as e:
        print(f"[convert_fsb] Conversion failed: {e}")
        return False


def _collect_fsb_files(root: Path) -> list[Path]:
    """Collect .fsb files in `root` and its `live_audio` subdirectory if present."""
    files = list(root.glob("*.fsb"))
    live_audio_dir = root / "live_audio"
    if live_audio_dir.is_dir():
        files.extend(live_audio_dir.glob("*.fsb"))
    return sorted(set(files))


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert .fsb audio to .wav")
    parser.add_argument("input", nargs="?", help="Path to .fsb file (or directory containing .fsb files)")
    parser.add_argument("-o", "--output", help="Output .wav path")
    parser.add_argument("--vgmstream-cli", type=Path, default=None, help="Path to vgmstream-cli.exe")
    args = parser.parse_args()

    if not args.input:
        default_dir = Path(os.path.expanduser(r"~\Saved Games\gakumas\_GkmSuite"))
        print(f"[convert_fsb] Searching for .fsb files in: {default_dir} (and live_audio/)")
        fsb_files = _collect_fsb_files(default_dir)
        if not fsb_files:
            print("[convert_fsb] No .fsb files found in _GkmSuite or _GkmSuite/live_audio.")
            return 0
        results = [convert_file(f, vgmstream_cli=args.vgmstream_cli) for f in fsb_files]
        return 0 if all(results) else 1

    in_path = Path(args.input)
    if in_path.is_dir():
        if args.output:
            parser.error("-o/--output cannot be used when input is a directory")
        fsb_files = _collect_fsb_files(in_path)
        if not fsb_files:
            print(f"[convert_fsb] No .fsb files found in: {in_path}")
            return 0
        results = [convert_file(f, vgmstream_cli=args.vgmstream_cli) for f in fsb_files]
        return 0 if all(results) else 1

    out_path = Path(args.output) if args.output else None
    return 0 if convert_file(in_path, out_path, vgmstream_cli=args.vgmstream_cli) else 1


if __name__ == "__main__":
    raise SystemExit(main())
