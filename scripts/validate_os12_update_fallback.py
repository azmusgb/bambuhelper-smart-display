#!/usr/bin/env python3
"""Validate that a bad update is undone by itself (apply_workshop_os12_update_fallback.py).

An update arms a fall-back: if the new build fails to stay up three times, the previous one is started again. On
31 Dec 2026 the WS350 ran a new build while its recovery status still named the old one as known good, with nothing
pending: recoveryTick() runs right after the upload's handler, and the old build, long since healthy, accepted itself
and erased the fall-back seconds before the restart. The display's own update never armed one.

Compiles the whole rebuilt recovery_manager.cpp against small stand-ins for the ESP32's two app slots and settings
memory, and runs updates through it: a good one, one that crashes at every start, and one that recovers.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_os12_rapid_reset import block, fail  # noqa: E402

ARDUINO = r'''
#pragma once
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
struct String {
  std::string s;
  String(const char* v = "") : s(v ? v : "") {}
  const char* c_str() const { return s.c_str(); }
  size_t length() const { return s.size(); }
  String operator+(const char* v) const { return String((s + v).c_str()); }
};
struct Restart {};
struct SerialStub { void println(const char*) {} void printf(const char*, ...) {} void flush() {} };
struct EspStub { void restart() { throw Restart(); } };
extern SerialStub Serial;
extern EspStub ESP;
uint32_t millis();
inline void delay(int) {}
'''
PREFERENCES = r'''
#pragma once
#include "Arduino.h"
extern std::map<std::string, std::string> nvs;
struct Preferences {
  bool open = false;
  bool begin(const char*, bool) { if (open) return false; open = true; return true; }
  void end() { open = false; }
  bool isKey(const char* k) { return open && nvs.count(k); }
  size_t put(const char* k, const std::string& v) { if (!open) return 0; nvs[k] = v; return 1; }
  size_t putString(const char* k, const String& v) { return put(k, v.s); }
  size_t putUChar(const char* k, uint8_t v) { return put(k, std::to_string(v)); }
  size_t putBool(const char* k, bool v) { return put(k, v ? "1" : "0"); }
  String getString(const char* k, const char* d) { return isKey(k) ? String(nvs[k].c_str()) : String(d); }
  uint8_t getUChar(const char* k, uint8_t d) { return isKey(k) ? static_cast<uint8_t>(std::stoi(nvs[k])) : d; }
  bool getBool(const char* k, bool d) { return isKey(k) ? nvs[k] == "1" : d; }
  bool remove(const char* k) { return open && nvs.erase(k) > 0; }
};
'''
OTA = r'''
#pragma once
#include "Arduino.h"
typedef int esp_err_t;
enum { ESP_OK = 0 };
struct esp_partition_t { const char* label; uint32_t address; };
struct esp_app_desc_t { int unused; };
enum { ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY };
extern const esp_partition_t slots[2];
extern int running, bootNext;
inline const esp_partition_t* esp_ota_get_running_partition() { return &slots[running]; }
inline const esp_partition_t* esp_ota_get_next_update_partition(const void*) { return &slots[1 - running]; }
inline const esp_partition_t* esp_partition_find_first(int, int, const char* l) {
  for (auto& s : slots) if (std::string(s.label) == l) return &s;
  return nullptr;
}
inline esp_err_t esp_ota_get_partition_description(const esp_partition_t*, esp_app_desc_t*) { return ESP_OK; }
inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t* p) { bootNext = p == &slots[1]; return ESP_OK; }
inline esp_err_t esp_ota_mark_app_valid_cancel_rollback() { return ESP_OK; }
inline const char* esp_err_to_name(esp_err_t) { return "error"; }
'''
HARNESS = r'''
#include "recovery_manager.cpp"
SerialStub Serial;
EspStub ESP;
std::map<std::string, std::string> nvs;
const esp_partition_t slots[2] = {{"app0", 0x10000}, {"app1", 0x800000}};
int running = 0, bootNext = 0;
static uint32_t nowMs;
uint32_t millis() { return nowMs; }
bool isWiFiConnected() { return true; }
bool isAPMode() { return false; }

static int bad;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL: %s\n", m); ++bad; } } while (0)

// A restart: RAM starts afresh; the settings memory and the chosen slot stay.
static void powerUp() {
  for (int guard = 0; guard < 5; ++guard) {
    running = bootNext;
    nowMs = 0;
    sRapidCount = 0; sSafeMode = sRapidCleared = sCandidatePending = sWebReady = false; sCandidateAttempts = 0;
    sFallbackLabel = String(); sKnownGoodLabel = String(); prefs = Preferences();
    RESET_ARMED
    try { recoveryBootProbe(); return; } catch (const Restart&) {}
  }
  CHECK(false, "the display must not restart for ever");
}
// The main loop until `uptime`, then a crash or a restart.
static void run(uint32_t uptime) {
  recoveryMarkWebReady();
  for (; nowMs < uptime; nowMs += 100) recoveryTick();
}
// Either update path, on a build that has been up for a while: write the other slot, arm, a few more seconds of loop.
static void update() {
  run(600000);
  bootNext = 1 - running;
  recoveryArmCandidateBoot();
  run(nowMs + 4000);
}
static void fresh() { nvs.clear(); running = bootNext = 0; powerUp(); }

int main() {
  fresh();
  update();
  CHECK(nvs["candidate"] == "1" && nvs["fallback"] == "app0", "the old build leaves the fall-back armed until it restarts");
  powerUp();
  CHECK(running == 1 && recoveryCandidatePending() && recoveryFallbackSlot().s == "app0", "the new build starts on trial");
  run(24000);
  CHECK(recoveryCandidatePending(), "it isn't accepted before 25 s");
  run(26000);
  CHECK(!recoveryCandidatePending() && recoveryKnownGoodSlot().s == "app1", "a build that stays up becomes the known good one");
  powerUp();
  CHECK(running == 1 && recoveryKnownGoodSlot().s == "app1" && !recoverySafeModeActive(), "and stays it after a restart");

  fresh();
  update();
  int starts = 0;
  for (powerUp(); running == 1 && starts < 10; powerUp()) { ++starts; run(3000); }  // crashes 3 s after every start
  CHECK(running == 0 && starts == 2, "a build that crashes at every start is undone at its third start");
  CHECK(recoveryKnownGoodSlot().s == "app0" && !recoveryCandidatePending(), "and the old build is the known good one");
  run(30000);
  powerUp();
  CHECK(running == 0 && !recoverySafeModeActive(), "the old build then restarts normally");

  fresh();
  update();
  powerUp(); run(3000);
  powerUp(); run(30000);
  CHECK(running == 1 && recoveryKnownGoodSlot().s == "app1", "one crash and then a good start keeps the new build");

  // The next update from there works the same way round.
  update();
  starts = 0;
  for (powerUp(); running == 0 && starts < 10; powerUp()) { ++starts; run(3000); }
  CHECK(running == 1, "a bad update from the other slot is undone too");
  return bad ? 1 : 0;
}
'''


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    repo = Path(ap.parse_args().repo).resolve()
    recovery = (repo / "src/recovery_manager.cpp").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="os12-update-fallback-") as td:
        d = Path(td)
        for name, text in (("Arduino.h", ARDUINO), ("Preferences.h", PREFERENCES), ("esp_ota_ops.h", OTA),
                           ("esp_partition.h", '#include "esp_ota_ops.h"\n'), ("esp_attr.h", ""), ("recovery_manager.cpp", recovery)):
            (d / name).write_text(text, encoding="utf-8")
        for rel in ("src/recovery_manager.h", "src/wifi_manager.h", "include/workshop_rapid_reset_policy.hpp"):
            (d / Path(rel).name).write_bytes((repo / rel).read_bytes())
        reset = "sArmedThisBoot = false;" if "sArmedThisBoot" in recovery else ""
        (d / "test.cpp").write_text(HARNESS.replace("RESET_ARMED", reset), encoding="utf-8")
        subprocess.run(["c++", "-std=c++11", "-w", f"-I{d}", str(d / "test.cpp"), "-o", str(d / "test")], check=True)
        failed = subprocess.run([str(d / "test")], timeout=60).returncode

    # Both ways to install an update arm it, after the new build is chosen and before the restart.
    upload = block((repo / "src/web_server.cpp").read_text(encoding="utf-8"), "static void handleOtaFinish()")
    device = block((repo / "src/workshop_update_service.cpp").read_text(encoding="utf-8"), "void performInstall()")
    for text, before, after, what in ((upload, "manualOtaPhase = \"accepted\";", "scheduleRestart(", "the web page's update"),
                                      (device, "if (!downloadAndStage(meta, error))", "ESP.restart();", "the display's own update")):
        if not 0 <= text.find(before) < text.find("recoveryArmCandidateBoot();") < text.find(after):
            print(f"FAIL: {what} must arm the fall-back before it restarts")
            failed = 1
    if failed:
        fail("a bad update would not be undone")
    print("PASS: a new build is on trial for 25 s, and one that keeps crashing is undone, for both ways to update")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
