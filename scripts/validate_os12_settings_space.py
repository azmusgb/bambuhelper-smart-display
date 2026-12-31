#!/usr/bin/env python3
"""Validate that a full settings memory (NVS, 20 KB) can't trap the display.

On 30 Dec 2026 the update from 12.9.1 to 12.10.0 left the WS350 in Recovery Safe Mode: the upload's last step saved
all four printer slots, 27 entries for each empty one, which filled NVS. The rapid-restart count could then not be
written back to 0, so every restart entered Safe Mode again.

Compiles the real functions of the rebuilt source against a Preferences stand-in with NVS's rule that writing, also
over an existing key, needs free entries, and erasing doesn't.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from scripts.validate_os12_rapid_reset import block, fail  # noqa: E402

HARNESS = r'''
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include "firmware/platform/recovery/rapid_reset_policy.hpp"

struct String {
  std::string s;
  String(const char* v = "") : s(v) {}
  const char* c_str() const { return s.c_str(); }
  size_t length() const { return s.size(); }
};
struct Entry { int span; std::string value; };
static std::map<std::string, Entry> nvs;
static int capacity = 504;  // four 126-entry pages; NVS keeps the fifth free
static int used() { int n = 0; for (auto& e : nvs) n += e.second.span; return n; }
struct Preferences {
  bool open = false;
  bool begin(const char*, bool) { if (open) return false; open = true; return true; }
  void end() { open = false; }
  bool isKey(const char* k) { return open && nvs.count(k); }
  size_t put(const char* k, int span, const std::string& v) {
    if (!open) return 0;
    auto it = nvs.find(k);
    if (it != nvs.end() && it->second.value == v) return 1;
    if (used() + span > capacity) return 0;
    nvs[k] = Entry{span, v};
    return 1;
  }
  size_t putString(const char* k, const String& v) { return put(k, 2, v.s); }
  size_t putUChar(const char* k, uint8_t v) { return put(k, 1, std::to_string(v)); }
  size_t putBool(const char* k, bool v) { return put(k, 1, std::to_string(v)); }
  size_t putBytes(const char* k, const void* p, size_t n) { return put(k, 3, std::string(static_cast<const char*>(p), n)); }
  uint8_t getUChar(const char* k, uint8_t d) { return isKey(k) ? static_cast<uint8_t>(std::stoi(nvs[k].value)) : d; }
  bool remove(const char* k) { return open && nvs.erase(k) > 0; }
};
static Preferences prefs;

enum { CONN_LOCAL = 0, REGION_US = 0, GAUGE_EMPTY = 0 };
static const int GAUGE_SLOT_COUNT = 6, IDLE_SLOT_COUNT = 4, LANDSCAPE_EXTRA_COUNT = 3, PORTRAIT_EXTRA_COUNT = 3, MAX_PRINTERS = 4;
#define NVS_NAMESPACE "bambu"
struct PrinterConfig {
  char ip[16], serial[20], accessCode[12], name[24], cloudUserId[24];
  uint8_t mode, region, gaugeSlots[GAUGE_SLOT_COUNT], idleSlots[IDLE_SLOT_COUNT], landscapeExtras[LANDSCAPE_EXTRA_COUNT],
      portraitExtras[PORTRAIT_EXTRA_COUNT], lightFlags, lightOffDelayMin;
  bool amsView;
};
struct Printer { PrinterConfig config; };
static Printer printers[MAX_PRINTERS];
static void defaultGaugeSlots(uint8_t* s) { for (int i = 0; i < GAUGE_SLOT_COUNT; ++i) s[i] = static_cast<uint8_t>(i + 1); }
static void defaultIdleSlots(uint8_t* s) { for (int i = 0; i < IDLE_SLOT_COUNT; ++i) s[i] = static_cast<uint8_t>(i + 1); }

@SETTINGS@

struct { void println(const char*) {} void printf(const char*, ...) {} void flush() {} } Serial;
struct { void restart() {} } ESP;
static const char* const kNamespace = "bh_recovery";
static const uint32_t kCandidateHealthyMs = 60000;
static const uint8_t kCandidateMaxAttempts = 3;
static bool sSafeMode, sRapidCleared, sCandidatePending, sWebReady;
static uint8_t sRapidCount, sCandidateAttempts;
static String sFallbackLabel;
static uint32_t now_ms;
static uint32_t millis() { return now_ms; }
static void delay(int) {}
static void loadState() {}
static void saveCandidate() {}
static void acceptCandidate() {}
static bool isWiFiConnected() { return true; }
static bool isAPMode() { return false; }
static int byLabel(const String&) { return 0; }
static bool switchTo(int, String&) { return false; }

@RECOVERY@

static bool boot(uint32_t uptime) {
  sSafeMode = false; sRapidCleared = false; sRapidCount = 0;
  recoveryBootProbe();
  now_ms = uptime;
  recoveryTick();
  return sSafeMode;
}
static void fill() { nvs["filler"] = Entry{0, ""}; nvs["filler"].span = capacity - used(); }
static int bad;
#define CHECK(c, m) do { if (!(c)) { std::printf("FAIL: %s\n", m); ++bad; } } while (0)

int main() {
  for (auto& p : printers) {
    std::memset(&p, 0, sizeof(p));
    p.config.lightOffDelayMin = 5;
    defaultGaugeSlots(p.config.gaugeSlots);
    defaultIdleSlots(p.config.idleSlots);
  }
  std::strcpy(printers[0].config.ip, "10.0.0.2");
  std::strcpy(printers[0].config.serial, "TEST");
  nvs["wifiSSID"] = Entry{2, "test"};

  // The upload's last step saves every slot.
  for (uint8_t i = 0; i < MAX_PRINTERS; ++i) savePrinterConfig(i);
  CHECK(nvs.count("p0_ip") && nvs.count("p0_ldly"), "the configured printer is saved");
  int empty = 0;
  for (auto& e : nvs) if (e.first.size() > 2 && e.first[0] == 'p' && e.first[1] > '0' && e.first[1] < '4' && e.first[2] == '_') ++empty;
  CHECK(empty == 0, "saving an empty printer slot writes nothing");
  CHECK(!prefs.open, "saving a slot closes the settings it opened");

  // Keys an older build left for an empty slot are dropped on the next save.
  nvs["p2_ip"] = Entry{2, ""};
  savePrinterConfig(2);
  CHECK(!nvs.count("p2_ip"), "an empty slot's old keys are erased");
  // An emptied-out but customised slot is still the owner's setting.
  printers[1].config.lightOffDelayMin = 9;
  savePrinterConfig(1);
  CHECK(nvs.count("p1_ldly"), "a customised slot without a printer is kept");
  // Inside saveSettings() the settings are already open and must stay open.
  prefs.begin(NVS_NAMESPACE, false);
  savePrinterConfig(3);
  CHECK(prefs.open, "saving an empty slot leaves the caller's settings open");
  prefs.end();

  // Memory full with two rapid restarts stored: Safe Mode once, then a normal start.
  nvs["rapid"] = Entry{1, "2"};
  fill();
  CHECK(boot(20000), "the third rapid restart enters Safe Mode");
  CHECK(!boot(20000), "a full settings memory doesn't keep the display in Safe Mode");
  // Memory full with one stored: a start that stays up clears it.
  nvs.erase("filler"); nvs["rapid"] = Entry{1, "1"}; fill();
  boot(20000);
  prefs.begin(kNamespace, true);
  CHECK(prefs.getUChar("rapid", 0) == 0, "15 s of uptime clears the count with a full settings memory");
  prefs.end();
  // With room, three rapid restarts still reach Safe Mode.
  nvs.erase("filler"); nvs.erase("rapid");
  CHECK(!boot(1000) && !boot(1000) && boot(1000), "three rapid restarts enter Safe Mode");
  CHECK(!boot(1000), "Safe Mode starts the count again");
  return bad ? 1 : 0;
}
'''


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    repo = Path(ap.parse_args().repo).resolve()
    settings = (repo / "src/settings.cpp").read_text(encoding="utf-8")
    recovery = (repo / "src/recovery_manager.cpp").read_text(encoding="utf-8")
    web = (repo / "src/web_server.cpp").read_text(encoding="utf-8")

    if not re.search(r"for \(uint8_t i = 0; i < MAX_PRINTERS; \+\+i\) \{\s*savePrinterConfig\(i\);",
                     block(web, "static void handleOtaFinish()")):
        fail("handleOtaFinish no longer saves every slot with savePrinterConfig(i); update this test")
    source = HARNESS.replace("@SETTINGS@", "\n".join(block(settings, s) for s in (
        "static bool printerSlotIsFactoryDefault(const PrinterConfig& cfg) {",
        "static void erasePrinterKeys(uint8_t index, bool prefsOpen) {",
        "void savePrinterConfig(uint8_t index) {")))
    source = source.replace("@RECOVERY@", "\n".join(block(recovery, s) for s in (
        "void recoveryBootProbe(){", "void recoveryTick(){")))
    with tempfile.TemporaryDirectory(prefix="os12-settings-space-") as td:
        cpp, binary = Path(td) / "test.cpp", Path(td) / "test"
        cpp.write_text(source, encoding="utf-8")
        subprocess.run(["c++", "-std=c++11", "-w", f"-I{ROOT}", str(cpp), "-o", str(binary)], check=True)
        if subprocess.run([str(binary)]).returncode:
            fail("the settings memory can still trap the display")
    print("PASS: empty printer slots take no settings memory, and a full one can't keep the display in Safe Mode")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
