#!/usr/bin/env python3
"""Validate the 12.3.10 Local AI cards in a reconstructed WS350 tree (apply_workshop_os12_localai_feed.py).

Checks the host smoke test, that the service is started and polled, that the portal routes exist once and never
send the key or CA back, that the fetch pins Local AI's CA and certificate name and backs off, and that the calm
screen draws the card only from fresh cards and stays one wake target.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TEST = ROOT / "tests/workshop_os12_localai_feed_smoke.cpp"
LAB_TEST = ROOT / "tests/workshop_os12_lab_judge_smoke.cpp"


class ValidationError(Exception):
    pass


def need(text: str, needle: str, label: str) -> None:
    if needle not in text:
        raise ValidationError(f"missing: {label} ({needle!r})")


def forbid(text: str, needle: str, label: str) -> None:
    if needle in text:
        raise ValidationError(f"forbidden: {label} ({needle!r})")


def block(text: str, signature: str) -> str:
    start = text.find(signature)
    if start < 0:
        raise ValidationError(f"missing function: {signature}")
    depth, i = 0, text.find("{", start)
    while i < len(text):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[start:i + 1]
        i += 1
    raise ValidationError(f"unterminated function: {signature}")


def smoke() -> None:
    for name, test in (("localai-feed-smoke", TEST), ("lab-judge-smoke", LAB_TEST)):
        with tempfile.TemporaryDirectory() as td:
            binary = Path(td) / name
            subprocess.run(["c++", "-std=c++11", "-O1", "-Wall", "-Wextra", "-Werror", "-pedantic", "-o", str(binary), str(test)], check=True)
            out = subprocess.run([str(binary)], check=False, capture_output=True, text=True)
            if out.returncode != 0:
                raise ValidationError(f"{name} failed:\n" + out.stdout)


def validate(repo: Path) -> None:
    smoke()
    for rel in ("include/workshop_localai_feed_core.hpp", "include/workshop_localai_feed.h", "src/workshop_localai_feed.cpp",
                "include/workshop_lab_judge.hpp"):
        if not (repo / rel).is_file():
            raise ValidationError(f"missing {rel}")
    main = (repo / "src/main.cpp").read_text(encoding="utf-8")
    web = (repo / "src/web_server.cpp").read_text(encoding="utf-8")
    hub = (repo / "src/smart_hub.cpp").read_text(encoding="utf-8")
    feed = (repo / "src/workshop_localai_feed.cpp").read_text(encoding="utf-8")
    need(main, "workshopLocalAiFeedBegin();", "service started")
    need(main, "workshopLocalAiFeedLoop();", "service polled")
    for route in ('SECURE_GET("/os12/localai/status"', 'SECURE_POST("/os12/localai/config"', 'SECURE_POST("/os12/localai/clear"'):
        if web.count(route) != 1:
            raise ValidationError(f"route must be registered once: {route}")
    status = block(web, "static void sendWorkshopLocalAiStatus(int httpCode = 200)")
    for secret in ('doc["key"]', 'doc["ca"]', "g_key", "caPem"):
        forbid(status, secret, "the status route never sends the key or CA")
    # Final review fix 2 (31 Oct 2026): the small status and one card at a time, never the ~3 KB snapshot, on the web
    # handler's stack; busy and failures come with the status.
    forbid(status, "workshopLocalAiFeedSnapshot()", "the status route never copies the whole feed snapshot")
    need(status, "const WorkshopLocalAiFeedStatus st = workshopLocalAiFeedStatus();", "the status route reads the small status")
    need(status, "workshopLocalAiFeedCard(i, &card)", "the status route reads one card at a time")
    # 31 Dec 2026: the clock takes the server's Date header until internet time arrives, and says which one set it.
    need(status, 'doc["clockFrom"]', "the status route says what set the clock")
    opened = block(feed, "bool openRequestTo(")
    if not 0 <= opened.find("client.connect(ip, 443, name, ca") < opened.find("settimeofday("):
        raise ValidationError("the clock may only be set from an answer whose certificate was checked")
    need(opened, "lai::takeServerTime((std::uint32_t)time(nullptr), server, g_clockFrom)", "the server's time is only a fallback")
    need(block(feed, "void workshopLocalAiFeedBegin()"), "g_clockFrom = lai::ClockFrom::Internet;", "internet time takes over")
    for field in ('doc["busy"] = st.busy;', 'doc["failures"] = st.failures;'):
        need(status, field, "the status JSON keeps its fields")
    status_fn = block(feed, "WorkshopLocalAiFeedStatus workshopLocalAiFeedStatus() {")
    for field in ("s.busy = g_snap.busy;", "s.failures = g_snap.failures;"):
        need(status_fn, field, "the small status carries busy and failures")
    fetch = block(feed, "bool openRequestTo(WiFiClientSecure& client, lai::Backend backend, const char* address, const char* name, const char* ca,")
    need(fetch, "client.connect(ip, 443, name, ca, nullptr, nullptr)", "TLS to Local AI's address, pinned to its CA and certificate name")
    need(fetch, "%s %s HTTP/1.0", "one HTTP/1.0 request (no chunked body)")
    need(fetch, "while (!client.available() && client.connected() && millis() - sentAt < waitMs) {",
         "waits for the answer before reading it (12.3.11: a read straight away gave HTTP 0)")
    need(fetch, "if (yieldToPerson && somethingWaits())", "12.6: the long poll gives way to a person at once")
    # 31 Oct 2026: one connection to Local AI or Pi Hub (display on Pi Hub, step 2).
    need(fetch, '"%s: %s\\r\\n", info.keyHeader', "the backend's key header signs the request in")
    forbid(fetch, "X-LocalAI-Display-Key: %s", "no hard-coded key header")
    forbid(fetch, '"Local AI', "the request's words name the backend it went to")
    forbid(feed, "lai::validKey(", "a key is checked against its own backend (validKeyFor)")
    need(fetch, "memset(key, 0, 56);", "the key copy is wiped after the request")
    need(block(feed, "bool fetch(FeedResult& r, char* error, size_t errorLen)"), '"/api/display/feed"', "the feed route")
    # 12.6 feed v2: messages, heartbeat, long poll. 30 Dec 2026: Ask, approvals and the picture gallery are gone (the
    # touchscreen is for printing), so nothing asks for them any more.
    for gone in ("/api/display/ask", "/api/display/approvals", "/api/display/images", "imageUrl", "image/jpeg"):
        forbid(feed, gone, "Ask, approvals and pictures are not on the display")
    for gone in ("Ask Local AI", "Latest image", "Approvals", "workshopLocalAiFeedAsk", "workshopLocalAiFeedDecide"):
        forbid(hub, gone, "Ask, approvals and pictures are not on the display")
    # A card's chevron, its tap and its pressed outline follow one rule (workshop::localai::cardTap).
    need(block(hub, "static bool wtWorkshopTouch(int16_t x, int16_t y) {"), "switch (wtAiCardTap(c)) {", "a card opens only what cardTap says")
    need(block(hub, "static bool hubPressRect(int16_t x, int16_t y, wsm::Rect& out) {"),
         "if (wtAiCardTap(wtAiCard(wtl::headIndex(v, h.index, count))) == workshop::localai::CardTap::None) return false;",
         "a card that opens nothing isn't outlined")
    need(hub, "wtDrawAiRow(row, card, bg, nullptr, wtAiCardTap(card) != workshop::localai::CardTap::None);", "and has no chevron")
    need(feed, "lai::messageIsNew(seq, lastSeq,", "12.6: a message shows once, and a restart doesn't replay old ones")
    need(feed, "lai::validPage(m[\"action\"][\"page\"] | \"\")", "12.6: a message may open only known pages")
    need(feed, "minutes >= 1 && minutes <= 240", "12.6: a message's timer is bounded")
    need(feed, '"/api/display/events?since=%s"', "12.6: the long poll")
    need(feed, '"/api/display/heartbeat"', "12.6: the heartbeat")
    forbid(feed, 'beat["key"]', "the heartbeat never carries the key")
    pair = block(feed, "void runPair()")
    need(pair, "fetchCa(backend, address, ca, sizeof(ca), error, sizeof(error))", "12.7: pairing reads the backend's CA first")
    need(pair, 'openRequestTo(client, backend, address, name, ca, nullptr, "POST", "/api/display/pair"', "12.7: the code goes over HTTPS pinned to that CA, with no key")
    need(pair, "lai::validKeyFor(backend, key)", "only that backend's key is saved")
    need(pair, "workshopLocalAiFeedConfigure(address, name, key, ca, backend)", "saved as by the portal")
    need(pair, "copyText(name, sizeof(name), info.defaultName);", "pairing starts from the backend's own certificate name")
    begin = block(feed, "void workshopLocalAiFeedBegin()")
    need(begin, 'lai::backendFrom(doc["backend"] | "")', "legacy settings are Local AI")
    configure = block(feed, "bool workshopLocalAiFeedConfigure(const char* address, const char* tlsName, const char* key, const char* caPem, lai::Backend backend)")
    need(configure, 'doc["backend"] = lai::backendId(backend)', "the backend is saved")
    need(configure, "lai::validKeyFor(backend, key)", "only that backend's key is accepted")
    need(block(feed, "bool configuredLocked()"), "lai::validKeyFor(g_backend, g_key)", "set up means a key for the saved backend")
    fetchCaBlock = block(feed, "bool fetchCa(lai::Backend backend, const char* address, char* ca, size_t caLen, char* error, size_t errorLen)")
    need(fetchCaBlock, "info.caPath", "the CA comes from the backend's own path")
    forbid(fetchCaBlock, "/localai-ca.crt", "no hard-coded CA path")
    fetchBlock = block(feed, "bool fetch(FeedResult& r, char* error, size_t errorLen)")
    need(fetchBlock, "lai::keepCards(", "the cards kept follow the core rule")
    need(feed, 'doc["ai"]["available"]', "the AI line follows the feed's ai.available")
    run_feed = block(feed, "void runFeed(std::uint32_t generation)")
    need(run_feed, "g_snap.aiAvailable = r.aiAvailable;", "ai.available reaches the snapshot")
    ok_branch = block(run_feed, "if (ok) {")
    after_ok = run_feed[run_feed.find(ok_branch) + len(ok_branch):]
    if not after_ok.lstrip().startswith("else {"):
        raise ValidationError("runFeed: the failure branch must follow if (ok) { ... }")
    runFeedFailBranch = block(after_ok, "else {")
    forbid(runFeedFailBranch, "workshopLocalAiFeedClear", "a failure (even 401) never forgets the key")
    need(runFeedFailBranch, "++g_snap.failures", "a failure backs off")
    # Fix 9 (31 Oct 2026): a message about an answer names the service the request went to, not the one saved now.
    need(fetch, "g_requestBackend = backend;", "the request's backend is kept for its messages")
    if feed.count("labelNow()") != 2:
        raise ValidationError("labelNow() only where no request ran (the task could not start); "
                              "answers use requestLabel()")
    need(runFeedFailBranch, "g_snap.aiAvailable = -1;", "fix 8: a failed feed forgets ai.available (never stale)")
    need(block(feed, "lai::Backend workshopLocalAiFeedBackend()"), "g_snap.configured ? g_backend : lai::Backend::LocalAi",
         "the saved backend, Local AI when not set up")
    need(pair, "memset(key, 0, sizeof(key));", "12.7: the key copy is wiped")
    forbid(feed, "setInsecure", "certificate checks are never skipped")
    need(feed, 'LittleFS.rename("/localai.tmp", kSettingsPath)', "settings saved whole (temp file, then rename)")
    forbid(feed, "Preferences", "settings are not kept in NVS (it is nearly full on the WS350)")
    need(block(feed, "void runFeed(std::uint32_t generation)"), "lai::nextDelayMs(g_snap.failures)", "backs off while Local AI doesn't answer")
    need(block(feed, "void runFeed(std::uint32_t generation)"), "generation == g_generation", "cards fetched under old settings are dropped")
    calm = block(hub, "static void wtDrawCalm(const WtPrint& w)")
    need(calm, "workshop::localai::fresh(millis(), ai.lastSuccessAtMs)", "only fresh cards are shown")
    need(calm, "wtl::calmLayout(s, aiShown)", "layout makes room only when a card is shown")
    card = block(hub, "static void wtDrawCalmAiCard(const wsm::Rect& r, const workshop::localai::Card& card)")
    for control in ("uiBottomNav(", "wsDrawRowBody(", "hubV1125Action(", "wsDrawChevronRight("):
        forbid(card, control, "the card is display only")
    # 12.4.0: Local AI is the third tab, leads the calm screen and takes Home's bottom row.
    need(hub, 'labels[4]={"Home","Printer","Pi Hub","More"}', "the third tab is Pi Hub")
    need(web, '{"id":"workshop","label":"Pi Hub"', "the catalog names the third tab Pi Hub")
    need(hub, 'kNames[3] = {"Home", "Printer", "Pi Hub"}', "the way back to the third tab says Pi Hub")
    need(hub, '"Every card is on the Pi Hub tab"', "idle Home names the tab as the tab bar does")
    need(hub, '"Pi Hub display %s", WORKSHOP_OS_RELEASE_VERSION', "the version line names the same product")
    need(calm, "if (aiFirst) wtDrawCalmAiCard(c.status, wtCalmCard(rot, hid, shown));", "Local AI's card leads the calm screen")
    need(calm, "const int8_t hid = wtJudgeHiddenIndex();", "26 Oct 2026: Later hides the judge card from the calm rotation too")
    need(calm, "printerBusy", "the printer's line only while it is doing something")
    need(block(hub, "static const char* wtHomeExtra(WsRowView& v)"), "wtHomeSummary(others)", "Home's Local AI row is the card that matters most")
    # 26 Oct 2026: Pi Hub's one "Needs you" list and the Print lab card.
    fetch_fn = block(feed, "bool fetch(FeedResult& r, char* error, size_t errorLen)")
    need(fetch_fn, 'doc["needs"].as<JsonArray>()', "the feed's needs list is read")
    need(fetch_fn, "r.needsFromPi = !needs.isNull();", "a feed without needs (Pi Hub not answering) falls back to the cards")
    need(fetch_fn, "lai::setNeed(r.needs[r.needCount++]", "needs are copied whole-character (UTF-8 safe)")
    need(fetch_fn, 'copyText(out.run, sizeof(out.run), c["run"] | "");', "a lab card keeps its run")
    need(block(feed, "void runFeed(std::uint32_t generation)"), "g_snap.needsFromPi = r.needsFromPi;", "needs reach the snapshot")
    need(fetch_fn, 'doc["needsCount"] | -1L', "the feed's needsCount (Pi Hub's whole list) is read")
    need(block(feed, "void runFeed(std::uint32_t generation)"), "g_snap.needsTotal = r.needsTotal;", "needsCount reaches the snapshot")
    top = block(hub, "static __attribute__((noinline)) uint8_t wtHomeTop(const WorkshopLocalAiFeedHome& h, WtHomeRow out[2], uint8_t& others)")
    # Final review fix 7 (31 Oct 2026): the feed picks Home's rows under its lock; no UI code copies the whole snapshot.
    home_fn = block(feed, "void workshopLocalAiFeedHome(const char* hiddenCardId, bool withWeather, bool pictureHere, WorkshopLocalAiFeedHome* out)")
    need(home_fn, "lai::homeTop(g_snap.needs, nn, out->fresh && g_snap.needsFromPi, g_snap.cards, out->count, hiddenCardId, g_snap.needsTotal,",
         "idle Home's two rows: Pi Hub's list whenever the feed carried it (even empty), else cards, less the judge card Later hid; "
         "\"+N more\" counts Pi Hub's whole list")
    need(home_fn, "portENTER_CRITICAL(&g_mux);", "Home's rows are picked under the feed's lock")
    need(block(hub, "static __attribute__((noinline)) uint8_t wtHomeRows(WtHomeRow rows[2], uint8_t& others, char* weather, size_t weatherLen)"),
         "wtFeedHome(weather != nullptr, &h);", "one small read per Home frame or touch, in a leaf")
    validate_warnings(hub, home_fn)
    forbid(hub, "workshopLocalAiFeedSnapshot()", "no screen copies the whole feed snapshot (8 KB loop stack)")
    forbid(web, "workshopLocalAiFeedSnapshot()", "no portal handler copies the whole feed snapshot")
    forbid(block(hub, "static void wtDrawHomeIdle(const WtPrint& w)"), "workshopLocalAiFeedSnapshot()", "no snapshot held while idle Home draws its rows")
    for fn in ("static uint8_t wtAiCount()", "static workshop::localai::Card wtAiCard(uint8_t i)", "static int8_t wtLabExtraIndex()",
               "static void wtDrawCalm(const WtPrint& w)"):
        forbid(block(hub, fn), "workshopLocalAiFeedSnapshot()", "small reads in hot draw paths (8 KB loop stack)")
    need(top, '"Pi Hub isn\'t answering"', "says when Pi Hub's list is missing")
    need(block(hub, "static void wtDrawHomeIdle(const WtPrint& w)"), "wtl::homeNeedRow(v, i)", "idle Home draws two need rows")
    need(block(hub, "static const char* wtHomeExtra(WsRowView& v)"), "wtLabExtraIndex()", "the Print lab card takes the printing Home's extra row")
    # 26 Oct 2026: Judge it on the display.
    need(hub, '#include "workshop_lab_judge.hpp"', "the Judge it rules are included")
    need(hub, "static wlab::LabJudge g_wtJudge;", "the sheet and its draft live in static storage")
    for fn in ("static __attribute__((noinline)) void wtDrawJudge(const wsm::Screen& s) {",
               "static __attribute__((noinline)) bool wtJudgeTouch(const wsm::Screen& s, int16_t x, int16_t y) {",
               "static __attribute__((noinline)) bool wtJudgePressRect(const wsm::Screen& s, int16_t x, int16_t y, wsm::Rect& out) {",
               "static __attribute__((noinline)) void wtJudgeTick() {"):
        body = block(hub, fn)
        forbid(body, "workshopLocalAiFeedSnapshot()", "Judge it never copies the whole feed snapshot (8 KB loop stack)")
        forbid(body, "wlab::LabJudge ", "Judge it keeps no sheet on the stack")
    need(block(hub, "static void wtDrawWorkshop(bool full) {"), "if (g_wtAiOverlay == 5) { wtDrawJudge(s); return; }", "the sheet is the Local AI tab's overlay 5")
    need(block(hub, "static bool wtWorkshopTouch(int16_t x, int16_t y) {"), "if (g_wtAiOverlay == 5) return wtJudgeTouch(s, x, y);", "the sheet owns its touches")
    need(block(hub, "static bool hubPressRect(int16_t x, int16_t y, wsm::Rect& out) {"), "if (g_wtAiOverlay == 5) return wtJudgePressRect(s, x, y, out);",
         "a press on the sheet outlines only its live targets")
    need(block(hub, "static void wtJudgeSend() {"), "g_wtJudge.beginSend(g_wtJudgeBody, wlab::kMaxPayload, esp_random(), esp_random())",
         "the verdict's request id is random, kept while the same draft is resent")
    need(block(hub, "static bool wtShowPrinterView(const char* name) {"), "return wtJudgeShow(name);", "/hub/show lab-judge pages")
    need(web, '{"id":"lab-judge","label":"Judge it","group":"Primary"}', "/hub/views lists the Judge it sheet")
    need(block(hub, "static void setPage(ScreenState s) {"), "  wtJudgeLeft();", "any navigation away closes the Judge it sheet")
    need(block(hub, "static __attribute__((noinline)) void wtDrawJudge(const wsm::Screen& s) {"), "g_wtJudgeGate.frame(millis(), nothing,",
         "an empty or left sheet closes itself")
    need(block(hub, "static void wtJudgeNoteWake() {"), "wtJudgeLeft();", "waking the calm screen closes the sheet")
    need(web, '{"id":"lab-judge-send","label":"Judge it - Send","group":"Primary"}', "/hub/views lists the Judge it Send page")
    judge = block(feed, "void runJudgeLoad() {")
    need(judge, '"/api/display/lab/judge?run=%s"', "the judge route")
    need(judge, "workshop::lab::validRun(run)", "only a run id goes into the path")
    need(judge, "readBody(client, contentLength, body, cap, got, error, sizeof(error))", "the sheet is read whole, bounded")
    need(judge, "workshop::lab::parseSheet(body, got, g_judgeSheet)", "the bounded reader parses it")
    verdict = block(feed, "void runVerdict() {")
    need(verdict, 'workshop::lab::verdictAccepted(g_lastCode, g_verdictId, doc["id"] | "")', "a 2xx naming the sent id is accepted, whatever its status")
    forbid(verdict, '"pending")', "a resent id's applied/refused status is not an error")
    need(verdict, '"/api/display/lab/verdict"', "the verdict route")
    need(verdict, "DeserializationOption::Filter(filter)", "only id and status are read from the answer")
    need(block(feed, "bool somethingWaits() {"), "g_judgeLoadPending || g_verdictPending", "the long poll gives way to Judge it")
    need(fetch, "if (code < 200 || code > 299) {", "the verdict route's 202 is a success")
    need(fetch, "lai::copyUtf8(error, errorLen, words);", "the service's words are cut whole-character")
    need(fetch, 'filter["detail"] = true;', "Pi Hub's (FastAPI) detail is read from a 4xx body")
    # Final review fix 1 (31 Oct 2026): any 4xx/5xx but 401 is read, so Pi Hub's 503 "AI unavailable — PC asleep" shows.
    need(fetch, "if (code >= 400 && code != 401 && contentLength <= 2048) {", "the service's words on a 5xx too (Pi Hub's 503)")
    forbid(fetch, "code < 500", "a 5xx body is not skipped")
    need(fetch, 'const char* words = why["error"] | "";\n                if (!words[0]) words = why["detail"] | "";',
         "error first, then a string detail (a 422 detail list is ignored)")
    validate_clear_plate(hub, feed)
    validate_pair_choice(hub, web, (repo / "include/web_pages.h").read_text(encoding="utf-8"),
                         (repo / "web/app.js").read_text(encoding="utf-8"))
    print("PASS: OS12 Local AI cards (smoke test, service, routes without secrets, pinned TLS with backoff, calm card, Judge it,"
          " pairing with Pi Hub or Local AI)")


def validate_warnings(hub: str, home_fn: str) -> None:
    """31 Dec 2026: a warning opens its own sheet; one this display has just disproved isn't shown (rules: the feed smoke test)."""
    need(home_fn, "out->top, pictureHere);", "a missing camera picture is left out while this display has one")
    if hub.count("workshopLocalAiFeedHome(") != 1:
        raise ValidationError("every reader of the needs goes through wtFeedHome, so all of them leave the same items out")
    need(hub, "workshopLocalAiFeedHome(wtJudgeHidden(), withWeather, workshop::localai::pictureFresh(millis(), g_wsPictureAt), h);",
         "Later's card and the camera's own picture")
    need(block(hub, "static void wsMoreService() {"), "if (frames) g_wsPictureAt = millis() | 1U;", "a picture is a frame this display drew")
    need(block(hub, "static workshop::localai::Card wtAiCard(uint8_t i) {"), "wtNeedsCard(c);", "the Needs you card says the same as Home")
    touch = block(hub, "static bool wtWarnTouch(const wsm::Screen& s, int16_t x, int16_t y) {")
    for sends in ("workshopLocalAiFeedClearPrinter", "sendCommand", "publish"):
        forbid(touch, sends, "the sheet sends nothing")
    for name, body in (("Home", block(hub, "static bool wtHomeTouch(int16_t x, int16_t y) {")),
                       ("the third tab", block(hub, "static bool wtWorkshopTouch(int16_t x, int16_t y) {"))):
        need(body, "if (g_wtWarn.shown) return wtWarnTouch(s, x, y);", f"the sheet owns {name}'s touches")
    if hub.count("  wtDrawWarn(s);") != 4:
        raise ValidationError("the sheet is drawn on the three Homes and the third tab")
    need(block(hub, "static void wtClearLeft() {"), "g_wtWarn.shown = false;", "any navigation closes the sheet")


def validate_clear_plate(hub: str, feed: str) -> None:
    """Clear plate asks first, is sent once by one tap, and says how it went (rules: the layout and feed smoke tests)."""
    if hub.count("workshopLocalAiFeedClearPrinter()") != 1:
        raise ValidationError("Clear plate must be sent from exactly one place")
    touch = block(hub, "static bool wtClearTouch(const wsm::Screen& s, int16_t x, int16_t y) {")
    need(touch, "wtl::clearTap(g_wtClear, hit == wtl::PromptHit::Confirm, millis(), wtClearOffered(wtPrint())) &&\n"
                "      !workshopLocalAiFeedClearPrinter()", "sent only by the question's own button, while the plate still waits")
    for gone in ("bambuddyClear", ":8000", "clear-plate", "hms/clear"):
        forbid(hub, gone, "the display never calls Bambuddy itself")
    forbid(hub, "Tap to dismiss", "a tap on a failed print asks; it dismisses nothing")
    need(block(hub, "static bool wtClearOffered(const WtPrint& w) {"),
         "!w.active && workshop::localai::plateWaits(workshopLocalAiFeedPlate())", "offered only while the plate waits and nothing prints")
    home = block(hub, "static bool wtHomeTouch(int16_t x, int16_t y) {")
    printer = block(hub, "static bool wtPrinterTouch(int16_t x, int16_t y, bool longPress) {")
    for name, body in (("Home", home), ("Printer", printer)):
        need(body, "if (wtl::clearShown(g_wtClear)) return wtClearTouch(s, x, y);", f"the question owns {name}'s touches")
        need(body, "wtl::clearAsk(g_wtClear, millis());", f"{name} asks first")
    if home.find("wtCalmShown()") > home.find("clearShown(g_wtClear)"):
        raise ValidationError("a tap that wakes the calm screen never reaches the question")
    need(block(hub, "static bool wtStopAt(int16_t x, int16_t y, wsm::Rect& drawn)"), "!wtl::clearShown(g_wtClear)",
         "Stop can't be held through the question")
    need(block(hub, "static void setPage(ScreenState s) {"), "  wtClearLeft();", "any navigation away closes the question")
    run = block(feed, "void runClear() {")
    if feed.count('"/api/display/printer/clear"') != 1 or run.count("getJson(") != 1:
        raise ValidationError("one Clear plate request per tap: no retry")
    need(run, "const bool ok = lai::clearAccepted(g_lastCode);", "cleared only on the service's yes")
    need(run, "lai::clearWords(words, sizeof(words), g_lastCode, g_requestSent, error, requestLabel());", "why not, or that it isn't known")
    need(block(feed, "bool workshopLocalAiFeedClearPrinter() {"), "g_snap.configured && !g_clear.busy", "one at a time")
    need(block(feed, "bool somethingWaits() {"), "g_clearPending", "the long poll gives way to Clear plate")


def validate_pair_choice(hub: str, web: str, pages: str, app_js: str) -> None:
    """31 Oct 2026 (display on Pi Hub, step 2): pairing chooses Pi Hub or Local AI on the screen, the portal and the script."""
    lai = "workshop::localai::"
    need(hub, f"static {lai}Backend g_wtPairBackend = {lai}Backend::PiHub;", "the overlay's choice lives in a static")
    need(hub, f"static const {lai}Backend kWtPairChoices[wtl::kPairChoices] = {{{lai}Backend::PiHub, {lai}Backend::LocalAi}};",
         "two choices: Pi Hub, then Local AI")
    opener = block(hub, "static void wtOpenPair() {")
    need(opener, f"if (!busy) wtPairChoose(st.configured ? st.backend : {lai}Backend::PiHub);",
         "fix 13: every opening follows the saved service (Pi Hub when nothing is paired), unless a pairing runs")
    forbid(hub, "g_wtPairBackendSet", "fix 13: no first-time-only choice")
    choose = block(hub, f"static void wtPairChoose({lai}Backend b) {{")
    need(choose, "g_wtPairSeenSeq = workshopLocalAiFeedPairSeq(nullptr);", "fix 11: a new choice hides the earlier result")
    draw = block(hub, "static void wtDrawPair(const wsm::Screen& s) {")
    need(draw, "wsDrawButton(wtl::pairChoiceRect(s, i), lai::backendInfo(kWtPairChoices[i]).label, !e.pairBusy, kWtPairChoices[i] == g_wtPairBackend, OS12V_BG);",
         "both choices drawn with their labels, the chosen one in the accent; fix 10: not live while pairing runs")
    need(draw, "const bool result = e.pairSeq && e.pairSeq != g_wtPairSeenSeq;", "fix 11: only a result since the choice changed")
    need(draw, "else if (result && e.pairOk && st.configured && st.backend == g_wtPairBackend) {",
         "fix 11: Paired with X only while X is saved and chosen")
    for fn in ("wtl::pairStepsY(s)", "wtl::pairBoxesY(s)", "wtl::pairStatusRect(s)", "wtl::pairStatusLines(s)"):
        need(draw, fn, "fix 12/14: the panel's offsets come from tabs_layout.hpp (checked by the layout smoke)")
    need(draw, 'snprintf(title, sizeof(title), "Pair with %s", info.label);', "the header names the chosen service")
    need(draw, '"In Pi Hub: System, Workshop display, Pair display. Then type its code here."', "Pi Hub's steps")
    need(draw, '"In Local AI: Services, Workshop display, Pair display. Then type its code here."', "Local AI's steps, unchanged")
    need(draw, 'snprintf(line, sizeof(line), "%s at %s", info.label, address);', "the address line names the chosen service")
    # 30 Dec 2026: the display pairs with Pi Hub or Local AI, so no words outside the chooser name just one of them.
    for old in ('"Pair with Local AI"', "Tap to pair with Local AI", "Pair the display with Local AI", "Local AI didn't answer", "Asking Local AI"):
        forbid(hub, old, "the connection's words fit Pi Hub and Local AI")
    need(hub, '"Pair this display"', "the connection row asks to pair")
    need(hub, '"%s didn\'t answer"', "Judge it names the service that didn't answer")
    forbid(pages, "Local AI on the display", "the portal panel is named for the connection")
    address = block(hub, "static void wtPairAddress(char* out, size_t len) {")
    need(address, "workshopLocalAiFeedBackend() == g_wtPairBackend", "the saved address only for the saved service")
    need(address, "lai::backendInfo(g_wtPairBackend).defaultAddress", "else the chosen service's usual address")
    forbid(address, '"10.0.0.81"', "no fixed Local AI address")
    forbid(hub, "workshopLocalAiFeedPair(address, g_wtPairCode)", "every pairing names the chosen service")
    if hub.count("workshopLocalAiFeedPair(address, g_wtPairCode, g_wtPairBackend)") != 2:
        raise ValidationError("the keypad's Pair and the capture's -go both pair with the chosen service")
    touch = block(hub, "static bool wtAiOverlayTouch(const wsm::Screen& s, int16_t x, int16_t y) {")
    choice = block(touch, "if (wtl::pairChoiceRect(s, i).contains(x, y)) {")
    need(choice, "g_wtPairCode[0] = 0;", "changing the choice clears the typed digits")
    need(block(hub, "static bool hubPressRect(int16_t x, int16_t y, wsm::Rect& out) {"),
         "if (wtl::pairChoiceRect(s, i).contains(x, y)) { out = wtl::pairChoiceRect(s, i); return true; }", "a press outlines the choice")
    need(hub, 'const bool piHub = strncmp(name, "localai-pairhub", 15) == 0;', "capture localai-pairhub[-123456[-go]] chooses Pi Hub")
    need(hub, f"wtPairChoose(piHub ? {lai}Backend::PiHub : {lai}Backend::LocalAi);", "capture localai-pair[-...] stays Local AI")
    # The portal: an optional backend on pair and config, and the status names it.
    status = block(web, "static void sendWorkshopLocalAiStatus(int httpCode = 200) {")
    need(status, 'doc["backend"] = workshop::localai::backendId(st.backend);', "status names the service")
    need(status, 'doc["aiAvailable"] = st.aiAvailable;', "status carries ai.available (-1, 0, 1)")
    for fn in ("static void handleWorkshopLocalAiConfig() {", "static void handleWorkshopLocalAiPair() {"):
        need(block(web, fn), 'workshop::localai::backendFrom(server.hasArg("backend") ? server.arg("backend").c_str() : "")',
             "an optional backend field (missing: Local AI)")
    need(block(web, "static void handleWorkshopLocalAiPair() {"), "workshopLocalAiFeedPair(server.arg(\"address\").c_str(), server.arg(\"code\").c_str(), backend)",
         "the portal pairs with the chosen service")
    need(pages, '<select id="localAiPairBackend"', "the portal's Pi Hub / Local AI choice")
    need(pages, '<option value="pihub">Pi Hub</option><option value="localai">Local AI</option>', "Pi Hub first, then Local AI")
    need(app_js, "var LOCAL_AI_PAIR_ADDRESS={pihub:'10.0.0.80',localai:'10.0.0.81'};", "the choice fills the address")
    need(app_js, "'&backend='+encodeURIComponent(backend)", "the pairing request names the service")
    need(app_js, "return (localAiLinkConfigured&&backend===localAiLinkBackend&&localAiLinkAddress)||LOCAL_AI_PAIR_ADDRESS[backend]||'';",
         "fix 15: the saved service's own address when it is chosen again")
    need(app_js, "addr.value=localAiPairAddressFor(sel.value);", "fix 15: the choice fills the address through the saved one")
    forbid(app_js, "'Paired with Local AI.'", "the paired line is the service's own words or the chosen label")
    script = (ROOT / "scripts/configure_localai_feed.py").read_text(encoding="utf-8")
    need(script, 'parser.add_argument("--backend", choices=("localai", "pihub"), default="localai"', "the script's --backend")
    need(script, '"pihub": ("10.0.0.80", "home.home.arpa")', "Pi Hub's address and name defaults")
    need(script, '"backend": args.backend', "the script sends the backend")
    # Fix round 1: the CA sent is the chosen service's: Local AI's default path is unchanged; Pi Hub has none and the
    # script refuses without --ca, before contacting the display; the file must hold a PEM certificate.
    need(script, 'CA_PATH = Path.home() / ".claude" / "localai-chat" / "localai-ca.crt"', "Local AI's default CA unchanged")
    need(script, 'return CA_PATH if backend == "localai" else None', "no default CA for Pi Hub")
    need(script, "For Pi Hub, pass --ca with Pi Hub's CA (http://10.0.0.80/home-ca.crt), or pair from the display or the portal.",
         "Pi Hub without --ca says what to do")
    need(script, '"-----BEGIN CERTIFICATE-----" not in text', "the CA file must be a PEM certificate")
    test = subprocess.run([sys.executable, "-I", str(ROOT / "scripts/test_configure_localai_feed.py")], check=False,
                          capture_output=True, text=True)
    if test.returncode != 0:
        raise ValidationError("scripts/test_configure_localai_feed.py failed:\n" + test.stderr[-2000:])


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", required=True)
    args = parser.parse_args()
    try:
        validate(Path(args.repo).resolve())
    except (ValidationError, subprocess.CalledProcessError) as exc:
        raise SystemExit(f"FAIL: {exc}") from exc
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
