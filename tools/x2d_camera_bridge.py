#!/usr/bin/env python3
"""Expose the Bambu Studio X2D camera as a bounded LAN-only JPEG endpoint.

The bridge intentionally keeps Bambu authentication/session material local to the
Mac. It launches Bambu Studio's existing ``bambu_source`` helper, decodes the raw
H.264 stream with the installed FFmpeg, scales it (320 px wide by default), and retains only
the latest complete JPEG in memory. The WS350 polls a fixed endpoint such as:

    http://<mac-lan-ip>:8091/x2d/frame.jpg

Or, with ``--rtsp-url-file`` (for an always-on Linux box such as a Raspberry Pi),
FFmpeg reads the printer's own LAN stream, ``rtsps://bblp:<access code>@<printer>:322/streaming/live/1``,
which needs "LAN Only Liveview" turned on at the printer. No Studio, no cloud.
The URL file holds the access code, so it must be readable by its owner only.

No Bambu URL, access code, UID, or printer identifier is returned by the HTTP
server. This is an experimental physical-test bridge, not a public Internet
service. Bind it only on a trusted LAN/VPN.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import signal
import subprocess
import sys
import threading
import time
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import socket
import ssl
import struct
from typing import Optional
from urllib.parse import quote, urlsplit

DEFAULT_CAMERA_ROOT = Path.home() / "Library/Application Support/BambuStudio/cameratools"
DEFAULT_PLUGIN_ROOT = Path.home() / "Library/Application Support/BambuStudio/plugins"
DEFAULT_URL_FILE = DEFAULT_CAMERA_ROOT / "url.txt"
MAX_JPEG_BYTES = 1024 * 1024
STREAM_BOUNDARY = "x2dframe"
STREAM_STALE_SECONDS = 3.0   # a stream whose frames stop for this long is closed, so a viewer reconnects instead of freezing
MAX_STREAM_VIEWERS = 2       # each viewer holds a thread; /x2d/*.jpg and health stay answerable
STREAM_POLL_SECONDS = 0.05

# A pipeline that has exited, or produced no frame for this long, is restarted.
STALL_SECONDS = 15.0
# FFmpeg repeats the last frame when the printer's stream stalls, so frames keep arriving while the picture is frozen.
# A live camera never returns byte-identical JPEGs (sensor noise), so identical bytes for this long mean a frozen source.
FROZEN_SECONDS = 20.0
RESTART_BACKOFF_SECONDS = (2.0, 5.0, 15.0, 30.0, 60.0)
# The restart delay goes back to its first step only after the pipeline has stayed healthy this long. A frame arriving
# is not recovery: on 15 Dec 2026 frames came back after every restart and froze again 20 s later, 100 times an hour.
HEALTHY_RESET_SECONDS = 120.0
# The H2D's stream timestamps jump about 240 s every second or two. The fps filter reads a jump as missing time and
# fills it with copies of the last frame, which is the frozen picture above. Stamped on arrival, a frame is as old as
# it really is: a stall still repeats the last frame (and still counts as frozen), a jump no longer does.
ARRIVAL_TIMESTAMP_ARGS = ["-use_wallclock_as_timestamps", "1"]

# FFmpeg's own words for what went wrong, by kind. Our stop closes its output pipes ("Error muxing a packet",
# "Broken pipe"); those are not camera faults and are left out.
_FAULTS = (
    ("auth", re.compile(rb"401 Unauthorized|403 Forbidden|authorization failed", re.I)),
    ("timestamps", re.compile(rb"DTS discontinuity|Non-monotonic DTS|timestamp discontinuity", re.I)),
    ("decoder", re.compile(rb"error while decoding|Invalid data found|decode_slice_header error|no frame!|corrupt", re.I)),
    ("transport", re.compile(rb"Connection (?:refused|reset|timed out)|Operation timed out|No route to host|"
                             rb"Network is unreachable|Error during demuxing|Input/output error", re.I)),
)


_CREDENTIALS = re.compile(rb"(rtsps?://)[^/@\s]*@")


def redact(line: bytes) -> bytes:
    """FFmpeg names its input in errors; never let the access code reach a log."""
    return _CREDENTIALS.sub(rb"\1***@", line)


def classify_fault(line: bytes) -> Optional[str]:
    """The kind of fault an FFmpeg log line reports (auth, timestamps, decoder, transport), or None."""
    for kind, pattern in _FAULTS:
        if pattern.search(line):
            return kind
    return None


def _forward_redacted(stream, note=None) -> None:
    for line in iter(stream.readline, b""):
        if note is not None:
            kind = classify_fault(line)
            if kind is not None:
                note(kind)
        sys.stderr.buffer.write(redact(line))
        sys.stderr.flush()


class LatestFrame:
    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._frame: Optional[bytes] = None
        self._sequence = 0
        self._updated_monotonic = 0.0
        self._digest = b""
        self._changed_monotonic = 0.0

    def update(self, frame: bytes) -> None:
        if len(frame) < 4 or len(frame) > MAX_JPEG_BYTES:
            return
        if not (frame.startswith(b"\xff\xd8") and frame.endswith(b"\xff\xd9")):
            return
        digest = hashlib.blake2b(frame, digest_size=8).digest()
        with self._lock:
            now = time.monotonic()
            self._frame = frame
            self._sequence += 1
            self._updated_monotonic = now
            if digest != self._digest:
                self._digest = digest
                self._changed_monotonic = now

    def snapshot(self) -> tuple[Optional[bytes], int, Optional[float]]:
        with self._lock:
            age = None
            if self._updated_monotonic:
                age = max(0.0, time.monotonic() - self._updated_monotonic)
            return self._frame, self._sequence, age

    def changed_age(self) -> Optional[float]:
        """Seconds since the picture last differed from the one before it; None before the first frame."""
        with self._lock:
            if not self._changed_monotonic:
                return None
            return max(0.0, time.monotonic() - self._changed_monotonic)


class CameraPipeline:
    def __init__(
        self,
        latest: LatestFrame,
        camera_root: Path,
        plugin_root: Path,
        url_file: Path,
        ffmpeg: str,
        fps: int,
        width: int,
        rtsp_url_file: Optional[Path] = None,
        latest_detect: Optional[LatestFrame] = None,
        detect_fps: int = 5,  # not below the picture rates: a slower branch makes ffmpeg emit every output in one burst per second
        latest_hd: Optional[LatestFrame] = None,
        hd_fps: int = 2,
    ) -> None:
        self.latest = latest
        self.latest_detect = latest_detect
        self.detect_fps = detect_fps
        self.latest_hd = latest_hd
        self.hd_fps = hd_fps
        self.camera_root = camera_root
        self.plugin_root = plugin_root
        self.url_file = url_file
        self.ffmpeg = ffmpeg
        self.fps = fps
        self.width = width
        self.rtsp_url_file = rtsp_url_file
        self._is_p1s = False
        self._p1s_sock: Optional[socket.socket] = None
        self.source: Optional[subprocess.Popen[bytes]] = None
        self.encoder: Optional[subprocess.Popen[bytes]] = None
        self._detect_r: Optional[int] = None
        self._detect_w: Optional[int] = None
        self._hd_r: Optional[int] = None
        self._hd_w: Optional[int] = None
        self.thread: Optional[threading.Thread] = None
        self.detect_thread: Optional[threading.Thread] = None
        self.hd_thread: Optional[threading.Thread] = None
        self.stop_event = threading.Event()
        self.last_error: Optional[str] = None
        self.restarts = 0
        self.fault_counts: dict[str, int] = {}     # FFmpeg-reported faults by kind since the bridge started
        self.restart_reason: Optional[str] = None  # why the supervisor last restarted the pipeline
        self.backoff_seconds = 0.0                 # the delay it used
        self.backoff_until = 0.0                   # monotonic time the delay ends; the pipeline is down until then

    def note_fault(self, kind: str) -> None:
        self.fault_counts[kind] = self.fault_counts.get(kind, 0) + 1

    def rtsp_input_args(self) -> list[str]:
        """FFmpeg's input options for the printer's LAN stream (TCP; the printer's certificate is self-signed)."""
        return ["-rtsp_transport", "tcp", "-timeout", "10000000", *ARRIVAL_TIMESTAMP_ARGS, "-i", self.rtsp_url()]

    def rtsp_url(self) -> str:
        """The printer's LAN stream URL from --rtsp-url-file (owner-only, rtsps://, rtsp://, or bambu://)."""
        assert self.rtsp_url_file is not None
        path = self.rtsp_url_file
        if not path.is_file():
            raise RuntimeError(f"missing RTSP URL file: {path}")
        if path.stat().st_mode & 0o077:
            raise RuntimeError(f"{path} must be readable by its owner only (chmod 600): it holds the access code")
        url = path.read_text(encoding="utf-8").strip()
        if not url.startswith(("rtsps://", "rtsp://", "bambu://")) or any(c.isspace() for c in url):
            raise RuntimeError(f"{path} must hold one rtsps:// or bambu:// URL")
        return url

    def validate(self) -> None:
        if self.fps < 1 or self.fps > 10:
            raise RuntimeError("--fps must be between 1 and 10")
        if self.hd_fps < 1 or self.hd_fps > 10:
            raise RuntimeError("--hd-fps must be between 1 and 10")
        if self.width < 160 or self.width > 480 or self.width % 2:
            raise RuntimeError("--width must be an even value from 160 through 480")
        if self.rtsp_url_file is not None:
            self.rtsp_url()
            return
        source = self.camera_root / "bambu_source"
        dylib = self.plugin_root / "libBambuSource.dylib"
        for path, label in (
            (source, "bambu_source"),
            (dylib, "libBambuSource.dylib"),
            (self.url_file, "Bambu camera url.txt"),
        ):
            if not path.is_file():
                raise RuntimeError(f"missing {label}: {path}")

    def encoder_args(self, input_args: list[str], detect_pipe: Optional[int] = None, hd_pipe: Optional[int] = None) -> list[str]:
        if detect_pipe is not None and hd_pipe is not None:
            return [
                self.ffmpeg, "-hide_banner", "-loglevel", "warning", *input_args, "-an",
                "-filter_complex",
                f"[0:v]split=3[v_disp][v_det][v_hd];"
                f"[v_disp]fps={self.fps},scale={self.width}:-2:flags=fast_bilinear[out_disp];"
                f"[v_det]fps={self.detect_fps},crop=in_h:in_h:(in_w*0.16):0,scale=416:416:flags=fast_bilinear[out_det];"
                f"[v_hd]fps={self.hd_fps},scale=1280:-2:flags=bicubic[out_hd]",
                "-map", "[out_disp]", "-c:v", "mjpeg", "-q:v", "5", "-f", "image2pipe", "pipe:1",
                "-map", "[out_det]", "-c:v", "mjpeg", "-q:v", "5", "-f", "image2pipe", f"pipe:{detect_pipe}",
                "-map", "[out_hd]", "-c:v", "mjpeg", "-q:v", "3", "-f", "image2pipe", f"pipe:{hd_pipe}",
            ]
        if detect_pipe is not None:
            return [
                self.ffmpeg, "-hide_banner", "-loglevel", "warning", *input_args, "-an",
                "-filter_complex",
                f"[0:v]split=2[v_disp][v_det];"
                f"[v_disp]fps={self.fps},scale={self.width}:-2:flags=fast_bilinear[out_disp];"
                f"[v_det]fps={self.detect_fps},crop=in_h:in_h:(in_w*0.16):0,scale=416:416:flags=fast_bilinear[out_det]",
                "-map", "[out_disp]", "-c:v", "mjpeg", "-q:v", "5", "-f", "image2pipe", "pipe:1",
                "-map", "[out_det]", "-c:v", "mjpeg", "-q:v", "5", "-f", "image2pipe", f"pipe:{detect_pipe}",
            ]
        return [
            self.ffmpeg, "-hide_banner", "-loglevel", "warning", *input_args, "-an",
            "-vf", f"fps={self.fps},scale={self.width}:-2:flags=fast_bilinear",
            "-c:v", "mjpeg", "-q:v", "5", "-f", "image2pipe", "pipe:1",
        ]

    def _read_p1s_frames(self) -> None:
        parsed = urlsplit(self.rtsp_url())
        host = parsed.hostname or "10.0.0.38"
        port = parsed.port or 6000
        user = parsed.username or "bblp"
        password = parsed.password or ""

        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE

        payload = struct.pack("<IIII", 0x40, 0x3000, 0, 0)
        payload += user.encode("ascii").ljust(32, b"\x00")
        payload += password.encode("ascii").ljust(32, b"\x00")

        buffer = bytearray()
        while not self.stop_event.is_set():
            sock = None
            try:
                raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                raw.settimeout(10.0)
                sock = ctx.wrap_socket(raw, server_hostname=host)
                self._p1s_sock = sock
                sock.connect((host, port))
                sock.sendall(payload)
                while not self.stop_event.is_set():
                    chunk = sock.recv(32 * 1024)
                    if not chunk:
                        break
                    buffer.extend(chunk)
                    while True:
                        start = buffer.find(b"\xff\xd8")
                        if start < 0:
                            if len(buffer) > 2:
                                del buffer[:-2]
                            break
                        if start > 0:
                            del buffer[:start]
                        end = buffer.find(b"\xff\xd9", 2)
                        if end < 0:
                            if len(buffer) > MAX_JPEG_BYTES:
                                buffer.clear()
                            break
                        end += 2
                        frame = bytes(buffer[:end])
                        del buffer[:end]
                        self.latest.update(frame)
            except Exception as exc:
                self.last_error = f"P1S port 6000: {exc}"
            finally:
                if sock is not None:
                    try:
                        sock.close()
                    except Exception:
                        pass
                self._p1s_sock = None
            if not self.stop_event.is_set():
                time.sleep(3)

    def start(self) -> None:
        self.validate()
        self.stop_event = threading.Event()
        detect_pipe = None
        hd_pipe = None
        pass_fds = []
        if self.latest_detect is not None:
            self._detect_r, self._detect_w = os.pipe()
            detect_pipe = self._detect_w
            pass_fds.append(self._detect_w)
        if self.latest_hd is not None:
            self._hd_r, self._hd_w = os.pipe()
            hd_pipe = self._hd_w
            pass_fds.append(self._hd_w)
        pass_fds_tuple = tuple(pass_fds)

        if self.rtsp_url_file is not None:
            url = self.rtsp_url()
            parsed = urlsplit(url)
            if parsed.port == 6000 or parsed.scheme in ("bambu", "tls"):
                if self._detect_w is not None:
                    os.close(self._detect_w)
                    self._detect_w = None
                if self._detect_r is not None:
                    os.close(self._detect_r)
                    self._detect_r = None
                if self._hd_w is not None:
                    os.close(self._hd_w)
                    self._hd_w = None
                if self._hd_r is not None:
                    os.close(self._hd_r)
                    self._hd_r = None
                self._is_p1s = True
                self.source = None
                self.encoder = None
                self.thread = threading.Thread(target=self._read_p1s_frames, name="x2d-p1s-reader", daemon=True)
                self.thread.start()
                return

            # One FFmpeg reads the printer's stream over TCP (the printer's certificate is self-signed).
            self.source = None
            self.encoder = subprocess.Popen(
                self.encoder_args(self.rtsp_input_args(), detect_pipe=detect_pipe, hd_pipe=hd_pipe),
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                pass_fds=pass_fds_tuple,
                bufsize=0,
            )
            if self._detect_w is not None:
                os.close(self._detect_w)
                self._detect_w = None
            if self._hd_w is not None:
                os.close(self._hd_w)
                self._hd_w = None
            threading.Thread(target=_forward_redacted, args=(self.encoder.stderr, self.note_fault), name="x2d-ffmpeg-log", daemon=True).start()
            self.thread = threading.Thread(target=self._read_frames, name="x2d-jpeg-reader", daemon=True)
            self.thread.start()
            if self.latest_detect is not None and self._detect_r is not None:
                self.detect_thread = threading.Thread(target=self._read_detect_frames, name="x2d-detect-reader", daemon=True)
                self.detect_thread.start()
            if self.latest_hd is not None and self._hd_r is not None:
                self.hd_thread = threading.Thread(target=self._read_hd_frames, name="x2d-hd-reader", daemon=True)
                self.hd_thread.start()
            return
        source_path = self.camera_root / "bambu_source"
        encoded_path = quote(str(self.url_file.resolve()), safe="/")
        camera_uri = f"bambu:///camera/{encoded_path}"

        source_cmd = [str(source_path), camera_uri]
        ffmpeg_cmd = self.encoder_args(["-fflags", "+genpts", "-f", "h264", "-r", "30", "-i", "pipe:0"], detect_pipe=detect_pipe, hd_pipe=hd_pipe)

        self.source = subprocess.Popen(
            source_cmd,
            cwd=self.plugin_root,
            stdout=subprocess.PIPE,
            stderr=None,
            bufsize=0,
        )
        if self.source.stdout is None:
            if self._detect_w is not None:
                os.close(self._detect_w)
                self._detect_w = None
            if self._detect_r is not None:
                os.close(self._detect_r)
                self._detect_r = None
            if self._hd_w is not None:
                os.close(self._hd_w)
                self._hd_w = None
            if self._hd_r is not None:
                os.close(self._hd_r)
                self._hd_r = None
            raise RuntimeError("bambu_source stdout pipe unavailable")

        self.encoder = subprocess.Popen(
            ffmpeg_cmd,
            stdin=self.source.stdout,
            stdout=subprocess.PIPE,
            stderr=None,
            pass_fds=pass_fds_tuple,
            bufsize=0,
        )
        self.source.stdout.close()
        if self._detect_w is not None:
            os.close(self._detect_w)
            self._detect_w = None
        if self._hd_w is not None:
            os.close(self._hd_w)
            self._hd_w = None
        if self.encoder.stdout is None:
            if self._detect_r is not None:
                os.close(self._detect_r)
                self._detect_r = None
            if self._hd_r is not None:
                os.close(self._hd_r)
                self._hd_r = None
            raise RuntimeError("FFmpeg stdout pipe unavailable")

        self.thread = threading.Thread(target=self._read_frames, name="x2d-jpeg-reader", daemon=True)
        self.thread.start()
        if self.latest_detect is not None and self._detect_r is not None:
            self.detect_thread = threading.Thread(target=self._read_detect_frames, name="x2d-detect-reader", daemon=True)
            self.detect_thread.start()
        if self.latest_hd is not None and self._hd_r is not None:
            self.hd_thread = threading.Thread(target=self._read_hd_frames, name="x2d-hd-reader", daemon=True)
            self.hd_thread.start()

    def _read_detect_frames(self) -> None:
        if self._detect_r is None:
            return
        fd = self._detect_r
        buffer = bytearray()
        try:
            while not self.stop_event.is_set():
                chunk = os.read(fd, 64 * 1024)
                if not chunk:
                    break
                buffer.extend(chunk)

                while True:
                    start = buffer.find(b"\xff\xd8")
                    if start < 0:
                        if len(buffer) > 2:
                            del buffer[:-2]
                        break
                    if start > 0:
                        del buffer[:start]
                    end = buffer.find(b"\xff\xd9", 2)
                    if end < 0:
                        if len(buffer) > MAX_JPEG_BYTES:
                            buffer.clear()
                        break
                    end += 2
                    frame = bytes(buffer[:end])
                    del buffer[:end]
                    if self.latest_detect is not None:
                        self.latest_detect.update(frame)
        except Exception:
            pass
        finally:
            try:
                os.close(fd)
            except Exception:
                pass
            if self._detect_r == fd:
                self._detect_r = None

    def _read_hd_frames(self) -> None:
        if self._hd_r is None:
            return
        fd = self._hd_r
        buffer = bytearray()
        try:
            while not self.stop_event.is_set():
                chunk = os.read(fd, 64 * 1024)
                if not chunk:
                    break
                buffer.extend(chunk)

                while True:
                    start = buffer.find(b"\xff\xd8")
                    if start < 0:
                        if len(buffer) > 2:
                            del buffer[:-2]
                        break
                    if start > 0:
                        del buffer[:start]
                    end = buffer.find(b"\xff\xd9", 2)
                    if end < 0:
                        if len(buffer) > MAX_JPEG_BYTES:
                            buffer.clear()
                        break
                    end += 2
                    frame = bytes(buffer[:end])
                    del buffer[:end]
                    if self.latest_hd is not None:
                        self.latest_hd.update(frame)
        except Exception:
            pass
        finally:
            try:
                os.close(fd)
            except Exception:
                pass
            if self._hd_r == fd:
                self._hd_r = None

    def _read_frames(self) -> None:
        assert self.encoder is not None and self.encoder.stdout is not None
        buffer = bytearray()
        try:
            while not self.stop_event.is_set():
                chunk = self.encoder.stdout.read(64 * 1024)
                if not chunk:
                    rc = self.encoder.poll()
                    if rc is not None and rc != 0:
                        self.last_error = f"FFmpeg exited with status {rc}"
                    break
                buffer.extend(chunk)

                while True:
                    start = buffer.find(b"\xff\xd8")
                    if start < 0:
                        if len(buffer) > 2:
                            del buffer[:-2]
                        break
                    if start > 0:
                        del buffer[:start]
                    end = buffer.find(b"\xff\xd9", 2)
                    if end < 0:
                        if len(buffer) > MAX_JPEG_BYTES:
                            self.last_error = "JPEG frame exceeded bridge safety limit"
                            buffer.clear()
                        break
                    end += 2
                    frame = bytes(buffer[:end])
                    del buffer[:end]
                    self.latest.update(frame)
        except Exception as exc:  # Keep health endpoint useful after a pipeline fault.
            self.last_error = str(exc)

    def stop(self) -> None:
        self.stop_event.set()
        if self._detect_r is not None:
            try:
                os.close(self._detect_r)
            except Exception:
                pass
            self._detect_r = None
        if self._detect_w is not None:
            try:
                os.close(self._detect_w)
            except Exception:
                pass
            self._detect_w = None
        # A running HD reader owns its read end and closes it when FFmpeg ends; closing it here as well could close
        # whatever was given that number next.
        hd_reader_alive = self.hd_thread is not None and self.hd_thread.is_alive()
        for name in ("_hd_w",) if hd_reader_alive else ("_hd_r", "_hd_w"):
            fd = getattr(self, name)
            if fd is not None:
                try:
                    os.close(fd)
                except Exception:
                    pass
                setattr(self, name, None)
        if self._p1s_sock is not None:
            try:
                self._p1s_sock.close()
            except Exception:
                pass
        for process in (self.encoder, self.source):
            if process is not None and process.poll() is None:
                process.terminate()
        deadline = time.monotonic() + 2.0
        for process in (self.encoder, self.source):
            if process is None:
                continue
            remaining = max(0.0, deadline - time.monotonic())
            try:
                process.wait(timeout=remaining)
            except subprocess.TimeoutExpired:
                process.kill()
                try:
                    process.wait(timeout=5)  # reaped, so no zombie FFmpeg is left behind a restart
                except subprocess.TimeoutExpired:
                    self.last_error = f"process {process.pid} did not exit after kill"
        for thread in (self.thread, self.detect_thread, self.hd_thread):
            if thread is not None:
                thread.join(timeout=1)
        for process in (self.encoder, self.source):
            if process is not None and process.stdout is not None and process.poll() is not None:
                try:
                    process.stdout.close()
                except Exception:
                    pass

    def running(self) -> bool:
        """True while both processes (or socket thread) and the frame reader are alive."""
        if self._is_p1s:
            return self.thread is not None and self.thread.is_alive()
        return (
            (self.rtsp_url_file is not None or (self.source is not None and self.source.poll() is None))
            and self.encoder is not None and self.encoder.poll() is None
            and self.thread is not None and self.thread.is_alive()
        )


def needs_restart(pipeline: CameraPipeline, latest: LatestFrame, started: float, now: float) -> Optional[str]:
    """Why the pipeline should be restarted, or None while it is healthy."""
    if not pipeline.running():
        return "camera pipeline exited"
    _, _, age = latest.snapshot()
    if now - started < STALL_SECONDS:
        return None
    if age is None or age > STALL_SECONDS:
        return f"no camera frame for {STALL_SECONDS:.0f} s"
    changed = latest.changed_age()
    if changed is not None and changed > FROZEN_SECONDS:
        return f"camera frame unchanged for {FROZEN_SECONDS:.0f} s"
    return None


def camera_state(pipeline: CameraPipeline, latest: LatestFrame, started: float, now: float) -> str:
    """One word for the camera: ok, starting, backing_off, exited, stalled (no fresh frame) or frozen (one frame repeated).

    "ok" means a viewer is getting a live picture now: a frame newer than STREAM_STALE_SECONDS whose content changed
    within FROZEN_SECONDS. It is stricter than needs_restart, which waits 15 s and 20 s before it restarts anything:
    a delivery gap of a few seconds is "stalled" here and restarts nothing."""
    if getattr(pipeline, "backoff_until", 0.0) > time.monotonic():
        return "backing_off"
    if not pipeline.running():
        return "exited"
    age = latest.snapshot()[2]
    if age is None or age > STREAM_STALE_SECONDS:
        return "starting" if now - started < STALL_SECONDS else "stalled"
    changed = latest.changed_age()
    if changed is None or changed > FROZEN_SECONDS:
        return "frozen"
    return "ok"


class RecoveryState:
    """How many restarts in a row have not led to sustained health, when the pipeline last started, and since when
    it has been continuously healthy (None while it is not)."""

    def __init__(self, failures: int = 0, started: float = 0.0, healthy_since: Optional[float] = None) -> None:
        self.failures, self.started, self.healthy_since = failures, started, healthy_since

    def delay(self) -> float:
        return RESTART_BACKOFF_SECONDS[min(self.failures, len(RESTART_BACKOFF_SECONDS) - 1)]

    def after_tick(self, now: float, healthy: bool) -> "RecoveryState":
        """The state after one supervisor pass that restarted nothing. Health must be unbroken for
        HEALTHY_RESET_SECONDS before the delay starts again: uptime with stalls in it does not count."""
        if not healthy:
            return RecoveryState(self.failures, self.started, None)
        since = now if self.healthy_since is None else self.healthy_since
        if self.failures and now - since >= HEALTHY_RESET_SECONDS:
            return RecoveryState(0, self.started, since)
        return RecoveryState(self.failures, self.started, since)


def supervise(pipeline: CameraPipeline, latest: LatestFrame, stop: threading.Event, clock=time.monotonic) -> None:
    """Restart the camera pipeline when it exits, stalls, or keeps repeating one frame.

    The printer only streams while Bambu Studio's live view is open, and
    bambu_source exits when the tunnel closes. Restarting re-reads url.txt, so
    reopening the live view in Studio is enough to bring frames back.
    """
    state = RecoveryState(0, clock())
    pipeline.started_monotonic = state.started
    while not stop.wait(1.0):
        now = clock()
        reason = needs_restart(pipeline, latest, state.started, now)
        if reason is None:
            state = state.after_tick(now, camera_state(pipeline, latest, state.started, now) == "ok")
            continue
        delay = state.delay()
        sys.stderr.write(f"[bridge] {reason}; restarting in {delay:.0f} s\n")
        pipeline.restart_reason, pipeline.backoff_seconds = reason, delay
        pipeline.stop()
        pipeline.backoff_until = time.monotonic() + delay
        if stop.wait(delay):
            return
        pipeline.backoff_until = 0.0
        try:
            pipeline.start()
            pipeline.restarts += 1
        except Exception as exc:  # url.txt missing while Studio is closed, etc.
            pipeline.last_error = str(exc)
        state = RecoveryState(state.failures + 1, clock())
        pipeline.started_monotonic = state.started


class BridgeServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(
        self,
        address: tuple[str, int],
        latest: LatestFrame,
        pipeline: CameraPipeline,
        latest_detect: Optional[LatestFrame] = None,
        latest_hd: Optional[LatestFrame] = None,
    ):
        super().__init__(address, BridgeHandler)
        self.latest = latest
        self.latest_detect = latest_detect
        self.latest_hd = latest_hd
        self.pipeline = pipeline
        self.started_monotonic = time.monotonic()
        self.stream_lock = threading.Lock()
        self.stream_viewers = 0


class BridgeHandler(BaseHTTPRequestHandler):
    server: BridgeServer
    # Headers and body go out as separate writes. With Nagle on, the body waits
    # for the client's ACK of the headers, and the ESP32's delayed ACK turned
    # each ~25 ms fetch into ~340 ms (about 2.5 fps on the WS350).
    disable_nagle_algorithm = True

    def log_request(self, code: object = "-", size: object = "-") -> None:
        # The WS350 polls about 5 times a second; log only non-200 responses so
        # a long-running (launchd) bridge log stays small.
        if str(getattr(code, "value", code)) != "200":
            super().log_request(code, size)

    def log_message(self, fmt: str, *args: object) -> None:
        sys.stderr.write("[bridge-http] " + (fmt % args) + "\n")

    def do_GET(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        path = self.path.split("?", 1)[0]
        if path == "/x2d/frame.jpg":
            self._frame(self.server.latest)
            return
        if path == "/x2d/detect.jpg":
            self._frame(self.server.latest_detect or self.server.latest)
            return
        if path in ("/x2d/hd.jpg", "/x2d/hd-frame.jpg"):
            self._frame(self.server.latest_hd or self.server.latest)
            return
        if path == "/x2d/stream.mjpg":
            self._stream(self.server.latest_hd or self.server.latest)
            return
        if path == "/x2d/health.json":
            self._health()
            return
        self.send_error(HTTPStatus.NOT_FOUND)

    def _stream(self, target: LatestFrame) -> None:
        """The same frames as hd.jpg, pushed as multipart/x-mixed-replace: no extra decoding, only a copy of each new
        frame. Ends (so the viewer reconnects) when frames go stale or the viewer stops reading."""
        frame, _sequence, age = target.snapshot()
        if frame is None or age is None or age > STREAM_STALE_SECONDS:
            self.send_response(HTTPStatus.SERVICE_UNAVAILABLE)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        server = self.server
        with server.stream_lock:
            if server.stream_viewers >= MAX_STREAM_VIEWERS:
                busy = True
            else:
                busy = False
                server.stream_viewers += 1
        if busy:
            self.send_response(HTTPStatus.SERVICE_UNAVAILABLE)
            self.send_header("Retry-After", "5")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        try:
            self.connection.settimeout(10)  # a viewer that stops reading must not hold its thread forever
            self.send_response(HTTPStatus.OK)
            self.send_header("Content-Type", f"multipart/x-mixed-replace; boundary={STREAM_BOUNDARY}")
            self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
            self.send_header("Pragma", "no-cache")
            self.send_header("Connection", "close")
            self.end_headers()
            self.close_connection = True
            last_sent = 0
            while True:
                frame, sequence, age = target.snapshot()
                if frame is None or age is None or age > STREAM_STALE_SECONDS:
                    return
                if sequence != last_sent:
                    last_sent = sequence
                    self.wfile.write(
                        f"--{STREAM_BOUNDARY}\r\nContent-Type: image/jpeg\r\nContent-Length: {len(frame)}\r\n\r\n".encode()
                        + frame + b"\r\n"
                    )
                    self.wfile.flush()
                else:
                    time.sleep(STREAM_POLL_SECONDS)
        except (BrokenPipeError, ConnectionResetError, TimeoutError, OSError):
            return
        finally:
            with server.stream_lock:
                server.stream_viewers -= 1

    def _frame(self, target: LatestFrame) -> None:
        frame, sequence, age = target.snapshot()
        if frame is None or age is None or age > 3.0:
            self.send_response(HTTPStatus.SERVICE_UNAVAILABLE)
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", "image/jpeg")
        self.send_header("Content-Length", str(len(frame)))
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
        self.send_header("Pragma", "no-cache")
        self.send_header("X-Frame-Sequence", str(sequence))
        self.end_headers()
        try:
            self.wfile.write(frame)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def _health(self) -> None:
        frame, sequence, age = self.server.latest.snapshot()
        det_frame, det_seq, det_age = (
            self.server.latest_detect.snapshot() if self.server.latest_detect else (None, 0, None)
        )
        source = getattr(self.server.pipeline, "source", None)
        encoder = getattr(self.server.pipeline, "encoder", None)
        source_rc = source.poll() if source else None
        ffmpeg_rc = encoder.poll() if encoder else None
        changed = self.server.latest.changed_age()
        state = camera_state(self.server.pipeline, self.server.latest,
                             getattr(self.server.pipeline, "started_monotonic", self.server.started_monotonic), time.monotonic())
        payload = {
            # The rule as before, and never ok while the state says otherwise.
            "ok": bool(
                frame is not None and age is not None and age <= STREAM_STALE_SECONDS and source_rc is None and ffmpeg_rc is None
                and changed is not None and changed <= FROZEN_SECONDS and state == "ok"
            ),
            "frameSequence": sequence,
            "frameAgeMs": None if age is None else round(age * 1000),
            "frameChangedAgeMs": None if changed is None else round(changed * 1000),
            "frameBytes": 0 if frame is None else len(frame),
            "detectSequence": det_seq,
            "detectAgeMs": None if det_age is None else round(det_age * 1000),
            "detectBytes": 0 if det_frame is None else len(det_frame),
            "sourceRunning": source_rc is None,
            "ffmpegRunning": ffmpeg_rc is None,
            "uptimeSeconds": round(time.monotonic() - self.server.started_monotonic),
            "lastError": getattr(self.server.pipeline, "last_error", None),
            "state": state,
            "faults": dict(getattr(self.server.pipeline, "fault_counts", {})),
            "restartReason": getattr(self.server.pipeline, "restart_reason", None),
            "restartBackoffSeconds": getattr(self.server.pipeline, "backoff_seconds", 0.0),
            "pipelineRestarts": getattr(self.server.pipeline, "restarts", 0),
        }
        encoded = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        self.send_response(HTTPStatus.OK if payload["ok"] else HTTPStatus.SERVICE_UNAVAILABLE)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(encoded)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(encoded)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Bambu X2D -> WS350 latest-JPEG bridge")
    parser.add_argument("--bind", default="0.0.0.0", help="HTTP bind address; default 0.0.0.0")
    parser.add_argument("--port", type=int, default=8091, help="HTTP port; default 8091")
    parser.add_argument("--fps", type=int, default=5, help="JPEG production rate, 1-10; default 5")
    parser.add_argument("--width", type=int, default=384, help="JPEG width, even 160-480; default 384 (fills the WS350 12.3.9+ camera page)")
    parser.add_argument("--hd-fps", type=int, default=2, help="rate of the 1280-wide frames (hd.jpg and stream.mjpg), 1-10; default 2")
    parser.add_argument("--ffmpeg", default="ffmpeg", help="FFmpeg executable; default PATH ffmpeg")
    parser.add_argument("--camera-root", type=Path, default=DEFAULT_CAMERA_ROOT)
    parser.add_argument("--plugin-root", type=Path, default=DEFAULT_PLUGIN_ROOT)
    parser.add_argument("--url-file", type=Path, default=DEFAULT_URL_FILE)
    parser.add_argument("--rtsp-url-file", type=Path, default=None,
                        help="read the printer's LAN stream (rtsps://bblp:<code>@<ip>:322/streaming/live/1) from this "
                             "owner-only file instead of Bambu Studio's helper")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    latest = LatestFrame()
    latest_detect = LatestFrame()
    latest_hd = LatestFrame()
    pipeline = CameraPipeline(
        latest=latest,
        camera_root=args.camera_root.expanduser(),
        plugin_root=args.plugin_root.expanduser(),
        url_file=args.url_file.expanduser(),
        ffmpeg=args.ffmpeg,
        fps=args.fps,
        width=args.width,
        rtsp_url_file=args.rtsp_url_file.expanduser() if args.rtsp_url_file else None,
        latest_detect=latest_detect,
        latest_hd=latest_hd,
        hd_fps=args.hd_fps,
    )
    pipeline.start()
    server = BridgeServer((args.bind, args.port), latest, pipeline, latest_detect=latest_detect, latest_hd=latest_hd)

    stop_requested = threading.Event()

    def request_stop(_signum: int, _frame: object) -> None:
        stop_requested.set()
        threading.Thread(target=server.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, request_stop)
    signal.signal(signal.SIGTERM, request_stop)

    supervisor = threading.Thread(
        target=supervise, args=(pipeline, latest, stop_requested), name="x2d-supervisor", daemon=True
    )
    supervisor.start()

    print(f"X2D JPEG bridge listening on http://{args.bind}:{args.port}/x2d/frame.jpg")
    print(f"Failure detection crop: http://{args.bind}:{args.port}/x2d/detect.jpg")
    print(f"High-definition frame: http://{args.bind}:{args.port}/x2d/hd.jpg")
    print(f"High-definition stream: http://{args.bind}:{args.port}/x2d/stream.mjpg")
    print("Health: /x2d/health.json")
    print("LAN/VPN only; do not port-forward this service to the public Internet.")
    try:
        server.serve_forever(poll_interval=0.25)
    finally:
        server.server_close()
        pipeline.stop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
