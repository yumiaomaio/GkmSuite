#!/usr/bin/env python3
"""Release packager for GkmSuite.

Builds Release `winmm.dll` and `version.dll` from `GkmCore/` plus the
standalone interactive `guide.html` from `GuideWeb/`, and creates two
distribution ZIP archives under `packaging/dist/` (plus optional unpacked
staging directories):

1. `GkmSuite-<version>.zip` (standard package, without FFmpeg)
   - `winmm.dll`
   - `_GkmSuite/USER_GUIDE.md`
   - `_GkmSuite/guide.html`
   - `_GkmSuite/▓▒░COVENANT░▒▓.md`
   - `_GkmSuite/version.dll.bak`
   - `_GkmSuite/libultrahdr/uhdr.dll`

2. `GkmSuite-<version>-ffmpeg.zip` (full package, with FFmpeg 9.1 recorder DLLs)
   - Everything in the standard package
   - `_GkmSuite/ffmpeg/{avcodec-63,avformat-63,avutil-61,swresample-7,swscale-10}.dll`
"""

from __future__ import annotations

import argparse
import datetime as dt
import shutil
import subprocess
import sys
import time
import zipfile
from pathlib import Path

FFMPEG_REQUIRED_DLLS = (
    "avcodec-63.dll",
    "avformat-63.dll",
    "avutil-61.dll",
    "swresample-7.dll",
    "swscale-10.dll",
)


def run_cmd(
    cmd: list[str],
    *,
    cwd: Path | None = None,
    retry_lnk1104: bool = False,
) -> None:
    attempts = 3 if retry_lnk1104 else 1
    for attempt in range(1, attempts + 1):
        print(f"+ {' '.join(cmd)}")
        proc = subprocess.run(cmd, cwd=cwd, text=True, capture_output=True, errors="replace")
        if proc.stdout:
            print(proc.stdout, end="")
        if proc.stderr:
            print(proc.stderr, end="", file=sys.stderr)
        if proc.returncode == 0:
            return
        combined = f"{proc.stdout}\n{proc.stderr}"
        if retry_lnk1104 and "LNK1104" in combined and attempt < attempts:
            print(f"[warn] transient LNK1104 on attempt {attempt}, retrying...", file=sys.stderr)
            time.sleep(1.5)
            continue
        raise RuntimeError(f"Command failed ({proc.returncode}): {' '.join(cmd)}")


def find_uhdr_dll(repo_root: Path, explicit: Path | None) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"uhdr.dll not found: {resolved}")
        return resolved

    candidates = (
        repo_root / "GkmCore" / "deps" / "libultrahdr" / "uhdr.dll",
        repo_root.parent / "GkmCore" / "tools" / "thirdparty" / "libultrahdr" / "dist" / "uhdr.dll",
        repo_root.parent / "GkmCore" / "tools" / "thirdparty" / "libultrahdr" / "build" / "uhdr.dll",
        repo_root.parent / "other" / "uhdr.dll",
    )
    for path in candidates:
        if path.is_file():
            return path.resolve()
    raise FileNotFoundError(
        "uhdr.dll not found in default locations; pass --uhdr-dll <path/to/uhdr.dll>"
    )


def has_all_ffmpeg_dlls(directory: Path) -> bool:
    return directory.is_dir() and all((directory / name).is_file() for name in FFMPEG_REQUIRED_DLLS)


def find_ffmpeg_dir(repo_root: Path, explicit: Path | None) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not has_all_ffmpeg_dlls(resolved):
            missing = [n for n in FFMPEG_REQUIRED_DLLS if not (resolved / n).is_file()]
            raise FileNotFoundError(f"FFmpeg directory {resolved} is missing: {', '.join(missing)}")
        return resolved

    candidates = (
        repo_root.parent / "other" / "ffmpeg-9.1-runtime",
        repo_root.parent / "other" / "ffmpeg-9.1-full_build-shared" / "bin",
        repo_root.parent / "ffmpeg-9.1-runtime",
        repo_root.parent / "ffmpeg-9.1-full_build-shared" / "bin",
        repo_root.parent / "other",
    )
    for path in candidates:
        if has_all_ffmpeg_dlls(path):
            return path.resolve()
    raise FileNotFoundError(
        "FFmpeg 9.1 runtime DLLs not found in default locations; pass --ffmpeg-dir <path>"
    )


def build_binaries(core_dir: Path, build_dir: Path, version: str) -> None:
    configure_cmd = [
        "cmake",
        "-S", str(core_dir),
        "-B", str(build_dir),
        "-DGKMHOOK_ENABLE_DBG=OFF",
        "-DGKMHOOK_ENABLE_RECORDER=ON",
        f"-DGKMHOOK_VERSION={version}",
    ]
    run_cmd(configure_cmd)
    # Link winmm and version sequentially to avoid parallel MSVC LNK1104 races.
    run_cmd(
        ["cmake", "--build", str(build_dir), "--config", "Release", "--target", "winmm", "--parallel"],
        retry_lnk1104=True,
    )
    run_cmd(
        ["cmake", "--build", str(build_dir), "--config", "Release", "--target", "version", "--parallel"],
        retry_lnk1104=True,
    )


def build_guide_html(guide_web_dir: Path) -> Path:
    npm_exe = shutil.which("npm")
    if npm_exe is None:
        raise RuntimeError("npm not found in PATH; cannot build GuideWeb/dist-guide/guide.html")

    if not (guide_web_dir / "node_modules").is_dir():
        install_cmd = "ci" if (guide_web_dir / "package-lock.json").is_file() else "install"
        run_cmd([npm_exe, install_cmd], cwd=guide_web_dir)

    run_cmd([npm_exe, "run", "build:guide"], cwd=guide_web_dir)
    built_html = guide_web_dir / "dist-guide" / "guide.html"
    if not built_html.is_file():
        raise FileNotFoundError(f"Expected built guide.html missing: {built_html}")
    return built_html.resolve()


def resolve_guide_html(repo_root: Path, explicit: Path | None, *, skip_build: bool) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"guide.html not found: {resolved}")
        return resolved

    guide_web_dir = repo_root / "GuideWeb"
    built_html = guide_web_dir / "dist-guide" / "guide.html"
    if not skip_build and (guide_web_dir / "package.json").is_file():
        return build_guide_html(guide_web_dir)
    if built_html.is_file():
        return built_html.resolve()
    raise FileNotFoundError(
        "GuideWeb/dist-guide/guide.html not found; run without --skip-build, pass --guide-html <path>, or pass --no-guide"
    )


def populate_base_stage(
    stage_dir: Path,
    winmm_dll: Path,
    version_dll: Path,
    uhdr_dll: Path,
    alt_name: str,
    guide_file: Path | None,
    guide_html: Path | None,
    covenant_file: Path | None,
) -> None:
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    data_dir = stage_dir / "_GkmSuite"
    uhdr_dir = data_dir / "libultrahdr"
    uhdr_dir.mkdir(parents=True, exist_ok=True)

    shutil.copy2(winmm_dll, stage_dir / "winmm.dll")
    shutil.copy2(version_dll, data_dir / alt_name)
    shutil.copy2(uhdr_dll, uhdr_dir / "uhdr.dll")
    if guide_file is not None:
        shutil.copy2(guide_file, data_dir / guide_file.name)
    if guide_html is not None:
        shutil.copy2(guide_html, data_dir / "guide.html")
    if covenant_file is not None:
        shutil.copy2(covenant_file, data_dir / covenant_file.name)


def write_zip_from_dir(source_dir: Path, zip_path: Path) -> None:
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    if zip_path.exists():
        zip_path.unlink()
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in sorted(source_dir.rglob("*")):
            if item.is_file():
                arcname = item.relative_to(source_dir).as_posix()
                zf.write(item, arcname)


def main() -> int:
    packaging_dir = Path(__file__).resolve().parent
    repo_root = packaging_dir.parent
    core_dir = repo_root / "GkmCore"
    default_build_dir = repo_root / "build"
    default_out_dir = packaging_dir / "dist"

    parser = argparse.ArgumentParser(description="Build and package GkmSuite release archives.")
    parser.add_argument(
        "--version",
        default=dt.date.today().strftime("%Y.%m.%d"),
        help="Version string embedded in DLLs and archive names (default: YYYY.MM.DD)",
    )
    parser.add_argument("--build-dir", type=Path, default=default_build_dir, help="CMake build directory")
    parser.add_argument("--out-dir", type=Path, default=default_out_dir, help="Output directory for archives")
    parser.add_argument("--uhdr-dll", type=Path, default=None, help="Path to uhdr.dll")
    parser.add_argument("--ffmpeg-dir", type=Path, default=None, help="Directory containing FFmpeg 9.1 DLLs")
    parser.add_argument("--guide-html", type=Path, default=None, help="Path to prebuilt guide.html (skips GuideWeb build)")
    parser.add_argument("--alt-name", default="version.dll.bak", help="Renamed fallback DLL inside _GkmSuite/")
    parser.add_argument("--skip-build", action="store_true", help="Reuse existing Release DLLs and guide.html without building")
    parser.add_argument("--lite-only", action="store_true", help="Only build standard package without FFmpeg")
    parser.add_argument("--no-guide", action="store_true", help="Do not include USER_GUIDE.md or guide.html in packages")
    parser.add_argument("--keep-stage", action="store_true", help="Keep unpacked staging directories in out-dir")
    args = parser.parse_args()

    alt_name = Path(args.alt_name).name
    if not alt_name:
        raise ValueError("--alt-name must not be empty")

    uhdr_dll = find_uhdr_dll(repo_root, args.uhdr_dll)
    ffmpeg_dir = None if args.lite_only else find_ffmpeg_dir(repo_root, args.ffmpeg_dir)
    guide_file = None if args.no_guide else (repo_root / "USER_GUIDE.md")
    if guide_file is not None and not guide_file.is_file():
        raise FileNotFoundError(f"USER_GUIDE.md not found: {guide_file}")
    guide_html = None if args.no_guide else resolve_guide_html(repo_root, args.guide_html, skip_build=args.skip_build)
    covenant_file = repo_root / "▓▒░COVENANT░▒▓.md"
    if not covenant_file.is_file():
        raise FileNotFoundError(f"Covenant file not found: {covenant_file}")

    if not args.skip_build:
        build_binaries(core_dir, args.build_dir.resolve(), args.version)

    release_dir = core_dir / "Release"
    winmm_dll = release_dir / "winmm.dll"
    version_dll = release_dir / "version.dll"
    for dll in (winmm_dll, version_dll):
        if not dll.is_file():
            raise FileNotFoundError(f"Expected Release binary missing: {dll}")

    out_dir = args.out_dir.resolve()
    lite_name = f"GkmSuite-{args.version}"
    lite_stage = out_dir / lite_name
    lite_zip = out_dir / f"{lite_name}.zip"

    populate_base_stage(lite_stage, winmm_dll, version_dll, uhdr_dll, alt_name, guide_file, guide_html, covenant_file)
    write_zip_from_dir(lite_stage, lite_zip)
    print(f"[ok] {lite_zip} ({lite_zip.stat().st_size / (1024 * 1024):.2f} MB)")

    if ffmpeg_dir is not None:
        full_name = f"GkmSuite-{args.version}-ffmpeg"
        full_stage = out_dir / full_name
        full_zip = out_dir / f"{full_name}.zip"

        if full_stage.exists():
            shutil.rmtree(full_stage)
        shutil.copytree(lite_stage, full_stage)
        ffmpeg_out = full_stage / "_GkmSuite" / "ffmpeg"
        ffmpeg_out.mkdir(parents=True, exist_ok=True)
        for dll_name in FFMPEG_REQUIRED_DLLS:
            shutil.copy2(ffmpeg_dir / dll_name, ffmpeg_out / dll_name)

        write_zip_from_dir(full_stage, full_zip)
        print(f"[ok] {full_zip} ({full_zip.stat().st_size / (1024 * 1024):.2f} MB)")

        if not args.keep_stage:
            shutil.rmtree(full_stage)

    if not args.keep_stage:
        shutil.rmtree(lite_stage)

    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
