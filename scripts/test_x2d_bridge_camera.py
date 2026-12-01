#!/usr/bin/env python3
"""Focused tests for the experimental X2D -> WS350 JPEG bridge."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import shutil
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"unable to load {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


bridge = load_module("x2d_camera_bridge", ROOT / "tools/x2d_camera_bridge.py")
patch = load_module("x2d_bridge_patch", ROOT / "apply_workshop_os12_x2d_bridge_camera.py")


LEGACY_STOP = "  if (videoRequested_ && videoSource_ == VideoSource::PrinterCamera) cameraStop();\n"


def prepare_reconstructed_backend(canonical_cpp: Path, destination: Path, ownership_stop: bool = True) -> None:
    """Reproduce the shared-camera-ownership state that precedes the X2D overlay."""
    text = canonical_cpp.read_text(encoding="utf-8")
    if ownership_stop:
        if text.count(LEGACY_STOP) != 1:
            raise RuntimeError("expected one canonical PrinterCamera stop line")
        text = text.replace(LEGACY_STOP, patch.STOP_ANCHORS[0], 1)

    old = """  } else if (std::strcmp(source, kPrinterCameraSource) == 0) {
    if (!cameraCanStreamDisplayedPrinter()) return false;
    cameraBegin();
    if (!cameraActive()) return false;
    next = VideoSource::PrinterCamera;
  } else {
"""

    new = """  } else if (std::strcmp(source, kPrinterCameraSource) == 0) {
    if (!cameraCanStreamDisplayedPrinter()) return false;
    cameraSetMediaOwned(true);
    cameraBegin();
    if (!cameraActive()) {
      cameraSetMediaOwned(false);
      return false;
    }
    next = VideoSource::PrinterCamera;
  } else {
"""

    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"expected one canonical printer-camera branch, found {count}")

    destination.write_text(text.replace(old, new, 1), encoding="utf-8")


def write_smart_hub_fixture(path: Path) -> None:
    path.write_text(
        'static int g_ui12SettingsView = 10;\n'
        'static void fixtureMedia() {\n'
        f'  const char* mediaHint = {patch.SMART_HUB_MEDIA_HINT_ANCHOR};\n'
        f'  {patch.SMART_HUB_DEMO_START_ANCHOR}\n'
        f'  const char* idleHint = {patch.SMART_HUB_IDLE_HINT_ANCHOR};\n'
        f'  const char* activeHint = {patch.SMART_HUB_ACTIVE_HINT_ANCHOR};\n'
        '}\n'
        'static void fixtureDraw(int screen) {\n'
        + patch.SMART_HUB_COMPOSITOR_ANCHOR
        + '}\n',
        encoding="utf-8",
    )


class LatestFrameTests(unittest.TestCase):
    def test_accepts_complete_jpeg(self) -> None:
        latest = bridge.LatestFrame()
        payload = b"\xff\xd8hello\xff\xd9"
        latest.update(payload)
        frame, sequence, age = latest.snapshot()
        self.assertEqual(frame, payload)
        self.assertEqual(sequence, 1)
        self.assertIsNotNone(age)

    def test_rejects_incomplete_jpeg(self) -> None:
        latest = bridge.LatestFrame()
        latest.update(b"not-a-jpeg")
        frame, sequence, age = latest.snapshot()
        self.assertIsNone(frame)
        self.assertEqual(sequence, 0)
        self.assertIsNone(age)

    def test_rejects_oversized_frame(self) -> None:
        latest = bridge.LatestFrame()
        payload = b"\xff\xd8" + (b"x" * bridge.MAX_JPEG_BYTES) + b"\xff\xd9"
        latest.update(payload)
        frame, sequence, _ = latest.snapshot()
        self.assertIsNone(frame)
        self.assertEqual(sequence, 0)


class FakePipeline:
    def __init__(self, running: bool) -> None:
        self._running = running

    def running(self) -> bool:
        return self._running


class SupervisorTests(unittest.TestCase):
    JPEG = b"\xff\xd8frame\xff\xd9"

    def test_exited_pipeline_restarts_immediately(self) -> None:
        latest = bridge.LatestFrame()
        latest.update(self.JPEG)
        self.assertEqual(bridge.needs_restart(FakePipeline(False), latest, 0.0, 1.0), "camera pipeline exited")

    def test_grace_period_before_first_frame(self) -> None:
        latest = bridge.LatestFrame()
        self.assertIsNone(bridge.needs_restart(FakePipeline(True), latest, 100.0, 100.0 + bridge.STALL_SECONDS - 1))
        self.assertIsNotNone(bridge.needs_restart(FakePipeline(True), latest, 100.0, 100.0 + bridge.STALL_SECONDS + 1))

    def test_fresh_frames_keep_pipeline(self) -> None:
        latest = bridge.LatestFrame()
        latest.update(self.JPEG)
        self.assertIsNone(bridge.needs_restart(FakePipeline(True), latest, 0.0, bridge.STALL_SECONDS + 5))

    def test_repeated_identical_frames_count_as_frozen(self) -> None:
        """FFmpeg repeats the last frame when the printer's stream stalls, so frame age alone stays fresh."""
        latest = bridge.LatestFrame()
        latest.update(self.JPEG)
        latest._changed_monotonic -= bridge.FROZEN_SECONDS + 1   # the content last changed this long ago
        latest.update(self.JPEG)                                  # ... and the same bytes arrive again, so age is fresh
        self.assertLess(latest.snapshot()[2], 1.0)
        reason = bridge.needs_restart(FakePipeline(True), latest, 0.0, bridge.STALL_SECONDS + 5)
        self.assertIn("unchanged", reason)

    def test_changing_frames_are_not_frozen(self) -> None:
        latest = bridge.LatestFrame()
        latest.update(b"\xff\xd8one\xff\xd9")
        latest._changed_monotonic -= bridge.FROZEN_SECONDS + 1
        latest.update(b"\xff\xd8two\xff\xd9")                     # new content resets the clock
        self.assertIsNone(bridge.needs_restart(FakePipeline(True), latest, 0.0, bridge.STALL_SECONDS + 5))

    def test_changed_age_is_none_before_any_frame(self) -> None:
        self.assertIsNone(bridge.LatestFrame().changed_age())


class RtspSourceTests(unittest.TestCase):
    """--rtsp-url-file: the printer's LAN stream read by FFmpeg alone (the Raspberry Pi bridge)."""

    URL = "rtsps://bblp:abcd1234@10.0.0.38:322/streaming/live/1"

    def pipeline(self, folder: Path, ffmpeg: str = "ffmpeg", text: str = URL, mode: int = 0o600):
        url = folder / "rtsp-url"
        url.write_text(text + "\n", encoding="utf-8")
        url.chmod(mode)
        return bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", ffmpeg, 5, 384, rtsp_url_file=url)

    def test_owner_only_file_with_one_url(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            self.pipeline(folder).validate()  # no Studio files needed
            with self.assertRaisesRegex(RuntimeError, "owner only"):
                self.pipeline(folder, mode=0o644).validate()
            with self.assertRaisesRegex(RuntimeError, "one rtsps:// or bambu:// URL"):
                self.pipeline(folder, text="http://10.0.0.38/").validate()

    def test_access_code_never_logged(self) -> None:
        line = b"[tls] rtsps://bblp:abcd1234@10.0.0.38:322/streaming/live/1: Connection refused\n"
        self.assertNotIn(b"abcd1234", bridge.redact(line))
        self.assertIn(b"rtsps://***@10.0.0.38:322", bridge.redact(line))

    def test_ffmpeg_alone_produces_frames(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            fake = folder / "ffmpeg"
            fake.write_text("#!/bin/sh\necho \"$@\" > \"$(dirname \"$0\")/args\"\n"
                            "printf '\\377\\330one\\377\\331'\nsleep 2\n", encoding="utf-8")
            fake.chmod(0o755)
            p = self.pipeline(folder, ffmpeg=str(fake))
            p.start()
            try:
                for _ in range(50):
                    if p.latest.snapshot()[0]:
                        break
                    time.sleep(0.05)
                self.assertEqual(p.latest.snapshot()[0], b"\xff\xd8one\xff\xd9")
                self.assertTrue(p.running())
                args = (folder / "args").read_text(encoding="utf-8")
                self.assertIn("-rtsp_transport tcp", args)
                self.assertIn("-i " + self.URL, args)
            finally:
                p.stop()


class DetectPipelineTests(unittest.TestCase):
    def test_encoder_args_with_detect(self) -> None:
        folder = Path("/tmp")
        latest = bridge.LatestFrame()
        det = bridge.LatestFrame()
        p = bridge.CameraPipeline(latest, folder, folder, folder / "url.txt", "ffmpeg", 5, 384, latest_detect=det)
        args = p.encoder_args(["-i", "test"], detect_pipe=4)
        self.assertIn("-filter_complex", args)
        self.assertIn("crop=in_h:in_h:(in_w*0.16):0", " ".join(args))
        self.assertIn("scale=416:416", " ".join(args))
        self.assertIn("pipe:4", args)

    def test_detect_branch_is_not_slower_than_the_picture_branches(self) -> None:
        """A 1 fps branch in the same filter graph made ffmpeg hand every output over in one burst per second (measured on
        the Pi: 5 frames at once, then nothing for ~1 s, so a latest-frame reader saw ~2 fps of a 5 fps stream)."""
        import re
        folder = Path("/tmp")
        p = bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", "ffmpeg", 5, 384,
                                  latest_detect=bridge.LatestFrame(), latest_hd=bridge.LatestFrame(), hd_fps=5)
        graph = " ".join(p.encoder_args(["-i", "test"], detect_pipe=4, hd_pipe=6))
        rates = {name: int(n) for name, n in re.findall(r"\[v_(disp|det|hd)\]fps=(\d+)", graph)}
        self.assertEqual(set(rates), {"disp", "det", "hd"})
        self.assertGreaterEqual(rates["det"], min(rates["disp"], rates["hd"]))

    def _hd_arrival_gaps(self, seconds: float = 5.0) -> list[float]:
        """Run the real filter graph on a synthetic 1080p30 source and return the gaps between HD frames as they arrive."""
        import os
        import subprocess
        import threading
        folder = Path("/tmp")
        p = bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", shutil.which("ffmpeg") or "ffmpeg",
                                  5, 384, latest_detect=bridge.LatestFrame(), latest_hd=bridge.LatestFrame(),
                                  hd_fps=5)
        det_r, det_w = os.pipe()
        hd_r, hd_w = os.pipe()
        args = p.encoder_args(["-re", "-f", "lavfi", "-i", "testsrc2=size=1920x1080:rate=30"], detect_pipe=det_w, hd_pipe=hd_w)
        proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, pass_fds=(det_w, hd_w))
        os.close(det_w)
        os.close(hd_w)
        stop = time.monotonic() + seconds
        arrivals: list[float] = []

        def drain(fd: int, record: bool) -> None:
            tail = b""
            while time.monotonic() < stop + 1:
                chunk = os.read(fd, 65536)
                if not chunk:
                    return
                if record:
                    data = tail + chunk
                    # every mjpeg frame starts with an SOI marker; count the ones that begin in this read
                    count = data.count(b"\xff\xd8\xff")
                    arrivals.extend([time.monotonic()] * count)
                    tail = data[-2:]

        threads = [threading.Thread(target=drain, args=(hd_r, True), daemon=True),
                   threading.Thread(target=drain, args=(det_r, False), daemon=True),
                   threading.Thread(target=lambda: proc.stdout.read(), daemon=True)]
        for t in threads:
            t.start()
        time.sleep(seconds + 0.5)
        proc.kill()
        proc.wait()
        os.close(hd_r)
        os.close(det_r)
        # a read that returns several frames at once is a burst: those frames share one arrival time
        distinct = sorted(set(round(a, 3) for a in arrivals))[1:]  # first read includes startup
        return [b - a for a, b in zip(distinct, distinct[1:])]

    @unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg not installed")
    def test_hd_frames_arrive_evenly_not_in_one_second_bursts(self) -> None:
        """Delivery, not config: runs the real graph with the bridge's default detect rate and bounds the HD gap.

        The 1 s burst needs the Pi's load to show (a fast Mac does not reproduce it with a 1 fps detect branch), so
        this guards the delivered behaviour here and the Pi measurement in docs/X2D_BRIDGE_CAMERA.md is the control."""
        gaps = self._hd_arrival_gaps()
        self.assertTrue(gaps, "no HD frames arrived")
        self.assertLess(max(gaps), 0.5, f"HD frames arrived with a {max(gaps):.2f} s gap at 5 fps")

    def test_detect_endpoint_served(self) -> None:
        import urllib.request
        import json
        latest = bridge.LatestFrame()
        det = bridge.LatestFrame()
        latest.update(b"\xff\xd8frame\xff\xd9")
        det.update(b"\xff\xd8detect\xff\xd9")
        server = bridge.BridgeServer(("127.0.0.1", 0), latest, FakePipeline(True), latest_detect=det)
        port = server.server_address[1]
        import threading
        t = threading.Thread(target=server.serve_forever, daemon=True)
        t.start()
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/x2d/detect.jpg") as r:
                self.assertEqual(r.read(), b"\xff\xd8detect\xff\xd9")
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/x2d/frame.jpg") as r:
                self.assertEqual(r.read(), b"\xff\xd8frame\xff\xd9")
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/x2d/health.json") as r:
                data = json.loads(r.read().decode())
                self.assertIn("detectSequence", data)
                self.assertEqual(data["detectSequence"], 1)
        finally:
            server.shutdown()
            server.server_close()


class MjpegStreamTests(unittest.TestCase):
    """/x2d/stream.mjpg: the HD frames as one multipart stream, so a viewer (OctoEverywhere's Alternative Webcam) needs no
    second decoder of the printer's camera."""

    def _serve(self, latest_hd):
        import threading
        latest = bridge.LatestFrame()
        server = bridge.BridgeServer(("127.0.0.1", 0), latest, FakePipeline(True), latest_hd=latest_hd)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        return server, server.server_address[1]

    def test_streams_new_hd_frames_as_multipart(self) -> None:
        import http.client
        import threading
        hd = bridge.LatestFrame()
        hd.update(b"\xff\xd8one\xff\xd9")
        server, port = self._serve(hd)
        try:
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            conn.request("GET", "/x2d/stream.mjpg")
            r = conn.getresponse()
            self.assertEqual(r.status, 200)
            self.assertTrue(r.getheader("Content-Type").startswith("multipart/x-mixed-replace; boundary="))
            threading.Timer(0.3, lambda: hd.update(b"\xff\xd8two\xff\xd9")).start()
            body = b""
            while b"two" not in body:
                chunk = r.read1(4096)
                if not chunk:
                    break
                body += chunk
            self.assertIn(b"\xff\xd8one\xff\xd9", body)
            self.assertIn(b"\xff\xd8two\xff\xd9", body)
            self.assertIn(b"Content-Type: image/jpeg", body)
            conn.close()
        finally:
            server.shutdown()
            server.server_close()

    def test_no_frame_yet_is_503_not_an_empty_stream(self) -> None:
        import urllib.error
        import urllib.request
        server, port = self._serve(bridge.LatestFrame())
        try:
            with self.assertRaises(urllib.error.HTTPError) as ctx:
                urllib.request.urlopen(f"http://127.0.0.1:{port}/x2d/stream.mjpg", timeout=5)
            self.assertEqual(ctx.exception.code, 503)
        finally:
            server.shutdown()
            server.server_close()

    def test_stream_ends_when_frames_go_stale(self) -> None:
        import http.client
        hd = bridge.LatestFrame()
        hd.update(b"\xff\xd8old\xff\xd9")
        server, port = self._serve(hd)
        old = bridge.STREAM_STALE_SECONDS
        bridge.STREAM_STALE_SECONDS = 0.4
        try:
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            conn.request("GET", "/x2d/stream.mjpg")
            r = conn.getresponse()
            data = r.read()  # returns only when the server closes the stream
            self.assertIn(b"old", data)
            conn.close()
        finally:
            bridge.STREAM_STALE_SECONDS = old
            server.shutdown()
            server.server_close()

    def test_viewer_slot_is_returned_when_the_client_leaves(self) -> None:
        import http.client
        import time
        hd = bridge.LatestFrame()
        hd.update(b"\xff\xd8x\xff\xd9")
        server, port = self._serve(hd)
        try:
            for _ in range(bridge.MAX_STREAM_VIEWERS + 2):   # more connects than slots: each must free its own
                c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                c.request("GET", "/x2d/stream.mjpg")
                self.assertEqual(c.getresponse().status, 200)
                c.close()
                hd.update(b"\xff\xd8y\xff\xd9")   # a new frame, so the server notices the closed socket on write
                deadline = time.monotonic() + 3
                while server.stream_viewers and time.monotonic() < deadline:
                    hd.update(b"\xff\xd8z\xff\xd9")
                    time.sleep(0.05)
                self.assertEqual(server.stream_viewers, 0)
        finally:
            server.shutdown()
            server.server_close()

    def test_viewers_are_capped(self) -> None:
        import http.client
        hd = bridge.LatestFrame()
        hd.update(b"\xff\xd8x\xff\xd9")
        server, port = self._serve(hd)
        conns = []
        try:
            for _ in range(bridge.MAX_STREAM_VIEWERS):
                c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                c.request("GET", "/x2d/stream.mjpg")
                self.assertEqual(c.getresponse().status, 200)
                conns.append(c)
            extra = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
            extra.request("GET", "/x2d/stream.mjpg")
            self.assertEqual(extra.getresponse().status, 503)
            extra.close()
        finally:
            for c in conns:
                c.close()
            server.shutdown()
            server.server_close()


class BridgeUrlTests(unittest.TestCase):
    def test_accepts_private_literal_ip_and_fixed_path(self) -> None:
        self.assertEqual(
            patch.validate_bridge_url("http://10.0.0.82:8091/x2d/frame.jpg"),
            "http://10.0.0.82:8091/x2d/frame.jpg",
        )

    def test_rejects_public_ip(self) -> None:
        with self.assertRaises(patch.PatchError):
            patch.validate_bridge_url("http://8.8.8.8:8091/x2d/frame.jpg")

    def test_rejects_credentials_query_and_wrong_path(self) -> None:
        bad = (
            "http://user:pass@10.0.0.82:8091/x2d/frame.jpg",
            "http://10.0.0.82:8091/x2d/frame.jpg?token=secret",
            "http://10.0.0.82:8091/arbitrary.jpg",
        )
        for raw in bad:
            with self.subTest(raw=raw), self.assertRaises(patch.PatchError):
                patch.validate_bridge_url(raw)


WEB_FIXTURE = (
    'static void sendWorkshopMediaStatus(int code = 200) {}\n'
    'static void handleWorkshopMediaVideoStart() {}\n'
    'static void handleWorkshopMediaVideoPause() {}\n'
    'void initWebServer() {\n'
    '  SECURE_POST("/os12/media/video/start", handleWorkshopMediaVideoStart);\n'
    '}\n'
)
CONFIGURED = "http://10.0.0.82:8091/x2d/frame.jpg"


def make_repo(root: Path, ownership_stop: bool = True) -> None:
    (root / "src").mkdir()
    (root / "include").mkdir()
    prepare_reconstructed_backend(
        ROOT / "firmware/platform/media/ws350_media_backend.cpp",
        root / "src/ws350_media_backend.cpp",
        ownership_stop,
    )
    shutil.copyfile(ROOT / "firmware/platform/media/ws350_media_backend.h", root / "include/ws350_media_backend.h")
    (root / "src/web_server.cpp").write_text(WEB_FIXTURE, encoding="utf-8")
    write_smart_hub_fixture(root / "src/smart_hub.cpp")


def snapshot(root: Path) -> dict[str, str]:
    return {str(p.relative_to(root)): p.read_text(encoding="utf-8") for p in sorted(root.rglob("*")) if p.is_file()}


def function_body(text: str, signature: str) -> str:
    start = text.index(signature)
    end = text.index("\n}\n", start)
    return text[start:end]


class AsyncWorkerTests(unittest.TestCase):
    def apply_fixture(self, ownership_stop: bool = True) -> str:
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            make_repo(repo, ownership_stop)
            patch.apply(repo, CONFIGURED)
            return (repo / "src/ws350_media_backend.cpp").read_text(encoding="utf-8")

    def test_network_io_runs_only_on_worker(self) -> None:
        text = self.apply_fixture()
        self.assertEqual(text.count(patch.ASYNC_MARKER), 1)
        self.assertIn('xTaskCreatePinnedToCore(x2dFetchWorker, "x2d-fetch"', text)
        self.assertIn("#include <freertos/semphr.h>", text)
        renderer = function_body(text, "void Ws350MediaBackend::renderX2dBridgeFrame(uint32_t nowMs)")
        for forbidden in ("HTTPClient", "http.GET", "getStreamPtr", "fillRect"):
            self.assertNotIn(forbidden, renderer)
        self.assertIn("tft.drawJpg(gX2dDisplayFrame", renderer)
        self.assertIn("gX2dDisplayBytes = frameBytes;", renderer)
        # The viewport fits the frame's real JPEG size, so the bridge may send viewer-sized frames.
        self.assertIn("x2dViewportOrigin(gX2dDisplayFrame, frameBytes, &x, &y)", renderer)
        self.assertIn("static bool x2dJpegSize(", text)
        # Evidence capture redraws the last frame offscreen; defined on every board.
        self.assertIn("bool x2dRedrawLastFrame() {", text)
        # The decode happens after the lock is released.
        self.assertLess(renderer.index("xSemaphoreGive"), renderer.index("tft.drawJpg"))

    def test_generation_is_revalidated_under_the_lock(self) -> None:
        text = self.apply_fixture()
        worker = function_body(text, "static void x2dFetchWorker(void*)")
        take = worker.index("xSemaphoreTake(gX2dFrameMutex")
        check = worker.index("generation == gX2dFetchGeneration")
        give = worker.index("xSemaphoreGive(gX2dFrameMutex)")
        self.assertLess(take, check)
        self.assertLess(check, give)
        setter = function_body(text, "static void x2dSetFetchEnabled(bool enabled, bool clearPublished)")
        self.assertLess(setter.index("xSemaphoreTake"), setter.index("++gX2dFetchGeneration"))
        self.assertLess(setter.index("gX2dPublishedBytes = 0U"), setter.index("xSemaphoreGive"))

    def test_session_lifecycle_gates_worker(self) -> None:
        text = self.apply_fixture()
        self.assertIn("if (!x2dBeginFetchSession()) return false;", text)
        pause = function_body(text, "bool Ws350MediaBackend::pauseVideo(bool paused)")
        self.assertIn("x2dSetFetchEnabled(!paused, true);", pause)
        stop = function_body(text, "bool Ws350MediaBackend::stopMedia()")
        self.assertIn(patch.STOP_ANCHORS[0] + patch.STOP_ADDITION, stop)

    def test_legacy_stop_form_is_accepted(self) -> None:
        text = self.apply_fixture(ownership_stop=False)
        self.assertIn(patch.STOP_ANCHORS[1] + patch.STOP_ADDITION, text)
        self.assertEqual(text.count("x2dStopFetchSession();"), 1)


class PatchIntegrationTests(unittest.TestCase):
    def test_overlay_patches_reconstructed_copy_not_canonical_assets(self) -> None:
        canonical_cpp = ROOT / "firmware/platform/media/ws350_media_backend.cpp"
        canonical_h = ROOT / "firmware/platform/media/ws350_media_backend.h"
        before_cpp = canonical_cpp.read_text(encoding="utf-8")
        before_h = canonical_h.read_text(encoding="utf-8")
        self.assertNotIn("HTTPClient", before_cpp)
        self.assertNotIn("kX2dBridgeSource", before_cpp)
        self.assertNotIn("X2dBridge", before_h)

        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            src = repo / "src"
            include = repo / "include"
            src.mkdir()
            include.mkdir()
            backend = src / "ws350_media_backend.cpp"
            backend_h = include / "ws350_media_backend.h"
            web = src / "web_server.cpp"
            smart_hub = src / "smart_hub.cpp"
            prepare_reconstructed_backend(canonical_cpp, backend)
            shutil.copyfile(canonical_h, backend_h)
            web.write_text(
                'static void sendWorkshopMediaStatus(int code = 200) {}\n'
                'static void handleWorkshopMediaVideoStart() {}\n'
                'static void handleWorkshopMediaVideoPause() {}\n'
                'void initWebServer() {\n'
                '  SECURE_POST("/os12/media/video/start", handleWorkshopMediaVideoStart);\n'
                '}\n',
                encoding="utf-8",
            )
            write_smart_hub_fixture(smart_hub)

            configured = "http://10.0.0.82:8091/x2d/frame.jpg"
            patch.apply(repo, configured)

            backend_text = backend.read_text(encoding="utf-8")
            header_text = backend_h.read_text(encoding="utf-8")
            web_text = web.read_text(encoding="utf-8")
            smart_hub_text = smart_hub.read_text(encoding="utf-8")
            self.assertIn(f'#define WORKSHOP_X2D_BRIDGE_URL "{configured}"', backend_text)
            self.assertIn("#include <HTTPClient.h>", backend_text)
            self.assertIn('kX2dBridgeSource[] = "x2d-bridge"', backend_text)
            self.assertIn("renderX2dBridgeFrame", backend_text)
            self.assertIn("X2dBridge", header_text)
            self.assertIn('media.playMjpeg("x2d-bridge", millis())', web_text)
            self.assertIn('smartHubShowPage("media-video")', web_text)
            self.assertIn(
                'SECURE_POST("/os12/media/video/start-x2d-bridge", handleWorkshopMediaVideoStartX2dBridge);',
                web_text,
            )
            self.assertNotIn('server.on("/os12/media/video/start-x2d-bridge"', web_text)
            self.assertIn(patch.SMART_HUB_X2D_START_REPLACEMENT, smart_hub_text)
            self.assertIn(patch.SMART_HUB_MEDIA_HINT_REPLACEMENT, smart_hub_text)
            self.assertIn(patch.SMART_HUB_ACTIVE_HINT_REPLACEMENT, smart_hub_text)
            self.assertIn("directVideoViewer", smart_hub_text)
            self.assertIn("const bool buffered = !directVideoViewer && hubEnsureFrame();", smart_hub_text)
            self.assertNotIn(patch.SMART_HUB_DEMO_START_ANCHOR, smart_hub_text)

        self.assertEqual(canonical_cpp.read_text(encoding="utf-8"), before_cpp)
        self.assertEqual(canonical_h.read_text(encoding="utf-8"), before_h)

    def test_overlay_refuses_double_application(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            make_repo(repo)
            patch.apply(repo, CONFIGURED)
            before = snapshot(repo)
            with self.assertRaises(patch.PatchError):
                patch.apply(repo, CONFIGURED)
            self.assertEqual(snapshot(repo), before)

    def test_late_anchor_failure_writes_nothing(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            make_repo(repo)
            hub = repo / "src/smart_hub.cpp"
            hub.write_text(hub.read_text(encoding="utf-8").replace(patch.SMART_HUB_COMPOSITOR_ANCHOR, ""), encoding="utf-8")
            before = snapshot(repo)
            with self.assertRaises(patch.PatchError):
                patch.apply(repo, CONFIGURED)
            self.assertEqual(snapshot(repo), before)


class WaitingIsNotPlayingTests(unittest.TestCase):
    """K6: a session that has drawn no frame is not "Video playing" and not a green Playing lamp."""

    PAGES = (Path(__file__).resolve().parents[1] / "firmware/platform/ui/more_pages.cppfrag").read_text(encoding="utf-8")

    def test_backend_counts_frames_drawn_in_the_session(self) -> None:
        block = patch.RENDER_X2D
        self.assertIn("gX2dFramesShown = gX2dFramesShown + 1U;", block)
        self.assertLess(block.index("tft.drawJpg("), block.index("gX2dFramesShown = gX2dFramesShown + 1U;"))
        begin = patch.ASYNC_BLOCK[patch.ASYNC_BLOCK.index("static bool x2dBeginFetchSession()"):]
        self.assertLess(begin.index("gX2dFramesShown = 0U;"), begin.index("x2dSetFetchEnabled(true, true);"))
        self.assertIn('extern "C" uint32_t workshop_x2d_frames_shown(void)', patch.ASYNC_BLOCK)

    def test_page_says_waiting_until_a_frame_is_drawn(self) -> None:
        pages = self.PAGES
        self.assertIn("workshop_x2d_frames_shown() == 0", pages)
        idle = pages[pages.index("static void wsDrawVideoIdle"):pages.index("static void wsDrawVideoControls")]
        self.assertIn('waiting ? "No picture yet"', idle)  # both the camera and the video-test wording
        self.assertEqual(idle.count('"No picture yet"'), 2)
        row = pages[pages.index("case R::VideoPause"):]
        row = row[:row.index("default:")]
        self.assertLess(row.index("wsPictureWaiting()"), row.index('"Playing"'))
        self.assertIn("Waiting for picture", row)
        # the control row is redrawn when the first frame turns waiting into playing
        self.assertIn("g_wsPictureRedraw.stale(wsPictureWaiting())", pages)  # against what the row last showed
        self.assertIn("g_wsPictureRedraw.drew(wsPictureWaiting())", pages)
        self.assertNotIn("g_wsPictureWasWaiting", pages)


if __name__ == "__main__":
    unittest.main()
