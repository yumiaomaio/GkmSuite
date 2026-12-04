#!/usr/bin/env python3
"""CLI tool for probing, scaling, and converting Linear EXR / HDR PQ PNG / Ultra HDR JPEG -> Ultra HDR JPEG."""

from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import shutil
import struct
import sys
import zlib
from dataclasses import dataclass
from pathlib import Path
import numpy as np

for _stream in (sys.stdout, sys.stderr):
    if hasattr(_stream, "reconfigure"):
        _stream.reconfigure(encoding="utf-8", errors="replace")

# ==================== libultrahdr Constants & Ctypes ABI ====================

UHDR_IMG_FMT_32bppRGBA8888 = 3
UHDR_IMG_FMT_64bppRGBAHalfFloat = 4

UHDR_CG_UNSPECIFIED = -1
UHDR_CG_BT_709 = 0
UHDR_CG_DISPLAY_P3 = 1
UHDR_CG_BT_2100 = 2

UHDR_CT_UNSPECIFIED = -1
UHDR_CT_LINEAR = 0
UHDR_CT_HLG = 1
UHDR_CT_PQ = 2
UHDR_CT_SRGB = 3

UHDR_CR_UNSPECIFIED = -1
UHDR_CR_LIMITED_RANGE = 0
UHDR_CR_FULL_RANGE = 1

UHDR_CODEC_JPG = 0

UHDR_HDR_IMG = 0
UHDR_SDR_IMG = 1
UHDR_BASE_IMG = 2
UHDR_GAIN_MAP_IMG = 3

GAMUT_NAMES = {
    UHDR_CG_UNSPECIFIED: "unspecified",
    UHDR_CG_BT_709: "bt709",
    UHDR_CG_DISPLAY_P3: "display_p3",
    UHDR_CG_BT_2100: "bt2100",
}

SUPPORTED_EXTS = {".exr", ".png", ".jpg", ".jpeg"}


class UhdrErrorInfo(ctypes.Structure):
    _fields_ = [
        ("error_code", ctypes.c_int),
        ("has_detail", ctypes.c_int),
        ("detail", ctypes.c_char * 256),
    ]


class UhdrRawImage(ctypes.Structure):
    _fields_ = [
        ("fmt", ctypes.c_int),
        ("cg", ctypes.c_int),
        ("ct", ctypes.c_int),
        ("range", ctypes.c_int),
        ("w", ctypes.c_uint),
        ("h", ctypes.c_uint),
        ("planes", ctypes.c_void_p * 3),
        ("stride", ctypes.c_uint * 3),
    ]


class UhdrCompressedImage(ctypes.Structure):
    _fields_ = [
        ("data", ctypes.c_void_p),
        ("data_sz", ctypes.c_size_t),
        ("capacity", ctypes.c_size_t),
        ("cg", ctypes.c_int),
        ("ct", ctypes.c_int),
        ("range", ctypes.c_int),
    ]


class UhdrMemBlock(ctypes.Structure):
    _fields_ = [
        ("data", ctypes.c_void_p),
        ("data_sz", ctypes.c_size_t),
        ("capacity", ctypes.c_size_t),
    ]


class UhdrGainmapMetadata(ctypes.Structure):
    _fields_ = [
        ("max_content_boost", ctypes.c_float * 3),
        ("min_content_boost", ctypes.c_float * 3),
        ("gamma", ctypes.c_float * 3),
        ("offset_sdr", ctypes.c_float * 3),
        ("offset_hdr", ctypes.c_float * 3),
        ("hdr_capacity_min", ctypes.c_float),
        ("hdr_capacity_max", ctypes.c_float),
        ("use_base_cg", ctypes.c_int),
    ]


def find_uhdr_dll(explicit: Path | None, reference_path: Path | None = None) -> Path:
    if explicit is not None:
        resolved = explicit.resolve()
        if not resolved.is_file():
            raise FileNotFoundError(f"uhdr.dll not found at explicit path: {resolved}")
        return resolved

    candidates: list[Path] = []
    search_anchors: list[Path] = []
    if reference_path is not None:
        p = reference_path.resolve()
        search_anchors.extend([p if p.is_dir() else p.parent, *p.parents[:4]])
    script_dir = Path(__file__).resolve().parent
    search_anchors.extend([script_dir, *script_dir.parents[:5], Path.cwd()])

    seen: set[Path] = set()
    for anchor in search_anchors:
        for rel in (
            Path("uhdr.dll"),
            Path("_GkmSuite/libultrahdr/uhdr.dll"),
            Path("libultrahdr/uhdr.dll"),
            Path("deps/libultrahdr/uhdr.dll"),
            Path("GkmCore/deps/libultrahdr/uhdr.dll"),
        ):
            cand = (anchor / rel).resolve()
            if cand not in seen:
                seen.add(cand)
                candidates.append(cand)

    for cand in candidates:
        if cand.is_file():
            return cand

    in_path = shutil.which("uhdr.dll")
    if in_path:
        return Path(in_path).resolve()

    raise FileNotFoundError(
        "Could not locate uhdr.dll automatically; pass --uhdr-dll <path/to/uhdr.dll>"
    )


def load_uhdr(dll_path: Path):
    lib = ctypes.CDLL(str(dll_path))
    c_void_p = ctypes.c_void_p
    c_int = ctypes.c_int
    c_float = ctypes.c_float

    lib.is_uhdr_image.argtypes = [c_void_p, c_int]
    lib.is_uhdr_image.restype = c_int

    lib.uhdr_create_encoder.argtypes = []
    lib.uhdr_create_encoder.restype = c_void_p
    lib.uhdr_release_encoder.argtypes = [c_void_p]
    lib.uhdr_release_encoder.restype = None

    lib.uhdr_enc_set_raw_image.argtypes = [c_void_p, ctypes.POINTER(UhdrRawImage), c_int]
    lib.uhdr_enc_set_raw_image.restype = UhdrErrorInfo
    lib.uhdr_enc_set_quality.argtypes = [c_void_p, c_int, c_int]
    lib.uhdr_enc_set_quality.restype = UhdrErrorInfo
    lib.uhdr_enc_set_gainmap_scale_factor.argtypes = [c_void_p, c_int]
    lib.uhdr_enc_set_gainmap_scale_factor.restype = UhdrErrorInfo
    lib.uhdr_enc_set_using_multi_channel_gainmap.argtypes = [c_void_p, c_int]
    lib.uhdr_enc_set_using_multi_channel_gainmap.restype = UhdrErrorInfo
    lib.uhdr_enc_set_min_max_content_boost.argtypes = [c_void_p, c_float, c_float]
    lib.uhdr_enc_set_min_max_content_boost.restype = UhdrErrorInfo
    lib.uhdr_enc_set_output_format.argtypes = [c_void_p, c_int]
    lib.uhdr_enc_set_output_format.restype = UhdrErrorInfo
    lib.uhdr_enc_set_exif_data.argtypes = [c_void_p, ctypes.POINTER(UhdrMemBlock)]
    lib.uhdr_enc_set_exif_data.restype = UhdrErrorInfo
    lib.uhdr_encode.argtypes = [c_void_p]
    lib.uhdr_encode.restype = UhdrErrorInfo
    lib.uhdr_get_encoded_stream.argtypes = [c_void_p]
    lib.uhdr_get_encoded_stream.restype = ctypes.POINTER(UhdrCompressedImage)

    lib.uhdr_create_decoder.argtypes = []
    lib.uhdr_create_decoder.restype = c_void_p
    lib.uhdr_release_decoder.argtypes = [c_void_p]
    lib.uhdr_release_decoder.restype = None
    lib.uhdr_dec_set_image.argtypes = [c_void_p, ctypes.POINTER(UhdrCompressedImage)]
    lib.uhdr_dec_set_image.restype = UhdrErrorInfo
    lib.uhdr_dec_set_out_img_format.argtypes = [c_void_p, c_int]
    lib.uhdr_dec_set_out_img_format.restype = UhdrErrorInfo
    lib.uhdr_dec_set_out_color_transfer.argtypes = [c_void_p, c_int]
    lib.uhdr_dec_set_out_color_transfer.restype = UhdrErrorInfo
    lib.uhdr_add_effect_resize.argtypes = [c_void_p, c_int, c_int]
    lib.uhdr_add_effect_resize.restype = UhdrErrorInfo
    lib.uhdr_dec_probe.argtypes = [c_void_p]
    lib.uhdr_dec_probe.restype = UhdrErrorInfo
    lib.uhdr_dec_get_image_width.argtypes = [c_void_p]
    lib.uhdr_dec_get_image_width.restype = c_int
    lib.uhdr_dec_get_image_height.argtypes = [c_void_p]
    lib.uhdr_dec_get_image_height.restype = c_int
    lib.uhdr_dec_get_gainmap_width.argtypes = [c_void_p]
    lib.uhdr_dec_get_gainmap_width.restype = c_int
    lib.uhdr_dec_get_gainmap_height.argtypes = [c_void_p]
    lib.uhdr_dec_get_gainmap_height.restype = c_int
    lib.uhdr_dec_get_exif.argtypes = [c_void_p]
    lib.uhdr_dec_get_exif.restype = ctypes.POINTER(UhdrMemBlock)
    lib.uhdr_dec_get_gainmap_metadata.argtypes = [c_void_p]
    lib.uhdr_dec_get_gainmap_metadata.restype = ctypes.POINTER(UhdrGainmapMetadata)
    lib.uhdr_decode.argtypes = [c_void_p]
    lib.uhdr_decode.restype = UhdrErrorInfo
    lib.uhdr_get_decoded_image.argtypes = [c_void_p]
    lib.uhdr_get_decoded_image.restype = ctypes.POINTER(UhdrRawImage)
    return lib


def uhdr_check(err: UhdrErrorInfo, step: str) -> None:
    if err.error_code != 0:
        detail = err.detail.decode("utf-8", "replace") if err.has_detail else ""
        raise RuntimeError(f"uhdr {step} failed (code={err.error_code}): {detail}")


# ==================== Input Parsing & Inspection ====================

@dataclass
class ExrHeader:
    width: int
    height: int
    channels: list[tuple[str, int]]
    compression: int
    offset_table_pos: int


def parse_exr_header(data: bytes, path: Path) -> ExrHeader:
    if len(data) < 8 or struct.unpack_from("<I", data, 0)[0] != 20000630:
        raise ValueError(f"Not a valid OpenEXR file: {path}")
    pos = 8
    channels: list[tuple[str, int]] = []
    width = height = 0
    compression = -1

    def read_cstr(offset: int) -> tuple[str, int]:
        end = data.index(0, offset)
        return data[offset:end].decode("ascii"), end + 1

    while True:
        name, pos = read_cstr(pos)
        if name == "":
            break
        _, pos = read_cstr(pos)
        (size,) = struct.unpack_from("<i", data, pos)
        pos += 4
        payload = data[pos:pos + size]
        pos += size
        if name == "channels":
            cpos = 0
            while cpos < len(payload):
                ch_end = payload.index(0, cpos)
                cname = payload[cpos:ch_end].decode("ascii")
                if cname == "":
                    break
                (ptype,) = struct.unpack_from("<i", payload, ch_end + 1)
                channels.append((cname, ptype))
                cpos = ch_end + 17
        elif name == "compression":
            compression = payload[0]
        elif name == "dataWindow":
            xmin, ymin, xmax, ymax = struct.unpack_from("<4i", payload, 0)
            width = xmax - xmin + 1
            height = ymax - ymin + 1

    return ExrHeader(width=width, height=height, channels=channels, compression=compression, offset_table_pos=pos)


def read_uncompressed_half_exr(path: Path) -> tuple[np.ndarray, int]:
    data = path.read_bytes()
    hdr = parse_exr_header(data, path)
    if hdr.compression != 0:
        raise NotImplementedError(
            f"Only uncompressed EXR (compression=0) is supported natively (got {hdr.compression}): {path}"
        )
    if not all(pt == 1 for _, pt in hdr.channels):
        raise NotImplementedError(f"Only HALF (float16) EXR channels are supported: {hdr.channels}")

    ch_names = [c[0] for c in hdr.channels]
    for req in ("R", "G", "B"):
        if req not in ch_names:
            raise ValueError(f"EXR missing '{req}' channel: {ch_names}")

    n_ch = len(hdr.channels)
    offsets = struct.unpack_from(f"<{hdr.height}Q", data, hdr.offset_table_pos)
    arr = np.empty((hdr.height, hdr.width, n_ch), dtype=np.float16)
    for off in offsets:
        y, _ = struct.unpack_from("<ii", data, off)
        row_buf = np.frombuffer(data, dtype=np.float16, count=hdr.width * n_ch, offset=off + 8)
        arr[y] = row_buf.reshape(n_ch, hdr.width).T

    r_idx, g_idx, b_idx = ch_names.index("R"), ch_names.index("G"), ch_names.index("B")
    rgb = arr[:, :, [r_idx, g_idx, b_idx]].astype(np.float32)
    rgb = np.nan_to_num(rgb, nan=0.0, posinf=65504.0, neginf=0.0)
    return np.clip(rgb, 0.0, 65504.0), UHDR_CG_BT_709


@dataclass
class PngMetadata:
    width: int
    height: int
    bit_depth: int
    color_type: int
    interlace: int
    cicp: tuple[int, int, int, int] | None
    max_cll_nits: float | None
    max_fall_nits: float | None
    idat_chunks: list[bytes]


def parse_png(path: Path) -> PngMetadata:
    raw = path.read_bytes()
    if raw[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"Not a PNG file: {path}")
    pos = 8
    idat_parts: list[bytes] = []
    width = height = bit_depth = color_type = interlace = 0
    cicp = None
    max_cll = max_fall = None

    while pos + 12 <= len(raw):
        (length,) = struct.unpack_from(">I", raw, pos)
        ctype = raw[pos + 4:pos + 8]
        cdata = raw[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", cdata)
        elif ctype == b"cICP" and len(cdata) >= 4:
            cicp = tuple(cdata[:4])  # type: ignore[assignment]
        elif ctype == b"cLLI" and len(cdata) >= 8:
            cll_raw, fall_raw = struct.unpack(">II", cdata[:8])
            max_cll = cll_raw / 10000.0
            max_fall = fall_raw / 10000.0
        elif ctype == b"IDAT":
            idat_parts.append(cdata)
        elif ctype == b"IEND":
            break

    return PngMetadata(
        width=width,
        height=height,
        bit_depth=bit_depth,
        color_type=color_type,
        interlace=interlace,
        cicp=cicp,
        max_cll_nits=max_cll,
        max_fall_nits=max_fall,
        idat_chunks=idat_parts,
    )


def read_hdr_pq_png(path: Path) -> tuple[np.ndarray, int]:
    meta = parse_png(path)
    if meta.bit_depth != 16 or meta.color_type not in (2, 6) or meta.interlace != 0:
        raise NotImplementedError(
            f"Only 16-bit non-interlaced RGB/RGBA PNG is supported (got {meta.width}x{meta.height}, "
            f"bit_depth={meta.bit_depth}, color_type={meta.color_type}, interlace={meta.interlace}): {path}"
        )
    if meta.cicp is not None and meta.cicp[:2] != (9, 16):
        print(
            f"[warn] {path.name}: cICP={meta.cicp} is not Rec.2020 PQ (9, 16); decoding as Rec.2020 PQ anyway.",
            file=sys.stderr,
        )

    bpp = 6 if meta.color_type == 2 else 8
    stride = meta.width * bpp
    decompressed = zlib.decompress(b"".join(meta.idat_chunks))
    rows = np.frombuffer(decompressed, dtype=np.uint8).reshape(meta.height, stride + 1)
    ftypes = rows[:, 0]
    pix = rows[:, 1:].reshape(meta.height, meta.width, bpp).astype(np.uint16)

    prev = np.zeros((meta.width, bpp), dtype=np.uint16)
    for y in range(meta.height):
        f = int(ftypes[y])
        row = pix[y]
        if f == 0:
            pass
        elif f == 2:
            row[:] = (row + prev) & 0xFF
        elif f == 1:
            for x in range(1, meta.width):
                row[x] = (row[x] + row[x - 1]) & 0xFF
        elif f == 3:
            row[0] = (row[0] + (prev[0] >> 1)) & 0xFF
            for x in range(1, meta.width):
                row[x] = (row[x] + ((row[x - 1] + prev[x]) >> 1)) & 0xFF
        elif f == 4:
            row[0] = (row[0] + prev[0]) & 0xFF
            for x in range(1, meta.width):
                a = row[x - 1].astype(np.int32)
                b = prev[x].astype(np.int32)
                c = prev[x - 1].astype(np.int32)
                p = a + b - c
                pa = np.abs(p - a)
                pb = np.abs(p - b)
                pc = np.abs(p - c)
                pr = np.where((pa <= pb) & (pa <= pc), a, np.where(pb <= pc, b, c))
                row[x] = (row[x].astype(np.int32) + pr) & 0xFF
        else:
            raise ValueError(f"Unknown PNG filter type {f} at row {y}: {path}")
        prev = row

    u16_bytes = pix.astype(np.uint8).reshape(meta.height, stride)
    n_ch = 3 if meta.color_type == 2 else 4
    u16 = u16_bytes.view(">u2").reshape(meta.height, meta.width, n_ch)[:, :, :3].astype(np.float32) / 65535.0

    # ST.2084 EOTF -> normalized linear (1.0 == 203 nits)
    m1 = 2610.0 / 16384.0
    m2 = (2523.0 / 4096.0) * 128.0
    c1 = 3424.0 / 4096.0
    c2 = (2413.0 / 4096.0) * 32.0
    c3 = (2392.0 / 4096.0) * 32.0
    vp = np.power(np.clip(u16, 0.0, 1.0), 1.0 / m2)
    num = np.maximum(vp - c1, 0.0)
    den = np.maximum(c2 - c3 * vp, 1e-12)
    linear = np.power(num / den, 1.0 / m1) * (10000.0 / 203.0)
    return linear.astype(np.float32), UHDR_CG_BT_2100


def read_ultrahdr_linear(
    lib,
    path: Path,
    *,
    effect_resize: tuple[int, int] | None = None,
) -> tuple[np.ndarray, int, bytes | None]:
    jpg_bytes = path.read_bytes()
    buf = ctypes.create_string_buffer(jpg_bytes, len(jpg_bytes))
    comp = UhdrCompressedImage(
        data=ctypes.addressof(buf),
        data_sz=len(jpg_bytes),
        capacity=len(jpg_bytes),
        cg=UHDR_CG_UNSPECIFIED,
        ct=UHDR_CT_UNSPECIFIED,
        range=UHDR_CR_UNSPECIFIED,
    )
    dec = lib.uhdr_create_decoder()
    try:
        uhdr_check(lib.uhdr_dec_set_image(dec, ctypes.byref(comp)), "dec_set_image")
        uhdr_check(lib.uhdr_dec_set_out_img_format(dec, UHDR_IMG_FMT_64bppRGBAHalfFloat), "dec_set_out_img_format")
        uhdr_check(lib.uhdr_dec_set_out_color_transfer(dec, UHDR_CT_LINEAR), "dec_set_out_color_transfer")
        if effect_resize is not None:
            uhdr_check(lib.uhdr_add_effect_resize(dec, effect_resize[0], effect_resize[1]), "dec_add_effect_resize")
        uhdr_check(lib.uhdr_decode(dec), "decode")
        exif_ptr = lib.uhdr_dec_get_exif(dec)
        exif_bytes = (
            ctypes.string_at(exif_ptr.contents.data, exif_ptr.contents.data_sz)
            if exif_ptr and exif_ptr.contents.data and exif_ptr.contents.data_sz > 0
            else None
        )
        raw = lib.uhdr_get_decoded_image(dec).contents
        w, h, stride, cg = int(raw.w), int(raw.h), int(raw.stride[0]), int(raw.cg)
        arr = np.ctypeslib.as_array((ctypes.c_uint16 * (h * stride * 4)).from_address(raw.planes[0]))
        f16 = arr.view(np.float16).reshape(h, stride, 4)[:h, :w, :3].astype(np.float32)
        return np.clip(np.nan_to_num(f16), 0.0, 65504.0), cg, exif_bytes
    finally:
        lib.uhdr_release_decoder(dec)


# ==================== Linear Lanczos-3 Resampling & Target Sizing ====================

def _resize_1d_weights(src_len: int, dst_len: int, a: float = 3.0) -> tuple[np.ndarray, np.ndarray]:
    scale = src_len / dst_len
    support = a * max(scale, 1.0)
    inv_scale = 1.0 / max(scale, 1.0)
    centers = (np.arange(dst_len, dtype=np.float64) + 0.5) * scale - 0.5
    left = np.floor(centers - support).astype(np.int32)
    right = np.ceil(centers + support).astype(np.int32)
    max_taps = int(np.max(right - left + 1))
    offsets = np.arange(max_taps, dtype=np.int32)[None, :] + left[:, None]
    dist = (offsets - centers[:, None]) * inv_scale
    in_range = np.abs(dist) < a
    x = dist * np.pi
    safe_x = np.where(np.abs(x) < 1e-8, 1.0, x)
    sinc_x = np.where(np.abs(x) < 1e-8, 1.0, np.sin(safe_x) / safe_x)
    xa = x / a
    safe_xa = np.where(np.abs(xa) < 1e-8, 1.0, xa)
    sinc_xa = np.where(np.abs(xa) < 1e-8, 1.0, np.sin(safe_xa) / safe_xa)
    w = np.where(in_range, sinc_x * sinc_xa, 0.0)
    w /= np.sum(w, axis=1, keepdims=True)
    indices = np.clip(offsets, 0, src_len - 1)
    return indices, w.astype(np.float32)


def resize_linear_lanczos3(rgb: np.ndarray, target_w: int, target_h: int) -> np.ndarray:
    h, w, _ = rgb.shape
    if (w, h) == (target_w, target_h):
        return rgb
    ix, wx = _resize_1d_weights(w, target_w)
    horiz = np.zeros((h, target_w, 3), dtype=np.float32)
    for t in range(ix.shape[1]):
        horiz += rgb[:, ix[:, t], :] * wx[:, t][None, :, None]
    iy, wy = _resize_1d_weights(h, target_h)
    out = np.zeros((target_h, target_w, 3), dtype=np.float32)
    for t in range(iy.shape[1]):
        out += horiz[iy[:, t], :, :] * wy[:, t][:, None, None]
    return np.clip(out, 0.0, 65504.0).astype(np.float32)


def compute_target_size(src_w: int, src_h: int, args: argparse.Namespace) -> tuple[int, int]:
    if args.short_edge is not None:
        if args.short_edge < 16:
            raise ValueError("--short-edge must be >= 16")
        if src_w <= src_h:
            w = args.short_edge
            h = max(16, int(round(w * src_h / src_w)))
        else:
            h = args.short_edge
            w = max(16, int(round(h * src_w / src_h)))
        return w, h

    if args.long_edge is not None:
        if args.long_edge < 16:
            raise ValueError("--long-edge must be >= 16")
        if src_w >= src_h:
            w = args.long_edge
            h = max(16, int(round(w * src_h / src_w)))
        else:
            h = args.long_edge
            w = max(16, int(round(h * src_w / src_h)))
        return w, h

    if args.scale is not None:
        if args.scale <= 0.0:
            raise ValueError("--scale must be > 0")
        return max(16, int(round(src_w * args.scale))), max(16, int(round(src_h * args.scale)))

    if args.width is not None and args.width < 16:
        raise ValueError("--width must be >= 16")
    if args.height is not None and args.height < 16:
        raise ValueError("--height must be >= 16")

    if args.width is not None and args.height is not None:
        if not args.stretch:
            src_aspect = src_w / src_h
            req_aspect = args.width / args.height
            if abs(req_aspect / src_aspect - 1.0) > 0.01:
                short_target = min(args.width, args.height)
                if src_w <= src_h:
                    return short_target, max(16, int(round(short_target * src_h / src_w)))
                return max(16, int(round(short_target * src_w / src_h))), short_target
        return args.width, args.height

    if args.width is not None:
        return args.width, max(16, int(round(args.width * src_h / src_w)))
    if args.height is not None:
        return max(16, int(round(args.height * src_w / src_h))), args.height
    return src_w, src_h


# ==================== Ultra HDR Encoding & Verification ====================

def bt2020_to_bt709_linear(rgb: np.ndarray) -> np.ndarray:
    mat = np.array([
        [1.6604910, -0.5876411, -0.0728499],
        [-0.1245505, 1.1328999, -0.0083494],
        [-0.0181508, -0.1005789, 1.1187297],
    ], dtype=np.float32)
    return rgb @ mat.T


def linear_to_srgb8(rgb_709: np.ndarray) -> np.ndarray:
    v = np.clip(rgb_709, 0.0, 1.0)
    s = np.where(v <= 0.0031308, v * 12.92, 1.055 * np.power(np.maximum(v, 0.0), 1.0 / 2.4) - 0.055)
    return np.clip(np.rint(s * 255.0), 0, 255).astype(np.uint8)


def encode_ultrahdr_from_linear(
    lib,
    rgb_linear: np.ndarray,
    cg: int,
    out_path: Path,
    *,
    quality: int = 95,
    gainmap_scale: int = 1,
    mono_gainmap: bool = False,
    max_boost: float = 16.0,
    exif_bytes: bytes | None = None,
) -> None:
    h, w, _ = rgb_linear.shape
    rgba_f16 = np.ones((h, w, 4), dtype=np.float16)
    rgba_f16[:, :, :3] = rgb_linear.astype(np.float16)
    rgba_f16 = np.ascontiguousarray(rgba_f16)

    rgb_709 = bt2020_to_bt709_linear(rgb_linear) if cg == UHDR_CG_BT_2100 else rgb_linear
    sdr_rgba = np.full((h, w, 4), 255, dtype=np.uint8)
    sdr_rgba[:, :, :3] = linear_to_srgb8(rgb_709)
    sdr_rgba = np.ascontiguousarray(sdr_rgba)

    hdr_raw = UhdrRawImage(
        fmt=UHDR_IMG_FMT_64bppRGBAHalfFloat,
        cg=cg,
        ct=UHDR_CT_LINEAR,
        range=UHDR_CR_FULL_RANGE,
        w=w,
        h=h,
        planes=(rgba_f16.ctypes.data, 0, 0),
        stride=(w, 0, 0),
    )
    sdr_raw = UhdrRawImage(
        fmt=UHDR_IMG_FMT_32bppRGBA8888,
        cg=UHDR_CG_BT_709,
        ct=UHDR_CT_SRGB,
        range=UHDR_CR_FULL_RANGE,
        w=w,
        h=h,
        planes=(sdr_rgba.ctypes.data, 0, 0),
        stride=(w, 0, 0),
    )

    enc = lib.uhdr_create_encoder()
    try:
        uhdr_check(lib.uhdr_enc_set_raw_image(enc, ctypes.byref(hdr_raw), UHDR_HDR_IMG), "set_hdr_image")
        uhdr_check(lib.uhdr_enc_set_raw_image(enc, ctypes.byref(sdr_raw), UHDR_SDR_IMG), "set_sdr_image")
        if exif_bytes:
            exif_buf = ctypes.create_string_buffer(exif_bytes, len(exif_bytes))
            exif_blk = UhdrMemBlock(
                data=ctypes.addressof(exif_buf),
                data_sz=len(exif_bytes),
                capacity=len(exif_bytes),
            )
            uhdr_check(lib.uhdr_enc_set_exif_data(enc, ctypes.byref(exif_blk)), "set_exif")
        uhdr_check(lib.uhdr_enc_set_quality(enc, quality, UHDR_BASE_IMG), "set_quality_base")
        uhdr_check(lib.uhdr_enc_set_quality(enc, quality, UHDR_GAIN_MAP_IMG), "set_quality_gainmap")
        uhdr_check(lib.uhdr_enc_set_gainmap_scale_factor(enc, max(1, min(128, gainmap_scale))), "set_gm_scale")
        uhdr_check(lib.uhdr_enc_set_using_multi_channel_gainmap(enc, 0 if mono_gainmap else 1), "set_mc_gm")
        uhdr_check(lib.uhdr_enc_set_min_max_content_boost(enc, 1.0, max_boost), "set_boost")
        uhdr_check(lib.uhdr_enc_set_output_format(enc, UHDR_CODEC_JPG), "set_output_format")
        uhdr_check(lib.uhdr_encode(enc), "encode")
        stream = lib.uhdr_get_encoded_stream(enc).contents
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_bytes(ctypes.string_at(stream.data, stream.data_sz))
    finally:
        lib.uhdr_release_encoder(enc)


def probe_file(lib, path: Path) -> dict:
    ext = path.suffix.lower()
    size_bytes = path.stat().st_size
    if ext in {".jpg", ".jpeg"}:
        data = path.read_bytes()
        buf = ctypes.create_string_buffer(data, len(data))
        is_uhdr = bool(lib.is_uhdr_image(buf, len(data)))
        if not is_uhdr:
            return {"file": str(path), "format": "jpeg", "is_uhdr": False, "bytes": size_bytes}
        comp = UhdrCompressedImage(
            data=ctypes.addressof(buf), data_sz=len(data), capacity=len(data),
            cg=UHDR_CG_UNSPECIFIED, ct=UHDR_CT_UNSPECIFIED, range=UHDR_CR_UNSPECIFIED,
        )
        dec = lib.uhdr_create_decoder()
        try:
            uhdr_check(lib.uhdr_dec_set_image(dec, ctypes.byref(comp)), "probe_set_image")
            uhdr_check(lib.uhdr_dec_probe(dec), "probe")
            w = lib.uhdr_dec_get_image_width(dec)
            h = lib.uhdr_dec_get_image_height(dec)
            gw = lib.uhdr_dec_get_gainmap_width(dec)
            gh = lib.uhdr_dec_get_gainmap_height(dec)
            meta = lib.uhdr_dec_get_gainmap_metadata(dec).contents
            exif_ptr = lib.uhdr_dec_get_exif(dec)
            exif_sz = int(exif_ptr.contents.data_sz) if exif_ptr else 0
            return {
                "file": str(path),
                "format": "ultrahdr_jpeg",
                "is_uhdr": True,
                "width": w,
                "height": h,
                "gainmap_width": gw,
                "gainmap_height": gh,
                "min_boost": [round(float(x), 4) for x in meta.min_content_boost],
                "max_boost": [round(float(x), 4) for x in meta.max_content_boost],
                "gamma": [round(float(x), 4) for x in meta.gamma],
                "hdr_capacity": [round(float(meta.hdr_capacity_min), 4), round(float(meta.hdr_capacity_max), 4)],
                "exif_bytes": exif_sz,
                "bytes": size_bytes,
            }
        finally:
            lib.uhdr_release_decoder(dec)

    if ext == ".png":
        meta = parse_png(path)
        return {
            "file": str(path),
            "format": "png",
            "width": meta.width,
            "height": meta.height,
            "bit_depth": meta.bit_depth,
            "color_type": meta.color_type,
            "cicp": list(meta.cicp) if meta.cicp else None,
            "max_cll_nits": meta.max_cll_nits,
            "max_fall_nits": meta.max_fall_nits,
            "bytes": size_bytes,
        }

    if ext == ".exr":
        hdr = parse_exr_header(path.read_bytes(), path)
        return {
            "file": str(path),
            "format": "exr",
            "width": hdr.width,
            "height": hdr.height,
            "compression": hdr.compression,
            "channels": [{"name": n, "pixel_type": pt} for n, pt in hdr.channels],
            "bytes": size_bytes,
        }

    raise ValueError(f"Unsupported extension: {path}")


# ==================== CLI Entrypoints ====================

def cmd_probe(args: argparse.Namespace) -> int:
    target = Path(args.input).resolve()
    if not target.exists():
        raise FileNotFoundError(f"Input not found: {target}")
    is_dir = target.is_dir()
    files = sorted(p for p in target.iterdir() if p.is_file() and p.suffix.lower() in SUPPORTED_EXTS) if is_dir else [target]
    if not files:
        raise FileNotFoundError(f"No supported image files found in {target}")

    dll = find_uhdr_dll(args.uhdr_dll, target)
    lib = load_uhdr(dll)
    results: list[dict] = []
    errors = 0
    for f in files:
        try:
            results.append(probe_file(lib, f))
        except Exception as exc:
            if not is_dir:
                raise
            errors += 1
            print(f"[error] {f.name}: {exc}", file=sys.stderr)
    if not results:
        raise RuntimeError(f"All {len(files)} file(s) failed during probe in {target}")

    if args.json:
        print(json.dumps(results if is_dir else results[0], ensure_ascii=False, indent=2))
        return 1 if errors else 0

    for item in results:
        fmt = item["format"]
        name = Path(item["file"]).name
        if fmt == "ultrahdr_jpeg":
            print(
                f"{name}: Ultra HDR {item['width']}x{item['height']} | gainmap {item['gainmap_width']}x{item['gainmap_height']} | "
                f"boost={item['min_boost'][0]}..{item['max_boost'][0]} | cap={item['hdr_capacity']} | {item['bytes'] // 1024} KB"
            )
        elif fmt == "png":
            print(
                f"{name}: PNG {item['width']}x{item['height']} {item['bit_depth']}bit ct={item['color_type']} "
                f"cICP={item['cicp']} MaxCLL={item['max_cll_nits']} | {item['bytes'] // 1024} KB"
            )
        elif fmt == "exr":
            chs = ",".join(c["name"] for c in item["channels"])
            print(f"{name}: EXR {item['width']}x{item['height']} comp={item['compression']} ch=[{chs}] | {item['bytes'] // 1024} KB")
        else:
            print(f"{name}: {fmt} | {item['bytes'] // 1024} KB")
    return 1 if errors else 0


def convert_single(lib, src: Path, dst: Path, args: argparse.Namespace) -> dict:
    if not (1 <= args.quality <= 100):
        raise ValueError("--quality must be in 1..100")
    if not (1 <= args.gainmap_scale <= 128):
        raise ValueError("--gainmap-scale must be in 1..128")
    if src.resolve() == dst.resolve():
        if not args.overwrite:
            raise FileExistsError(f"Refusing to overwrite source without --overwrite: {dst}")
        if src.suffix.lower() not in {".jpg", ".jpeg"}:
            raise ValueError(f"Refusing to overwrite non-JPEG source in-place: {src}")

    ext = src.suffix.lower()
    exif_bytes: bytes | None = None
    if ext == ".exr":
        if args.method == "uhdr-fast":
            print("[note] --method uhdr-fast only applies to Ultra HDR JPEG; using lanczos3", file=sys.stderr)
        rgb, cg = read_uncompressed_half_exr(src)
        src_h, src_w = rgb.shape[:2]
        dst_w, dst_h = compute_target_size(src_w, src_h, args)
        scaled = resize_linear_lanczos3(rgb, dst_w, dst_h)
    elif ext == ".png":
        if args.method == "uhdr-fast":
            print("[note] --method uhdr-fast only applies to Ultra HDR JPEG; using lanczos3", file=sys.stderr)
        rgb, cg = read_hdr_pq_png(src)
        src_h, src_w = rgb.shape[:2]
        dst_w, dst_h = compute_target_size(src_w, src_h, args)
        scaled = resize_linear_lanczos3(rgb, dst_w, dst_h)
    elif ext in {".jpg", ".jpeg"}:
        info = probe_file(lib, src)
        if not info.get("is_uhdr"):
            raise ValueError(f"Input JPEG is not an Ultra HDR image: {src}")
        src_w, src_h = info["width"], info["height"]
        dst_w, dst_h = compute_target_size(src_w, src_h, args)
        if args.method == "uhdr-fast" and (dst_w, dst_h) != (src_w, src_h):
            scaled, cg, exif_bytes = read_ultrahdr_linear(lib, src, effect_resize=(dst_w, dst_h))
        else:
            rgb, cg, exif_bytes = read_ultrahdr_linear(lib, src)
            scaled = resize_linear_lanczos3(rgb, dst_w, dst_h)
    else:
        raise ValueError(f"Unsupported input format: {src}")

    encode_ultrahdr_from_linear(
        lib,
        scaled,
        cg,
        dst,
        quality=args.quality,
        gainmap_scale=args.gainmap_scale,
        mono_gainmap=args.mono_gainmap,
        max_boost=args.max_boost,
        exif_bytes=exif_bytes,
    )
    verified = probe_file(lib, dst)
    if not verified.get("is_uhdr"):
        raise RuntimeError(f"Post-encode check failed (is_uhdr=False): {dst}")
    verified["source"] = str(src)
    verified["source_size"] = f"{src_w}x{src_h}"
    verified["gamut"] = GAMUT_NAMES.get(cg, str(cg))
    return verified


def cmd_convert(args: argparse.Namespace) -> int:
    src = Path(args.input).resolve()
    if not src.exists():
        raise FileNotFoundError(f"Input not found: {src}")

    dll = find_uhdr_dll(args.uhdr_dll, src)
    lib = load_uhdr(dll)

    if src.is_dir():
        out_dir = Path(args.output).resolve() if args.output else (src / "ultrahdr_scaled")
        out_dir.mkdir(parents=True, exist_ok=True)
        files = sorted(p for p in src.iterdir() if p.is_file() and p.suffix.lower() in SUPPORTED_EXTS)
        if not files:
            raise FileNotFoundError(f"No supported image files found in {src}")
        errors = 0
        for f in files:
            dst = out_dir / f"{f.stem}_ultrahdr.jpg"
            try:
                res = convert_single(lib, f, dst, args)
                print(
                    f"[ok] {f.name} ({res['source_size']}) -> {dst.name} "
                    f"({res['width']}x{res['height']}, gm={res['gainmap_width']}x{res['gainmap_height']}, "
                    f"boost={res['min_boost'][0]}..{res['max_boost'][0]}, {res['bytes'] // 1024} KB)"
                )
            except Exception as exc:
                errors += 1
                print(f"[error] {f.name}: {exc}", file=sys.stderr)
        return 1 if errors else 0

    if not src.is_file():
        raise FileNotFoundError(f"Input file not found: {src}")

    if args.output:
        out_path = Path(args.output).resolve()
        dst = (out_path / f"{src.stem}_ultrahdr.jpg") if out_path.is_dir() else out_path
    else:
        dst = src.with_name(f"{src.stem}_scaled_ultrahdr.jpg")

    res = convert_single(lib, src, dst, args)
    print(
        f"[ok] {src.name} ({res['source_size']}, {res['gamut']}) -> {dst} "
        f"({res['width']}x{res['height']}, gm={res['gainmap_width']}x{res['gainmap_height']}, "
        f"boost={res['min_boost'][0]}..{res['max_boost'][0]}, {res['bytes'] // 1024} KB)"
    )
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Ultra HDR probe/resize/convert CLI powered by uhdr.dll.")
    parser.add_argument("--uhdr-dll", type=Path, default=None, help="Explicit path to uhdr.dll")
    sub = parser.add_subparsers(dest="command", required=True)

    p_probe = sub.add_parser("probe", help="Inspect EXR / PQ PNG / Ultra HDR JPEG metadata")
    p_probe.add_argument("--uhdr-dll", type=Path, default=argparse.SUPPRESS, help="Explicit path to uhdr.dll")
    p_probe.add_argument("input", help="Image file or directory")
    p_probe.add_argument("--json", action="store_true", help="Output JSON")
    p_probe.set_defaults(func=cmd_probe)

    p_conv = sub.add_parser("convert", help="Resize/convert EXR, PQ PNG, or Ultra HDR JPEG to Ultra HDR JPEG")
    p_conv.add_argument("--uhdr-dll", type=Path, default=argparse.SUPPRESS, help="Explicit path to uhdr.dll")
    p_conv.add_argument("input", help="Input image file or directory")
    p_conv.add_argument("-o", "--output", default=None, help="Output file (for single file) or directory (for batch)")

    size_grp = p_conv.add_argument_group("target size (precedence: short-edge > long-edge > scale > width/height)")
    size_grp.add_argument("--short-edge", type=int, default=None, help="Scale preserving aspect ratio so min(w,h) == N")
    size_grp.add_argument("--long-edge", type=int, default=None, help="Scale preserving aspect ratio so max(w,h) == N")
    size_grp.add_argument("--scale", type=float, default=None, help="Uniform scale factor (e.g. 0.5)")
    size_grp.add_argument("--width", type=int, default=None, help="Target width (>= 16); with --height fits short side unless --stretch")
    size_grp.add_argument("--height", type=int, default=None, help="Target height (>= 16); with --width fits short side unless --stretch")
    size_grp.add_argument("--stretch", action="store_true", help="Allow aspect-ratio stretching when both --width and --height are given")

    enc_grp = p_conv.add_argument_group("encoding")
    enc_grp.add_argument("--method", choices=("lanczos3", "uhdr-fast"), default="lanczos3", help="Resize method (default: lanczos3)")
    enc_grp.add_argument("--quality", type=int, default=95, help="JPEG quality 1..100 (default: 95)")
    enc_grp.add_argument("--gainmap-scale", type=int, default=1, help="Gain map downscale factor 1..128 (default: 1)")
    enc_grp.add_argument("--mono-gainmap", action="store_true", help="Use single-channel monochrome gain map")
    enc_grp.add_argument("--max-boost", type=float, default=16.0, help="Recommended max content boost (default: 16.0)")
    enc_grp.add_argument("--overwrite", action="store_true", help="Allow overwriting input file in-place")
    p_conv.set_defaults(func=cmd_convert)
    return parser


def main() -> int:
    parser = build_parser()
    args = parser.parse_args()
    return args.func(args)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
