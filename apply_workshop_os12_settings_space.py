#!/usr/bin/env python3
"""Save an empty printer slot as no keys (12.10.0).

The settings memory (NVS) is 20 KB. saveSettings() already stores an unused printer slot as "no keys", but
savePrinterConfig() wrote its 14 default values, 27 entries. The last step of a firmware upload saves all four slots
that way, so an update filled NVS on the WS350 (30 Dec 2026) and the display came back in Recovery Safe Mode.
savePrinterConfig() now follows the same rule, whoever calls it.
"""
from __future__ import annotations

import argparse
import sys as _sys
from pathlib import Path

_here = Path(__file__).resolve().parent
if str(_here) not in _sys.path:
    _sys.path.insert(0, str(_here))
from scripts.smart_home_patch_utils import PatchError, replace_once  # noqa: E402

OLD = '''  bool needOpen = !prefs.isKey("wifiSSID");  // heuristic check
  if (needOpen) prefs.begin(NVS_NAMESPACE, false);

  char key[16];
  PrinterConfig& cfg = printers[index].config;

  snprintf(key, sizeof(key), "p%d_ip", index);
'''
NEW = '''  bool needOpen = !prefs.isKey("wifiSSID");  // heuristic check
  PrinterConfig& cfg = printers[index].config;
  if (printerSlotIsFactoryDefault(cfg)) {
    erasePrinterKeys(index, !needOpen);  // an unused slot is "no keys", as in saveSettings()
    return;
  }
  if (needOpen) prefs.begin(NVS_NAMESPACE, false);

  char key[16];

  snprintf(key, sizeof(key), "p%d_ip", index);
'''


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--apply", action="store_true")
    args = ap.parse_args()
    if not args.apply:
        raise SystemExit("refusing to modify source without --apply")
    path = Path(args.repo).resolve() / "src" / "settings.cpp"
    try:
        path.write_text(replace_once(path.read_text(encoding="utf-8"), OLD, NEW, "savePrinterConfig"), encoding="utf-8")
    except (PatchError, OSError) as exc:
        raise SystemExit(f"FAIL: {exc}")
    print("An empty printer slot is saved as no keys")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
