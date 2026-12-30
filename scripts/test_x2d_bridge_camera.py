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


class FakeClock:
    def __init__(self) -> None:
        self.now = 1000.0

    def __call__(self) -> float:
        return self.now


class ScriptedStop:
    """Stands in for the supervisor's stop event: every wait advances the fake clock, and the run ends after `seconds`."""

    def __init__(self, clock: FakeClock, seconds: float, each_second=None) -> None:
        self.clock, self.until, self.each_second, self.waits = clock, clock.now + seconds, each_second, []

    def wait(self, seconds: float) -> bool:
        self.waits.append(seconds)
        self.clock.now += seconds
        if self.each_second is not None:
            self.each_second()
        return self.clock.now >= self.until


class RecoveringPipeline:
    """A pipeline whose running() answer the test scripts; it counts starts and stops."""

    def __init__(self, running: bool = False) -> None:
        self.is_running, self.starts, self.stops, self.restarts, self.last_error = running, 0, 0, 0, None

    def running(self) -> bool:
        return self.is_running

    def start(self) -> None:
        self.starts += 1

    def stop(self) -> None:
        self.stops += 1


class RecoveryTests(unittest.TestCase):
    """The 15 Dec 2026 loop: the H2D's stream froze every few seconds and the bridge restarted FFmpeg 100 times an hour."""

    def delays(self, stop: ScriptedStop) -> list[float]:
        return [w for w in stop.waits if w != 1.0]

    def test_repeated_failed_recovery_climbs_the_backoff_and_stays_at_its_top(self) -> None:
        clock = FakeClock()
        stop = ScriptedStop(clock, 400)
        pipeline = RecoveringPipeline(running=False)
        bridge.supervise(pipeline, bridge.LatestFrame(), stop, clock=clock)
        self.assertEqual(self.delays(stop)[:7], [2.0, 5.0, 15.0, 30.0, 60.0, 60.0, 60.0])
        self.assertGreaterEqual(pipeline.starts, 6)

    def test_a_frozen_picture_after_each_restart_does_not_reset_the_backoff(self) -> None:
        """The defect: frames arrived after every restart, so the delay went back to 2 s each time."""
        clock = FakeClock()
        latest = bridge.LatestFrame()
        pipeline = RecoveringPipeline(running=True)
        jpeg = b"\xff\xd8same\xff\xd9"

        def frozen_source() -> None:  # the same bytes every second: fresh by age, frozen by content
            latest.update(jpeg)
            latest._changed_monotonic -= 1.0

        stop = ScriptedStop(clock, 400, frozen_source)
        latest.update(jpeg)
        bridge.supervise(pipeline, latest, stop, clock=clock)
        delays = self.delays(stop)
        self.assertGreaterEqual(len(delays), 4)
        self.assertEqual(delays[:4], [2.0, 5.0, 15.0, 30.0])
        self.assertLessEqual(pipeline.starts, 8, "restarts stay bounded while the picture is frozen")

    def backoff_after(self, healthy_seconds: float, stall_every: float = 0.0, stall_for: float = 0.0) -> list[float]:
        """Fail twice, then run for `healthy_seconds` (optionally with a delivery stall of `stall_for` s every
        `stall_every` s, too short to restart anything), then fail again: the delays the supervisor used."""
        clock = FakeClock()
        latest = bridge.LatestFrame()
        pipeline = RecoveringPipeline(running=False)
        counter = [0]
        stop = None

        def source() -> None:
            if pipeline.starts == 2 and not hasattr(pipeline, "up_from"):
                pipeline.up_from = clock.now
                pipeline.is_running = True
            up = clock.now - getattr(pipeline, "up_from", clock.now)
            stalled = bool(stall_every) and (up % stall_every) < stall_for
            if stalled:   # no frame this second: the newest one ages past the viewer's limit, not the restart limit
                latest._updated_monotonic = time.monotonic() - (bridge.STREAM_STALE_SECONDS + 1)
            else:
                counter[0] += 1
                latest.update(b"\xff\xd8" + str(counter[0]).encode() + b"\xff\xd9")
            if hasattr(pipeline, "up_from") and up >= healthy_seconds:
                pipeline.is_running = False
                if pipeline.starts >= 3:
                    stop.until = clock.now

        stop = ScriptedStop(clock, 10_000, source)
        bridge.supervise(pipeline, latest, stop, clock=clock)
        return self.delays(stop)

    def test_backoff_resets_only_after_sustained_health(self) -> None:
        self.assertEqual(self.backoff_after(bridge.HEALTHY_RESET_SECONDS / 2)[:3], [2.0, 5.0, 15.0],
                         "health shorter than the reset time: the delay keeps climbing")
        self.assertEqual(self.backoff_after(bridge.HEALTHY_RESET_SECONDS + 5)[:3], [2.0, 5.0, 2.0],
                         "sustained health: the delay starts again")
        self.assertGreaterEqual(bridge.HEALTHY_RESET_SECONDS, 3 * bridge.FROZEN_SECONDS,
                                "one frame, or one frozen-detection period, must not count as recovered")

    def test_uptime_with_recurring_short_stalls_is_not_sustained_health(self) -> None:
        """The H2D on 15 Dec 2026: gaps of 5 to 11 s every 10 to 15 s. Nothing restarts, and nothing is recovered."""
        delays = self.backoff_after(4 * bridge.HEALTHY_RESET_SECONDS, stall_every=30.0, stall_for=8.0)
        self.assertEqual(delays[:3], [2.0, 5.0, 15.0], "four reset-times of uptime, never 120 s without a stall")
        self.assertEqual(len(delays), 3, "the stalls themselves restarted nothing")

    def test_recovery_state_counts_unbroken_health_only(self) -> None:
        state = bridge.RecoveryState(failures=3, started=0.0)
        state = state.after_tick(10.0, True)
        state = state.after_tick(10.0 + bridge.HEALTHY_RESET_SECONDS - 1, True)
        self.assertEqual(state.failures, 3)
        state = state.after_tick(10.0 + bridge.HEALTHY_RESET_SECONDS, False)       # one degraded pass
        state = state.after_tick(10.0 + bridge.HEALTHY_RESET_SECONDS + 1, True)    # the count starts again here
        self.assertEqual(state.failures, 3)
        state = state.after_tick(10.0 + 2 * bridge.HEALTHY_RESET_SECONDS, True)
        self.assertEqual(state.failures, 3)
        state = state.after_tick(10.0 + 2 * bridge.HEALTHY_RESET_SECONDS + 1, True)
        self.assertEqual(state.failures, 0)

    def test_startup_grace_restarts_nothing_and_is_not_health(self) -> None:
        clock = FakeClock()
        pipeline = RecoveringPipeline(running=True)
        stop = ScriptedStop(clock, bridge.STALL_SECONDS - 2)          # no frame yet, still inside the grace period
        bridge.supervise(pipeline, bridge.LatestFrame(), stop, clock=clock)
        self.assertEqual((pipeline.stops, pipeline.starts), (0, 0))
        self.assertEqual(bridge.camera_state(pipeline, bridge.LatestFrame(), 100.0, 101.0), "starting")
        self.assertIsNone(bridge.RecoveryState(2, 0.0).after_tick(5.0, False).healthy_since)

    def test_health_ok_and_state_always_agree(self) -> None:
        import json
        import threading
        import urllib.error
        import urllib.request
        jpeg = b"\xff\xd8frame\xff\xd9"

        def fresh() -> "bridge.LatestFrame":
            latest = bridge.LatestFrame()
            latest.update(jpeg)
            return latest

        def aged(seconds: float) -> "bridge.LatestFrame":
            latest = fresh()
            latest._updated_monotonic -= seconds
            return latest

        def frozen() -> "bridge.LatestFrame":
            latest = fresh()
            latest._changed_monotonic -= bridge.FROZEN_SECONDS + 1
            latest.update(jpeg)
            return latest

        def backing_off() -> RecoveringPipeline:
            pipeline = RecoveringPipeline(running=False)
            pipeline.backoff_until = time.monotonic() + 30
            return pipeline

        long_up, just_up = 600, 1
        cases = [  # the frames are made just before each read: a case's own age must not include the cases before it
            ("ok", fresh, lambda: RecoveringPipeline(True), long_up),
            ("ok", fresh, lambda: RecoveringPipeline(True), just_up),
            ("starting", bridge.LatestFrame, lambda: RecoveringPipeline(True), just_up),
            ("starting", lambda: aged(bridge.STREAM_STALE_SECONDS + 1), lambda: RecoveringPipeline(True), just_up),
            ("stalled", lambda: aged(bridge.STREAM_STALE_SECONDS + 1), lambda: RecoveringPipeline(True), long_up),
            ("stalled", lambda: aged(bridge.STALL_SECONDS + 1), lambda: RecoveringPipeline(True), long_up),
            ("frozen", frozen, lambda: RecoveringPipeline(True), long_up),
            ("frozen", frozen, lambda: RecoveringPipeline(True), just_up),
            ("exited", fresh, lambda: RecoveringPipeline(False), long_up),
            ("backing_off", fresh, backing_off, long_up),
        ]
        for expected, make_latest, make_pipeline, up in cases:
            latest, pipeline = make_latest(), make_pipeline()
            pipeline.started_monotonic = time.monotonic() - up
            server = bridge.BridgeServer(("127.0.0.1", 0), latest, pipeline)
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                url = f"http://127.0.0.1:{server.server_address[1]}/x2d/health.json"
                try:
                    with urllib.request.urlopen(url) as response:
                        status, data = response.status, json.loads(response.read().decode())
                except urllib.error.HTTPError as error:
                    status, data = error.code, json.loads(error.read().decode())
                    error.close()
            finally:
                server.shutdown()
                server.server_close()
            self.assertEqual(data["state"], expected)
            self.assertEqual(data["ok"], data["state"] == "ok", (expected, data))
            self.assertEqual(status, 200 if data["ok"] else 503)

    def test_healthy_moving_images_never_restart(self) -> None:
        clock = FakeClock()
        latest = bridge.LatestFrame()
        pipeline = RecoveringPipeline(running=True)
        counter = [0]

        def moving_source() -> None:
            counter[0] += 1
            latest.update(b"\xff\xd8" + str(counter[0]).encode() + b"\xff\xd9")

        stop = ScriptedStop(clock, 300, moving_source)
        bridge.supervise(pipeline, latest, stop, clock=clock)
        self.assertEqual((pipeline.stops, pipeline.starts), (0, 0))

    def test_a_stationary_scene_with_sensor_noise_is_healthy(self) -> None:
        """A still bed is not a frozen stream: real frames differ by a few bytes each time."""
        latest = bridge.LatestFrame()
        for i in range(5):
            latest.update(b"\xff\xd8still-scene" + bytes([i]) + b"\xff\xd9")
            latest._changed_monotonic -= bridge.FROZEN_SECONDS - 1   # almost, but never, frozen for the limit
        self.assertIsNone(bridge.needs_restart(FakePipeline(True), latest, 0.0, bridge.STALL_SECONDS + 5))
        self.assertEqual(bridge.camera_state(FakePipeline(True), latest, 0.0, bridge.STALL_SECONDS + 5), "ok")

    def test_health_states_name_what_is_wrong(self) -> None:
        late = bridge.STALL_SECONDS + 5
        jpeg = b"\xff\xd8frame\xff\xd9"
        empty = bridge.LatestFrame()
        self.assertEqual(bridge.camera_state(FakePipeline(True), empty, 100.0, 101.0), "starting")
        stale = bridge.LatestFrame()
        stale.update(jpeg)
        stale._updated_monotonic -= bridge.STREAM_STALE_SECONDS + 1
        self.assertEqual(bridge.camera_state(FakePipeline(True), stale, 100.0, 101.0), "starting",
                         "just restarted, newest frame from before the restart: not ok yet")
        self.assertEqual(bridge.camera_state(FakePipeline(True), empty, 0.0, late), "stalled")
        self.assertEqual(bridge.camera_state(FakePipeline(False), empty, 0.0, 1.0), "exited")
        frozen = bridge.LatestFrame()
        frozen.update(jpeg)
        frozen._changed_monotonic -= bridge.FROZEN_SECONDS + 1
        frozen.update(jpeg)
        self.assertEqual(bridge.camera_state(FakePipeline(True), frozen, 0.0, late), "frozen")
        old = bridge.LatestFrame()
        old.update(jpeg)
        old._updated_monotonic -= bridge.STALL_SECONDS + 1
        self.assertEqual(bridge.camera_state(FakePipeline(True), old, 0.0, late), "stalled")
        waiting = RecoveringPipeline(running=False)
        waiting.backoff_until = time.monotonic() + 30
        self.assertEqual(bridge.camera_state(waiting, empty, 0.0, 1.0), "backing_off")

    def test_ffmpeg_messages_are_sorted_into_fault_kinds(self) -> None:
        cases = {
            b"[rtsp @ 0x1] DTS discontinuity in stream 0: packet 40 with DTS 119793, packet 41 with DTS 21875148": "timestamps",
            b"[vost#0:0/mjpeg @ 0x1] Non-monotonic DTS; previous: 5, current: 3": "timestamps",
            b"[rtsp @ 0x1] method DESCRIBE failed: 401 Unauthorized": "auth",
            b"[in#0 @ 0x1] Error opening input: Server returned 401 Unauthorized (authorization failed)": "auth",
            b"[h264 @ 0x1] error while decoding MB 12 4, bytestream -5": "decoder",
            b"[in#0 @ 0x1] Error opening input: Invalid data found when processing input": "decoder",
            b"[tcp @ 0x1] Connection to tcp://10.0.0.106:322 failed: Connection refused": "transport",
            b"[in#0 @ 0x1] Error opening input: Operation timed out": "transport",
            b"[in#0/rtsp @ 0x1] Error during demuxing: Connection reset by peer": "transport",
        }
        for line, kind in cases.items():
            self.assertEqual(bridge.classify_fault(line), kind, line)
        self.assertIsNone(bridge.classify_fault(b"frame=  100 fps=5.0 q=5.0 size=N/A"))
        self.assertIsNone(bridge.classify_fault(b"[out#1/image2pipe @ 0x1] Error muxing a packet"),
                          "our own stop closes the pipes; that is not a camera fault")

    def test_health_reports_state_faults_and_backoff(self) -> None:
        import json
        import threading
        import urllib.error
        import urllib.request
        latest = bridge.LatestFrame()
        jpeg = b"\xff\xd8frame\xff\xd9"
        latest.update(jpeg)
        latest._changed_monotonic -= bridge.FROZEN_SECONDS + 1
        latest.update(jpeg)
        pipeline = RecoveringPipeline(running=True)
        pipeline.fault_counts = {"timestamps": 3}
        pipeline.restart_reason = "camera frame unchanged for 20 s"
        pipeline.backoff_seconds = 15.0
        server = bridge.BridgeServer(("127.0.0.1", 0), latest, pipeline)
        server.started_monotonic = time.monotonic() - 60
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            with self.assertRaises(urllib.error.HTTPError) as caught:
                urllib.request.urlopen(f"http://127.0.0.1:{server.server_address[1]}/x2d/health.json")
            data = json.loads(caught.exception.read().decode())
            caught.exception.close()
        finally:
            server.shutdown()
            server.server_close()
        self.assertFalse(data["ok"])
        self.assertEqual(data["state"], "frozen")
        self.assertEqual(data["faults"], {"timestamps": 3})
        self.assertEqual(data["restartReason"], "camera frame unchanged for 20 s")
        self.assertEqual(data["restartBackoffSeconds"], 15.0)

    def test_stop_reaps_an_encoder_that_ignores_terminate_and_closes_every_pipe(self) -> None:
        import os
        import subprocess
        import sys
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            pipeline = bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", "ffmpeg", 5, 384)
            stubborn = subprocess.Popen(
                [sys.executable, "-c", "import signal,time,sys; signal.signal(signal.SIGTERM, signal.SIG_IGN); print('up', flush=True); time.sleep(60)"],
                stdout=subprocess.PIPE)
            self.assertEqual(stubborn.stdout.readline().strip(), b"up")
            pipeline.encoder = stubborn
            pipeline._hd_r, pipeline._hd_w = os.pipe()
            pipeline._detect_r, pipeline._detect_w = os.pipe()
            fds = (pipeline._hd_r, pipeline._hd_w, pipeline._detect_r, pipeline._detect_w)
            pipeline.stop()
            self.assertIsNotNone(stubborn.poll(), "the encoder was left running")
            self.assertFalse(pipeline.running())
            for fd in fds:
                with self.assertRaises(OSError):
                    os.fstat(fd)
            stubborn.stdout.close()


@unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg not installed")
class TimestampJumpTests(unittest.TestCase):
    """The H2D's stream jumps about 240 s every second or two (capture of 15 Dec 2026, docs/X2D_BRIDGE_CAMERA.md).

    The pts-based fps filter fills each jump with copies of the last frame; frames stamped on arrival have no jump."""

    def frames(self, input_args: list[str]) -> list[bytes]:
        import subprocess
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            clip = folder / "jump.mkv"
            subprocess.run(
                ["ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc2=size=320x240:rate=30:duration=2",
                 "-vf", "setpts=PTS+if(gte(N\\,30)\\,60/TB\\,0)", "-c:v", "mjpeg", "-q:v", "5", "-copyts", str(clip)],
                check=True)
            pipeline = bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", "ffmpeg", 5, 384)
            # Fed through a pipe over two seconds, as a stream arrives: a file read at once has no arrival times.
            data = clip.read_bytes()
            proc = subprocess.Popen(pipeline.encoder_args([*input_args, "-f", "matroska", "-i", "pipe:0"]), stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            collected: list[bytes] = []
            import threading
            reader = threading.Thread(target=lambda: collected.append(proc.stdout.read()), daemon=True)
            reader.start()
            step = max(1, len(data) // 20)
            for offset in range(0, len(data), step):
                proc.stdin.write(data[offset:offset + step])
                proc.stdin.flush()
                time.sleep(0.1)
            proc.stdin.close()
            self.assertEqual(proc.wait(timeout=120), 0)
            reader.join(timeout=10)
            proc.stdout.close()
            out = collected[0] if collected else b""
        frames, start = [], out.find(b"\xff\xd8")
        while start >= 0:
            end = out.find(b"\xff\xd9", start + 2)
            if end < 0:
                break
            frames.append(out[start:end + 2])
            start = out.find(b"\xff\xd8", end + 2)
        return frames

    @staticmethod
    def longest_run(frames: list[bytes]) -> int:
        best = run = 0
        last = None
        for frame in frames:
            run = run + 1 if frame == last else 1
            best, last = max(best, run), frame
        return best

    def test_a_timestamp_jump_becomes_duplicate_frames_without_arrival_stamps(self) -> None:
        frames = self.frames([])
        self.assertGreater(self.longest_run(frames), 5 * bridge.FROZEN_SECONDS,
                           "the control: a 60 s jump at 5 fps is about 300 copies, longer than the frozen limit")

    def test_arrival_stamps_leave_no_duplicates_across_a_timestamp_jump(self) -> None:
        frames = self.frames(bridge.ARRIVAL_TIMESTAMP_ARGS)
        self.assertTrue(frames, "no frames")
        self.assertGreaterEqual(len(set(frames)), 5)
        self.assertLess(self.longest_run(frames), 5 * bridge.FROZEN_SECONDS / 4, "far under the frozen limit, with room for a slow runner")

    def test_the_printer_stream_is_read_with_arrival_stamps(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            url = folder / "rtsp-url"
            url.write_text("rtsps://bblp:abcd1234@10.0.0.38:322/streaming/live/1\n", encoding="utf-8")
            url.chmod(0o600)
            pipeline = bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", "ffmpeg", 5, 384, rtsp_url_file=url)
            args = pipeline.rtsp_input_args()
        joined = " ".join(args)
        self.assertIn("-rtsp_transport tcp", joined)
        self.assertIn(" ".join(bridge.ARRIVAL_TIMESTAMP_ARGS), joined)
        self.assertLess(args.index(bridge.ARRIVAL_TIMESTAMP_ARGS[0]), args.index("-i"), "an input option goes before -i")

    def test_only_the_rtsp_reader_gets_arrival_stamps(self) -> None:
        """Every rtsps:// printer (X2D, H2D) goes through rtsp_input_args. The Mac's bambu_source pipe keeps its own
        input options, and a port-6000 printer is read from a socket with no FFmpeg at all."""
        import inspect
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            pipeline = bridge.CameraPipeline(bridge.LatestFrame(), folder, folder, folder / "url.txt", "ffmpeg", 5, 384)
            self.assertNotIn(bridge.ARRIVAL_TIMESTAMP_ARGS[0], pipeline.encoder_args(["-f", "h264", "-i", "pipe:0"]))
        source = inspect.getsource(bridge.CameraPipeline.start)
        self.assertEqual(source.count("rtsp_input_args()"), 1)
        self.assertNotIn("ARRIVAL_TIMESTAMP_ARGS", source)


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

    def test_camera_words_name_what_to_check_now(self) -> None:
        """The camera comes from the Pi over the printer's LAN stream; no hint sends anyone to the Mac or an X2D."""
        import apply_workshop_os12_x2d_viewer_polish as polish
        hint = patch.ASYNC_BLOCK[patch.ASYNC_BLOCK.index("workshop_x2d_wait_hint(void) {"):]
        hint = hint[:hint.index("\n}\n")]
        self.assertIn("LAN Only Liveview", hint)
        self.assertIn("LAN Only Liveview", polish.CAMERA_HINT_NEW)
        shown = [hint, polish.ROW_LABEL_NEW, polish.PAGE_TITLE_NEW, polish.CAMERA_HINT_NEW, patch.SMART_HUB_MEDIA_HINT_REPLACEMENT,
                 patch.SMART_HUB_IDLE_HINT_REPLACEMENT, patch.SMART_HUB_ACTIVE_HINT_REPLACEMENT]
        for words in shown:
            for old in ("Mac", "Bambu Studio", '"X2D', "X2D camera", "X2D Live"):
                self.assertNotIn(old, words)


if __name__ == "__main__":
    unittest.main()
