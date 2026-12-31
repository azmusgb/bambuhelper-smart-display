#!/usr/bin/env python3
"""Workshop OS: what the 31 Dec 2026 review of the touchscreen changes in the generated and baseline sources.

Runs after apply_workshop_os12_review_hardening.py, whose touch functions it extends. The screens themselves are in
firmware/platform/ui (tabs_layout.hpp, tabs_pages.cppfrag, more_layout.hpp, more_pages.cppfrag).

- A list scrolls with a finger that slides on it, as well as with the header's arrows (press_gesture.hpp DragScroll,
  host-tested). A press that became a drag taps nothing, and one that starts on Stop, on the tab bar, or under a sheet, a
  prompt or a picker never becomes one.
- After a printer error the display goes back to its own screens. It went to the old gauge screen, which nothing else
  opens any more, and stayed there until somebody tapped.
- The tab bar's Printer looks like a 3D printer (it was a rectangle with a line), and More is three dots (it looked like a
  brightness control).
"""
from __future__ import annotations

import argparse
import sys as _sys
from pathlib import Path

_here = Path(__file__).resolve().parent
if str(_here) not in _sys.path:
    _sys.path.insert(0, str(_here))
from scripts.smart_home_patch_utils import PatchError, replace_cpp_function  # noqa: E402

BUILD_MARKER = "#define WORKSHOP_OS12_DISPLAY_UX 1"
REVIEW_MARKER = "#define WORKSHOP_OS12_REVIEW_HARDENING 1"

STATE_OLD = "static wpress::Tracker g_hubPress;\n"
STATE_NEW = STATE_OLD + """// 31 Dec 2026: the list under the finger, while a press may still become a drag.
static wpress::DragScroll g_hubDrag;
static uint8_t* g_hubDragRow = nullptr;  // the scroll position it moves
static uint8_t g_hubDragScreen = 0;
"""

DOWN_CANCEL_OLD = "  g_hubPress.cancel();\n  if (!g_cfg.enabled || !smartHubIsScreen(getScreenState())) return;\n"
DOWN_CANCEL_NEW = "  g_hubPress.cancel();\n  g_hubDrag.end();\n  g_wtStopHold.down(false);\n  g_wtCalmSince = millis();\n  if (!g_cfg.enabled || !smartHubIsScreen(getScreenState())) return;\n"
DOWN_PRESS_OLD = "  g_hubPress.down(x, y, millis(), (uint8_t)getScreenState(), target ? hubBox(r) : wpress::noBox());\n"
DOWN_PRESS_NEW = DOWN_PRESS_OLD + """  uint8_t last = 0;
  if (!prompt) wtStopHoldDown(x, y);
  g_hubDragRow = prompt ? nullptr : hubDragList(x, y, last);
  g_hubDragScreen = (uint8_t)getScreenState();
  g_hubDrag.down(x, y, g_hubDragRow != nullptr, wsm::kRowPitch, g_hubDragRow ? *g_hubDragRow : 0, last);
"""

MOVE_SIGNATURE = "void smartHubTouchMove(uint16_t rawX, uint16_t rawY) {\n"
MOVE_OLD = MOVE_SIGNATURE + """  if (!g_hubPress.active() || !g_cfg.enabled || !smartHubIsScreen(getScreenState())) return;
  int16_t x = 0, y = 0;
  mapHubTouch(rawX, rawY, x, y);
"""
MOVE_NEW = """// 31 Dec 2026: the finger moved on a list. True while the press is a drag: it is no tap any more, so its outline goes.
static bool hubDragMove(int16_t x, int16_t y) {
  if (g_hubDragScreen != (uint8_t)getScreenState() || workshopStatusTokenPromptVisible() || workshopCodeTokenPromptVisible()) {
    g_hubDrag.end();
    return false;
  }
  const bool was = g_hubDrag.dragging();
  int row = 0;
  if (g_hubDrag.move(x, y, row)) {
    *g_hubDragRow = (uint8_t)row;  // the page clamps it when it draws
    g_dirty = true;
  }
  if (!g_hubDrag.dragging()) return false;
  if (!was) {
    g_hubPress.cancel();
    if (g_hubPressShown) { g_hubPressShown = false; g_dirty = true; }
  }
  noteHubNavigation();
  return true;
}

""" + MOVE_SIGNATURE + """  if (!g_cfg.enabled || !smartHubIsScreen(getScreenState())) return;
  int16_t x = 0, y = 0;
  mapHubTouch(rawX, rawY, x, y);
  if (hubDragMove(x, y) || !g_hubPress.active()) return;
"""

CANCEL_OLD = "void smartHubTouchCancel() {\n  g_hubPress.cancel();\n"
CANCEL_NEW = CANCEL_OLD + "  g_hubDrag.end();\n"
END_OLD = "struct HubPressEnd { ~HubPressEnd() { g_hubPress.cancel(); } };\n"
END_NEW = "struct HubPressEnd { ~HubPressEnd() { g_hubPress.cancel(); g_hubDrag.end(); } };\n"
RELEASE_OLD = "  if(hubStatusTokenPromptTouch(x,y))return true;\n  if(hubCodeTokenPromptTouch(x,y))return true;\n"
RELEASE_NEW = "  if (g_hubDrag.dragging()) return true;  // 31 Dec 2026: the end of a drag taps nothing\n" + RELEASE_OLD

ICON_SIGNATURE = "static void hubV1125TabIcon(uint8_t i,int16_t cx,int16_t cy,uint16_t c)"
ICON_NEW = """static void hubV1125TabIcon(uint8_t i,int16_t cx,int16_t cy,uint16_t c) {
  if(i==0) {
    tft.drawLine(cx-8,cy,cx,cy-7,c);
    tft.drawLine(cx,cy-7,cx+8,cy,c);
    tft.drawRect(cx-6,cy,12,9,c);
  } else if(i==1) {  // a 3D printer: its frame, the nozzle on its rail, and a print on the plate
    tft.drawRoundRect(cx-9,cy-9,19,18,3,c);
    tft.drawFastHLine(cx-8,cy-5,17,c);
    tft.fillTriangle(cx-3,cy-4,cx+3,cy-4,cx,cy,c);
    tft.fillRect(cx-3,cy+2,7,4,c);
    tft.drawFastHLine(cx-6,cy+6,13,c);
  } else {  // More: three dots (the third tab has its own icon)
    for(int16_t k=-1;k<=1;k++)tft.fillCircle(cx+8*k,cy,2,c);
  }
}
"""

HMS_SIGNATURE = "static void closeHmsScreen()"
HMS_NEW = """static void closeHmsScreen() {
  rotState.lastRotateMs = millis();
  // 31 Dec 2026: back to the display's own Home. SCREEN_PRINTING is the old gauge screen: only a display with the new
  // screens switched off still uses it.
  if (smartHubEnabled()) { smartHubEnter(); return; }
  setScreenState(SCREEN_PRINTING);
}
"""


def load(path: Path) -> str:
    if not path.is_file():
        raise PatchError(f"missing {path}")
    return path.read_text(encoding="utf-8")


def replace_once(text: str, old: str, new: str, label: str) -> str:
    if text.count(old) != 1:
        raise PatchError(f"{label}: expected once, found {text.count(old)}")
    return text.replace(old, new, 1)


def apply(repo: Path) -> None:
    build_path = repo / "include" / "smart_home_build.h"
    build = load(build_path)
    if REVIEW_MARKER not in build:
        raise PatchError("the display UX layer runs after apply_workshop_os12_review_hardening.py")
    if BUILD_MARKER in build:
        raise PatchError("the display UX layer is already applied")

    hub_path = repo / "src" / "smart_hub.cpp"
    hub = load(hub_path)
    hub = replace_once(hub, STATE_OLD, STATE_NEW, "drag state")
    hub = replace_once(hub, DOWN_CANCEL_OLD, DOWN_CANCEL_NEW, "a new press ends the last drag")
    hub = replace_once(hub, DOWN_PRESS_OLD, DOWN_PRESS_NEW, "the list under the finger")
    hub = replace_once(hub, MOVE_OLD, MOVE_NEW, "the finger drags the list")
    hub = replace_once(hub, CANCEL_OLD, CANCEL_NEW, "a cancelled press ends the drag")
    hub = replace_once(hub, END_OLD, END_NEW, "the release ends the drag")
    hub = replace_once(hub, RELEASE_OLD, RELEASE_NEW, "a drag's release")
    hub = replace_cpp_function(hub, ICON_SIGNATURE, ICON_NEW, "tab icons")

    main_path = repo / "src" / "main.cpp"
    main_text = replace_cpp_function(load(main_path), HMS_SIGNATURE, HMS_NEW, "after a printer error")

    hub_path.write_text(hub, encoding="utf-8")
    main_path.write_text(main_text, encoding="utf-8")
    build_path.write_text(build.rstrip() + "\n" + BUILD_MARKER + "\n", encoding="utf-8")
    print("Workshop OS display UX installed: lists drag, a printer error ends on Home, clearer Printer and More icons")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--apply", action="store_true")
    args = ap.parse_args()
    if not args.apply:
        raise SystemExit("refusing to modify source without --apply")
    try:
        apply(Path(args.repo).resolve())
    except PatchError as exc:
        raise SystemExit(f"FAIL: {exc}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
