# Recorder IPC (v6)

The scripting interface is the IPC itself; there is no command-line wrapper to keep in sync.
Protocol version 6 defines string option kinds (`"int"|"float"|"bool"|"string"|"dict"`), explicit
`CatalogResult` / `ProgressSnapshot` / `RpcError` wire models, and validates `ioBufferMb` within
`0..512` (`IoBufferMbRange`). Semantic checks of a `start` request run on the game thread;
failures arrive through `state.error`.

## Transport

- Named pipe: `\\.\pipe\gakumas-record` (byte mode, duplex, local machine only).
- Framing: one message = **4-byte little-endian payload length** followed by one **UTF-8 JSON**
  document. There is no newline delimiter.
- One connection carries any number of requests; a subscribed connection also receives events.
- At most 8 connections are served at once; a further client sees `ERROR_PIPE_BUSY` and retries.
- A request that never completes its frame (a half message) is dropped after 5 s, closing that
  connection instead of parking its thread.
- The hook must be loaded (the game is running). `start` requires an active Live scene; `stop` is
  accepted anywhere and dropped outside Live.

## Messages

**Client → server**

```json
{"id": 1, "method": "state"}
{"id": 2, "method": "start", "params": { "...": "..." }}
{"id": 3, "method": "subscribe", "params": {"events": ["state", "progress"], "intervalMs": 100}}
```

**Server → client** — every message has a `type`:

```json
{"type": "response", "id": 1, "result": { "...": "..." }}
{"type": "response", "id": 2, "error": {"code": "badRequest", "message": "fps out of range"}}

{"type": "event", "event": "state", "seq": 7, "state": { "...": "..." }}
{"type": "event", "event": "progress", "seq": 8,
 "progress": {"frames": 735, "encodeFps": 59.8, "wallSeconds": 12.3, "contentSeconds": 12.1,
              "bytesWritten": 148776192, "droppedFrames": 0, "writeErrors": 0}}
{"type": "event", "event": "heartbeat", "seq": 9, "ts": 1710000000000}
```

`id` is echoed on responses; `seq` is per-connection monotonic. A reader dispatches on `type`.

A client may give up on a request (its own deadline) without closing the connection: responses are
matched by `id`, so a late answer to an abandoned request can be discarded instead of being mistaken
for the next response.

`error.code` is stable and meant for branching; `error.message` is for display. Codes:
`badRequest` (malformed frame/payload), `unknownMethod`, `tooManySubscribers`,
`internalError`.

## Methods

| method | params | result |
|---|---|---|
| `hello` | – | `{"protocol":6,"features":["push"],"gameDir":"…","pid":1234,"state":{…}}` |
| `catalog` | – | `{"ready":bool,"source":"…","encoders":[…],"containers":[…],"fpsRange":[30,240]}` |
| `start` | `StartRequest` | `{"queued":true}` |
| `stop` | – | `{"queued":true}` |
| `state` | – | `StateSnapshot` |
| `ping` | – | `{"ok":true}` |
| `subscribe` | `{"events":["state","progress"],"intervalMs":100}` | `{"subscribed":true,"seq":0,"intervalMs":100}` |
| `unsubscribe` | – | `{"subscribed":false}` |

Callers should compare `hello.protocol` (`6`) with their own version and refuse to proceed on a
mismatch: the DLL and the frontend ship together, so a mismatch means a stale install.

`catalog` returns a `CatalogResult` **snapshot**, not a live probe: the recorder core probes encoders
asynchronously on a worker thread and publishes the result. While `ready` is `false` the payload has
`"ready": false` and empty `encoders`, and the caller retries (poll at ~1s intervals until ready). Once ready, `source` identifies the catalog origin (e.g. `"probe"` or `"mock"`), and
each option under `encoders[].options[]` carries `"kind": "int" | "float" | "bool" | "string" | "dict"`
instead of raw FFmpeg integers. The response can be tens of kilobytes because it carries every AVOption table.

The probe builds its own D3D11 device on the adapter the game renders on (captured from Unity's
device creation) so `cuda444` is right from the first response; when that adapter is unknown it uses
the CUDA adapter, then the default one. The catalog is final: there is no re-probe when the game
enters Live.

The server returns every encoder the probe accepted; clients targeting standard codecs typically keep only H.264 / H.265 / AV1 /
FFV1, while a raw caller may see extra families (the mock fixture contains VP9).

## Push

`subscribe` switches the connection into push mode. Note: the `events` array parameter currently validates only that `"state"` is listed; the server does **not** filter events by that list and delivers `state`, `progress`, and `heartbeat` as described below. The server sends:

- **`state`** — the complete `StateSnapshot`, emitted when a structural field changes
  (`recording`, `pending`, `live`, `path`, `error`, `convert`, `session`, output size, look) and
  once right after subscribing. Idempotent: a slow reader can drop intermediate events safely.
- **`progress`** (`ProgressSnapshot`) — `frames`, `encodeFps`, `wallSeconds`, `contentSeconds`,
  `bytesWritten`, `droppedFrames`, `writeErrors`, once per `intervalMs` while a session runs
  (`recording` or `pending`); `intervalMs` is clamped to `20..5000` (default `250`, e.g. `100` ms for
  interactive progress). The numbers are the newest published snapshot, so a 100 ms subscriber receives an
  event every 100 ms even when consecutive game snapshots repeat.
- **`heartbeat`** — every 5 s when nothing else was sent; keeps idle connections detectable. A
  client that receives nothing for ~15 s should treat the connection as dead and reconnect: a
  request timeout cannot catch a subscription that silently stopped delivering events.

`unsubscribe` or closing the connection ends the stream. Events and responses share the pipe, so
their order is well-defined per connection. There is one subscription per connection; calling
`subscribe` again only updates `intervalMs`.

Events are sent from the connection's own thread, between request reads, so the game thread never
touches the pipe and a subscriber cannot stall the recorder.

## `start` payload

```json
{
  "settings": {
    "encoder": "hevc_nvenc",
    "pixelFormat": "yuv444p",
    "container": "mp4",
    "outWidth": 2560,
    "outHeight": 1440,
    "avOptions": "preset=p7;tune=hq",
    "movflags": "",
    "ioBufferMb": 32,
    "hdr": false,
    "colorRange": 1,
    "hdrPaperWhiteNits": 203.0,
    "hdrMaxNits": 4000.0,
    "hdrRollOff": true,
    "hdrClli": false,
    "path": "D:\\recordings\\live_20261111_012345.mp4"
  },
  "live": {
    "fps": 60,
    "fullSong": false,
    "look": {"expandMode": 1, "supersample": 4.0, "sweatLevel": 0, "targetShortEdge": 0}
  }
}
```

> Note: `+faststart` applies to `mp4` only and is mutually exclusive with `ioBufferMb` buffering; keep `"movflags": ""` when using `ioBufferMb > 0` (or when `container` is `"matroska"`). Except for `settings.encoder` and `settings.path`, all other fields are optional and fall back to the defaults below.

| field | default | notes |
|---|---|---|
| `settings.encoder` | required | must exist in `catalog` |
| `settings.pixelFormat` | `""` | empty = encoder default; otherwise one of `yuv420p`, `yuv422p`, `yuv444p`, `yuv420p10le`, `yuv422p10le`, `yuv444p10le` (software encoders check `pixelFormatMask`; runtime hardware encoders report `pixelFormatMask = 0` and validate via `supports8Bit` / `supports10Bit` / `cuda444`) |
| `settings.container` | `"mp4"` | `mp4`, `matroska`, `mkv` |
| `settings.outWidth` / `outHeight` | `0` | `0`/`0` = capture size; otherwise 16..8192 (engine rounds to even, keeps aspect) |
| `settings.avOptions` | `""` | `key=value;key=value`; bad names/values fail when the encoder opens |
| `settings.movflags` | `""` | muxer flags, e.g. `+faststart` |
| `settings.ioBufferMb` | `0` | 0 = default; valid range `0..512` (`IoBufferMbRange` on out-of-range) |
| `settings.hdr` | `false` | `true` enables HDR10 (Rec.2020 + ST.2084 PQ); requires a 10-bit HEVC/AV1 encoder (`supports10Bit`, non-`h264`) and a 10-bit pixel format |
| `settings.colorRange` | `1` | `0` = limited (TV), `1` = full (PC); SDR sessions always resolve to full range |
| `settings.hdrPaperWhiteNits` | `203.0` | SDR diffuse-white reference level in nits (`50.0`..`500.0`) |
| `settings.hdrMaxNits` | `4000.0` | HDR peak / BT.2390 EETF target luminance in nits (`hdrPaperWhiteNits`..`10000.0`) |
| `settings.hdrRollOff` | `true` | enables post-BT.2020 BT.2390 EETF highlight roll-off toward `hdrMaxNits` (`false` bypasses roll-off) |
| `settings.hdrClli` | `false` | requests `CLLI` metadata emission alongside `MDCV` when supported |
| `settings.path` | required | exact output path; the hook does not create the directory |
| `live.fps` | `60` | 30..240 |
| `live.fullSong` | `false` | |
| `live.look.expandMode` | `-1` | `-1` keep current, `0` original, `1` fill, `2` 16:9, `3` 21:9 |
| `live.look.supersample` | `0.0` | `0` keep current, otherwise 1..16 |
| `live.look.targetShortEdge` | `0` | `0` keep; otherwise 128..16384. Temporarily pins the Live RT shorter edge (longer edge follows the scene aspect) for this session only: never saved, restored on stop, dropped on Live exit. Wins over `supersample` when both are set, without rewriting `state.look.supersample`. |
| `live.look.sweatLevel` | `-1` | `-1` keep current, `0` original (natural sweat), `1` suppress face sheen, `2` full removal (no sweat) |

`start` is **fully asynchronous**: the server only parses the payload and queues it. Every
semantic check — Live state, `recording already active`, encoder / pixel format / container against
the published catalog, `ioBufferMb` range (`0..512`), HDR10 encoder/10-bit format/`colorRange`/nits
constraints, fps and output-size ranges, path, look values — runs on the game thread when the request
is consumed, and a rejection arrives as a non-empty `state.error` while the request is dropped.
`ValidateStartRequest` enforces the same rules on the client/mock side (`StartRequestError`, including
`IoBufferMbRange`). AVOption validity, driver support and muxer compatibility are only known when the
encoder opens; those errors arrive the same way.

`{"queued":true}` therefore means "delivered to the game thread", not "accepted". Wait for a
`state` event with `recording: true`, or for `state.error` to become non-empty.

A failed start is reported, never hidden: the hook does not substitute another encoder, pixel format
or container. Asking for an unavailable hardware encoder fails with its status in `state.error`, and
the user picks another encoder (Live can be replayed; a silently different file cannot be undone).

A session stops automatically 0.5 s before the timeline reports its end: that boundary is where the
closing transition starts, so the tail margin trades the last half second of a full-song take for a
recording without the fade. `state.durationSeconds` still reports the full song length.

## `state` fields

```json
{
  "recording": true, "pending": false, "live": true, "phase": "recording",
  "path": "D:\\recordings\\live_20261111_012345.mkv",
  "wallSeconds": 12.3, "contentSeconds": 12.1, "durationSeconds": 180.0,
  "encodeFps": 59.8, "frames": 735,
  "width": 2560, "height": 1440, "targetFps": 60,
  "bytesWritten": 148776192, "droppedFrames": 0, "writeErrors": 0,
  "error": "",
  "convert": "gpu",
  "actualPixelFormat": "yuv444p16le",
  "session": {"encoder": "hevc_nvenc", "pixelFormat": "yuv444p", "container": "matroska",
              "avOptions": "preset=p7", "hdr": false, "colorRange": 1},
  "look": {"valid": true, "expandMode": 1, "supersample": 4.0, "sweatLevel": 0,
           "sourceWidth": 1920, "sourceHeight": 1080, "fillAspect": 1.7778}
}
```

- `look.fillAspect`: client/window aspect used by the Fill viewport; clients use it to predict the
  render target for a pending `expandMode` before the hook rebuilds it. `0` = unknown. `look.supersample` reflects the user's persisted config even while `targetShortEdge` overrides the active RT dimensions (`sourceWidth` × `sourceHeight`).

- `pending`: a start request was accepted and the frame pipeline is not ready yet.
- `phase`: `idle`, `waitingTarget` (a presentation override is rebuilding the render target),
  `openingEncoder` (the encoder is opening; `pending` is true here) or `recording`. Clients should
  show it: a start that waits a frame or more is otherwise indistinguishable from a dead button.
- `wallSeconds` / `contentSeconds`: wall clock vs. timeline time; `durationSeconds` is -1 when
  unknown.
- `error`: last start/stop failure; cleared when a new start request is accepted. AVOption errors
  (multi-line FFmpeg log) appear here.
- `convert`: actual conversion path while recording — `gpu` (D3D11/CUDA zero-copy), `nv12`
  (CPU 4:2:0 8-bit readback), `p010` (CPU 4:2:0 10-bit readback), `yuv444` (CPU 4:4:4 planar
  readback), or `rgba` (CPU RGBA readback fallback when GPU conversion is unavailable or full chroma
  needs software conversion). Clients should surface a warning when a session falls back to `rgba`.
- `bytesWritten`: muxer output so far (includes container overhead); `0` when idle. `path` retains the last recording's output path after stopping (until the next `start` is accepted).
- `droppedFrames` / `writeErrors`: encoder submit failures and muxer write failures.
- `actualPixelFormat`: the format the encoder actually opened with after remaps (10-bit 4:4:4
  becomes `yuv444p16le` on NVENC); empty when idle.
- `session`: the settings of the running session (`encoder`, `pixelFormat`, `container`,
  `avOptions`, `hdr`, `colorRange`); `avOptions` is the requested text (FFmpeg may still remap
  individual options); string fields are empty when idle, and `hdr` / `colorRange` reset to
  `false` / `1`.

## Examples

### Python (bundled helper)

`scripts/record_ipc.py` (under `<skill_dir>/scripts/`) is a small transport with three commands (`call`, `watch`, `record`); it does not know recorder-specific
flags:

```powershell
python "<skill_dir>/scripts/record_ipc.py" call hello
python "<skill_dir>/scripts/record_ipc.py" call state
python "<skill_dir>/scripts/record_ipc.py" call catalog --summary --timeout 20
python "<skill_dir>/scripts/record_ipc.py" call catalog --encoder hevc_nvenc --timeout 20 --pretty
python "<skill_dir>/scripts/record_ipc.py" call stop
python "<skill_dir>/scripts/record_ipc.py" call start --params @start.json
python "<skill_dir>/scripts/record_ipc.py" call start --params '{"settings":{...},"live":{...}}'
python "<skill_dir>/scripts/record_ipc.py" watch --interval 100                  # prints events as JSON lines
python "<skill_dir>/scripts/record_ipc.py" watch --until-idle --interval 100     # stops when an active session returns to idle (or exits 1 on error)
python "<skill_dir>/scripts/record_ipc.py" record --params @start.json           # single-connection subscribe -> baseline -> start -> wait until idle/error
```

`--params` takes `@file.json` or inline JSON; `--envelope` prints the whole response, `--pretty`
indents. For `catalog`, `--summary` drops per-encoder `options[]` tables and `--encoder <name>`
filters to one encoder. For `watch`, `--duration <sec>`, `--max-events <N>`, and `--until-idle`
bound execution; `--pipe` works before or after the subcommand. `record` subscribes, drains the
initial `state` snapshot for an exact baseline `seq`, sends `start` via `call_subscribed` on the
same pipe, prints JSON lines (unless `--quiet`), and exits `1` on `state.error` or `0` on clean
stop. Errors go to stderr with exit code 1.
`catalog` may answer `{"ready":false}` until the background probe lands — poll it a few times before
treating the result as final.

Subscribe from your own code:

```python
import sys, time
sys.path.insert(0, r"<skill_dir>\scripts")
from record_ipc import Client

client = Client(timeout=10)
try:
    client.subscribe(100)
    baseline_seq = 0
    while True:
        frame = client.read_frame(10)
        if frame.get("event") == "state":
            baseline_seq = int(frame.get("seq") or 0)
            break
    _, buffered = client.call_subscribed("start", {
        "settings": {"encoder": "hevc_nvenc", "pixelFormat": "yuv420p", "container": "mp4",
                     "path": r"D:\recordings\live_test.mp4"},
        "live": {"fps": 60, "fullSong": False,
                 "look": {"expandMode": -1, "supersample": 0.0, "sweatLevel": -1}},
    })
    pending = list(buffered)
    while True:
        frame = pending.pop(0) if pending else client.read_frame(10)
        if int(frame.get("seq") or 0) <= baseline_seq:
            continue
        if frame.get("event") == "state" and frame["state"]["error"]:
            raise SystemExit(frame["state"]["error"])
        if frame.get("event") == "state" and frame["state"]["recording"]:
            break
    _, stop_buf = client.call_subscribed("stop")
    pending.extend(stop_buf)
    while True:
        frame = pending.pop(0) if pending else client.read_frame(10)
        if frame.get("event") == "state" and frame["state"]["error"]:
            raise SystemExit(frame["state"]["error"])
        if frame.get("event") == "state" and frame["state"]["phase"] == "idle":
            break
finally:
    client.close()
```

## Output paths

The protocol takes an absolute `path`; the hook only writes it. Recommended output path convention:

- directory: `<gameDir>_GkmSuite\recordings` (`gameDir` from `hello` already ends with `\`), or a directory you choose,
- name: `live_YYYYMMDD_HHMMSS.<mp4|mkv>`, with `_2`, `_3`, … when that second is already taken.

`gameDir` comes from `hello`; `record_ipc.py` does not build paths for you.
