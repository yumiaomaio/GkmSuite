# FFmpeg 9.0.2 build inputs (LGPL v2.1+)

This directory makes the recorder and the bench self-contained: no external SDK path is needed to
configure or compile.

| Path | Contents |
|---|---|
| `include/` | Public headers copied verbatim from the FFmpeg 9.0.2 shared development package |
| `*-63.lib` / `*-10.lib` / `*-61.lib` | MSVC import libraries for `avcodec`, `avformat`, `avutil`, `swscale` |
| `*.exp` | Export files produced together with those import libraries |
| `LICENSE` | FFmpeg license text |

The import libraries were regenerated from the package's `.def` files because FFmpeg ships
dlltool/MinGW style libraries that MSVC can link but `/DELAYLOAD` rejects:

```bat
lib /def:avcodec-63.def  /machine:x64 /out:avcodec-63.lib
lib /def:avformat-63.def /machine:x64 /out:avformat-63.lib
lib /def:avutil-61.def   /machine:x64 /out:avutil-61.lib
lib /def:swscale-10.def  /machine:x64 /out:swscale-10.lib
```

## Runtime DLLs are not vendored

They are ~245 MB and are deployed separately, not linked: `encode/avcodec.cpp` installs a
delay-load hook that looks for them in `<game>\_GkmSuite\ffmpeg\` (then the game directory).

Needed for recording: `avcodec-63.dll`, `avformat-63.dll`, `avutil-61.dll`, `swscale-10.dll`.
`resample-7.dll` is additionally required by `record_bench`, which copies the five DLLs from
`FFMPEG_DIR/bin` after a build when that package is present.

## Upgrading

Replace `include/` and regenerate the import libraries from the new `.def` files, then update the
`/DELAYLOAD:` names in `CMakeLists.txt` and the delay-load hook in `encode/avcodec.cpp`.

Headers must match the DLL ABI exactly: mixing e.g. the FFmpeg 8 headers with the 9.0.2 DLLs
compiles but crashes at runtime.
