#!/usr/bin/env python3
"""Validate the 31 Dec 2026 touchscreen changes on the reconstructed tree.

The host tests prove the rules (press_gesture, tabs_layout, more_layout, localai_feed smoke tests); this proves the device
is wired to them.
"""
from __future__ import annotations

import argparse
from pathlib import Path


class ValidationError(RuntimeError):
    pass


def block(text: str, signature: str) -> str:
    start = text.find(signature)
    while start >= 0:  # past forward declarations
        brace, semi = text.find("{", start), text.find(";", start)
        if brace >= 0 and (semi < 0 or brace < semi):
            break
        start = text.find(signature, start + 1)
    if start < 0:
        raise ValidationError(f"missing function: {signature}")
    depth = 0
    for i in range(brace, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[start:i + 1]
    raise ValidationError(f"unbalanced function: {signature}")


def need(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise ValidationError(f"missing {label}: {needle}")


def before(text: str, first: str, second: str, label: str) -> None:
    need(text, first, label)
    need(text, second, label)
    if text.find(first) > text.find(second):
        raise ValidationError(f"{label}: {first} must come before {second}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    repo = Path(ap.parse_args().repo).resolve()
    hub = (repo / "src" / "smart_hub.cpp").read_text(encoding="utf-8")
    main_cpp = (repo / "src" / "main.cpp").read_text(encoding="utf-8")

    release = block(hub, "bool smartHubHandleTouch(uint16_t rawX, uint16_t rawY, bool longPress)")
    before(release, "if (g_hubDrag.dragging()) return true;", "hubStatusTokenPromptTouch(x,y)", "the end of a drag taps nothing")
    move = block(hub, "void smartHubTouchMove(uint16_t rawX, uint16_t rawY)")
    before(move, "hubDragMove(x, y)", "g_hubPress.outlineVisible(", "a drag comes before the outline")
    need(block(hub, "static bool hubDragMove(int16_t x, int16_t y)"), "g_hubPress.cancel();", "a drag is no press any more")
    down = block(hub, "void smartHubTouchDown(uint16_t rawX, uint16_t rawY)")
    need(down, "g_hubDragRow = prompt ? nullptr : hubDragList(x, y, last);", "nothing drags under an approval prompt")
    need(block(hub, "void smartHubTouchCancel()"), "g_hubDrag.end();", "a cancelled press ends its drag")
    before(down, "g_wtStopHold.down(false);", "if (!g_cfg.enabled", "every press forgets the last one's Stop hold")
    need(down, "if (!prompt) wtStopHoldDown(x, y);", "a Stop hold starts at the touch-down, never under a prompt")
    lists = block(hub, "static uint8_t* hubDragList(int16_t x, int16_t y, uint8_t& last)")
    for needle, label in (("g_wsPick.isOpen()", "nothing drags behind the picker"), ("g_wsDialog != WsDialog::None", "or a dialog"),
                          ("wtl::clearShown(g_wtClear)", "or the Clear plate question"), ("g_wtWarn.shown", "or a warning"),
                          ("wtStopTouchRect(w, drawn).contains(x, y)", "a press on Stop is a hold, never a drag"),
                          ("wtCalmShown()", "the calm screen only wakes"), ("g_wtAiOverlay", "or a sheet")):
        need(lists, needle, label)

    closed = block(main_cpp, "static void closeHmsScreen()")
    before(closed, "if (smartHubEnabled()) { smartHubEnter(); return; }", "setScreenState(SCREEN_PRINTING);", "a printer error ends on Home")
    if main_cpp.count("closeHmsScreen();") < 3:
        raise ValidationError("every way out of the error screen goes through closeHmsScreen")
    # Settings: nothing on the touchscreen that changes nothing here (the older screens' own settings are in the portal).
    view = block(hub, "static void wsRowView(wsm::RowId id, WsRowView& v)")
    for dead in ("gaugeSmoothing", "clockTimeSize", "finishDisplayMins", "timeDisplayMode", "hubThemePresetLabel", "splitEnabled", "screensaverBrightness"):
        if dead in view:
            raise ValidationError(f"the touchscreen lists a setting its screens do not use: {dead}")
    tile = block(hub, "static void wsTileStatus(wsm::PageId id, char* out, size_t len, int16_t maxW, uint16_t& color)")
    need(tile, 'snprintf(out, len, "Version %s", WORKSHOP_OS_RELEASE_VERSION);', "the version is readable on the Updates tile")
    judge = block(hub, "static __attribute__((noinline)) void wtDrawJudge(const wsm::Screen& s)")
    need(judge, "if (L.hasLater) ::ui::Button::draw(canvas, ::ui::Rect{L.later.x,", "no Later button with nothing to judge")
    # The words are the drawing's own, in the text colour; kept as an error they were amber (seen on the WS350, 31 Dec 2026).
    if hub.count('"Nothing to judge right now."') != 1:
        raise ValidationError("nothing to judge is not an error")
    # A row's label and words share the row by what the label needs, so neither is cut while there is room beside it.
    body = block(hub, "static void wsDrawRowBodyKit(const wsm::Screen& s, wsm::RowKind kind, const char* labelText, const WsRowView& v,")
    need(body, "wsm::splitRow(label, valueSlot, tft.textWidth(labelText))", "a row's words get the room its label leaves")
    # Home's finished card has one line for the job while a tap clears the plate: the time was cut off after a long name.
    card = block(hub, "static void wtDrawHomeCard(const wsm::Screen& s, const wsm::Rect& r, const WtPrint& w)")
    need(card, 'snprintf(finished, sizeof(finished), "Finished at %s", at);', "Home says when the print finished, whatever the job's name")
    # The calm screen comes on by itself (its switch did nothing: only the retired screens' timeouts started it), only on a quiet
    # Home, and gives way when something starts. One that was asked for (/hub/show calm) stays.
    calm = block(hub, "static void wtCalmService(const WtPrint& w)")
    for part, why in (("wtHomeIdle(w) && !wtHomeIdleForced()", "no print, problem or recent finish"),
                      ("!workshopTimerActive() && !g_workshopTimerDone", "no timer"),
                      ("!g_wtWarn.shown && !wtl::clearShown(g_wtClear) && !wtBannerShown()", "nothing open over Home"),
                      ("wtl::calmDue(millis(), g_wtCalmSince, quiet)", "the tested wait"),
                      ("if (g_ambientEnabled && due && !g_ambientActive)", "only with its switch on"),
                      ("else if (!quiet && g_ambientActive && !g_wtCalmAsked)", "it gives way when something starts, unless it was asked for")):
        need(calm, part, f"calm idle: {why}")
    before(block(hub, "static void wtDrawHome(bool full)"), "wtCalmService(w);", "if (wtCalmShown())", "Home decides before it draws")
    need(block(hub, "static void wtClearLeft()"), "wtCalmLeft();", "a page change starts the wait again")
    before(down, "g_wtCalmSince = millis();", "if (!g_cfg.enabled", "and so does every touch")
    need(block(hub, "static bool wtHomeTouch(int16_t x, int16_t y)"),
         "{ g_ambientActive = false; wtCalmLeft(); g_dirty = true; wtJudgeNoteWake(); }", "a wake tap never brings the calm screen straight back")
    # An opened warning says all of it: the sheet's words come from the feed by the warning's id, not from Home's short row.
    warn = block(hub, "static void wtWarnOpen(const workshop::localai::Card& c)")
    need(warn, "workshopLocalAiFeedNeedDetail(c.id, g_wtWarn.words, sizeof(g_wtWarn.words));", "the warning's whole words")
    need(block(hub, "static __attribute__((noinline)) void wtDrawWarn(const wsm::Screen& s)"),
         'g_wtWarn.words[0] ? g_wtWarn.words : c.text[0] ? c.text : "Pi Hub didn\'t say more."', "or the card's own")
    # /hub/show warning opens the first warning's sheet, so a capture can check it without a finger on the glass.
    view = block(hub, "static bool wtShowPrinterView(const char* name)")
    need(view, 'if (name && strcmp(name, "warning") == 0) return wtWarnShow();', "/hub/show warning")
    show = block(hub, "static __attribute__((noinline)) bool wtWarnShow()")
    need(show, 'if (!wtHomeRows(rows, others, nullptr, 0) || strcmp(rows[0].c.kind, "needs") != 0) return false;', "only a real warning, never an empty sheet")
    if show.index("setPage(SCREEN_HUB_HOME);") > show.index("wtWarnOpen(rows[0].c);"):
        raise ValidationError("going Home closes the sheet, so it opens after that")
    print("PASS: lists drag without tapping (never from Stop, a sheet or a prompt), and a printer error ends on Home; settings list only what these screens use")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except ValidationError as exc:
        raise SystemExit(f"FAIL: {exc}")
