#!/usr/bin/env python3
"""
Convert FMOD SoundBank (.fsb) audio files dumped by gkmhook into uncompressed PCM/Float WAV.
Uses pyvgmstream (vgmstream engine).
"""

import os
import sys
import argparse
from pathlib import Path

try:
    import pyvgmstream
except ImportError:
    print("[convert_fsb] ERROR: pyvgmstream is not installed.")
    print("Please run: python -m pip install pyvgmstream")
    sys.exit(1)


def convert_file(fsb_path: Path, wav_path: Path = None) -> bool:
    if not fsb_path.exists():
        print(f"[convert_fsb] File not found: {fsb_path}")
        return False

    if wav_path is None:
        wav_path = fsb_path.with_suffix(".wav")

    print(f"[convert_fsb] Decoding: {fsb_path.name} -> {wav_path.name}")
    try:
        # Probe stream info first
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


def main():
    parser = argparse.ArgumentParser(description="Convert .fsb audio to .wav")
    parser.add_argument("input", nargs="?", help="Path to .fsb file (or directory containing .fsb files)")
    parser.add_argument("-o", "--output", help="Output .wav path")
    args = parser.parse_args()

    if not args.input:
        # Default: search _GkmSuite directory
        default_dir = Path(os.path.expanduser(r"~\Saved Games\gakumas\_GkmSuite"))
        print(f"[convert_fsb] Searching for .fsb files in: {default_dir}")
        fsb_files = list(default_dir.glob("*.fsb"))
        if not fsb_files:
            print("[convert_fsb] No .fsb files found in _GkmSuite directory.")
            return
        for f in fsb_files:
            convert_file(f)
        return

    in_path = Path(args.input)
    if in_path.is_dir():
        for f in in_path.glob("*.fsb"):
            convert_file(f)
    else:
        out_path = Path(args.output) if args.output else None
        convert_file(in_path, out_path)


if __name__ == "__main__":
    main()
