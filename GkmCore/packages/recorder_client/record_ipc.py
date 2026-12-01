#!/usr/bin/env python3
"""Thin transport for the gakumas recorder IPC (protocol v6).

The protocol is a 4-byte little-endian length followed by one UTF-8 JSON document, over
`\\\\.\\pipe\\gakumas-record` (or a custom `--pipe`). There are no recorder-specific flags here:
you send a method name and the method's `params` exactly as documented in `IPC.md` and the server
validates them.

    python record_ipc.py call hello
    python record_ipc.py call state
    python record_ipc.py call catalog --timeout 20
    python record_ipc.py call start --params @start.json
    python record_ipc.py call start --params '{"settings":{...},"live":{...}}'
    python record_ipc.py watch              # subscribe and print events as JSON lines

Exit codes: 0 = ok, 1 = IPC/error/timeout, 2 = usage error.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import struct
import sys
import threading
import time

PIPE_NAME = r"\\.\pipe\gakumas-record"
PROTOCOL_VERSION = 6
MAX_MESSAGE_BYTES = 16 * 1024 * 1024
DEFAULT_TIMEOUT = 5.0


def normalize_pipe_name(pipe_name: str | None) -> str:
    if not pipe_name:
        return PIPE_NAME
    if pipe_name.startswith(r"\\.\pipe\\") or pipe_name.startswith("\\\\.\\pipe\\"):
        return pipe_name
    return rf"\\.\pipe\{pipe_name}"


def _format_rpc_error(error) -> str:
    if isinstance(error, dict):
        code = error.get("code") or ""
        message = error.get("message") or ""
        if code and message:
            return f"{code}: {message}"
        return message or code or "IPC error"
    return str(error)


class IpcError(RuntimeError):
    """The server returned an error response, or the pipe failed."""


class IpcTimeout(IpcError):
    """No response/event arrived before the deadline; the connection is closed."""


def _read_exact(pipe, size: int) -> bytes:
    chunks = []
    remaining = size
    while remaining:
        chunk = pipe.read(remaining)
        if not chunk:
            raise IpcError("pipe closed while reading")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def _cancel_thread_io(thread_id: int) -> None:
    """Unblock a worker stuck in a synchronous pipe read (Windows only)."""
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenThread.restype = ctypes.c_void_p
    kernel32.OpenThread.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    kernel32.CancelSynchronousIo.argtypes = [ctypes.c_void_p]
    kernel32.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = kernel32.OpenThread(0x0001, 0, thread_id)  # THREAD_TERMINATE
    if not handle:
        return
    try:
        kernel32.CancelSynchronousIo(handle)
    finally:
        kernel32.CloseHandle(handle)


class Client:
    def __init__(self, pipe_name: str = PIPE_NAME, timeout: float = DEFAULT_TIMEOUT) -> None:
        self.pipe_name = normalize_pipe_name(pipe_name)
        self.timeout = timeout
        self._next_id = 0
        self._pipe = None

    def _open(self):
        try:
            return open(self.pipe_name, "r+b", buffering=0)
        except OSError as exc:
            raise IpcError(f"game IPC not available ({exc})") from exc

    @staticmethod
    def _write(pipe, document: dict) -> None:
        payload = json.dumps(document, ensure_ascii=False).encode("utf-8")
        if len(payload) > MAX_MESSAGE_BYTES:
            raise IpcError(f"message exceeds {MAX_MESSAGE_BYTES} bytes")
        pipe.write(struct.pack("<I", len(payload)) + payload)

    @staticmethod
    def _read_frame(pipe):
        header = _read_exact(pipe, 4)
        (length,) = struct.unpack("<I", header)
        if length == 0 or length > MAX_MESSAGE_BYTES:
            raise IpcError(f"invalid frame length {length}")
        return json.loads(_read_exact(pipe, length).decode("utf-8"))

    def _exchange(self, pipe, document: dict, timeout: float):
        outcome: dict = {}

        def worker() -> None:
            try:
                self._write(pipe, document)
                outcome["response"] = self._read_frame(pipe)
            except BaseException as exc:  # noqa: BLE001 - re-raised in the caller
                outcome["error"] = exc

        thread = threading.Thread(target=worker, daemon=True)
        thread.start()
        thread.join(timeout)
        if thread.is_alive():
            _cancel_thread_io(thread.ident)
            try:
                pipe.close()
            except OSError:
                pass
            raise IpcTimeout(f"no response within {timeout}s")
        if "error" in outcome:
            error = outcome["error"]
            raise error if isinstance(error, IpcError) else IpcError(str(error))
        response = outcome.get("response")
        if not isinstance(response, dict):
            raise IpcError("server returned a non-object response")
        return response

    def request(self, method: str, params=None, timeout: float | None = None) -> dict:
        """One request on a fresh connection; returns the raw response envelope."""
        self._next_id += 1
        document = {"id": self._next_id, "method": method}
        if params is not None:
            document["params"] = params
        pipe = self._open()
        try:
            return self._exchange(pipe, document, timeout if timeout is not None else self.timeout)
        finally:
            try:
                pipe.close()
            except OSError:
                pass

    def call(self, method: str, params=None, timeout: float | None = None):
        response = self.request(method, params, timeout)
        if "error" in response:
            raise IpcError(_format_rpc_error(response["error"]))
        return response.get("result")

    def hello(self, verify_protocol: bool = True, timeout: float | None = None) -> dict:
        result = self.call("hello", timeout=timeout)
        if not isinstance(result, dict):
            raise IpcError("invalid hello response")
        if verify_protocol and result.get("protocol") != PROTOCOL_VERSION:
            raise IpcError(
                f"protocol mismatch: server={result.get('protocol')} expected={PROTOCOL_VERSION}"
            )
        return result

    def subscribe(
        self,
        interval_ms: int = 100,
        timeout: float | None = None,
        events: tuple[str, ...] | list[str] = ("state", "progress"),
    ) -> dict:
        """Open the persistent event connection used by read_frame()."""
        event_list = list(events) if events else ["state"]
        self._next_id += 1
        document = {
            "id": self._next_id,
            "method": "subscribe",
            "params": {"events": event_list, "intervalMs": interval_ms},
        }
        self.close()
        self._pipe = self._open()
        response = self._exchange(self._pipe, document, timeout if timeout is not None else self.timeout)
        if "error" in response:
            self.close()
            raise IpcError(_format_rpc_error(response["error"]))
        return response.get("result", {})

    def read_frame(self, timeout: float | None = None) -> dict:
        if self._pipe is None:
            raise IpcError("not subscribed")
        outcome: dict = {}

        def worker() -> None:
            try:
                outcome["frame"] = self._read_frame(self._pipe)
            except BaseException as exc:  # noqa: BLE001
                outcome["error"] = exc

        thread = threading.Thread(target=worker, daemon=True)
        thread.start()
        thread.join(timeout if timeout is not None else self.timeout)
        if thread.is_alive():
            _cancel_thread_io(thread.ident)
            self.close()
            raise IpcTimeout("no event before timeout")
        if "error" in outcome:
            error = outcome["error"]
            self.close()
            raise error if isinstance(error, IpcError) else IpcError(str(error))
        return outcome["frame"]

    def close(self) -> None:
        if self._pipe is not None:
            try:
                self._pipe.close()
            except OSError:
                pass
            self._pipe = None


def _load_params(text: str):
    if text.startswith("@"):
        path = text[1:]
        try:
            with open(path, "r", encoding="utf-8") as handle:
                text = handle.read()
        except OSError as exc:
            raise SystemExit(f"cannot read params file {path!r}: {exc}")
    try:
        return json.loads(text)
    except json.JSONDecodeError as exc:
        raise SystemExit(f"--params is not valid JSON: {exc}")


def _dump(value, pretty: bool) -> None:
    print(json.dumps(value, ensure_ascii=False, indent=2 if pretty else None,
                     separators=None if pretty else (",", ":")))


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        prog="record_ipc.py",
        description=f"Talk to the gakumas recorder over its named pipe (protocol v{PROTOCOL_VERSION}).",
    )
    parser.add_argument("--pipe", default=PIPE_NAME, help="named pipe override (name or full \\\\.\\pipe\\... path)")
    subparsers = parser.add_subparsers(dest="command", required=True)

    call = subparsers.add_parser("call", help="send one request")
    call.add_argument("method", help="hello / catalog / start / stop / state / ping / subscribe / unsubscribe")
    call.add_argument("--params", help="method params as inline JSON or @file.json")
    call.add_argument("--summary", action="store_true", help="for catalog: omit per-encoder options[] tables")
    call.add_argument("--encoder", help="for catalog: filter to a single encoder name")
    call.add_argument("--envelope", action="store_true", help="print the full response envelope")
    call.add_argument("--pretty", action="store_true")
    call.add_argument("--timeout", type=float, default=DEFAULT_TIMEOUT)
    call.add_argument("--pipe", default=argparse.SUPPRESS, help="named pipe override (name or full \\\\.\\pipe\\... path)")

    watch = subparsers.add_parser("watch", help="subscribe and print events as JSON lines")
    watch.add_argument("--interval", type=int, default=100, help="minimal event interval in ms")
    watch.add_argument("--events", default="state,progress", help="comma-separated subscription event list")
    watch.add_argument("--duration", type=float, default=None, help="stop after N seconds")
    watch.add_argument("--max-events", type=int, default=None, help="stop after N events")
    watch.add_argument("--until-idle", action="store_true", help="stop once an active session returns to idle")
    watch.add_argument("--timeout", type=float, default=15.0, help="per-event read timeout")
    watch.add_argument("--pretty", action="store_true")
    watch.add_argument("--pipe", default=argparse.SUPPRESS, help="named pipe override (name or full \\\\.\\pipe\\... path)")

    args = parser.parse_args(argv)

    if args.command == "call":
        params = _load_params(args.params) if args.params else None
        client = Client(pipe_name=args.pipe, timeout=args.timeout)
        try:
            response = client.request(args.method, params)
        except IpcError as exc:
            print(str(exc), file=sys.stderr)
            return 1
        if "error" in response:
            print(_format_rpc_error(response["error"]), file=sys.stderr)
            return 1
        result = response.get("result")
        if args.method == "hello" and isinstance(result, dict) and result.get("protocol") != PROTOCOL_VERSION:
            print(
                f"protocol mismatch: server={result.get('protocol')} expected={PROTOCOL_VERSION}",
                file=sys.stderr,
            )
            return 1
        if args.method == "catalog" and isinstance(result, dict) and (args.summary or args.encoder):
            result = dict(result)
            encoders = list(result.get("encoders") or [])
            if args.encoder:
                encoders = [enc for enc in encoders if isinstance(enc, dict) and enc.get("name") == args.encoder]
            if args.summary:
                encoders = [{k: v for k, v in enc.items() if k != "options"} for enc in encoders if isinstance(enc, dict)]
            result["encoders"] = encoders
            if args.envelope:
                response = dict(response)
                response["result"] = result
        _dump(response if args.envelope else result, args.pretty)
        return 0

    events = [item.strip() for item in args.events.split(",") if item.strip()]
    client = Client(pipe_name=args.pipe, timeout=args.timeout)
    try:
        info = client.subscribe(args.interval, args.timeout, events=events)
    except IpcError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    _dump({"subscribed": info}, pretty=False)
    sys.stdout.flush()
    deadline = time.monotonic() + args.duration if args.duration is not None else None
    event_count = 0
    seen_active = False
    try:
        while True:
            if args.max_events is not None and event_count >= args.max_events:
                return 0
            read_timeout = args.timeout
            if deadline is not None:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    return 0
                read_timeout = min(read_timeout, remaining)
            try:
                frame = client.read_frame(read_timeout)
            except IpcTimeout:
                if deadline is not None and time.monotonic() >= deadline:
                    return 0
                raise
            _dump(frame, args.pretty)
            sys.stdout.flush()
            event_count += 1
            if args.until_idle and frame.get("type") == "event" and frame.get("event") == "state":
                st = frame.get("state") or {}
                if st.get("recording") or st.get("pending"):
                    seen_active = True
                elif seen_active and st.get("phase") == "idle":
                    return 0
    except KeyboardInterrupt:
        return 0
    except IpcError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    finally:
        client.close()


if __name__ == "__main__":
    sys.exit(main())
