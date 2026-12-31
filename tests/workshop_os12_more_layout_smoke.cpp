// Host test for firmware/platform/ui/more_layout.hpp (WS350 More area).
//
// Checks, in landscape 480x320 (the WS350's real orientation) and portrait
// 320x480, that every control on every page routes a tap at its centre and at
// all four inner edges to that control, that nothing overlaps the tab bar,
// that every target is at least 44 x 44, that Back is the same everywhere,
// and that the page tree is at most two levels deep and fully reachable.
// 12.3.6: the tab bar's touch zone keeps a guard band below the content, the
// pressed-highlight rectangle (hitRect) always contains the point that hit
// it, and only interactive, enabled rows are drawn raised.
// 12.3.9: Printer > Camera (the Video page in camera mode) has no control
// row: its picture runs from the header to the tab bar, Pause is a header
// button, and a full-screen scan proves only the tabs, Back and Pause react.
//
//   g++ -std=c++11 -Wall -Wextra -Werror -pedantic tests/workshop_os12_more_layout_smoke.cpp -o /tmp/more-layout-smoke

#include "../firmware/platform/ui/more_layout.hpp"

#include <stdio.h>
#include <string.h>

using namespace workshop::ui::more;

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

bool sameHit(const Hit& a, const Hit& b) { return a.kind == b.kind && a.index == b.index && a.part == b.part; }

// Centre plus the four inner edges of a rectangle.
void probePoints(const Rect& r, int xs[5], int ys[5]) {
  xs[0] = r.x + r.w / 2; ys[0] = r.y + r.h / 2;
  xs[1] = r.x;           ys[1] = r.y + r.h / 2;
  xs[2] = r.right() - 1; ys[2] = r.y + r.h / 2;
  xs[3] = r.x + r.w / 2; ys[3] = r.y;
  xs[4] = r.x + r.w / 2; ys[4] = r.bottom() - 1;
}

void expectRoutes(Screen s, PageId id, uint8_t scroll, bool dialog, const Rect& r, const Hit& want, const char* where) {
  int xs[5], ys[5];
  probePoints(r, xs, ys);
  for (int i = 0; i < 5; ++i) {
    const Hit got = hitTest(s, id, scroll, dialog, xs[i], ys[i]);
    check(sameHit(got, want), "tap routes to its control", where, xs[i], ys[i]);
  }
}

void checkChrome(Screen s, const char* o) {
  const Rect band = tabBand(s);
  const Rect header = headerBand(s);
  int covered = 0;
  for (uint8_t i = 0; i < kTabCount; ++i) {
    const Rect t = tabRect(s, i);
    check(bigEnough(t), "tab at least 44x44", o, t.w, t.h);
    check(inside(t, band), "tab inside tab band", o, i);
    const Rect touch = tabTouchRect(s, i);
    check(bigEnough(touch), "tab touch zone at least 44x44", o, touch.w, touch.h);
    check(inside(touch, t), "tab touch zone inside the drawn tab", o, i);
    check(touch.y == band.y + kTabGuard, "tab touch zone starts below the guard band", o, touch.y);
    check(touch.y - visibleRows(s) * kRowH - kRowTop >= kTabGuard - 1, "guard band between rows and tabs", o, touch.y);
    covered += t.w;
    for (uint8_t j = static_cast<uint8_t>(i + 1); j < kTabCount; ++j)
      check(!intersects(t, tabRect(s, j)), "tabs do not overlap", o, i, j);
  }
  check(covered == s.w, "tab bar spans the screen", o, covered);
  check(band.bottom() == s.h, "tab bar at the bottom", o);

  const Rect back = backRect(s);
  check(bigEnough(back), "Back at least 44x44", o, back.w, back.h);
  check(back.x == 0 && back.y == 0, "Back at top-left", o);
  check(inside(back, header), "Back inside header", o);
  const Rect up = scrollUpRect(s), down = scrollDownRect(s);
  check(bigEnough(up) && bigEnough(down), "scroll buttons at least 44x44", o);
  check(inside(up, header) && inside(down, header), "scroll buttons inside header", o);
  check(!intersects(up, down) && !intersects(back, up), "header controls do not overlap", o);
  check(titleRect(s, false, true).w >= 96, "title has room next to the scroll buttons", o, titleRect(s, false, true).w);
  check(!intersects(header, band), "header and tab bar are apart", o);
  check(visibleRows(s) >= 4, "at least four rows fit (48 px rows)", o, visibleRows(s));
  check(scrollStep(s) >= 1, "scroll step positive", o);

  const Rect card = dialogCard(s), cancel = dialogCancelRect(s), confirm = dialogConfirmRect(s);
  check(inside(card, contentBand(s)), "dialog inside content", o);
  check(bigEnough(cancel) && bigEnough(confirm), "dialog buttons at least 44x44", o);
  check(inside(cancel, card) && inside(confirm, card), "dialog buttons inside card", o);
  check(!intersects(cancel, confirm), "dialog buttons apart", o);
}

void checkTree(const char* o) {
  check(kPageCount <= 14, "at most 14 pages", o, kPageCount);
  bool reachable[32] = {false};
  reachable[0] = true;
  for (uint8_t i = 0; i < kPageCount; ++i) {
    const PageSpec& p = kPages[i];
    check(static_cast<uint8_t>(p.id) == i, "page table in id order", p.title, i);
    check(p.level <= 2, "at most two levels below More", p.title, p.level);
    if (i == 0) {
      check(p.layout == PageLayout::Tiles && p.level == 0, "root is the tile page", p.title);
    } else {
      const PageSpec& parent = page(p.parent);
      check(parent.level + 1 == p.level, "parent is one level up", p.title, parent.level);
      check(p.backLabel && p.backLabel[0], "Back names the parent", p.title);
    }
    check(p.viewId && p.viewId[0], "view id present", p.title);
    PageId round = PageId::Root;
    check(pageFromViewId(p.viewId, round) && round == p.id, "view id round trip", p.viewId);
    for (uint8_t j = static_cast<uint8_t>(i + 1); j < kPageCount; ++j)
      check(strcmp(p.viewId, kPages[j].viewId) != 0, "view ids unique", p.viewId);
    if (p.layout != PageLayout::Tiles) check(p.rowCount > 0, "page has rows", p.title);
  }
  for (uint8_t t = 0; t < kRootTileCount; ++t) {
    const PageSpec& p = page(kRootTiles[t]);
    check(p.level == 1 && p.parent == PageId::Root, "tiles open level-1 pages", p.title);
    reachable[static_cast<uint8_t>(p.id)] = true;
  }
  for (uint8_t i = 0; i < kPageCount; ++i) {
    const PageSpec& p = kPages[i];
    for (uint8_t r = 0; r < p.rowCount; ++r) {
      if (p.rows[r].kind != RowKind::Nav) continue;
      const PageSpec& target = page(p.rows[r].target);
      check(target.parent == p.id, "Nav row opens a child of its page", p.rows[r].label);
      reachable[static_cast<uint8_t>(target.id)] = true;
    }
  }
  for (uint8_t i = 0; i < kPageCount; ++i) check(reachable[i], "page reachable from More", kPages[i].title);
  const PageSpec& portal = page(PageId::LocalPortal);
  check(portal.level == 1 && portal.parent == PageId::Root, "Local Portal is one tap below More", o);
  check(pageSensitive(PageId::LocalPortal), "Local Portal is capture-sensitive", o);
  int codeRows = 0;
  for (uint8_t r = 0; r < portal.rowCount; ++r) if (portal.rows[r].kind == RowKind::Code) ++codeRows;
  check(codeRows == 1, "Local Portal shows the access code", o, codeRows);
  // scripts/capture-ws350-views.zsh redacts (8, 45)-(472, 93) on catalog v3:
  // the access-code row is the first row, exactly there in 480x320 at scroll 0, and scrolled out of view otherwise.
  const Screen land = makeScreen(480, 320);
  check(maxScroll(land, PageId::LocalPortal) > 0, "Local Portal scrolls (five 48 px rows)", o);
  for (uint8_t sc = 1; sc <= maxScroll(land, PageId::LocalPortal); ++sc)
    for (uint8_t r = 0; r < portal.rowCount; ++r)
      if (portal.rows[r].kind == RowKind::Code) check(rowRect(land, PageId::LocalPortal, sc, r).empty(), "the access code is off screen once scrolled", o, sc);
  for (uint8_t r = 0; r < portal.rowCount; ++r) {
    if (portal.rows[r].kind != RowKind::Code) continue;
    const Rect code = rowRect(land, PageId::LocalPortal, 0, r);
    check(code.x == 8 && code.y == 45 && code.right() == 472 && code.bottom() == 93,
          "access-code row matches the capture redaction", o, code.y, code.bottom());
  }
}

void checkRow(Screen s, PageId id, uint8_t scroll, uint8_t r, const Rect& row, const char* o, int& controls) {
  const PageSpec& p = page(id);
  const RowSpec& spec = p.rows[r];
  char where[96];
  snprintf(where, sizeof(where), "%s / %s / %s", o, p.title, spec.label);
  check(row.h == kRowH && kRowH >= 48, "a row is the kit's 48 px", where, row.h);
  check(inside(row, contentBand(s)), "row inside the content area", where, row.y, row.bottom());
  check(!intersects(row, tabBand(s)), "row clear of the tab bar", where);
  check(!intersects(row, headerBand(s)), "row clear of the header", where);
  check(labelRect(s, row, spec.kind).w > 40, "label has room", where, labelRect(s, row, spec.kind).w);

  Part parts[2];
  int n = 0;
  if (spec.kind == RowKind::Stepper) { parts[0] = Part::Minus; parts[1] = Part::Plus; n = 2; }
  else if (spec.kind == RowKind::Action2) { parts[0] = Part::ActionA; parts[1] = Part::ActionB; n = 2; }
  else { parts[0] = Part::Whole; n = 1; }

  for (int i = 0; i < n; ++i) {
    const Rect touch = partTouchRect(s, row, spec.kind, parts[i]);
    check(bigEnough(touch), "control at least 44x44", where, touch.w, touch.h);
    check(inside(touch, row), "control inside its row", where);
    const Rect drawn = partDrawRect(s, row, spec.kind, parts[i]);
    if (!drawn.empty()) check(inside(drawn, touch), "drawn button inside its touch area", where);
    expectRoutes(s, id, scroll, false, touch, makeHit(HitKind::Row, r, parts[i]), where);
    ++controls;
  }
  if (n == 2) {
    check(!intersects(partTouchRect(s, row, spec.kind, parts[0]), partTouchRect(s, row, spec.kind, parts[1])),
          "two buttons do not overlap", where);
  }
  if (spec.kind == RowKind::Stepper) {
    const Rect value = stepperValueRect(s, row);
    check(value.w >= 60, "stepper value has room", where, value.w);
    check(!intersects(value, partDrawRect(s, row, spec.kind, Part::Minus)), "value clear of '-'", where);
    check(!intersects(value, partDrawRect(s, row, spec.kind, Part::Plus)), "value clear of '+'", where);
    check(!intersects(labelRect(s, row, spec.kind), partDrawRect(s, row, spec.kind, Part::Minus)), "label clear of '-'", where);
  }
  if (spec.kind != RowKind::Stepper && spec.kind != RowKind::Action2) {
    check(valueRect(s, row, spec.kind).w > 40 || spec.kind == RowKind::Action, "value slot has room", where);
  }
  if (spec.kind == RowKind::Toggle) {
    // 12.2.1: the only thing between a toggle's label and its switch is the
    // optional value text, and an empty value draws nothing (12.2.0 drew an
    // em dash there, shown as a stray "|").
    const Rect sw = partDrawRect(s, row, spec.kind, Part::Whole);
    const Rect value = valueRect(s, row, spec.kind);
    check(value.right() <= sw.x - 8, "toggle value text clear of the switch", where, value.right(), sw.x);
    check(labelRect(s, row, spec.kind).right() <= sw.x - 8, "toggle label clear of the switch", where);
    check(!drawsValueText("") && !drawsValueText(nullptr), "toggle with no value draws nothing beside the switch", where);
  }
}

// 31 Dec 2026: a row's words get the room its label leaves. A fixed 200 px label column cut "Up to 5 s" to "Up...",
// "bambuhelper.local" to "bambuhelper.lo..." and a warning's title on Home, with empty room beside them.
void checkSplit() {
  const Screen s = makeScreen(480, 320);
  const Rect row = makeRect(8, 100, 464, 48);
  const RowKind kinds[] = {RowKind::Info, RowKind::Nav, RowKind::Choice, RowKind::Code, RowKind::Toggle, RowKind::Action, RowKind::Action2};
  for (RowKind k : kinds)
    for (int need = 0; need <= 480; ++need) {
      const RowSplit r = splitRow(labelRect(s, row, k), valueRect(s, row, k), need);
      check(r.value.right() == valueRect(s, row, k).right(), "the words end where they did", "split", need);
      check(r.labelW <= labelRect(s, row, k).w && r.labelW >= 0, "the label stays left of the control", "split", need);
      check(labelRect(s, row, k).x + r.labelW + 12 <= r.value.x || r.value.w == 0, "12 px between label and words", "split", need);
      if (need <= valueRect(s, row, k).x - 8 - labelRect(s, row, k).x && need <= labelRect(s, row, k).w)
        check(r.labelW >= need && r.value.w >= valueRect(s, row, k).w - 4, "a label that fits loses nothing, and neither do its words", "split", need);
    }
  check(splitRow(labelRect(s, row, RowKind::Action2), valueRect(s, row, RowKind::Action2), 72).value.w >= 120, "Recorder: Up to 5 s", "split");
  check(splitRow(labelRect(s, row, RowKind::Toggle), valueRect(s, row, RowKind::Toggle), 132).value.w >= 170, "Name on network: bambuhelper.local", "split");
  const RowSplit home = splitRow(labelRect(s, row, RowKind::Nav), valueRect(s, row, RowKind::Nav), 205);
  check(home.labelW >= 205 && home.value.w >= 150, "Home: Failure detection is blind", "split", home.labelW, home.value.w);
  const RowSplit both = splitRow(labelRect(s, row, RowKind::Nav), valueRect(s, row, RowKind::Nav), 400);
  check(both.labelW >= 240 && both.value.w >= 140, "a very long label leaves the words some room", "split", both.labelW, both.value.w);
}

void checkPages(Screen s, const char* o, int& controls) {
  const Rect back = backRect(s);
  for (uint8_t i = 0; i < kPageCount; ++i) {
    const PageId id = kPages[i].id;
    const PageSpec& p = kPages[i];
    char where[96];
    snprintf(where, sizeof(where), "%s / %s", o, p.title);

    // Tabs are live on every page, even with a dialog open.
    for (uint8_t t = 0; t < kTabCount; ++t) {
      expectRoutes(s, id, 0, false, tabTouchRect(s, t), makeHit(HitKind::Tab, t, Part::Whole), where);
      expectRoutes(s, id, 0, true, tabTouchRect(s, t), makeHit(HitKind::Tab, t, Part::Whole), where);
      controls += 2;
      // The guard band above the tab touch zone belongs to nothing.
      const Rect drawn = tabRect(s, t);
      for (int gy = drawn.y; gy < drawn.y + kTabGuard; ++gy) {
        check(hitTest(s, id, 0, false, drawn.x + drawn.w / 2, gy).kind == HitKind::None, "tab guard band is dead", where, gy);
        check(hitTest(s, id, 0, true, drawn.x + drawn.w / 2, gy).kind == HitKind::None, "tab guard band is dead (dialog)", where, gy);
      }
    }
    if (p.level > 0) {
      expectRoutes(s, id, 0, false, back, makeHit(HitKind::Back, 0, Part::Whole), where);
      expectRoutes(s, id, 0, true, back, makeHit(HitKind::Back, 0, Part::Whole), where);
      controls += 2;
      if (p.layout == PageLayout::List && p.rowCount > 0) {
        expectRoutes(s, id, 0, true, dialogCancelRect(s), makeHit(HitKind::DialogCancel, 0, Part::Whole), where);
        expectRoutes(s, id, 0, true, dialogConfirmRect(s), makeHit(HitKind::DialogConfirm, 0, Part::Whole), where);
        controls += 2;
      }
    }

    if (p.layout == PageLayout::Tiles) {
      for (uint8_t t = 0; t < kRootTileCount; ++t) {
        const Rect tile = tileRect(s, t);
        check(bigEnough(tile), "tile at least 44x44", where, tile.w, tile.h);
        check(inside(tile, contentBand(s)), "tile inside content", where, tile.y, tile.bottom());
        for (uint8_t u = static_cast<uint8_t>(t + 1); u < kRootTileCount; ++u)
          check(!intersects(tile, tileRect(s, u)), "tiles do not overlap", where, t, u);
        expectRoutes(s, id, 0, false, tile, makeHit(HitKind::Tile, t, Part::Whole), where);
        ++controls;
      }
      continue;
    }

    if (p.layout == PageLayout::Video) {
      const Rect video = videoRect(s, id);
      check(video.h >= 120, "video area is usable", where, video.h);
      check(inside(video, contentBand(s)), "video inside content", where);
    }

    const uint8_t maxS = maxScroll(s, id);
    check(clampScroll(s, id, 1000) == maxS && clampScroll(s, id, -3) == 0, "scroll clamps", where);
    if (maxS > 0) {
      expectRoutes(s, id, 0, false, scrollUpRect(s), makeHit(HitKind::ScrollUp, 0, Part::Whole), where);
      expectRoutes(s, id, 0, false, scrollDownRect(s), makeHit(HitKind::ScrollDown, 0, Part::Whole), where);
      controls += 2;
    }
    bool seen[64] = {false};
    for (int scroll = 0; scroll <= maxS; ++scroll) {
      for (uint8_t r = 0; r < p.rowCount; ++r) {
        const Rect row = rowRect(s, id, static_cast<uint8_t>(scroll), r);
        if (row.empty()) continue;
        seen[r] = true;
        checkRow(s, id, static_cast<uint8_t>(scroll), r, row, o, controls);
      }
    }
    for (uint8_t r = 0; r < p.rowCount; ++r) check(seen[r], "every row can be scrolled into view", where, r);
    // Paging by scrollStep from the top reaches the end.
    int pos = 0, guard = 0;
    while (pos < maxS && guard++ < 64) pos = clampScroll(s, id, pos + scrollStep(s));
    check(pos == maxS, "scroll down reaches the last row", where, pos);
  }
}

// Every point that hits something lies inside the rectangle the pressed
// highlight draws for that hit, and that rectangle stays on screen. Nothing
// but a tab is hit inside the tab band.
void checkHitRects(Screen s, const char* o) {
  const Rect screen = makeRect(0, 0, s.w, s.h);
  for (uint8_t i = 0; i < kPageCount; ++i) {
    const PageId id = kPages[i].id;
    const uint8_t maxS = maxScroll(s, id);
    for (int scroll = 0; scroll <= maxS; ++scroll) {
      for (int dialog = 0; dialog < 2; ++dialog) {
        for (int y = 0; y < s.h; y += 3) {
          for (int x = 0; x < s.w; x += 5) {
            const Hit h = hitTest(s, id, static_cast<uint8_t>(scroll), dialog != 0, x, y);
            if (h.kind == HitKind::None) continue;
            const Rect r = hitRect(s, id, static_cast<uint8_t>(scroll), h);
            check(r.contains(x, y), "pressed highlight covers the point that hit it", kPages[i].title, x, y);
            check(inside(r, screen), "pressed highlight on screen", kPages[i].title, x, y);
            if (tabBand(s).contains(x, y)) check(h.kind == HitKind::Tab, "only tabs in the tab band", kPages[i].title, x, y);
          }
        }
      }
    }
  }
  (void)o;
}

// /hub/show media-lab: Microphone and Recorder on screen. 31 Dec 2026: they are tests, so they are on Device health.
void checkMediaRows(Screen s, const char* o) {
  const uint8_t scroll = scrollToRow(s, PageId::DeviceHealth, RowId::MicTest);
  const RowId rows[2] = {RowId::MicTest, RowId::Recorder};
  for (int i = 0; i < 2; ++i) {
    const int r = rowIndex(PageId::DeviceHealth, rows[i]);
    check(r >= 0, "media row exists on Device health", o, i);
    if (r >= 0) check(!rowRect(s, PageId::DeviceHealth, scroll, static_cast<uint8_t>(r)).empty(), "media row on screen", o, i);
    check(rowIndex(PageId::SoundAlerts, rows[i]) == -1, "and not on Sound & Alerts", o, i);
  }
  check(rowIndex(PageId::SoundAlerts, RowId::None) == -1, "unknown row has no index", o);
}

// 31 Dec 2026: the touchscreen lists only what changes something on it. The settings of the old gauge and clock screens
// (themes, gauges, standby, finish screen, clock faces) are on the web page.
void checkSettings() {
  const char* o = "settings";
  const RowId display[] = {RowId::Brightness, RowId::NightNav, RowId::TimeLocaleNav, RowId::AmbientHome, RowId::Rotation};
  check(rowCount(PageId::Display) == 5, "Display: five rows", o, rowCount(PageId::Display));
  for (int i = 0; i < 5; ++i) check(rowIndex(PageId::Display, display[i]) == i, "Display's rows in order", o, i);
  const RowId night[] = {RowId::NightMode, RowId::NightBrightness, RowId::NightStart, RowId::NightEnd};
  check(rowCount(PageId::Night) == 4, "Night mode: four rows, one screen", o, rowCount(PageId::Night));
  for (int i = 0; i < 4; ++i) check(rowIndex(PageId::Night, night[i]) == i, "Night mode's rows in order", o, i);
  check(page(PageId::TimeLocale).parent == PageId::Display && rowIndex(PageId::Network, RowId::TimeLocaleNav) == -1, "the clock's settings are under Display", o);
  check(rowIndex(PageId::SoundAlerts, RowId::SpeakerTest) >= 0 && rowIndex(PageId::SoundAlerts, RowId::VideoTestNav) == -1, "Sound & Alerts keeps only its Speaker test", o);
  check(page(PageId::VideoTest).parent == PageId::UpdatesAbout && rowIndex(PageId::UpdatesAbout, RowId::VideoTestNav) >= 0, "Video test is beside Device health", o);
  const Screen s = makeScreen(480, 320);
  check(!pageScrolls(s, PageId::Network) && !pageScrolls(s, PageId::Night) && !pageScrolls(s, PageId::TimeLocale), "these fit one screen", o);
  check(maxScroll(s, PageId::Display) == 1, "Display is one row longer than the screen", o, maxScroll(s, PageId::Display));
  PageId id;
  check(pageFromViewId("display-clock", id) && id == PageId::Night, "the page keeps its /hub/show id", o);
  check(!pageFromViewId("display-gauges", id), "Gauges is gone", o);
}

// Display-kit K9: a named choice, a colour or a clock time is a Choice row (the value and a chevron, a tap opens the
// Picker), not a Stepper. Numbers keep the Stepper; these settings are on the Choice rows.
void checkChoiceRows() {
  const RowId choices[] = {RowId::TimeZone, RowId::DateFormat, RowId::NightStart, RowId::NightEnd,
                           RowId::GlowColor, RowId::PlugReadout, RowId::HmsSeverity,
                           RowId::HmsPresent, RowId::GlowMode, RowId::GlowStyle, RowId::GlowDuration, RowId::LedFinishEffect, RowId::QuietStart, RowId::QuietEnd};
  const Screen s = makeScreen(480, 320);
  check(pickerKit(s) && !pickerKit(makeScreen(320, 480)), "the Picker is for the 480 x 320 panel", "choice rows");
  for (unsigned i = 0; i < sizeof(choices) / sizeof(choices[0]); ++i) {
    bool found = false;
    for (int pg = 0; pg < static_cast<int>(kPageCount) && !found; ++pg) {
      const PageSpec& p = page(static_cast<PageId>(pg));
      for (uint8_t r = 0; r < p.rowCount; ++r) {
        if (p.rows[r].id != choices[i]) continue;
        found = true;
        check(p.rows[r].kind == RowKind::Choice, "a named choice, colour or time is a Choice row", p.rows[r].label);
        const Rect row = rowRect(s, p.id, 0, r);
        if (row.empty()) continue;  // below the first page: its hit is checked with the page's other rows
        const Hit h = hitTest(s, p.id, 0, false, row.x + row.w / 2, row.y + row.h / 2);
        check(h.kind == HitKind::Row && h.index == r && h.part == Part::Whole, "a tap anywhere on a Choice row opens it", p.rows[r].label);
        check(row.h >= 44 && !valueRect(s, row, RowKind::Choice).empty() && valueRect(s, row, RowKind::Choice).right() <= row.right() - 28,
              "the value leaves room for the chevron", p.rows[r].label);
      }
    }
    check(found, "the Choice row is on a page", "choice rows", static_cast<int>(i));
  }
}

void checkRowStyle() {
  const RowKind kinds[] = {RowKind::Info, RowKind::Nav, RowKind::Toggle, RowKind::Stepper,
                           RowKind::Action, RowKind::Action2, RowKind::Code, RowKind::Choice};
  for (unsigned i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
    const RowKind k = kinds[i];
    const bool readOnly = k == RowKind::Info || k == RowKind::Code;
    check(rowInteractive(k) == !readOnly, "read-only kinds are Info and Code", "row style", static_cast<int>(k));
    check(!rowRaised(k, false), "a disabled row is drawn flat", "row style", static_cast<int>(k));
    check(rowRaised(k, true) == !readOnly, "only interactive rows are drawn raised", "row style", static_cast<int>(k));
  }
}

// Printer > Camera (12.3.9): the picture gets the whole content band, Pause
// sits in the header, and nothing else reacts.
void checkCamera(Screen s, const char* o, int& controls) {
  const PageId id = PageId::VideoTest;
  const Rect video = cameraVideoRect(s), oldVideo = videoRect(s, id);
  const Rect pause = cameraPauseRect(s), pauseDrawn = cameraPauseDrawRect(s), title = cameraTitleRect(s);
  check(inside(video, contentBand(s)), "camera picture inside the content band", o);
  check(video.y == kHeaderH && video.bottom() == tabBand(s).y && video.w == s.w, "camera picture from header to tab bar", o,
        video.y, video.bottom());
  check(video.h >= oldVideo.h + kRowH, "camera picture gains the control row", o, video.h, oldVideo.h);
  check(!intersects(video, tabBand(s)) && !intersects(video, headerBand(s)), "camera picture clear of header and tab bar", o);
  // A 16:9 frame fitted into each area: the camera one is larger.
  const int oldW = oldVideo.h * 16 / 9 < oldVideo.w ? oldVideo.h * 16 / 9 : oldVideo.w;
  const int newW = video.h * 16 / 9 < video.w ? video.h * 16 / 9 : video.w;
  check(s.landscape() ? newW > oldW : newW >= oldW, "a 16:9 frame shows larger on the camera page", o, oldW, newW);
  if (s.landscape()) check(video.w == 480 && video.h == 222 && newW == 394, "landscape camera picture 480x222", o, video.h, newW);
  check(videoRect(s, id, true).y == video.y && videoRect(s, id, true).h == video.h, "videoRect(camera) is the camera band", o);
  check(videoRect(s, id, false).h == oldVideo.h, "videoRect(not camera) keeps the control row", o);
  check(videoRect(s, PageId::Display, true).h == videoRect(s, PageId::Display).h, "camera mode only changes Video pages", o);
  check(bigEnough(pause) && inside(pause, headerBand(s)), "camera Pause at least 44x44 in the header", o, pause.w, pause.h);
  check(inside(pauseDrawn, pause), "camera Pause drawn inside its touch area", o);
  check(!intersects(pause, backRect(s)) && !intersects(title, pause) && !intersects(title, backRect(s)),
        "camera header parts apart", o);
  check(title.w >= 96, "camera title has room", o, title.w);
  for (int dialog = 0; dialog < 2; ++dialog) {
    for (uint8_t t = 0; t < kTabCount; ++t) {
      int xs[5], ys[5];
      probePoints(tabTouchRect(s, t), xs, ys);
      for (int i = 0; i < 5; ++i)
        check(sameHit(hitTest(s, id, 0, dialog != 0, xs[i], ys[i], true), makeHit(HitKind::Tab, t, Part::Whole)),
              "camera: tab routes", o, xs[i], ys[i]);
      ++controls;
      const Rect drawn = tabRect(s, t);
      for (int gy = drawn.y; gy < drawn.y + kTabGuard; ++gy)
        check(hitTest(s, id, 0, dialog != 0, drawn.x + drawn.w / 2, gy, true).kind == HitKind::None, "camera: guard band dead", o, gy);
    }
    int xs[5], ys[5];
    probePoints(backRect(s), xs, ys);
    for (int i = 0; i < 5; ++i)
      check(sameHit(hitTest(s, id, 0, dialog != 0, xs[i], ys[i], true), makeHit(HitKind::Back, 0, Part::Whole)),
            "camera: Back routes", o, xs[i], ys[i]);
    probePoints(pause, xs, ys);
    for (int i = 0; i < 5; ++i)
      check(sameHit(hitTest(s, id, 0, dialog != 0, xs[i], ys[i], true),
                    dialog ? makeHit(HitKind::None, 0, Part::Whole) : makeHit(HitKind::HeaderAction, 0, Part::Whole)),
            "camera: Pause routes (not under a dialog)", o, xs[i], ys[i]);
    controls += 2;
  }
  // Full-screen scan: only tabs, Back and Pause react; the picture never does.
  int stray = 0, sx = -1, sy = -1;
  for (int y = 0; y < s.h; ++y)
    for (int x = 0; x < s.w; ++x) {
      const Hit h = hitTest(s, id, 0, false, x, y, true);
      if (h.kind == HitKind::None) continue;
      const bool ok = (h.kind == HitKind::Tab || h.kind == HitKind::Back || h.kind == HitKind::HeaderAction) &&
                      hitRect(s, id, 0, h).contains(x, y) && !video.contains(x, y) &&
                      (!tabBand(s).contains(x, y) || h.kind == HitKind::Tab);
      if (!ok) { if (!stray) { sx = x; sy = y; } ++stray; }
    }
  check(stray == 0, "camera: every tap lands on a drawn control, none on the picture", o, sx, sy);
  // Camera mode changes nothing on the other pages.
  for (uint8_t i = 0; i < kPageCount; ++i) {
    if (kPages[i].layout == PageLayout::Video) continue;
    int diff = 0;
    for (int y = 0; y < s.h; y += 3)
      for (int x = 0; x < s.w; x += 5)
        if (!sameHit(hitTest(s, kPages[i].id, 0, false, x, y), hitTest(s, kPages[i].id, 0, false, x, y, true))) ++diff;
    check(diff == 0, "camera flag ignored on non-video pages", kPages[i].title, diff);
  }
}

}  // namespace

void checkValueText() {
  check(!drawsValueText(nullptr), "null value draws nothing", "value text");
  check(!drawsValueText(""), "empty value draws nothing", "value text");
  check(drawsValueText("Off (stable)"), "a value is drawn", "value text");
}

int main() {
  checkSplit();
  checkValueText();
  checkRowStyle();
  checkChoiceRows();
  checkSettings();
  const Screen screens[2] = {makeScreen(480, 320), makeScreen(320, 480)};
  const char* names[2] = {"landscape 480x320", "portrait 320x480"};
  checkTree("tree");
  int controls[2] = {0, 0};
  for (int i = 0; i < 2; ++i) {
    checkChrome(screens[i], names[i]);
    checkPages(screens[i], names[i], controls[i]);
    checkHitRects(screens[i], names[i]);
    checkMediaRows(screens[i], names[i]);
    checkCamera(screens[i], names[i], controls[i]);
  }
  if (g_failures) {
    printf("more-layout smoke: %d of %d checks failed\n", g_failures, g_checks);
    return 1;
  }
  printf("more-layout smoke: PASS (%d checks; %d pages; %d / %d control routes probed in landscape / portrait)\n",
         g_checks, static_cast<int>(kPageCount), controls[0], controls[1]);
  return 0;
}
