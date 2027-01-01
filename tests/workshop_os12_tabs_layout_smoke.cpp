// Host test for firmware/platform/ui/tabs_layout.hpp (WS350 Home, Printer
// and Workshop tabs).
//
// Checks, in landscape 480x320 (the WS350's real orientation) and portrait
// 320x480, for every view and every state the firmware can show (AMS with
// 0-17 rows, every scroll position):
// - every control routes a tap at its centre and all four inner edges to
//   itself, every target is at least 44 x 44, and nothing overlaps the header,
//   the tab bar or another item;
// - every pixel of the content area that reacts to a tap lies inside a drawn
//   control (no invisible zones);
// - Stop is only its drawn button, is never next to Pause (the light's row is
//   between them), and its label and the rest of its row do nothing;
// - the Local AI prompts keep their buttons inside the dialog card, clear of
//   the tab bar;
// - the calm idle screen: a full-screen scan proves every pixel is the wake
//   target and nothing else (no tab, Home card or row behind it reacts), and
//   its clock, date and status texts follow the 12/24 h and date settings;
// - (12.3.6) the tab bar's top guard band is dead on every view, the pressed
//   highlight (hitRect) covers every point that hit it, and read-only items
//   (temperatures, Info rows, the Printer status card, AMS trays) are not
//   interactive, so they are drawn flat and never highlighted.
// - (12.3.9) the running-print card layout on Home and Printer > Status: the
//   48 px percentage, time left, done-at, bar and detail line each fit inside
//   the card, apart from each other and from Home's chevron; and one done-at
//   time that holds still while the printer's estimate does, and is the same
//   for every screen that asks.
// - (12.9.1) honest readings: a missing or old printer report never shows as
//   0° or "Ready"; temperatures are "--" until a recent report, the idle word
//   is "No readings" or "Unknown" when the report can't back "Ready", and an
//   AMS tray with no amount says so instead of an assumed 1000 g spool.
//
//   g++ -std=c++11 -Wall -Wextra -Werror -pedantic tests/workshop_os12_tabs_layout_smoke.cpp -o /tmp/tabs-layout-smoke

#include "../firmware/platform/ui/more_layout.hpp"
#include "../firmware/platform/ui/tabs_layout.hpp"

#include <stdio.h>
#include <string.h>

using namespace workshop::ui;
using namespace workshop::ui::tabs;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool ok, const char* what, const char* where, int a = 0, int b = 0) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  if (g_failures <= 60) printf("FAIL %s [%s] (%d, %d)\n", what, where, a, b);
}

bool bigEnough(const Rect& r) { return r.w >= kMinTouch && r.h >= kMinTouch; }
// The kit's target: a row is 48 px and the whole row is what a tap hits.
bool kitTarget(const Rect& r) { return r.w >= more::kRowH && r.h >= more::kRowH; }
bool sameHit(const Hit& a, const Hit& b) { return a.kind == b.kind && a.index == b.index && a.part == b.part; }

void probePoints(const Rect& r, int xs[5], int ys[5]) {
  xs[0] = r.x + r.w / 2; ys[0] = r.y + r.h / 2;
  xs[1] = r.x;           ys[1] = r.y + r.h / 2;
  xs[2] = r.right() - 1; ys[2] = r.y + r.h / 2;
  xs[3] = r.x + r.w / 2; ys[3] = r.y;
  xs[4] = r.x + r.w / 2; ys[4] = r.bottom() - 1;
}

void expectRoutes(Screen s, View id, uint8_t n, uint8_t scroll, const Rect& r, const Hit& want, const char* where) {
  int xs[5], ys[5];
  probePoints(r, xs, ys);
  const bool scrolling = scrolls(s, view(id), n);
  for (int i = 0; i < 5; ++i) {
    // The two scroll buttons' 48 px touch targets reach 3 px into the first row below the header: that is theirs.
    if (scrolling && (tabScrollUpRect(s).contains(xs[i], ys[i]) || tabScrollDownRect(s).contains(xs[i], ys[i]))) continue;
    const Hit got = hitTest(s, id, n, scroll, xs[i], ys[i]);
    check(sameHit(got, want), "tap routes to its control", where, xs[i], ys[i]);
  }
}

// The drawn target a hit lands on (what the user sees as the control).
Rect drawnTarget(Screen s, const ViewSpec& v, uint8_t n, uint8_t scroll, const Hit& h) {
  if (h.kind == HitKind::Segment) return segmentRect(s, h.index);
  if (h.kind == HitKind::Tab) return more::tabRect(s, h.index);
  if (h.kind == HitKind::ScrollUp) return tabScrollUpRect(s);
  if (h.kind == HitKind::ScrollDown) return tabScrollDownRect(s);
  if (h.kind != HitKind::Item) return makeRect(0, 0, 0, 0);
  const Rect r = itemRect(s, v, n, scroll, h.index);
  const ItemSpec& it = item(v, h.index, n);
  if (it.kind == ItemKind::Hold) return holdTouchRect(s, r);
  if (it.kind == ItemKind::Row && it.rowKind == RowKind::Stepper) return more::partTouchRect(s, r, it.rowKind, h.part);
  return r;  // cards, primary buttons and rows are drawn over their whole rect
}

void checkChrome(Screen s, const char* o) {
  const Rect band = more::tabBand(s), header = more::headerBand(s), content = more::contentBand(s);
  check(!intersects(segmentBand(s), header) && !intersects(segmentBand(s), band), "segments between header and tabs", o);
  for (uint8_t i = 0; i < kSegmentCount; ++i) {
    const Rect r = segmentRect(s, i);
    check(bigEnough(r), "segment at least 44x44", o, r.w, r.h);
    check(inside(r, content), "segment inside content", o, i);
    for (uint8_t j = static_cast<uint8_t>(i + 1); j < kSegmentCount; ++j)
      check(!intersects(r, segmentRect(s, j)), "segments do not overlap", o, i, j);
    if (i == kCameraSegment) continue;  // Camera opens a page; it is not a view
    check(segmentOf(segmentView(i)) == i, "segment <-> view round trip", o, i);
    View back = View::Home;
    check(printerViewFromId(printerViewId(segmentView(i)), back) && back == segmentView(i), "/hub/show id round trip", o, i);
  }
  check(kViewSegments == 3 && kCameraSegment == kSegmentCount - 1, "Camera is the last segment, after the three views", o);
  // Local AI prompts: buttons in the dialog card, never on the tab bar.
  const Rect card = more::dialogCard(s);
  const Rect cancel = promptCancelRect(s), allow = promptAllowRect(s);
  check(bigEnough(cancel) && bigEnough(allow), "prompt buttons at least 44x44", o);
  check(inside(cancel, card) && inside(allow, card), "prompt buttons inside the card", o);
  check(!intersects(cancel, band) && !intersects(allow, band), "prompt buttons clear of the tab bar", o);
  check(!intersects(cancel, allow), "prompt buttons apart", o);
}

void checkTree(const char* o) {
  for (uint8_t i = 0; i < kViewCount; ++i) {
    const ViewSpec& v = kViews[i];
    check(static_cast<uint8_t>(v.id) == i, "view table in id order", v.title, i);
    check(v.itemCount > 0, "view has items", v.title);
    check(!v.repeat || v.list, "repeating views are lists", v.title);
    check(!v.headRepeat || (v.list && !v.repeat), "head-repeating views are lists, and not also repeating", v.title);
    if (v.headRepeat) check((v.items[0].id == ItemId::WsAiCard && v.tab == Tab::Workshop) || (v.items[0].id == ItemId::HomeAi && v.tab == Tab::Home),
                            "Local AI cards lead the third tab and idle Home", v.title);
    check(v.segments == (v.tab == Tab::Printer), "only Printer has segments", v.title);
    for (uint8_t j = 0; j < v.itemCount; ++j) {
      const ItemSpec& it = v.items[j];
      check(it.label && it.label[0], "item has a label", v.title, j);
      if (v.repeat || v.headRepeat) check(it.kind == ItemKind::Row, "a repeated item is a row", it.label);
      if (it.kind == ItemKind::Card && it.tappable)
        check(v.id == View::Home || v.id == View::HomeIdle, "only Home's cards are buttons", it.label);  // idle Home too
    }
  }
  // Head-repeat mapping: n cards, then the tools in order.
  {
    const ViewSpec& w = view(View::WorkshopSetup);
    check(!strcmp(w.title, "Pi Hub") && !strcmp(view(View::WorkshopInventory).title, "Pi Hub"), "the third tab's page is called Pi Hub", o);
    check(itemCount(w, 0) == w.itemCount && itemCount(w, 3) == w.itemCount + 2 && itemCount(w, 99) == w.itemCount + kMaxAiRows - 1, "Local AI rows: at least one, at most six", o);
    // 30 Dec 2026: Ask, Latest image and Approvals are gone: the touchscreen is for printing.
    check(w.items[1].id == ItemId::WsPair, "after the cards, the connection", o);
    check(!strcmp(w.items[1].label, "Connection"), "the connection row fits Pi Hub and Local AI", o);
    check(item(w, 2, 3).id == ItemId::WsAiCard && item(w, 3, 3).id == w.items[1].id && item(w, itemCount(w, 3) - 1, 3).id == w.items[w.itemCount - 1].id, "cards, then the tools in order", o);
    check(headIndex(w, 2, 3) == 2 && headIndex(w, 3, 3) == 0, "card index", o);
  }
  // Idle Home at a glance: the top two "Needs you" rows, the printer card and the timer, all on one screen; no print card.
  // idle_home_two_rows_fit (26 Oct 2026): two need rows, each a 44 px target, never scrolling, in both orientations.
  {
    const ViewSpec& h = view(View::HomeIdle);
    check(h.tab == Tab::Home && !h.headRepeat && !h.list, "idle Home is one fixed screen", o);
    check(h.itemCount == 4 && h.items[0].id == ItemId::HomeAi && h.items[1].id == ItemId::HomeAi &&
          h.items[2].id == ItemId::HomePrinterRow && h.items[3].id == ItemId::WsTimer,
          "idle_home_two_rows_fit: need, need, printer, timer", o);
    check(h.items[0].kind == ItemKind::Row && h.items[1].kind == ItemKind::Row && itemInteractive(h.items[0]) && itemInteractive(h.items[1]),
          "idle_home_two_rows_fit: each need row is a tappable row", o);
    check(homeNeedRow(h, 0) == 0 && homeNeedRow(h, 1) == 1 && homeNeedRow(h, 2) == -1 && homeNeedRow(h, 3) == -1 && homeNeedRow(h, 9) == -1,
          "idle_home_two_rows_fit: which need each row shows", o);
    check(h.items[2].tappable, "the printer card opens its tab", o);
    for (uint8_t j = 0; j < h.itemCount; ++j) check(h.items[j].id != ItemId::HomeCard, "idle Home has no print card", o);
    for (uint8_t k = 0; k < 2; ++k) {
      const Screen sc = k ? more::makeScreen(320, 480) : more::makeScreen(480, 320);
      check(!scrolls(sc, h, 6), "idle Home never scrolls, even with six cards", o);
      for (uint8_t j = 0; j < h.itemCount; ++j) check(!itemRect(sc, h, 6, 0, j).empty(), "every idle Home item fits", o, k, j);
      const Rect a = itemRect(sc, h, 6, 0, 0), b = itemRect(sc, h, 6, 0, 1);
      check(bigEnough(a) && bigEnough(b) && a.bottom() <= b.y, "idle_home_two_rows_fit: two 44 px rows, one under the other", o, k);
      const Hit ha = hitTest(sc, View::HomeIdle, 6, 0, a.x + a.w / 2, a.y + a.h / 2), hb = hitTest(sc, View::HomeIdle, 6, 0, b.x + b.w / 2, b.y + b.h / 2);
      check(ha.kind == HitKind::Item && ha.index == 0 && hb.kind == HitKind::Item && hb.index == 1, "idle_home_two_rows_fit: each row is its own target", o, k);
    }
  }
  // Stop exists exactly once, as the hold item on Control, after Pause.
  int holds = 0, primaries = 0;
  for (uint8_t i = 0; i < kViewCount; ++i)
    for (uint8_t j = 0; j < kViews[i].itemCount; ++j) {
      if (kViews[i].items[j].kind == ItemKind::Hold) ++holds;
      if (kViews[i].items[j].kind == ItemKind::Primary) ++primaries;
    }
  check(holds == 1 && primaries == 1, "one hold (Stop) and one primary (Pause/Resume)", o, holds, primaries);
  // 31 Dec 2026: what a print needs is on Control's first screen, with the light always between Pause and Stop; the smart
  // plug's row comes last, and only when a plug is set up.
  const ViewSpec& c = view(View::PrinterControl);
  check(itemCount(c, 0) == 3 && item(c, 0).id == ItemId::ControlPrimary && item(c, 1).id == ItemId::ControlLight &&
        item(c, 2).id == ItemId::ControlStop, "Control: Pause, light, Stop", o);
  check(itemCount(c, 1) == 4 && itemCount(c, 9) == 4 && item(c, 3).id == ItemId::ControlPower, "a smart plug adds Printer power, last", o);
  for (uint8_t i = 0; i < kViewCount; ++i)
    check(kViews[i].optionalLast == (kViews[i].id == View::PrinterControl), "only Control has an optional row", kViews[i].title);
  // /hub/show ids of the Printer segments.
  View pv = View::Home;
  check(printerViewFromId("printer", pv) && pv == View::PrinterStatus, "printer opens Status", o);
  check(printerViewFromId("printer-ams", pv) && pv == View::PrinterAms, "printer-ams opens AMS", o);
  check(printerViewFromId("printer-control", pv) && pv == View::PrinterControl, "printer-control opens Control", o);
  check(!printerViewFromId("printer-am", pv) && !printerViewFromId("printer-amss", pv) && !printerViewFromId("", pv) &&
        !printerViewFromId(nullptr, pv), "other ids are not Printer views", o);
  // The clock text used for "done at".
  char t[16];
  check(strcmp(clockText(t, sizeof(t), 18, 42, false), "6:42 PM") == 0, "12-hour clock", t);
  check(strcmp(clockText(t, sizeof(t), 0, 5, false), "12:05 AM") == 0, "midnight", t);
  check(strcmp(clockText(t, sizeof(t), 12, 0, false), "12:00 PM") == 0, "noon", t);
  check(strcmp(clockText(t, sizeof(t), 7, 9, true), "07:09") == 0, "24-hour clock", t);
  check(strcmp(clockText(t, sizeof(t), 23, 59, true), "23:59") == 0, "24-hour late", t);
}

void checkItem(Screen s, const ViewSpec& v, uint8_t n, uint8_t scroll, uint8_t i, const Rect& r, const char* o, int& controls) {
  const ItemSpec& it = item(v, i, n);
  char where[112];
  snprintf(where, sizeof(where), "%s / %s / %s / n=%u scroll=%u", o, v.title, it.label, (unsigned)n, (unsigned)scroll);
  // Idle Home on the 480 x 320 panel is the display kit's own geometry (72 px needs, a 58 px band), not the 44 px slot
  // grid: tests/workshop_os12_home_idle_kit_smoke.cpp checks it against the kit's headers.
  const bool kitGeometry = v.id == View::HomeIdle && homeIdleKit(s);
  // Items are the kit's 48 px rows, 4 px apart: an item of n slots is n * 52 - 4 px.
  const int slots = (r.h + more::kRowGap) / more::kRowPitch;
  const bool homeCard = it.id == ItemId::HomeCard && s.landscape();  // sized to its content, see kHomeCardH
  check(kitGeometry || homeCard || (r.h == slots * more::kRowPitch - more::kRowGap && slots >= 1), "item is whole 48 px rows", where, r.h);
  check(kitGeometry || r.h >= more::kRowH, "item at least the kit's 48 px", where, r.h);
  check(v.segments || r.h >= kMinTouch, "item at least 44 px (Printer 43)", where, r.h);
  check(inside(r, more::contentBand(s)), "item inside the content area", where, r.y, r.bottom());
  check(!intersects(r, more::tabBand(s)) && !intersects(r, more::headerBand(s)), "item clear of header and tab bar", where);
  if (v.segments) check(!intersects(r, segmentBand(s)), "item clear of the segments", where);

  switch (it.kind) {
    case ItemKind::Card:
      if (it.tappable) {
        expectRoutes(s, v.id, n, scroll, r, makeHit(HitKind::Item, i, Part::Whole), where);
        ++controls;
      } else {
        expectRoutes(s, v.id, n, scroll, r, makeHit(HitKind::None, i, Part::Whole), where);
      }
      break;
    case ItemKind::Temps:
      expectRoutes(s, v.id, n, scroll, r, makeHit(HitKind::None, i, Part::Whole), where);
      for (uint8_t c = 0; c < 3; ++c) {
        const Rect cell = tempCellRect(s, r, c);
        check(inside(cell, r) && cell.w >= 96, "temperature cell fits", where, cell.w);
        if (!s.landscape()) continue;
        // 31 Dec 2026: the name over the value, each with the cell's width, so neither is cut ("Nozzl...", "Cham...").
        const Rect name = tempNameRect(cell), value = tempValueRect(cell);
        check(inside(name, more::rowSurface(cell)) && inside(value, more::rowSurface(cell)), "name and value inside the strip", where, c);
        check(!intersects(name, value) && name.bottom() <= value.y, "name over value", where, c);
        check(name.w >= 100 && name.h >= 14 && value.w >= 120 && value.h >= 19, "room for Nozzle R, Chamber and 220° / 220°", where, name.w, value.w);
      }
      check(s.landscape() ? r.h == more::kRowH : r.h == 3 * more::kRowPitch - more::kRowGap, "strip in landscape, rows in portrait", where, r.h);
      break;
    case ItemKind::Primary:
      check(kitTarget(r), "primary is the kit's 48 px", where);
      check(inside(primaryDrawRect(r), r), "primary drawn inside its row", where);
      expectRoutes(s, v.id, n, scroll, r, makeHit(HitKind::Item, i, Part::Whole), where);
      ++controls;
      break;
    case ItemKind::Hold: {
      const Rect touch = holdTouchRect(s, r), drawn = holdDrawRect(s, r);
      check(kitTarget(touch), "hold button is the kit's 48 px", where, touch.w, touch.h);
      check(inside(drawn, touch) && inside(touch, r), "hold button inside its row", where);
      check(touch.w <= r.w / 2, "hold button is not the whole row", where, touch.w);
      expectRoutes(s, v.id, n, scroll, touch, makeHit(HitKind::Item, i, Part::Whole), where);
      // The label side of the row does nothing.
      const Rect label = makeRect(r.x, r.y, touch.x - r.x, r.h);
      expectRoutes(s, v.id, n, scroll, label, makeHit(HitKind::None, i, Part::Whole), where);
      ++controls;
      break;
    }
    case ItemKind::Row:
    default: {
      check(more::labelRect(s, r, it.rowKind).w > 40, "label has room", where);
      if (it.rowKind == RowKind::Stepper) {
        const Part parts[2] = {Part::Minus, Part::Plus};
        for (int p = 0; p < 2; ++p) {
          const Rect touch = more::partTouchRect(s, r, it.rowKind, parts[p]);
          check(bigEnough(touch) && inside(touch, r), "stepper button at least 44x44 in its row", where);
          expectRoutes(s, v.id, n, scroll, touch, makeHit(HitKind::Item, i, parts[p]), where);
          ++controls;
        }
        check(more::stepperValueRect(s, r).w >= 60, "stepper value has room", where);
      } else {
        expectRoutes(s, v.id, n, scroll, r, makeHit(HitKind::Item, i, Part::Whole), where);
        ++controls;
        if (it.rowKind != RowKind::Action) check(more::valueRect(s, r, it.rowKind).w > 40, "value slot has room", where);
      }
      break;
    }
  }
}

// Every reacting pixel of the content area is inside the drawn control it
// routes to.
void checkNoHiddenZones(Screen s, const ViewSpec& v, uint8_t n, uint8_t scroll, const char* where) {
  int stray = 0, sx = 0, sy = 0;
  for (int y = 0; y < s.h; ++y)
    for (int x = 0; x < s.w; ++x) {
      const Hit h = hitTest(s, v.id, n, scroll, x, y);
      if (h.kind == HitKind::None) continue;
      if (!drawnTarget(s, v, n, scroll, h).contains(x, y)) { if (!stray) { sx = x; sy = y; } ++stray; }
      if (!hitRect(s, v.id, n, scroll, h).contains(x, y)) { if (!stray) { sx = x; sy = y; } ++stray; }
      if (more::tabBand(s).contains(x, y) && h.kind != HitKind::Tab) { if (!stray) { sx = x; sy = y; } ++stray; }
    }
  check(stray == 0, "every tap lands on a drawn control", where, sx, sy);
}

void checkView(Screen s, const ViewSpec& v, uint8_t n, const char* o, int& controls) {
  char where[96];
  snprintf(where, sizeof(where), "%s / %s / n=%u", o, v.title, (unsigned)n);
  const uint8_t count = itemCount(v, n);
  const uint8_t maxS = maxScroll(s, v, n);
  check(clampScroll(s, v, n, 1000) == maxS && clampScroll(s, v, n, -2) == 0, "scroll clamps", where);
  if (!v.list) check(maxS == 0, "cards views never scroll", where);

  for (uint8_t t = 0; t < kTabCount; ++t) {
    expectRoutes(s, v.id, n, 0, more::tabTouchRect(s, t), makeHit(HitKind::Tab, t, Part::Whole), where);
    ++controls;
    const Rect drawn = more::tabRect(s, t);
    for (int gy = drawn.y; gy < drawn.y + more::kTabGuard; ++gy)
      check(hitTest(s, v.id, n, 0, drawn.x + drawn.w / 2, gy).kind == HitKind::None, "tab guard band is dead", where, gy);
  }
  if (v.segments)
    for (uint8_t i = 0; i < kSegmentCount; ++i) {
      expectRoutes(s, v.id, n, 0, segmentRect(s, i), makeHit(HitKind::Segment, i, Part::Whole), where);
      ++controls;
    }
  if (maxS > 0) {
    expectRoutes(s, v.id, n, 0, tabScrollUpRect(s), makeHit(HitKind::ScrollUp, 0, Part::Whole), where);
    expectRoutes(s, v.id, n, 0, tabScrollDownRect(s), makeHit(HitKind::ScrollDown, 0, Part::Whole), where);
    controls += 2;
  } else {
    // No scroll buttons: the header's right side is the status chip, not a target.
    const Hit h = hitTest(s, v.id, n, 0, tabScrollDownRect(s).x + 10, 20);
    check(h.kind == HitKind::None, "header is not a target without scroll buttons", where);
  }

  bool seen[kMaxAmsRows + 1] = {false};
  for (int scroll = 0; scroll <= maxS; ++scroll) {
    for (uint8_t i = 0; i < count; ++i) {
      const Rect r = itemRect(s, v, n, static_cast<uint8_t>(scroll), i);
      if (r.empty()) continue;
      seen[i] = true;
      checkItem(s, v, n, static_cast<uint8_t>(scroll), i, r, o, controls);
      for (uint8_t j = static_cast<uint8_t>(i + 1); j < count; ++j)
        check(!intersects(r, itemRect(s, v, n, static_cast<uint8_t>(scroll), j)), "items do not overlap", where, i, j);
    }
    checkNoHiddenZones(s, v, n, static_cast<uint8_t>(scroll), where);
  }
  for (uint8_t i = 0; i < count; ++i) check(seen[i], v.list ? "every row can be scrolled into view" : "every item fits", where, i);
  int pos = 0, guard = 0;
  while (pos < maxS && guard++ < 64) pos = clampScroll(s, v, n, pos + more::scrollStep(s));
  check(pos == maxS, "scroll down reaches the last row", where, pos);
}

void checkStop(Screen s, const char* o) {
  const ViewSpec& c = view(View::PrinterControl);
  check(!scrolls(s, c, 0), "without a smart plug Control is one screen", o);
  for (uint8_t plug = 0; plug <= 1; ++plug) {
    const uint8_t last = maxScroll(s, c, plug);
    const Rect primary = itemRect(s, c, plug, 0, 0);
    check(!holdItemTouch(s, View::PrinterControl, plug, 0, ItemId::ControlStop).empty(), "Stop is on Control's first screen", o, plug);
    for (uint8_t scroll = 0; scroll <= last; ++scroll) {
      const Rect stopRow = itemRect(s, c, plug, scroll, 2), light = itemRect(s, c, plug, scroll, 1);
      const Rect stop = holdItemTouch(s, View::PrinterControl, plug, scroll, ItemId::ControlStop);
      if (stop.empty()) { check(stopRow.empty(), "Stop's target goes with its row", o, scroll); continue; }
      check(stop.x == holdTouchRect(s, stopRow).x && stop.y == stopRow.y, "Stop target found by id", o, scroll);
      const Rect pause = itemRect(s, c, plug, scroll, 0);
      // Never next to Pause: the light's whole row is between them.
      if (!pause.empty())
        check(!light.empty() && light.y >= pause.bottom() && light.bottom() <= stop.y && stop.y - pause.bottom() >= more::kRowPitch,
              "the light is between Pause and Stop", o, scroll);
      check(!intersects(stop, more::tabBand(s)), "Stop clear of the tab bar", o);
      check(stop.w * stop.h < primary.w * primary.h / 2, "Stop is a smaller target than Pause", o);
    }
  }
  // No other view has a Stop target.
  for (uint8_t i = 0; i < kViewCount; ++i) {
    if (kViews[i].id == View::PrinterControl) continue;
    check(holdItemTouch(s, kViews[i].id, kMaxAmsRows, 0, ItemId::ControlStop).empty(), "Stop only on Control", kViews[i].title);
  }
}


// 31 Dec 2026: the calm screen comes on after ten minutes in which nobody touched the display and nothing was going on.
void checkCalmDue() {
  uint32_t since = 1000;
  check(!calmDue(1000, since, true) && !calmDue(1000 + kCalmAfterMs - 1, since, true) && since == 1000, "not before ten minutes", "calm");
  check(calmDue(1000 + kCalmAfterMs, since, true), "after ten quiet minutes", "calm");
  check(!calmDue(1000 + kCalmAfterMs, since, false) && since == 1000 + kCalmAfterMs, "never while something is going on", "calm");
  check(!calmDue(since + kCalmAfterMs - 1, since, true) && calmDue(since + kCalmAfterMs, since, true), "and ten minutes from its end", "calm");
  since = 0xFFFFFF00UL;
  check(!calmDue(0x100, since, true) && calmDue((uint32_t)(0xFFFFFF00UL + kCalmAfterMs), since, true), "over the clock's wrap", "calm");
  check(kCalmAfterMs == 600000UL, "ten minutes", "calm");
}

// The calm idle screen: every pixel wakes, and only wakes.
void checkCalm(Screen s, const char* o) {
  const CalmLayout c = calmLayout(s);
  const Rect screen = makeRect(0, 0, s.w, s.h);
  const Rect parts[4] = {c.clock, c.date, c.status, c.hint};
  for (int i = 0; i < 4; ++i) {
    check(!parts[i].empty() && inside(parts[i], screen), "calm part on screen", o, i);
    for (int j = i + 1; j < 4; ++j) check(!intersects(parts[i], parts[j]), "calm parts do not overlap", o, i, j);
    if (i < 3) check(parts[i].bottom() <= parts[i + 1].y, "calm parts top to bottom", o, i);
  }
  check(c.clock.h >= 90 && c.clock.w >= 280, "calm clock is large", o, c.clock.w, c.clock.h);
  check(c.status.h == kCalmRowH, "calm status is one line", o, c.status.h);
  check(c.hint.y == more::tabBand(s).y && c.hint.h == more::tabBand(s).h, "wake hint where the tab bar would be", o);
  check(c.clock.y >= 16, "calm clock clear of the top edge", o, c.clock.y);
  check(c.ai.empty(), "no Local AI card slot unless asked for", o);

  // 12.3.10: with a Local AI card, five parts top to bottom, nothing overlaps, the clock is still clear of the top.
  const CalmLayout a = calmLayout(s, true);
  const Rect ap[5] = {a.clock, a.date, a.status, a.ai, a.hint};
  for (int i = 0; i < 5; ++i) {
    check(!ap[i].empty() && inside(ap[i], screen), "calm part on screen (with Local AI)", o, i);
    for (int j = i + 1; j < 5; ++j) check(!intersects(ap[i], ap[j]), "calm parts do not overlap (with Local AI)", o, i, j);
    if (i < 4) check(ap[i].bottom() <= ap[i + 1].y, "calm parts top to bottom (with Local AI)", o, i);
  }
  check(a.ai.h == kCalmRowH && a.ai.w == a.status.w && a.ai.x == a.status.x, "Local AI card lines up with the status", o);
  check(a.clock.y >= 16 && a.clock.h == c.clock.h, "the clock keeps its size and stays clear of the top", o, a.clock.y);

  // Full-screen scan: every pixel is the wake target, including every pixel
  // where Home would have a tab, its card or its rows.
  int notWake = 0, nx = -1, ny = -1, homeControls = 0;
  for (int y = 0; y < s.h; ++y)
    for (int x = 0; x < s.w; ++x) {
      const Hit h = calmHitTest(s, x, y);
      if (h.kind != HitKind::Wake || h.index != 0 || h.part != Part::Whole) { if (!notWake) { nx = x; ny = y; } ++notWake; }
      const Hit home = hitTest(s, View::Home, 0, 0, x, y);
      if (home.kind != HitKind::None) ++homeControls;
    }
  check(notWake == 0, "every calm pixel only wakes", o, nx, ny);
  check(homeControls > 0, "Home has controls the wake tap must not reach", o, homeControls);
  // Off-screen points are not a target.
  check(calmHitTest(s, -1, 0).kind == HitKind::None && calmHitTest(s, s.w, s.h - 1).kind == HitKind::None,
        "nothing off screen", o);
  // No view's hit test ever returns Wake: only the calm screen wakes.
  for (uint8_t i = 0; i < kViewCount; ++i)
    for (int y = 0; y < s.h; y += 7)
      for (int x = 0; x < s.w; x += 7)
        if (hitTest(s, kViews[i].id, 0, 0, x, y).kind == HitKind::Wake) {
          check(false, "only the calm screen wakes", kViews[i].title, x, y);
          y = s.h;
          break;
        }
}

void checkHonestReadings() {
  char t[64];
  // temperatures_need_a_recent_report: 0° is never drawn for a missing reading.
  check(strcmp(temperatureText(t, sizeof(t), false, 0.0f, 0.0f, true), "--") == 0, "no report: temperature is --", t);
  check(strcmp(temperatureText(t, sizeof(t), false, 26.0f, 0.0f, false), "--") == 0, "old report: temperature is --", t);
  check(strcmp(temperatureText(t, sizeof(t), true, 26.0f, 0.0f, true), "26°") == 0, "fresh idle temperature", t);
  check(strcmp(temperatureText(t, sizeof(t), true, 150.0f, 220.0f, true), "150° / 220°") == 0, "heating with target", t);
  check(strcmp(temperatureText(t, sizeof(t), true, 150.0f, 220.0f, false), "150°") == 0, "heating, target hidden", t);
  // ready_needs_a_recent_idle_report
  check(idlePrinterWord(false, false) == PrinterWord::NoReadings, "no report is No readings", "idle word");
  check(idlePrinterWord(false, true) == PrinterWord::NoReadings, "old report is No readings", "idle word");
  check(idlePrinterWord(true, false) == PrinterWord::Unknown, "recent report without a state is Unknown", "idle word");
  check(idlePrinterWord(true, true) == PrinterWord::Ready, "recent idle report is Ready", "idle word");
  check(strcmp(printerWordText(PrinterWord::NoReadings), "No readings") == 0, "No readings text", "idle word");
  check(strcmp(printerWordText(PrinterWord::Unknown), "Unknown") == 0, "Unknown text", "idle word");
  check(strcmp(printerWordText(PrinterWord::Ready), "Ready") == 0, "Ready text", "idle word");
  // readings_age_says_how_long
  check(strcmp(readingsAgeText(t, sizeof(t), false, 0), "Waiting for the printer's first report") == 0, "never read", t);
  check(strcmp(readingsAgeText(t, sizeof(t), true, 90), "No report from the printer for 1 min") == 0, "minutes", t);
  check(strcmp(readingsAgeText(t, sizeof(t), true, 47823), "No report from the printer for 13 h") == 0, "hours", t);
  check(strcmp(readingsAgeText(t, sizeof(t), true, 3 * 86400 + 5), "No report from the printer for 3 days") == 0, "days", t);
  // ams_amount_is_never_assumed
  check(strcmp(trayAmountText(t, sizeof(t), "PLA", true, -1), "PLA") == 0, "unknown amount: only the type", t);
  check(strcmp(trayAmountText(t, sizeof(t), "PLA", true, 65), "PLA · 65% left") == 0, "printer's estimate", t);
  check(strcmp(trayAmountText(t, sizeof(t), "", true, -1), "Filament") == 0, "no type", t);
  check(strcmp(trayAmountText(t, sizeof(t), nullptr, true, 0), "Filament · 0% left") == 0, "empty spool estimate", t);
  check(strcmp(trayAmountText(t, sizeof(t), "PLA", false, 50), "Empty") == 0, "no spool", t);
  // the_first_error_never_hides_the_others
  char a[40];
  check(strcmp(alertsText(a, sizeof(a), "Nozzle clogged", 1), "Nozzle clogged") == 0, "one error: its words", a);
  check(strcmp(alertsText(a, sizeof(a), "Nozzle clogged", 3), "Nozzle clogged · 2 more") == 0, "three errors: the first and how many more", a);
  for (int n = 1; n < 60; ++n) {
    char longText[96], mixed[96];
    memset(longText, 'x', (size_t)n); longText[n] = 0;
    mixed[0] = 0;
    for (int k = 0; k < n && k < 40; ++k) strcat(mixed, k % 3 ? "x" : "\xC2\xB0");
    for (int which = 0; which < 2; ++which) {
      alertsText(a, sizeof(a), which ? mixed : longText, 12);
      const size_t len = strlen(a);
      check(len < sizeof(a) && len > 11 && strcmp(a + len - 11, " \xC2\xB7 11 more") == 0, "however long the first error is, the count is whole", a, n);
      bool whole = true;  // every two-byte character still has both of its bytes
      for (size_t k = 0; k < len; ++k) {
        const unsigned char c = (unsigned char)a[k];
        if (c == 0xC2) { whole = whole && ((unsigned char)a[k + 1] & 0xC0) == 0x80; ++k; }
        else whole = whole && c < 0x80;
      }
      check(whole, "no half characters", a, n);
    }
  }
  CalmStatus st;
  st.percent = 0; st.doneAt = ""; st.timerSeconds = 0;
  st.state = CalmState::NoReadings;
  check(strcmp(calmStatusText(t, sizeof(t), st), "No printer readings") == 0, "calm: no readings", t);
  st.state = CalmState::Unknown;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Printer state unknown") == 0, "calm: unknown", t);
}

void checkCalmText() {
  char t[64];
  check(strcmp(dateText(t, sizeof(t), 2026, 10, 18, 0, 2), "Sunday · 10/18/2026") == 0, "date MM/DD/YYYY", t);
  check(strcmp(dateText(t, sizeof(t), 2026, 10, 8, 4, 0), "Thursday · 08.10.2026") == 0, "date DD.MM.YYYY", t);
  check(strcmp(dateText(t, sizeof(t), 2026, 1, 5, 1, 1), "Monday · 05-01-2026") == 0, "date DD-MM-YYYY", t);
  check(strcmp(dateText(t, sizeof(t), 2026, 3, 9, 1, 3), "Monday · 2026-03-09") == 0, "date YYYY-MM-DD", t);
  check(strcmp(dateText(t, sizeof(t), 2026, 12, 7, 1, 4), "Monday · 7 Dec 2026") == 0, "date DD Mon YYYY", t);
  check(strcmp(dateText(t, sizeof(t), 2026, 12, 7, 1, 5), "Monday · Dec 7, 2026") == 0, "date Mon DD, YYYY", t);
  CalmStatus st;
  st.state = CalmState::Printing; st.percent = 42; st.doneAt = "6:42 PM"; st.timerSeconds = 0;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Printing 42% · done 6:42 PM") == 0, "printing with done time", t);
  st.doneAt = "18:42";
  check(strcmp(calmStatusText(t, sizeof(t), st), "Printing 42% · done 18:42") == 0, "printing, 24 h done time", t);
  st.doneAt = "";
  check(strcmp(calmStatusText(t, sizeof(t), st), "Printing 42%") == 0, "printing without a clock", t);
  st.state = CalmState::Paused;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Paused at 42%") == 0, "paused", t);
  st.state = CalmState::TimerRunning; st.timerSeconds = 754;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Timer 12:34 left") == 0, "timer", t);
  st.timerSeconds = 3723;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Timer 1:02:03 left") == 0, "long timer", t);
  st.state = CalmState::TimerDone;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Timer done") == 0, "timer done", t);
  st.state = CalmState::Idle;
  check(strcmp(calmStatusText(t, sizeof(t), st), "Printer idle") == 0, "idle", t);
  // The large clock follows the 12/24 h setting.
  check(strcmp(clockText(t, sizeof(t), 9, 5, false), "9:05 AM") == 0, "calm clock, 12 h", t);
  check(strcmp(clockText(t, sizeof(t), 21, 5, true), "21:05") == 0, "calm clock, 24 h", t);
}

// Read-only items are not interactive (drawn flat, never highlighted).
void checkInteractive() {
  for (uint8_t i = 0; i < kViewCount; ++i) {
    const ViewSpec& v = kViews[i];
    for (uint8_t j = 0; j < v.itemCount; ++j) {
      const ItemSpec& it = v.items[j];
      bool want = true;
      if (it.kind == ItemKind::Temps) want = false;
      if (it.kind == ItemKind::Card) want = it.tappable;
      if (it.kind == ItemKind::Row) want = it.rowKind != RowKind::Info && it.rowKind != RowKind::Code;
      check(itemInteractive(it) == want, "interactive only when it does something", it.label);
    }
  }
  check(!itemInteractive(view(View::PrinterAms).items[0]), "AMS trays are read-only", "AMS");
  check(!itemInteractive(view(View::PrinterStatus).items[0]), "Printer status card is read-only", "Printer");
  check(itemInteractive(view(View::Home).items[0]) && view(View::Home).items[0].id == ItemId::HomeExtra, "Home leads with the Local AI row, which opens the Local AI tab", "Home");
  check(itemInteractive(view(View::Home).items[1]) && view(View::Home).items[1].id == ItemId::HomeCard, "Home card opens Printer", "Home");
}

// 12.3.9 running-print card: every part inside the card, apart, big enough.
void checkPrintCard(Screen s, const char* o) {
  const struct { View view; bool home; } cards[2] = {{View::Home, true}, {View::PrinterStatus, false}};
  for (int k = 0; k < 2; ++k) {
    const ViewSpec& v = view(cards[k].view);
    uint8_t cardIndex = 0;  // 12.4.0: Home's card follows its Local AI row
    for (uint8_t j = 0; j < v.itemCount; ++j) if (v.items[j].kind == ItemKind::Card) { cardIndex = j; break; }
    const Rect card = itemRect(s, v, 0, 0, cardIndex);
    const Rect surface = more::rowSurface(card);
    const PrintCardLayout c = printCardLayout(s, card, cards[k].home);
    char where[64];
    snprintf(where, sizeof(where), "%s / %s card", o, v.title);
    const Rect parts[6] = {c.names, c.percent, c.left, c.doneAt, c.bar, c.detail};
    for (int i = 0; i < 6; ++i) {
      if (parts[i].empty()) { check(i == 0 && !cards[k].home, "only Printer has no names line", where, i); continue; }
      check(inside(parts[i], surface), "card part inside the card", where, i, parts[i].bottom());
      check(!intersects(parts[i], more::tabBand(s)) && !intersects(parts[i], more::headerBand(s)), "card part clear of chrome", where, i);
      if (cards[k].home) check(parts[i].right() <= cardChevronX(card) - 8, "card part clear of the chevron", where, i);
      for (int j = i + 1; j < 6; ++j) check(!intersects(parts[i], parts[j]), "card parts do not overlap", where, i, j);
    }
    // "100" in font 6 is 3 x 27 px; "%" in 19 px follows it.
    check(c.percent.w >= 3 * 27 + 3 + 16 && c.percent.h >= kPercentH, "percentage fits 100%", where, c.percent.w, c.percent.h);
    // Line heights of the display's own faces: 19 px (FONT_BODY) and 23 px (FONT_LARGE). Smaller boxes let the time left
    // be drawn over the job name (WS350, 31 Dec 2026).
    if (cards[k].home) check(c.names.h >= 19, "job name has room", where, c.names.h);
    // 31 Dec 2026: the time left is in the kit's 26 px face, the size of the row values that matter.
    check(c.left.w >= (s.landscape() ? 200 : 120) && c.left.h >= 26, "time left has room", where, c.left.w, c.left.h);
    check(c.doneAt.w >= 120 && c.doneAt.h >= 19, "done-at has room", where, c.doneAt.w, c.doneAt.h);
    check(c.left.x > c.percent.right() && c.doneAt.x == c.left.x && c.doneAt.y >= c.left.bottom(), "time left over done-at beside the percentage", where);
    check(c.bar.w >= 200 && c.bar.h == kProgressH && c.bar.y >= c.percent.bottom(), "progress bar under the numbers", where, c.bar.w);
    check(c.detail.y >= c.bar.bottom() && c.detail.h >= 19, "detail line under the bar", where, c.detail.h);
    check(c.detail.bottom() + 1 <= surface.bottom() - 1, "detail line's glyphs clear the card border", where, c.detail.bottom(), surface.bottom());
  }
}

// 31 Dec 2026: Printer > Status is one screen: the card and the temperatures. What was a third row, under the fold, is on
// the card.
void checkStatusFits(Screen s, const char* o) {
  const ViewSpec& v = view(View::PrinterStatus);
  check(!scrolls(s, v, 0), "Status never scrolls", o);
  check(v.itemCount == 2 && v.items[0].id == ItemId::PrinterCard && v.items[1].id == ItemId::PrinterTemps, "Status: card, temperatures", o);
}

// 12.3.9 done-at time: fixed while the estimate holds, the same for every
// screen, follows a new estimate, resets without one.
void checkDoneAt() {
  const long t0 = 1792000000L;  // a whole minute
  DoneAt d = {0, 0};
  const long a = doneAtEpoch(d, 773, t0 - 1);      // 8:16:59
  const long b = doneAtEpoch(d, 773, t0 + 1);      // 8:17:01, same estimate
  check(a == b, "done-at holds across a seconds wrap", "done-at", (int)(b - a));
  check(a == t0 - 1 + 773L * 60L, "done-at is now plus the estimate", "done-at");
  DoneAt other = d;  // a second screen reading the same anchor
  check(doneAtEpoch(other, 773, t0 + 30) == a, "every screen gets the same time", "done-at");
  const long c = doneAtEpoch(d, 772, t0 + 60);
  check(c == t0 + 60 + 772L * 60L, "a new estimate moves the time", "done-at", (int)(c - a));
  check(doneAtEpoch(d, 772, t0 + 60 + 100) == c, "holds for 100 s on one estimate", "done-at");
  const long stalled = doneAtEpoch(d, 772, t0 + 60 + 121);
  check(stalled == t0 + 60 + 121 + 772L * 60L, "a stalled estimate re-fixes after 2 min", "done-at");
  check(doneAtEpoch(d, 772, t0 - 3600) == t0 - 3600 + 772L * 60L, "a clock step back re-fixes", "done-at");
  check(doneAtEpoch(d, 0, t0) == 0 && d.minutes == 0 && d.epoch == 0, "no estimate, no time", "done-at");
  check(doneAtEpoch(d, 5, t0) == t0 + 300, "a fresh estimate after none", "done-at");
}

}  // namespace

// 12.7: the pairing screen (the third tab's one overlay besides Judge it), and the message banner over any header.
void checkPairing(Screen s, const char* o) {
  check(askDoneTouch(s).contains(askDoneRect(s).x + 2, askDoneRect(s).y + 2) && askDoneTouch(s).h >= kMinTouch && inside(askDoneRect(s), askDoneTouch(s)),
        "Done is in its touch area", o);
  check(bannerRect(s).y >= 0 && bannerRect(s).right() <= s.w && bannerRect(s).h >= kMinTouch, "banner is a touch target on the screen", o);
  // 12.7: the pairing keypad: twelve touch-sized keys, apart, inside the content area, clear of the info panel.
  for (uint8_t i = 0; i < kPairKeys; ++i) {
    check(pairKeyRect(s, i).h >= kMinTouch && pairKeyRect(s, i).w >= kMinTouch && inside(pairKeyRect(s, i), more::contentBand(s)), "pair key fits", o, i);
    check(!intersects(pairKeyRect(s, i), pairInfoRect(s)), "keys clear of the code", o, i);
    for (uint8_t j = i + 1; j < kPairKeys; ++j) check(!intersects(pairKeyRect(s, i), pairKeyRect(s, j)), "keys apart", o, i * 16 + j);
  }
  // 31 Oct 2026: the Pi Hub / Local AI choice: two touch-sized buttons above the info panel, apart, clear of the
  // keypad and Done. The panel under them keeps two lines of steps, the six boxes and a status line (portrait).
  for (uint8_t i = 0; i < kPairChoices; ++i) {
    const Rect c = pairChoiceRect(s, i);
    check(c.h >= kMinTouch && c.w >= 88 && inside(c, more::contentBand(s)), "pair choice is touch-sized, on the screen", o, i, c.w);
    check(!intersects(c, pairInfoRect(s)) && c.bottom() < pairInfoRect(s).y, "pair choice above the info panel", o, i);
    check(!intersects(c, askDoneTouch(s)), "pair choice clear of Done", o, i);
    for (uint8_t k = 0; k < kPairKeys; ++k) check(!intersects(c, pairKeyRect(s, k)), "pair choice clear of the keypad", o, i * 16 + k);
  }
  check(pairChoiceRect(s, 0).right() < pairChoiceRect(s, 1).x, "pair choices apart", o);
  check(pairInfoRect(s).w >= 200 && pairInfoRect(s).h >= 100 && inside(pairInfoRect(s), more::contentBand(s)), "room for the code and the steps", o, pairInfoRect(s).w, pairInfoRect(s).h);
  // 31 Oct 2026 (final review 12, 14): the panel's insides follow pairInfoRect in both orientations: the steps, then
  // the code boxes, then the status lines, all inside it; three status lines in landscape (as before the choice), two
  // in portrait, so the longest Pi Hub detail ("That code isn't right or has run out. Ask for a new one.", 57
  // characters; ~60 allowed) fits at about 7 px a character in FONT_SMALL.
  {
    const Rect info = pairInfoRect(s), st = pairStatusRect(s);
    const uint8_t steps = pairStepLines(s);
    check(steps == (s.landscape() ? 3 : 2), "pair steps: three lines in landscape, two in portrait", o, steps);
    check(pairStepsY(s) >= info.y && pairStepsY(s) + steps * kPairLineH <= pairBoxesY(s), "pair steps above the code boxes", o, pairBoxesY(s));
    check(pairBoxesY(s) + kPairBoxH + 4 == st.y && pairBoxesY(s) + kPairBoxH <= info.bottom(), "code boxes, then the status", o, st.y);
    check(inside(st, info) && st.bottom() == info.bottom(), "pair status inside the panel, to its bottom", o, st.y, st.h);
    const uint8_t lines = pairStatusLines(s);
    check(lines * kPairLineH <= st.h, "pair status lines fit their rect", o, lines, st.h);
    check(lines == (s.landscape() ? 3 : 2), "pair status: three lines in landscape, two in portrait", o, lines);
    check(lines * (st.w / 7) >= 60 + lines * 8, "the longest Pi Hub detail fits the status lines (word-wrap slack)", o, lines, st.w);
    // Landscape keeps its 46 px keys (6 px apart), as before the choice; portrait's are at least the 44 px minimum.
    for (uint8_t i = 0; i < kPairKeys; ++i)
      check(pairKeyRect(s, i).h >= (s.landscape() ? 46 : kMinTouch), "pair keys: 46 px in landscape", o, i, pairKeyRect(s, i).h);
    check(!s.landscape() || pairKeyRect(s, 3).y - pairKeyRect(s, 0).bottom() == 6, "landscape key rows 6 apart", o);
    check(pairKeypadArea(s).bottom() <= (s.landscape() ? info.bottom() : s.h - more::kTabH), "keypad within its band", o, pairKeypadArea(s).bottom());
  }
}

// The owner's two rules for Home and Printer after the kit rows (PR 272 on the device): Home's first screen shows the
// Local AI row, the print card and the temperatures with no scrolling (it did before the 48 px rows), and the header
// keeps the printer's status chip when a view scrolls: the scroll buttons sit beside it, never over it.
void checkFirstScreenAndHeader(Screen s, const char* o) {
  const Rect band = more::tabBand(s);
  if (s.landscape()) {
    const ViewSpec& home = view(View::Home);
    check(!scrolls(s, home, 0), "Home does not scroll on the 480 x 320 panel (temperatures on the first screen)", o);
    for (uint8_t i = 0; i < home.itemCount; ++i) {
      const Rect r = itemRect(s, home, 0, 0, i);
      check(r.w > 0 && r.h > 0 && r.bottom() <= band.y, "Home item on the first screen, above the tab bar", o, i, r.bottom());
    }
    const Rect temps = itemRect(s, home, 0, 0, 2);
    check(home.items[2].id == ItemId::HomeTemps && temps.w > 0 && temps.bottom() <= band.y, "Home's temperatures are on the first screen", o, temps.y);
  }
  const Rect chip = more::chipRect(s);
  for (uint8_t i = 0; i < kViewCount; ++i) {
    const ViewSpec& v = kViews[i];
    if (!v.list) continue;
    const Rect up = tabScrollUpRect(s), down = tabScrollDownRect(s);
    check(!intersects(up, chip) && !intersects(down, chip), "scroll buttons do not cover the status chip", o, i);
    check(!intersects(up, down), "scroll buttons apart", o);
    check(up.w >= 48 && up.h >= 48 && down.w >= 48 && down.h >= 48, "scroll buttons at least 48 x 48", o, up.w, up.h);
    check(titleRect(s, true).w >= 64, "title keeps room beside the scroll buttons and chip", o, titleRect(s, true).w);
    check(titleRect(s, true).right() <= up.x && titleRect(s, false).right() <= chip.x, "title clear of the controls", o);
  }
}

// Clear plate: the display asks before it sends, sends once, and says how it went. Bambuddy may start the next queued
// print as soon as the plate is cleared, so nothing here may send by itself, twice, or on the tap that opened the question.
void checkClearPlate() {
  const char* o = "clear plate";
  ClearPlate c;
  check(!clearShown(c) && !clearTap(c, true, 1000, true), "nothing asked: nothing to confirm", o);
  clearAsk(c, 1000);
  check(clearShown(c) && c.step == ClearStep::Ask, "a tap asks", o);
  check(!clearTap(c, true, 1000 + kClearGuardMs - 1, true) && c.step == ClearStep::Ask, "a double tap doesn't confirm", o);
  check(!clearTap(c, false, 9000, true) && !clearShown(c), "Cancel sends nothing", o);

  clearAsk(c, 1000);
  check(!clearTap(c, true, 9000, false) && !clearShown(c), "the plate stopped waiting while it was asked: nothing is sent", o);

  clearAsk(c, 1000);
  check(clearTap(c, true, 9000, true) && c.step == ClearStep::Sending, "Clear plate sends", o);
  check(!clearTap(c, true, 9500, true) && !clearTap(c, false, 9500, true) && c.step == ClearStep::Sending, "one request, whatever is tapped", o);
  clearAsk(c, 9600);
  check(c.step == ClearStep::Sending, "no second question while one is on its way", o);
  check(!clearTick(c, 200000, false) && c.step == ClearStep::Sending, "a request on its way doesn't time out here", o);
  clearDone(c, 10000, false);
  check(c.step == ClearStep::Failed && clearShown(c), "a refusal stays up", o);
  check(!clearTap(c, true, 20000, true) && !clearShown(c), "a refusal only closes: it never sends again", o);

  clearAsk(c, 1000);
  clearTap(c, true, 9000, true);
  clearDone(c, 10000, true);
  check(!clearShown(c), "cleared: the question goes", o);
  clearDone(c, 10000, false);
  check(!clearShown(c), "an answer nobody waits for changes nothing", o);

  clearAsk(c, 1000);
  check(!clearTick(c, 1000 + kClearIdleMs - 1, true) && clearShown(c), "the question waits a minute", o);
  check(clearTick(c, 1000 + kClearIdleMs, true) && !clearShown(c), "then closes, and nothing is sent", o);
  clearAsk(c, 1000);
  check(clearTick(c, 2000, false) && !clearShown(c), "cleared somewhere else: the question goes", o);

  // Leaving the page closes a question or a refusal; a request on its way is still reported.
  clearAsk(c, 1000);
  check(!clearLeave(c) && !clearShown(c), "leaving closes the question", o);
  clearAsk(c, 1000);
  clearTap(c, true, 9000, true);
  check(clearLeave(c) && !clearShown(c), "leaving while it sends: the answer comes as a message", o);
}

// The question's buttons: the kit's 48 px targets, 8 px apart, inside the card, with room for the words above them.
void checkClearLayout(Screen s, const char* o) {
  const Rect card = more::dialogCard(s), no = promptCancelRect(s), yes = promptAllowRect(s), shut = promptCloseRect(s);
  check(kitTarget(no) && kitTarget(yes) && kitTarget(shut), "question buttons at least 48 px", o, no.h, yes.h);
  check(yes.x - no.right() >= 8, "question buttons 8 px apart", o, yes.x - no.right());
  check(inside(shut, card) && shut.x == no.x && shut.right() == yes.right(), "Close spans the card", o);
  check(no.y - (card.y + kPromptTextY) >= kPromptLines * kPromptLineH, "room for the question's words", o, no.y);
  check(promptHit(s, true, no.x + 4, no.y + 4) == PromptHit::Cancel && promptHit(s, true, yes.x + 4, yes.y + 4) == PromptHit::Confirm, "each button is itself", o);
  check(promptHit(s, true, card.x + 4, card.y + 4) == PromptHit::None, "the words do nothing", o);
  check(promptHit(s, false, no.x + 4, no.y + 4) == PromptHit::Cancel && promptHit(s, false, yes.x + 4, yes.y + 4) == PromptHit::Cancel, "a refusal's one button closes", o);
}

int main() {
  const Screen screens[2] = {more::makeScreen(480, 320), more::makeScreen(320, 480)};
  const char* names[2] = {"landscape 480x320", "portrait 320x480"};
  checkTree("tree");
  checkCalmText();
  checkHonestReadings();
  checkInteractive();
  checkDoneAt();
  checkClearPlate();
  int controls[2] = {0, 0};
  checkCalmDue();
  for (int k = 0; k < 2; ++k) {
    checkChrome(screens[k], names[k]);
    checkStop(screens[k], names[k]);
    checkClearLayout(screens[k], names[k]);
    checkFirstScreenAndHeader(screens[k], names[k]);
    checkCalm(screens[k], names[k]);
    checkPrintCard(screens[k], names[k]);
    checkStatusFits(screens[k], names[k]);
    checkPairing(screens[k], names[k]);
    for (uint8_t i = 0; i < kViewCount; ++i) {
      const ViewSpec& v = kViews[i];
      if (v.repeat) {
        for (uint8_t n = 0; n <= kMaxAmsRows; ++n) checkView(screens[k], v, n, names[k], controls[k]);
      } else if (v.headRepeat) {
        // 12.4.0 Local AI tab: 0 cards (one "why not" row) up to more than the most it lists.
        for (uint8_t n = 0; n <= kMaxAiRows + 2; ++n) checkView(screens[k], v, n, names[k], controls[k]);
      } else {
        for (uint8_t n = 0; n <= (v.optionalLast ? 1 : 0); ++n) checkView(screens[k], v, n, names[k], controls[k]);
      }
    }
  }
  if (g_failures) {
    printf("tabs-layout smoke: %d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  printf("tabs-layout smoke: PASS (%d checks; %d views; %d / %d control routes probed in landscape / portrait)\n",
         g_checks, static_cast<int>(kViewCount), controls[0], controls[1]);
  return 0;
}
