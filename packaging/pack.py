#!/usr/bin/env python3
"""Release packager for GkmSuite.

Builds Release `winmm.dll` and `version.dll` from `GkmCore/` plus the
standalone interactive `interactive-guide.html` and the rendered `使用说明.html` from
`GuideWeb/`, and creates two distribution archives under `packaging/dist/`
(plus optional unpacked staging directories):

1. `GkmSuite-<version>.zip` (standard package, without FFmpeg)
   - `winmm.dll`
   - `_GkmSuite/USER_GUIDE.md`
   - `_GkmSuite/interactive-guide.html`
   - `_GkmSuite/使用说明.html`
   - `_GkmSuite/▓▒░COVENANT░▒▓.md`
   - `_GkmSuite/version.dll.bak`
   - `_GkmSuite/libultrahdr/uhdr.dll`
   - `_GkmSuite/plugins/README.md`
   - `_GkmSuite/skills/hdr-photo-skill/{SKILL.md,USER_GUIDE.md,uhdr_cli.py}`

2. `GkmSuite-<version>-ffmpeg.7z` (full package, LZMA2 `.7z` with FFmpeg 9.1, vgmstream-cli & AI skills)
   - Everything in the standard package
   - `_GkmSuite/ffmpeg/{avcodec-63,avdevice-63,avfilter-12,avformat-63,avutil-61,swresample-7,swscale-10}.dll`
   - `_GkmSuite/ffmpeg/{ffmpeg.exe,ffprobe.exe,LICENSE}`
   - `_GkmSuite/vgmstream/{vgmstream-cli.exe,*.dll,COPYING,README.md}`
   - `_GkmSuite/skills/recorder-skill/{SKILL.md,references/*.md,scripts/*.py}`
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

SKILL_DIR_NAME = "recorder-skill"
HDR_PHOTO_SKILL_DIR_NAME = "hdr-photo-skill"
GUIDE_HTML_NAME = "interactive-guide.html"
DOC_HTML_NAME = "使用说明.html"

FFMPEG_REQUIRED_FILES = (
    "avcodec-63.dll",
    "avdevice-63.dll",
    "avfilter-12.dll",
    "avformat-63.dll",
    "avutil-61.dll",
    "swresample-7.dll",
    "swscale-10.dll",
    "ffmpeg.exe",
    "ffprobe.exe",
)

VGMSTREAM_REQUIRED_FILES = (
    "vgmstream-cli.exe",
    "avcodec-vgmstream-59.dll",
    "avformat-vgmstream-59.dll",
    "avutil-vgmstream-57.dll",
    "swresample-vgmstream-4.dll",
    "libatrac9.dll",
    "libcelt-0061.dll",
    "libcelt-0110.dll",
    "libg719_decode.dll",
    "libmpg123-0.dll",
    "libspeex-1.dll",
    "libvorbis.dll",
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


def has_all_files(directory: Path, required_files: tuple[str, ...]) -> bool:
    return directory.is_dir() and all((directory / name).is_file() for name in required_files)


def find_required_dir(
    label: str,
    required_files: tuple[str, ...],
    candidates: tuple[Path, ...],
    explicit: Path | None,
    flag_name: str,
) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not has_all_files(resolved, required_files):
            missing = [n for n in required_files if not (resolved / n).is_file()]
            raise FileNotFoundError(f"{label} directory {resolved} is missing: {', '.join(missing)}")
        return resolved

    for path in candidates:
        if has_all_files(path, required_files):
            return path.resolve()
    raise FileNotFoundError(
        f"{label} files not found in default locations; pass {flag_name} <path>"
    )


def find_ffmpeg_dir(repo_root: Path, explicit: Path | None) -> Path:
    candidates = (
        repo_root.parent / "other" / "ffmpeg-9.1-full_build-shared" / "bin",
        repo_root.parent / "ffmpeg-9.1-full_build-shared" / "bin",
        repo_root.parent / "other" / "ffmpeg-9.1-runtime",
        repo_root.parent / "ffmpeg-9.1-runtime",
        repo_root.parent / "other",
    )
    return find_required_dir("FFmpeg 9.1", FFMPEG_REQUIRED_FILES, candidates, explicit, "--ffmpeg-dir")


def find_vgmstream_dir(repo_root: Path, explicit: Path | None) -> Path:
    candidates = (
        repo_root.parent / "other" / "vgmstream-win64",
        repo_root.parent / "vgmstream-win64",
        repo_root.parent / "other",
    )
    return find_required_dir("vgmstream", VGMSTREAM_REQUIRED_FILES, candidates, explicit, "--vgmstream-dir")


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
        raise RuntimeError(f"npm not found in PATH; cannot build GuideWeb/dist-guide/{GUIDE_HTML_NAME}")

    if not (guide_web_dir / "node_modules").is_dir():
        install_cmd = "ci" if (guide_web_dir / "package-lock.json").is_file() else "install"
        run_cmd([npm_exe, install_cmd], cwd=guide_web_dir)

    run_cmd([npm_exe, "run", "build:guide"], cwd=guide_web_dir)
    built_html = guide_web_dir / "dist-guide" / GUIDE_HTML_NAME
    if not built_html.is_file():
        raise FileNotFoundError(f"Expected built {GUIDE_HTML_NAME} missing: {built_html}")
    return built_html.resolve()


def resolve_guide_html(repo_root: Path, explicit: Path | None, *, skip_build: bool) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"{GUIDE_HTML_NAME} not found: {resolved}")
        return resolved

    guide_web_dir = repo_root / "GuideWeb"
    built_html = guide_web_dir / "dist-guide" / GUIDE_HTML_NAME
    if not skip_build and (guide_web_dir / "package.json").is_file():
        return build_guide_html(guide_web_dir)
    if built_html.is_file():
        return built_html.resolve()
    raise FileNotFoundError(
        f"GuideWeb/dist-guide/{GUIDE_HTML_NAME} not found; run without --skip-build, pass --guide-html <path>, or pass --no-guide"
    )


def build_doc_html(guide_web_dir: Path) -> Path:
    npm_exe = shutil.which("npm")
    if npm_exe is None:
        raise RuntimeError(f"npm not found in PATH; cannot build GuideWeb/dist-doc/{DOC_HTML_NAME}")

    if not (guide_web_dir / "node_modules").is_dir():
        install_cmd = "ci" if (guide_web_dir / "package-lock.json").is_file() else "install"
        run_cmd([npm_exe, install_cmd], cwd=guide_web_dir)

    run_cmd([npm_exe, "run", "build:doc"], cwd=guide_web_dir)
    built_html = guide_web_dir / "dist-doc" / DOC_HTML_NAME
    if not built_html.is_file():
        raise FileNotFoundError(f"Expected built doc html missing: {built_html}")
    return built_html.resolve()


def resolve_doc_html(repo_root: Path, explicit: Path | None, *, skip_build: bool) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"doc html not found: {resolved}")
        return resolved

    guide_web_dir = repo_root / "GuideWeb"
    built_html = guide_web_dir / "dist-doc" / DOC_HTML_NAME
    if not skip_build and (guide_web_dir / "package.json").is_file():
        return build_doc_html(guide_web_dir)
    if built_html.is_file():
        return built_html.resolve()
    raise FileNotFoundError(
        f"GuideWeb/dist-doc/{DOC_HTML_NAME} not found; run without --skip-build, pass --doc-html <path>, or pass --no-guide"
    )


def populate_base_stage(
    stage_dir: Path,
    winmm_dll: Path,
    version_dll: Path,
    uhdr_dll: Path,
    alt_name: str,
    guide_file: Path | None,
    guide_html: Path | None,
    doc_html: Path | None,
    covenant_file: Path | None,
    plugins_readme: Path | None,
) -> None:
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    data_dir = stage_dir / "_GkmSuite"
    uhdr_dir = data_dir / "libultrahdr"
    uhdr_dir.mkdir(parents=True, exist_ok=True)
    plugins_dir = data_dir / "plugins"
    plugins_dir.mkdir(parents=True, exist_ok=True)

    shutil.copy2(winmm_dll, stage_dir / "winmm.dll")
    shutil.copy2(version_dll, data_dir / alt_name)
    shutil.copy2(uhdr_dll, uhdr_dir / "uhdr.dll")
    if plugins_readme is not None:
        shutil.copy2(plugins_readme, plugins_dir / "README.md")
    if guide_file is not None:
        shutil.copy2(guide_file, data_dir / guide_file.name)
    if guide_html is not None:
        shutil.copy2(guide_html, data_dir / GUIDE_HTML_NAME)
    if doc_html is not None:
        shutil.copy2(doc_html, data_dir / DOC_HTML_NAME)
    if covenant_file is not None:
        shutil.copy2(covenant_file, data_dir / covenant_file.name)


def populate_skill_dir(skill_src_dir: Path, skill_dest_dir: Path) -> None:
    if not (skill_src_dir / "SKILL.md").is_file():
        raise FileNotFoundError(f"Skill SKILL.md not found: {skill_src_dir}")
    if skill_dest_dir.exists():
        shutil.rmtree(skill_dest_dir)
    shutil.copytree(
        skill_src_dir,
        skill_dest_dir,
        ignore=shutil.ignore_patterns("__pycache__", "*.pyc", ".pytest_cache"),
    )


def write_zip_from_dir(source_dir: Path, zip_path: Path) -> None:
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    if zip_path.exists():
        zip_path.unlink()
    with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for item in sorted(source_dir.rglob("*")):
            if item.is_file():
                arcname = item.relative_to(source_dir).as_posix()
                zf.write(item, arcname)


def find_7z_executable(explicit: Path | None) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"7z executable not found: {resolved}")
        return resolved

    which_7z = shutil.which("7z")
    candidates = (
        *( [Path(which_7z)] if which_7z else [] ),
        Path(r"C:\Program Files\7-Zip\7z.exe"),
        Path(r"C:\Program Files (x86)\7-Zip\7z.exe"),
    )
    for path in candidates:
        if path.is_file():
            return path.resolve()
    raise FileNotFoundError("7z.exe not found in PATH or default 7-Zip locations; pass --7z <path/to/7z.exe>")


def write_7z_from_dir(source_dir: Path, archive_path: Path, seven_z: Path) -> None:
    archive_path.parent.mkdir(parents=True, exist_ok=True)
    if archive_path.exists():
        archive_path.unlink()
    run_cmd(
        [str(seven_z), "a", "-t7z", "-mx=3", "-bso0", "-bsp0", str(archive_path), "."],
        cwd=source_dir,
    )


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
    parser.add_argument("--ffmpeg-dir", type=Path, default=None, help="Directory containing FFmpeg 9.1 DLLs and CLI")
    parser.add_argument("--vgmstream-dir", type=Path, default=None, help="Directory containing vgmstream-cli.exe and DLLs")
    parser.add_argument("--7z", dest="seven_z", type=Path, default=None, help="Path to 7z.exe (used for -ffmpeg.7z)")
    parser.add_argument("--guide-html", type=Path, default=None, help=f"Path to prebuilt {GUIDE_HTML_NAME} (skips GuideWeb build)")
    parser.add_argument("--doc-html", type=Path, default=None, help=f"Path to prebuilt {DOC_HTML_NAME} (skips GuideWeb build)")
    parser.add_argument("--alt-name", default="version.dll.bak", help="Renamed fallback DLL inside _GkmSuite/")
    parser.add_argument("--skip-build", action="store_true", help="Reuse existing Release DLLs and prebuilt guide/doc html without building")
    parser.add_argument("--lite-only", action="store_true", help="Only build standard package without FFmpeg")
    parser.add_argument("--no-guide", action="store_true", help=f"Do not include USER_GUIDE.md, {GUIDE_HTML_NAME} or {DOC_HTML_NAME} in packages")
    parser.add_argument("--no-skill", action="store_true", help="Do not include AI skills inside _GkmSuite/skills/")
    parser.add_argument("--keep-stage", action="store_true", help="Keep unpacked staging directories in out-dir")
    args = parser.parse_args()

    alt_name = Path(args.alt_name).name
    if not alt_name:
        raise ValueError("--alt-name must not be empty")

    uhdr_dll = find_uhdr_dll(repo_root, args.uhdr_dll)
    ffmpeg_dir = None if args.lite_only else find_ffmpeg_dir(repo_root, args.ffmpeg_dir)
    vgmstream_dir = None if args.lite_only else find_vgmstream_dir(repo_root, args.vgmstream_dir)
    seven_z = None if args.lite_only else find_7z_executable(args.seven_z)
    guide_file = None if args.no_guide else (repo_root / "doc" / "USER_GUIDE.md")
    if guide_file is not None and not guide_file.is_file():
        raise FileNotFoundError(f"USER_GUIDE.md not found: {guide_file}")
    guide_html = None if args.no_guide else resolve_guide_html(repo_root, args.guide_html, skip_build=args.skip_build)
    doc_html = None if args.no_guide else resolve_doc_html(repo_root, args.doc_html, skip_build=args.skip_build)
    covenant_file = repo_root / "▓▒░COVENANT░▒▓.md"
    if not covenant_file.is_file():
        raise FileNotFoundError(f"Covenant file not found: {covenant_file}")
    plugins_readme = packaging_dir / "plugins_README.md"
    if not plugins_readme.is_file():
        raise FileNotFoundError(f"Plugins README not found: {plugins_readme}")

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

    populate_base_stage(lite_stage, winmm_dll, version_dll, uhdr_dll, alt_name, guide_file, guide_html, doc_html, covenant_file, plugins_readme)
    if not args.no_skill:
        hdr_photo_skill_src = core_dir / "packages" / "Skills" / "hdr-photo-skill"
        hdr_photo_skill_dest = lite_stage / "_GkmSuite" / "skills" / HDR_PHOTO_SKILL_DIR_NAME
        populate_skill_dir(hdr_photo_skill_src, hdr_photo_skill_dest)
    write_zip_from_dir(lite_stage, lite_zip)
    print(f"[ok] {lite_zip} ({lite_zip.stat().st_size / (1024 * 1024):.2f} MB)")

    if ffmpeg_dir is not None:
        assert seven_z is not None
        full_name = f"GkmSuite-{args.version}-ffmpeg"
        full_stage = out_dir / full_name
        full_archive = out_dir / f"{full_name}.7z"

        if full_stage.exists():
            shutil.rmtree(full_stage)
        shutil.copytree(lite_stage, full_stage)
        ffmpeg_out = full_stage / "_GkmSuite" / "ffmpeg"
        ffmpeg_out.mkdir(parents=True, exist_ok=True)
        for file_name in FFMPEG_REQUIRED_FILES:
            shutil.copy2(ffmpeg_dir / file_name, ffmpeg_out / file_name)
        ffmpeg_license = core_dir / "deps" / "ffmpeg9" / "LICENSE"
        if ffmpeg_license.is_file():
            shutil.copy2(ffmpeg_license, ffmpeg_out / "LICENSE")
        if vgmstream_dir is not None:
            vgm_out = full_stage / "_GkmSuite" / "vgmstream"
            vgm_out.mkdir(parents=True, exist_ok=True)
            for file_name in VGMSTREAM_REQUIRED_FILES:
                shutil.copy2(vgmstream_dir / file_name, vgm_out / file_name)
            for extra_name in ("COPYING", "README.md"):
                extra_file = vgmstream_dir / extra_name
                if extra_file.is_file():
                    shutil.copy2(extra_file, vgm_out / extra_name)
        if not args.no_skill:
            skill_src = core_dir / "packages" / "Skills" / "recorder-skill"
            skill_dest = full_stage / "_GkmSuite" / "skills" / SKILL_DIR_NAME
            populate_skill_dir(skill_src, skill_dest)

        write_7z_from_dir(full_stage, full_archive, seven_z)
        print(f"[ok] {full_archive} ({full_archive.stat().st_size / (1024 * 1024):.2f} MB)")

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
