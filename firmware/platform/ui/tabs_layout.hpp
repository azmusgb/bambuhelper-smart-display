#pragma once

// Workshop OS 12.3: geometry for the WS350 Home, Printer and Workshop tabs.
//
// Plain C++11, no Arduino. Built on the More layout (more_layout.hpp, which
// must be included first): the same 44 px header, the same tab bar, the same
// 44 px slots and row controls. The firmware draws and hit-tests the three
// tabs from these functions only, and tests/workshop_os12_tabs_layout_smoke.cpp
// checks them on the host in both orientations, for every state the firmware
// can show.
//
// Rules this file encodes (on top of the More rules):
// - a view is a stack of items in 44 px slots between the header and the tab
//   bar: status cards (several slots), a temperature strip (one slot in
//   landscape, three plain rows in portrait) and More-style rows;
// - nothing is tappable unless it is drawn as tappable (a card with a chevron,
//   a row control, a button). There are no invisible zones;
// - Stop is a hold-guarded button on its own row, never next to Pause, and
//   only the drawn button routes to it;
// - the calm idle screen (12.3.3) has no controls at all: the whole screen is
//   one wake target, and a wake tap never reaches a control below it;
// - (12.3.6) the tab bar touch zone keeps the More guard band (tabTouchRect),
//   only interactive items are drawn raised (itemInteractive), and hitRect()
//   gives the rectangle the pressed highlight outlines.
// - (12.3.9) while a print runs, the Home and Printer status cards share one
//   layout (printCardLayout): the percentage in the 48 px numeric font, time
//   left and the done-at time beside it, the progress bar, one detail line.
//   The done-at time is fixed when the printer's estimate changes (DoneAt),
//   so every screen shows the same time and it does not tick.
// - (12.9.1) honest readings: temperatures, the idle word and AMS amounts say
//   what the printer's recent report backs, and nothing more (temperatureText,
//   idlePrinterWord, readingsAgeText, trayAmountText).

#include <math.h>
#include <stdio.h>

namespace workshop {
namespace ui {
namespace tabs {

using more::Part;
using more::Rect;
using more::RowKind;
using more::Screen;
using more::kMinTouch;
using more::kTabCount;
using more::makeRect;

// Tab bar index of each tab (the same tab bar as More).
enum class Tab : uint8_t { Home = 0, Printer = 1, Workshop = 2 };

enum class View : uint8_t {
  Home = 0,
  PrinterStatus,
  PrinterAms,
  PrinterControl,
  WorkshopSetup,      // Filament Inventory not connected
  WorkshopInventory,  // Filament Inventory connected
  HomeIdle,           // 12.4.1: Home while the printer has nothing to show (no big print card)
  Count
};

static const uint8_t kViewCount = static_cast<uint8_t>(View::Count);

enum class ItemKind : uint8_t {
  Card,     // status card over several slots; one target when tappable
  Temps,    // read-only temperatures: a strip in landscape, rows in portrait
  Row,      // a More row (Info, Nav, Toggle, Stepper, Action)
  Primary,  // the view's main action: a filled button across the row
  Hold,     // a hold-guarded action; only its button is a target
};

enum class ItemId : uint8_t {
  None = 0,
  // Home
  HomeCard, HomeTemps, HomeExtra, HomeAi, HomePrinterRow,
  // Printer > Status
  PrinterCard, PrinterTemps, PrinterDetail,
  // Printer > AMS (one row per tray, repeated)
  AmsTray,
  // Printer > Control
  ControlPrimary, ControlLight, ControlPower, ControlStop,
  // Workshop
  WsAiCard, WsAsk, WsImage, WsApprovals, WsPair, WsInventorySetup, WsHowTo, WsInventory, WsReadiness, WsLoaded, WsReview, WsManage,
  WsTimer, WsTimerLength, WsNote,
  Count
};

struct ItemSpec {
  ItemId id;
  ItemKind kind;
  RowKind rowKind;  // Row items: the More row kind
  bool tappable;    // Card items: the whole card opens something
  const char* label;
};

struct ViewSpec {
  View id;
  Tab tab;
  bool segments;    // Printer's Status / AMS / Control control in the first slot
  bool list;        // scrolls (by items) when longer than the screen
  bool repeat;      // items[0] repeated for a runtime count (AMS trays)
  const char* title;
  const ItemSpec* items;
  uint8_t itemCount;
  bool headRepeat;  // 12.4.0: items[0] repeated for a runtime count (at least once), then items[1..] (Local AI cards)
};

#define WT_ITEMS(name) name, static_cast<uint8_t>(sizeof(name) / sizeof(name[0]))

// 12.4.0: Local AI first, then the printer.
static const ItemSpec kHomeItems[] = {
  {ItemId::HomeExtra, ItemKind::Row, RowKind::Nav, false, "Local AI"},  // the workshop timer while it runs
  {ItemId::HomeCard, ItemKind::Card, RowKind::Info, true, "Print"},
  {ItemId::HomeTemps, ItemKind::Temps, RowKind::Info, false, "Temperatures"},
};

static const ItemSpec kPrinterStatusItems[] = {
  {ItemId::PrinterCard, ItemKind::Card, RowKind::Info, false, "Status"},
  {ItemId::PrinterTemps, ItemKind::Temps, RowKind::Info, false, "Temperatures"},
  {ItemId::PrinterDetail, ItemKind::Row, RowKind::Info, false, "Layer"},
};

static const ItemSpec kPrinterAmsItems[] = {
  {ItemId::AmsTray, ItemKind::Row, RowKind::Info, false, "Slot"},
};

static const ItemSpec kPrinterControlItems[] = {
  {ItemId::ControlPrimary, ItemKind::Primary, RowKind::Action, false, "Pause print"},
  {ItemId::ControlLight, ItemKind::Row, RowKind::Toggle, false, "Chamber light"},
  {ItemId::ControlPower, ItemKind::Row, RowKind::Action, false, "Printer power"},
  {ItemId::ControlStop, ItemKind::Hold, RowKind::Action, false, "Stop print"},
};

// 12.4.0: the third tab is Local AI. Its cards come first (one row each, at least one: All clear or why there
// are none), then the workshop tools that used to be the whole tab.
static const ItemSpec kWorkshopSetupItems[] = {
  {ItemId::WsAiCard, ItemKind::Row, RowKind::Nav, false, "Local AI"},  // 12.4.3: a tap asks about it
  {ItemId::WsAsk, ItemKind::Row, RowKind::Nav, false, "Ask Local AI"},     // 12.4.2
  {ItemId::WsImage, ItemKind::Row, RowKind::Nav, false, "Latest image"},
  {ItemId::WsApprovals, ItemKind::Row, RowKind::Nav, false, "Approvals"},  // 12.6
  {ItemId::WsPair, ItemKind::Row, RowKind::Nav, false, "Local AI connection"},  // 12.7
  // 24 Oct 2026: no "Filament inventory · Not set up" row. Filament Inventory is retired; spools are in Bambuddy and
  // reach this tab as Local AI's Materials card.
  {ItemId::WsTimer, ItemKind::Row, RowKind::Action, false, "Timer"},
  {ItemId::WsTimerLength, ItemKind::Row, RowKind::Stepper, false, "Timer length"},
  {ItemId::WsNote, ItemKind::Row, RowKind::Info, false, "Note"},
};

static const ItemSpec kWorkshopInventoryItems[] = {
  {ItemId::WsAiCard, ItemKind::Row, RowKind::Nav, false, "Local AI"},  // 12.4.3: a tap asks about it
  {ItemId::WsAsk, ItemKind::Row, RowKind::Nav, false, "Ask Local AI"},     // 12.4.2
  {ItemId::WsImage, ItemKind::Row, RowKind::Nav, false, "Latest image"},
  {ItemId::WsApprovals, ItemKind::Row, RowKind::Nav, false, "Approvals"},  // 12.6
  {ItemId::WsPair, ItemKind::Row, RowKind::Nav, false, "Local AI connection"},  // 12.7
  {ItemId::WsInventory, ItemKind::Row, RowKind::Action, false, "Filament inventory"},
  {ItemId::WsReadiness, ItemKind::Row, RowKind::Info, false, "Print readiness"},
  {ItemId::WsLoaded, ItemKind::Row, RowKind::Info, false, "Loaded spools"},
  {ItemId::WsReview, ItemKind::Row, RowKind::Info, false, "Needs review"},
  {ItemId::WsTimer, ItemKind::Row, RowKind::Action, false, "Timer"},
  {ItemId::WsTimerLength, ItemKind::Row, RowKind::Stepper, false, "Timer length"},
  {ItemId::WsManage, ItemKind::Row, RowKind::Nav, false, "Manage in Local Portal"},
  {ItemId::WsNote, ItemKind::Row, RowKind::Info, false, "Note"},
};

// 12.4.1: Home while the printer is idle, offline or not set up. The big print card is only for a print that is
// running, finished or failed.
// Home at a glance: no scrolling: the top two "Needs you" rows (26 Oct 2026: Pi Hub's one list from the top, else
// Local AI's cards; title and one line each, "+N more" on the second), the printer, then the workshop timer. The
// clock and the weather are in the header; the full list is on the Local AI tab, which a need row opens.
static const ItemSpec kHomeIdleItems[] = {
  {ItemId::HomeAi, ItemKind::Row, RowKind::Nav, false, "Needs you"},
  {ItemId::HomeAi, ItemKind::Row, RowKind::Nav, false, "Needs you"},
  {ItemId::HomePrinterRow, ItemKind::Card, RowKind::Info, true, "Printer"},
  {ItemId::WsTimer, ItemKind::Row, RowKind::Action, false, "Timer"},
};

static const ViewSpec kViews[] = {
  {View::Home, Tab::Home, false, true, false, "Home", WT_ITEMS(kHomeItems), false},
  {View::PrinterStatus, Tab::Printer, true, true, false, "Printer", WT_ITEMS(kPrinterStatusItems), false},
  {View::PrinterAms, Tab::Printer, true, true, true, "Printer", WT_ITEMS(kPrinterAmsItems), false},
  {View::PrinterControl, Tab::Printer, true, true, false, "Printer", WT_ITEMS(kPrinterControlItems), false},
  {View::WorkshopSetup, Tab::Workshop, false, true, false, "Local AI", WT_ITEMS(kWorkshopSetupItems), true},
  {View::WorkshopInventory, Tab::Workshop, false, true, false, "Local AI", WT_ITEMS(kWorkshopInventoryItems), true},
  {View::HomeIdle, Tab::Home, false, false, false, "Home", WT_ITEMS(kHomeIdleItems), false},
};

#undef WT_ITEMS

// 26 Oct 2026: which of idle Home's need rows item i is (0 the top need, 1 the second); -1 for other items.
inline int8_t homeNeedRow(const ViewSpec& v, uint8_t i) {
  if (i >= v.itemCount || v.items[i].id != ItemId::HomeAi) return -1;
  int8_t k = 0;
  for (uint8_t j = 0; j < i; ++j)
    if (v.items[j].id == ItemId::HomeAi) ++k;
  return k;
}

// The most AMS rows the firmware lists: 4 units x 4 trays + the external spool.
static const uint8_t kMaxAmsRows = 17;

inline const ViewSpec& view(View id) {
  const uint8_t i = static_cast<uint8_t>(id);
  return kViews[i < kViewCount ? i : 0];
}

// The most Local AI cards the tab lists (Local AI sends at most six; the image card is not shown).
static const uint8_t kMaxAiRows = 6;

// Rows a head-repeating view gives its first item: the runtime count, at least one, at most kMaxAiRows.
inline uint8_t headRows(uint8_t runtimeCount) {
  return runtimeCount == 0 ? 1 : (runtimeCount > kMaxAiRows ? kMaxAiRows : runtimeCount);
}

// Number of items shown. Repeating views take the runtime count.
inline uint8_t itemCount(const ViewSpec& v, uint8_t runtimeCount) {
  if (v.headRepeat) return static_cast<uint8_t>(headRows(runtimeCount) + v.itemCount - 1);
  if (!v.repeat) return v.itemCount;
  return runtimeCount > kMaxAmsRows ? kMaxAmsRows : runtimeCount;
}

inline const ItemSpec& item(const ViewSpec& v, uint8_t i, uint8_t runtimeCount = 0) {
  if (v.headRepeat) {
    const uint8_t heads = headRows(runtimeCount);
    if (i < heads) return v.items[0];
    const uint8_t k = static_cast<uint8_t>(i - heads + 1);
    return v.items[k < v.itemCount ? k : 0];
  }
  if (v.repeat || i >= v.itemCount) return v.items[0];
  return v.items[i];
}

// For a head-repeating view: which of the runtime rows item i is (0 for the first).
inline uint8_t headIndex(const ViewSpec& v, uint8_t i, uint8_t runtimeCount) {
  return v.headRepeat && i < headRows(runtimeCount) ? i : 0;
}

// ---------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------

inline uint8_t firstSlot(const ViewSpec& v) { return v.segments ? 1 : 0; }

// Item heights, in px. Rows, the primary button and the hold button are the kit's 48 px. A status card takes two row
// pitches (100 px) in landscape, three (152 px) in portrait; Home's running-print card is kHomeCardH, sized to its
// content so that the first page still shows Local AI, the card and the temperatures (it was a 152 px card with
// empty space, which pushed the temperatures off the first screen). The landscape temperature strip is one 48 px row.
static const int16_t kHomeCardH = 112;
// The list ends this far above the tab bar.
static const int16_t kListBottomGap = 2;

inline int16_t itemHeight(Screen s, const ViewSpec& v, const ItemSpec& it) {
  (void)v;
  switch (it.kind) {
    case ItemKind::Card:
      if (s.landscape()) return it.id == ItemId::HomeCard ? kHomeCardH : static_cast<int16_t>(2 * more::kRowPitch - more::kRowGap);
      return static_cast<int16_t>(3 * more::kRowPitch - more::kRowGap);
    case ItemKind::Temps:
      return s.landscape() ? more::kRowH : static_cast<int16_t>(3 * more::kRowPitch - more::kRowGap);
    default:
      return more::kRowH;
  }
}

// Top of the list (below the Printer strip, when the view has one) and the lowest y an item may reach.
inline int16_t listTop(const ViewSpec& v) {
  return static_cast<int16_t>(more::kRowTop + (v.segments ? more::kRowH + more::kRowGap : 0));
}
inline int16_t listBottom(Screen s) { return static_cast<int16_t>(s.h - more::kTabH - kListBottomGap); }

inline uint8_t listCapacity(Screen s, const ViewSpec& v) {
  const int n = more::visibleRows(s) - firstSlot(v);
  return static_cast<uint8_t>(n > 0 ? n : 0);
}

// The first item from which every later one fits (a list scrolls by items, which differ in height).
inline uint8_t maxScroll(Screen s, const ViewSpec& v, uint8_t runtimeCount) {
  if (!v.list) return 0;
  const uint8_t n = itemCount(v, runtimeCount);
  const int cap = listBottom(s) - listTop(v);
  int tail = 0;
  uint8_t first = n;
  for (int j = n - 1; j >= 0; --j) {
    tail += itemHeight(s, v, item(v, static_cast<uint8_t>(j), runtimeCount)) + (tail ? more::kRowGap : 0);
    if (tail > cap) break;
    first = static_cast<uint8_t>(j);
  }
  return first >= n ? static_cast<uint8_t>(n ? n - 1 : 0) : first;
}

inline bool scrolls(Screen s, const ViewSpec& v, uint8_t runtimeCount) { return maxScroll(s, v, runtimeCount) > 0; }

inline uint8_t clampScroll(Screen s, const ViewSpec& v, uint8_t runtimeCount, int scroll) {
  const int m = maxScroll(s, v, runtimeCount);
  if (scroll < 0) return 0;
  return static_cast<uint8_t>(scroll > m ? m : scroll);
}

// Idle Home on the display kit's parts (display-kit rollout step 4). The kit draws a 480 x 320 panel, so this is the
// kit's own geometry for that panel only: its 48 px header, two Needs-you rows of the kit's 72 px, then one band of
// 58 px with the printer card and the timer card side by side (the Button inside is the kit's 48 px). 4 px between
// the rows and the band, 8 px at the sides and between the two cards; the 54 px tab bar is below. Other panels keep
// the slot grid. The numbers are the kit's (ui::NeedsRow::kHeight, ui::Button 48 px, kHeaderH): the display-kit smoke
// test checks them against the kit's headers.
static const int16_t kHomeIdleKitW = 480;
static const int16_t kHomeIdleKitH = 320;
static const int16_t kHomeIdleHeaderH = 48;
static const int16_t kHomeIdleNeedH = 72;
static const int16_t kHomeIdleBandH = 58;
static const int16_t kHomeIdleGap = 4;
static const int16_t kHomeIdleMargin = 8;
static const int16_t kHomeIdleTimerW = 188;

inline bool homeIdleKit(Screen s) { return s.w == kHomeIdleKitW && s.h == kHomeIdleKitH; }

// Item i of kHomeIdleItems on the kit's panel: need, need, printer card, timer card.
inline Rect homeIdleRect(uint8_t i) {
  const int16_t x = kHomeIdleMargin, w = static_cast<int16_t>(kHomeIdleKitW - 2 * kHomeIdleMargin);
  const int16_t y0 = static_cast<int16_t>(kHomeIdleHeaderH + kHomeIdleGap);
  const int16_t y2 = static_cast<int16_t>(y0 + 2 * kHomeIdleNeedH + 2 * kHomeIdleGap);
  switch (i) {
    case 0: return makeRect(x, y0, w, kHomeIdleNeedH);
    case 1: return makeRect(x, static_cast<int16_t>(y0 + kHomeIdleNeedH + kHomeIdleGap), w, kHomeIdleNeedH);
    case 2: return makeRect(x, y2, static_cast<int16_t>(w - kHomeIdleTimerW - kHomeIdleMargin), kHomeIdleBandH);
    case 3: return makeRect(static_cast<int16_t>(x + w - kHomeIdleTimerW), y2, kHomeIdleTimerW, kHomeIdleBandH);
    default: return makeRect(0, 0, 0, 0);
  }
}

// Printer's tab strip is the display kit's Tabs part: 48 px high (ui::Tabs::kHeight), the first slot's row.
static const int16_t kSegmentH = more::kRowH;

// Rectangle of item `i`, or empty when it is scrolled out of view or does
// not fit.
inline Rect itemRect(Screen s, const ViewSpec& v, uint8_t runtimeCount, uint8_t scroll, uint8_t i) {
  const uint8_t n = itemCount(v, runtimeCount);
  if (i >= n) return makeRect(0, 0, 0, 0);
  if (v.id == View::HomeIdle && homeIdleKit(s)) return homeIdleRect(i);
  if (!v.list) scroll = 0;
  if (i < scroll) return makeRect(0, 0, 0, 0);
  int y = listTop(v);
  for (uint8_t j = scroll; j < i; ++j) y += itemHeight(s, v, item(v, j, runtimeCount)) + more::kRowGap;
  const int h = itemHeight(s, v, item(v, i, runtimeCount));
  if (y + h > listBottom(s)) return makeRect(0, 0, 0, 0);
  const Rect top = more::slotRect(s, 0);
  return makeRect(top.x, y, top.w, h);
}

// ---------------------------------------------------------------------------
// Printer segments (Status / AMS / Control)
// ---------------------------------------------------------------------------

// Four buttons: Status, AMS and Control select a view; Camera (12.3.7) opens
// the camera page, whose Back returns to Printer.
static const uint8_t kSegmentCount = 4;
static const uint8_t kViewSegments = 3;
static const uint8_t kCameraSegment = 3;

// The strip is ui::Tabs::tabRect's own arithmetic (equal shares of the width, no gaps), so what is drawn is what is hit.
inline Rect segmentBand(Screen s) {
  const Rect slot = more::slotRect(s, 0);
  return makeRect(slot.x, slot.y, slot.w, kSegmentH);
}

inline Rect segmentRect(Screen s, uint8_t i) {
  const Rect band = segmentBand(s);
  const int x0 = band.x + band.w * i / kSegmentCount, x1 = band.x + band.w * (i + 1) / kSegmentCount;
  return makeRect(x0, band.y, x1 - x0, band.h);
}

inline View segmentView(uint8_t i) {
  return i == 1 ? View::PrinterAms : (i == 2 ? View::PrinterControl : View::PrinterStatus);
}

inline uint8_t segmentOf(View v) {
  return v == View::PrinterAms ? 1 : (v == View::PrinterControl ? 2 : 0);
}

// /hub/views and /hub/show ids of the three Printer segments (catalog v3,
// 12.3.3): "printer" opens Status, "printer-ams" AMS, "printer-control"
// Control.
inline const char* printerViewId(View v) {
  return v == View::PrinterAms ? "printer-ams" : (v == View::PrinterControl ? "printer-control" : "printer");
}

inline bool printerViewFromId(const char* id, View& out) {
  if (!id) return false;
  for (uint8_t i = 0; i < kViewSegments; ++i) {
    const View v = segmentView(i);
    const char* a = printerViewId(v);
    const char* b = id;
    while (*a && *a == *b) { ++a; ++b; }
    if (*a == 0 && *b == 0) { out = v; return true; }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Inside items
// ---------------------------------------------------------------------------

// Temperature cells: three side by side in landscape, three rows in portrait.
inline Rect tempCellRect(Screen s, const Rect& area, uint8_t i) {
  if (s.landscape()) {
    const int cell = area.w / 3;
    const int x = area.x + i * cell;
    return makeRect(x, area.y, i == 2 ? area.right() - x : cell, area.h);
  }
  return makeRect(area.x, area.y + i * more::kRowPitch, area.w, more::kRowH);
}

// Primary button: drawn across the row; the whole row is the target.
inline Rect primaryDrawRect(const Rect& row) { return row; }  // the kit's 48 px Button is the whole row

// Hold button (Stop): right-aligned, smaller than a primary button and
// outlined. The touch area is the button widened by 4 px and the full row
// height; the rest of the row is not a target.
inline Rect holdDrawRect(Screen s, const Rect& row) {
  const int w = s.landscape() ? 136 : 116;
  return makeRect(row.right() - 8 - w, row.y, w, row.h);  // the kit's 48 px Button
}

inline Rect holdTouchRect(Screen s, const Rect& row) {
  const Rect d = holdDrawRect(s, row);
  return makeRect(d.x - 4, row.y, d.w + 8, row.h);
}

// Card chevron (drawn on tappable cards so the target is visible).
inline int cardChevronX(const Rect& card) { return card.right() - 16; }

// Print status card while a print runs (12.3.9). Home's card (112 px,
// tappable, with a chevron) also has the printer and job names on top;
// Printer > Status (two slots in landscape) has the job name as its detail
// line. The parts are laid out in an 88 px block (Printer) or a 101 px block
// (Home), centred in taller cards.
struct PrintCardLayout {
  Rect names;    // Home only: printer name (10 px) over the job name (14 px)
  Rect percent;  // the digits in the 48 px numeric font, then "%"
  Rect left;     // "12h 53m left" (19 px), or "Paused"
  Rect doneAt;   // "Done 9:09 AM" (14 px)
  Rect bar;      // progress bar
  Rect detail;   // Home: layer, or the first error; Printer: the job name
};

static const int16_t kPercentW = 116;  // "100" in font 6 (3 x 27 px) and "%" in 19 px
static const int16_t kPercentH = 40;   // font 6 digits are 36 px above the baseline
static const int16_t kProgressH = 10;

inline PrintCardLayout printCardLayout(Screen s, const Rect& card, bool home) {
  (void)s;
  PrintCardLayout c;
  const int x = card.x + 18;
  const int w = card.w - 18 - (home ? 34 : 18);  // Home leaves room for the chevron
  const int block = home ? 101 : 88;  // Home: names, digits, bar, detail in the 112 px card
  const int y = card.y + (card.h > block ? (card.h - block) / 2 : 0);
  // Printer's card is only 88 px: tighter gaps there keep the 14 px detail line's glyphs (which reach a few px
  // below its 16 px box) off the card's bottom border.
  const int top = home ? 28 : 2;
  const int colX = x + kPercentW + 8, colW = x + w - colX;
  c.names = home ? makeRect(x, y + 2, w, 26) : makeRect(0, 0, 0, 0);
  c.percent = makeRect(x, y + top, kPercentW, kPercentH + 6);
  c.left = makeRect(colX, y + top + 2, colW, 22);
  c.doneAt = makeRect(colX, y + top + 26, colW, 18);
  c.bar = makeRect(x, y + top + kPercentH + (home ? 6 : 10), w, kProgressH);
  c.detail = makeRect(x, c.bar.bottom() + (home ? 1 : 2), w, 16);
  return c;
}

// One done-at time for every screen (12.3.9). The printer reports whole
// minutes left; recomputing now + minutes on every frame made the time jump
// by a minute whenever the seconds wrapped, and Home and Printer could show
// different times. The time is fixed when the estimate changes, and again
// only if it falls more than two minutes behind (a stalled estimate).
struct DoneAt {
  uint16_t minutes;  // the estimate the time was fixed for; 0 = none
  long epoch;        // the fixed done-at time (seconds)
};

inline long doneAtEpoch(DoneAt& d, uint16_t minutesLeft, long now) {
  if (!minutesLeft) { d.minutes = 0; d.epoch = 0; return 0; }
  const long fresh = now + static_cast<long>(minutesLeft) * 60L;
  if (d.minutes != minutesLeft || d.epoch <= 0 || fresh - d.epoch > 120L || d.epoch - fresh > 120L) {
    d.minutes = minutesLeft;
    d.epoch = fresh;
  }
  return d.epoch;
}

// Header: title on the left, then the scroll buttons (when the view scrolls), then the status chip, which is always
// there: the printer's state must not disappear from the header when a view scrolls. The buttons sit just left of the
// chip, two 52 px wide, 48 px high touch targets (the header is 44 px, so they reach 4 px into the content; the
// buttons are tested before the items, and the first item's top 3 px under them are not a target there).
static const int16_t kScrollBtnW = 52;
static const int16_t kScrollBtnH = 48;
inline Rect tabScrollUpRect(Screen s) { return makeRect(more::chipRect(s).x - 8 - 2 * kScrollBtnW, 0, kScrollBtnW, kScrollBtnH); }
inline Rect tabScrollDownRect(Screen s) { return makeRect(more::chipRect(s).x - 8 - kScrollBtnW, 0, kScrollBtnW, kScrollBtnH); }
inline Rect titleRect(Screen s, bool scrollButtons) {
  const int left = 12;
  const int right = scrollButtons ? tabScrollUpRect(s).x - 4 : more::chipRect(s).x - 8;
  return makeRect(left, 0, right - left, more::kHeaderH);
}

// ---------------------------------------------------------------------------
// Hit testing
// ---------------------------------------------------------------------------

enum class HitKind : uint8_t { None = 0, Tab, ScrollUp, ScrollDown, Segment, Item, Wake };

struct Hit {
  HitKind kind;
  uint8_t index;  // tab, segment or item index
  Part part;
};

inline Hit makeHit(HitKind kind, uint8_t index, Part part) {
  Hit h;
  h.kind = kind;
  h.index = index;
  h.part = part;
  return h;
}

inline Hit hitTest(Screen s, View id, uint8_t runtimeCount, uint8_t scroll, int x, int y) {
  // The tab bar is drawn on every tab, so it is always live.
  for (uint8_t i = 0; i < kTabCount; ++i)
    if (more::tabTouchRect(s, i).contains(x, y)) return makeHit(HitKind::Tab, i, Part::Whole);
  if (more::tabBand(s).contains(x, y)) return makeHit(HitKind::None, 0, Part::Whole);  // the guard band
  const ViewSpec& v = view(id);
  if (scrolls(s, v, runtimeCount)) {
    if (tabScrollUpRect(s).contains(x, y)) return makeHit(HitKind::ScrollUp, 0, Part::Whole);
    if (tabScrollDownRect(s).contains(x, y)) return makeHit(HitKind::ScrollDown, 0, Part::Whole);
  }
  if (v.segments) {
    for (uint8_t i = 0; i < kSegmentCount; ++i)
      if (segmentRect(s, i).contains(x, y)) return makeHit(HitKind::Segment, i, Part::Whole);
  }
  const uint8_t n = itemCount(v, runtimeCount);
  for (uint8_t i = 0; i < n; ++i) {
    const Rect r = itemRect(s, v, runtimeCount, scroll, i);
    if (!r.contains(x, y)) continue;
    const ItemSpec& it = item(v, i, runtimeCount);
    switch (it.kind) {
      case ItemKind::Card:
        return it.tappable ? makeHit(HitKind::Item, i, Part::Whole) : makeHit(HitKind::None, i, Part::Whole);
      case ItemKind::Temps:
        return makeHit(HitKind::None, i, Part::Whole);
      case ItemKind::Primary:
        return makeHit(HitKind::Item, i, Part::Whole);
      case ItemKind::Hold:
        return holdTouchRect(s, r).contains(x, y) ? makeHit(HitKind::Item, i, Part::Whole)
                                                   : makeHit(HitKind::None, i, Part::Whole);
      case ItemKind::Row:
      default: {
        if (it.rowKind == RowKind::Stepper) {
          if (more::partTouchRect(s, r, it.rowKind, Part::Minus).contains(x, y)) return makeHit(HitKind::Item, i, Part::Minus);
          if (more::partTouchRect(s, r, it.rowKind, Part::Plus).contains(x, y)) return makeHit(HitKind::Item, i, Part::Plus);
          return makeHit(HitKind::None, i, Part::Whole);
        }
        return makeHit(HitKind::Item, i, Part::Whole);
      }
    }
  }
  return makeHit(HitKind::None, 0, Part::Whole);
}

// Whether an item does something when tapped. Read-only items (temperature
// strip, Info rows, non-tappable cards) are drawn flat and get no pressed
// highlight (12.3.6).
inline bool itemInteractive(const ItemSpec& it) {
  switch (it.kind) {
    case ItemKind::Card: return it.tappable;
    case ItemKind::Temps: return false;
    case ItemKind::Primary:
    case ItemKind::Hold: return true;
    case ItemKind::Row:
    default: return more::rowInteractive(it.rowKind);
  }
}

// Rectangle a hit refers to (the pressed highlight). Empty for None and
// Wake. Every point hitTest routes to a hit lies inside hitRect of that hit.
inline Rect hitRect(Screen s, View id, uint8_t runtimeCount, uint8_t scroll, const Hit& h) {
  const ViewSpec& v = view(id);
  switch (h.kind) {
    case HitKind::Tab: return more::tabTouchRect(s, h.index);
    case HitKind::ScrollUp: return tabScrollUpRect(s);
    case HitKind::ScrollDown: return tabScrollDownRect(s);
    case HitKind::Segment: return segmentRect(s, h.index);
    case HitKind::Item: {
      const Rect r = itemRect(s, v, runtimeCount, scroll, h.index);
      if (r.empty()) return r;
      const ItemSpec& it = item(v, h.index, runtimeCount);
      if (it.kind == ItemKind::Hold) return holdTouchRect(s, r);
      if (it.kind == ItemKind::Row && it.rowKind == RowKind::Stepper) return more::partTouchRect(s, r, it.rowKind, h.part);
      return r;
    }
    default:
      return makeRect(0, 0, 0, 0);
  }
}

// Rectangle the hold-progress bar is drawn over for a hold item (empty when
// the item is not on screen).
inline Rect holdItemTouch(Screen s, View id, uint8_t runtimeCount, uint8_t scroll, ItemId which) {
  const ViewSpec& v = view(id);
  const uint8_t n = itemCount(v, runtimeCount);
  for (uint8_t i = 0; i < n; ++i) {
    const ItemSpec& it = item(v, i, runtimeCount);
    if (it.id != which || it.kind != ItemKind::Hold) continue;
    const Rect r = itemRect(s, v, runtimeCount, scroll, i);
    if (r.empty()) return r;
    return holdTouchRect(s, r);
  }
  return makeRect(0, 0, 0, 0);
}

// ---------------------------------------------------------------------------
// Clear plate: the question in the More dialog card. Two buttons while it asks; one, Close, when it was refused.
// ---------------------------------------------------------------------------

static const int kPromptTextY = 48, kPromptLineH = 22;  // the words, from the card's top
static const uint8_t kPromptLines = 4;
inline Rect promptCancelRect(Screen s) { return more::dialogCancelRect(s); }
inline Rect promptAllowRect(Screen s) { return more::dialogConfirmRect(s); }
inline Rect promptCloseRect(Screen s) {
  const Rect a = promptCancelRect(s);
  return makeRect(a.x, a.y, promptAllowRect(s).right() - a.x, a.h);
}
enum class PromptHit : uint8_t { None, Cancel, Confirm };
inline PromptHit promptHit(Screen s, bool asking, int x, int y) {
  if (!asking) return promptCloseRect(s).contains(x, y) ? PromptHit::Cancel : PromptHit::None;
  if (promptCancelRect(s).contains(x, y)) return PromptHit::Cancel;
  return promptAllowRect(s).contains(x, y) ? PromptHit::Confirm : PromptHit::None;
}

// The question's rules. Bambuddy may start the next queued print as soon as the plate is cleared, so it is sent only by
// a tap on Clear plate, once, while the plate still waits; a refusal can only be closed, never sent again from here.
enum class ClearStep : uint8_t { None, Ask, Sending, Failed };
struct ClearPlate {
  ClearStep step;
  uint32_t atMs;  // when this step began
  ClearPlate() : step(ClearStep::None), atMs(0) {}
};
static const uint32_t kClearGuardMs = 600UL;   // a double tap on the card must not land on Clear plate
static const uint32_t kClearIdleMs = 60000UL;  // a question or a refusal nobody touches closes
inline bool clearShown(const ClearPlate& c) { return c.step != ClearStep::None; }
inline void clearAsk(ClearPlate& c, uint32_t now) {
  if (c.step == ClearStep::Sending) return;
  c.step = ClearStep::Ask;
  c.atMs = now;
}
// A tap on one of its buttons; true when the request is to be sent now.
inline bool clearTap(ClearPlate& c, bool confirm, uint32_t now, bool waits) {
  if (c.step == ClearStep::None || c.step == ClearStep::Sending) return false;
  if (c.step == ClearStep::Ask && confirm && now - c.atMs < kClearGuardMs) return false;
  const bool send = c.step == ClearStep::Ask && confirm && waits;
  c.step = send ? ClearStep::Sending : ClearStep::None;
  c.atMs = now;
  return send;
}
inline void clearDone(ClearPlate& c, uint32_t now, bool ok) {
  if (c.step != ClearStep::Sending) return;
  c.step = ok ? ClearStep::None : ClearStep::Failed;
  c.atMs = now;
}
// Every frame; true when it closed by itself.
inline bool clearTick(ClearPlate& c, uint32_t now, bool waits) {
  const bool stale = c.step == ClearStep::Ask && !waits;
  const bool idle = (c.step == ClearStep::Ask || c.step == ClearStep::Failed) && now - c.atMs >= kClearIdleMs;
  if (!stale && !idle) return false;
  c.step = ClearStep::None;
  return true;
}
// Leaving the page closes it; true when a request is on its way, whose answer then comes as a message.
inline bool clearLeave(ClearPlate& c) {
  const bool sending = c.step == ClearStep::Sending;
  c.step = ClearStep::None;
  return sending;
}

// ---------------------------------------------------------------------------
// 12.4.2: Local AI tab overlays. Ask: the header with Done in the chip's place,
// three question buttons, the answer card under them, the tab bar. Latest
// image: the picture over the whole screen with a caption strip; a tap closes.
// ---------------------------------------------------------------------------

// 12.6: six questions, two rows of three.
static const uint8_t kAskCount = 6;
static const uint8_t kAskColumns = 3;
static const int kAskButtonH = 44;
inline Rect askDoneRect(Screen s) { return more::chipRect(s); }
inline Rect askDoneTouch(Screen s) { return makeRect(s.w - 124, 0, 124, more::kHeaderH); }
inline Rect askButtonRect(Screen s, uint8_t i) {
  const int gap = 8, w = (s.w - 2 * more::kMarginX - gap * (kAskColumns - 1)) / kAskColumns;
  const int col = i % kAskColumns, row = i / kAskColumns;
  return makeRect(more::kMarginX + col * (w + gap), more::kHeaderH + 6 + row * (kAskButtonH + 6), w, kAskButtonH);
}
inline Rect askAnswerRect(Screen s) {
  const int top = askButtonRect(s, kAskCount - 1).bottom() + 8;
  return makeRect(more::kMarginX, top, s.w - 2 * more::kMarginX, s.h - more::kTabH - 6 - top);
}

// 12.6: a message from Local AI, over the header: a tap does its action.
inline Rect bannerRect(Screen s) { return makeRect(more::kMarginX, 4, s.w - 2 * more::kMarginX, 56); }

// 12.6: Approvals: the header with Done, up to four rows, each with Approve and Reject when Local AI allows it here,
// and a status line under them.
static const uint8_t kApprovalRows = 4;
inline Rect approvalRowRect(Screen s, uint8_t i) { return makeRect(more::kMarginX, more::kHeaderH + 4 + i * 48, s.w - 2 * more::kMarginX, 48); }
inline Rect approvalRejectRect(Screen s, uint8_t i) { const Rect r = approvalRowRect(s, i); return makeRect(r.right() - 92, r.y + 2, 88, 44); }
inline Rect approvalApproveRect(Screen s, uint8_t i) { const Rect r = approvalRowRect(s, i); return makeRect(r.right() - 92 - 8 - 100, r.y + 2, 100, 44); }
// 12.7: pairing: the code and what to do on one side, a keypad (1-9, delete, 0, Pair) on the other (under it in
// portrait).
// 31 Oct 2026: landscape keeps keys 46 tall, rows 6 apart; portrait's are 44 tall, rows 4 apart (the most that fits),
// so its panel keeps two status lines under the Pi Hub / Local AI choice.
static const uint8_t kPairKeys = 12;
static const int kPairKeyW = 76, kPairKeyGapX = 6;
inline int pairKeyH(Screen s) { return s.landscape() ? 46 : 44; }
inline int pairKeyGapY(Screen s) { return s.landscape() ? 6 : 4; }
inline Rect pairKeypadArea(Screen s) {
  const int w = 3 * kPairKeyW + 2 * kPairKeyGapX, h = 4 * pairKeyH(s) + 3 * pairKeyGapY(s);
  if (s.landscape()) return makeRect(s.w - more::kMarginX - w, more::kHeaderH + 8, w, h);
  return makeRect((s.w - w) / 2, s.h - more::kTabH - 8 - h, w, h);
}
inline Rect pairKeyRect(Screen s, uint8_t i) {
  const Rect a = pairKeypadArea(s);
  return makeRect(a.x + (i % 3) * (kPairKeyW + kPairKeyGapX), a.y + (i / 3) * (pairKeyH(s) + pairKeyGapY(s)), kPairKeyW, pairKeyH(s));
}
// 31 Oct 2026: which service to pair with: two choices (0 Pi Hub, 1 Local AI) side by side over the info panel's
// width, above it; the info panel starts under them.
static const uint8_t kPairChoices = 2;
static const int kPairChoiceH = 44;
inline Rect pairChoiceRect(Screen s, uint8_t i) {
  const Rect a = pairKeypadArea(s);
  const int gap = 6, w = s.landscape() ? a.x - 12 - more::kMarginX : s.w - 2 * more::kMarginX, cw = (w - gap) / 2;
  return makeRect(more::kMarginX + i * (cw + gap), more::kHeaderH + 8, cw, kPairChoiceH);
}
inline Rect pairInfoRect(Screen s) {
  const Rect a = pairKeypadArea(s);
  const int top = more::kHeaderH + 8 + kPairChoiceH + 6;
  if (s.landscape()) return makeRect(more::kMarginX, top, a.x - 12 - more::kMarginX, s.h - more::kTabH - 8 - top);
  return makeRect(more::kMarginX, top, s.w - 2 * more::kMarginX, a.y - 8 - top);
}
// 31 Oct 2026: the info panel's insides, all from pairInfoRect: the steps (three lines where the panel is tall, two
// where not), the six code boxes, then the status lines down to the panel's bottom (at most three).
static const int kPairLineH = 18, kPairBoxH = 40;
inline uint8_t pairStepLines(Screen s) { return pairInfoRect(s).h >= 140 ? 3 : 2; }
inline int pairStepsY(Screen s) { return pairInfoRect(s).y + 2; }
inline int pairBoxesY(Screen s) { return pairStepsY(s) + pairStepLines(s) * kPairLineH + 2; }
inline Rect pairStatusRect(Screen s) {
  const Rect a = pairInfoRect(s);
  const int top = pairBoxesY(s) + kPairBoxH + 4;
  return makeRect(a.x, top, a.w, a.bottom() - top);
}
inline uint8_t pairStatusLines(Screen s) {
  const int rows = pairStatusRect(s).h / kPairLineH;
  return (uint8_t)(rows < 1 ? 1 : rows > 3 ? 3 : rows);
}

inline Rect approvalStatusRect(Screen s) {
  const int top = approvalRowRect(s, kApprovalRows - 1).bottom() + 2;
  return makeRect(more::kMarginX, top, s.w - 2 * more::kMarginX, s.h - more::kTabH - top);
}
static const int16_t kImageCaptionH = 30;
inline Rect imageArea(Screen s) { return makeRect(0, 0, s.w, s.h - kImageCaptionH); }
inline Rect imageCaption(Screen s) { return makeRect(0, s.h - kImageCaptionH, s.w, kImageCaptionH); }

// ---------------------------------------------------------------------------
// Clock text for "done at" (ETA): minutes from now in local time.
// ---------------------------------------------------------------------------

// Formats hour/minute as "6:42 PM" or "18:42". Returns `out`.
inline char* clockText(char* out, size_t len, int hour, int minute, bool use24h) {
  if (!out || len < 6) return out;
  hour = ((hour % 24) + 24) % 24;
  minute = ((minute % 60) + 60) % 60;
  int h = hour;
  const char* suffix = "";
  if (!use24h) {
    suffix = hour < 12 ? " AM" : " PM";
    h = hour % 12;
    if (h == 0) h = 12;
  }
  size_t o = 0;
  if (use24h || h >= 10) out[o++] = static_cast<char>('0' + h / 10);
  out[o++] = static_cast<char>('0' + h % 10);
  out[o++] = ':';
  out[o++] = static_cast<char>('0' + minute / 10);
  out[o++] = static_cast<char>('0' + minute % 10);
  for (const char* p = suffix; *p && o + 1 < len; ++p) out[o++] = *p;
  out[o < len ? o : len - 1] = '\0';
  return out;
}

// ---------------------------------------------------------------------------
// Calm idle screen (12.3.3): a large clock, the date, one status line and
// "Tap anywhere to wake". No header, no tab bar, nothing else to tap.
// ---------------------------------------------------------------------------

struct CalmLayout {
  Rect clock;   // the time, centred
  Rect date;    // the date in the saved format
  Rect status;  // one status line on a card surface
  Rect ai;      // 12.3.10: one Local AI card under it, when there are cards (empty otherwise)
  Rect hint;    // "Tap anywhere to wake", where the tab bar would be
};

static const int16_t kCalmRowH = 44;  // the calm screen's status lines are cards, not rows
static const int16_t kCalmClockH = 96;
static const int16_t kCalmDateH = 32;
static const int16_t kCalmGapWithAi = 10;
static const int16_t kCalmAiGap = 6;
static const int16_t kCalmGap = 20;

// withAi (12.3.10): room for one Local AI card under the status line; the gaps shrink so the clock stays clear of
// the top edge. Without cards the screen is exactly as before.
inline CalmLayout calmLayout(Screen s, bool withAi = false) {
  CalmLayout c;
  c.hint = more::tabBand(s);
  const int gap = withAi ? kCalmGapWithAi : kCalmGap;
  const int total = kCalmClockH + kCalmDateH + gap + kCalmRowH + (withAi ? kCalmAiGap + kCalmRowH : 0);
  const int top = (c.hint.y - total) / 2;
  const int margin = 16;
  c.clock = makeRect(margin, top, s.w - 2 * margin, kCalmClockH);
  c.date = makeRect(margin, top + kCalmClockH, s.w - 2 * margin, kCalmDateH);
  const int statusW = s.landscape() ? 384 : s.w - 2 * margin;
  c.status = makeRect((s.w - statusW) / 2, c.date.bottom() + gap, statusW, kCalmRowH);
  c.ai = withAi ? makeRect(c.status.x, c.status.bottom() + kCalmAiGap, statusW, kCalmRowH) : makeRect(0, 0, 0, 0);
  return c;
}

// The calm screen's only target is the whole screen, and a tap on it only
// wakes the display: it never reaches the tab bar or a Home control.
inline Hit calmHitTest(Screen s, int x, int y) {
  if (x < 0 || y < 0 || x >= s.w || y >= s.h) return makeHit(HitKind::None, 0, Part::Whole);
  return makeHit(HitKind::Wake, 0, Part::Whole);
}

// Date in the saved format (netSettings.dateFormat, 0-5), after the weekday:
// "Sunday · 10/18/2026". `month` is 1-12, `wday` 0 (Sunday) - 6.
inline char* dateText(char* out, size_t len, int year, int month, int day, int wday, uint8_t format) {
  static const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  static const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (!out || !len) return out;
  const char* wd = kDays[((wday % 7) + 7) % 7];
  const char* mon = kMonths[((month - 1) % 12 + 12) % 12];
  switch (format % 6U) {
    case 1: snprintf(out, len, "%s · %02d-%02d-%04d", wd, day, month, year); break;
    case 2: snprintf(out, len, "%s · %02d/%02d/%04d", wd, month, day, year); break;
    case 3: snprintf(out, len, "%s · %04d-%02d-%02d", wd, year, month, day); break;
    case 4: snprintf(out, len, "%s · %d %s %04d", wd, day, mon, year); break;
    case 5: snprintf(out, len, "%s · %s %d, %04d", wd, mon, day, year); break;
    default: snprintf(out, len, "%s · %02d.%02d.%04d", wd, day, month, year); break;
  }
  return out;
}

// What the calm status line says. A print comes first, then the workshop
// timer, then the printer.
enum class CalmState : uint8_t { NoPrinter, Offline, Attention, Idle, Finished, Printing, Paused, TimerRunning, TimerDone,
                                 NoReadings, Unknown };

struct CalmStatus {
  CalmState state;
  uint8_t percent;        // Printing, Paused
  const char* doneAt;     // Printing: clock time ("6:42 PM"), or empty when unknown
  uint32_t timerSeconds;  // TimerRunning
};

// ---------------------------------------------------------------------------
// Honest readings (12.9.1)
// ---------------------------------------------------------------------------
// A connected printer is not the same as a printer the display has heard from. These say only what the printer's
// recent report backs: a missing temperature is "--", never 0°; "Ready" needs a recent report that says idle; and an
// AMS tray's amount is the printer's own estimate or "amount unknown", never an assumed 1000 g spool.

// "26°", "150° / 220°" while heating (withTarget), or "--" with no recent report.
inline char* temperatureText(char* out, size_t len, bool fresh, float now, float want, bool withTarget) {
  if (!out || !len) return out;
  if (!fresh) snprintf(out, len, "--");
  else if (withTarget && want > 1.0f && fabsf(want - now) >= 2.0f) snprintf(out, len, "%.0f° / %.0f°", now, want);
  else snprintf(out, len, "%.0f°", now);
  return out;
}

// What a connected printer that isn't printing is called.
enum class PrinterWord : uint8_t { Ready, NoReadings, Unknown };

inline PrinterWord idlePrinterWord(bool freshReadings, bool stateKnown) {
  if (!freshReadings) return PrinterWord::NoReadings;
  return stateKnown ? PrinterWord::Ready : PrinterWord::Unknown;
}

inline const char* printerWordText(PrinterWord word) {
  switch (word) {
    case PrinterWord::NoReadings: return "No readings";
    case PrinterWord::Unknown: return "Unknown";
    case PrinterWord::Ready:
    default: return "Ready";
  }
}

// Why there are no readings: never heard from, or how long since the last report (rounded down).
inline char* readingsAgeText(char* out, size_t len, bool everRead, unsigned long ageSeconds) {
  if (!out || !len) return out;
  if (!everRead) { snprintf(out, len, "Waiting for the printer's first report"); return out; }
  if (ageSeconds >= 2UL * 86400UL) snprintf(out, len, "No report from the printer for %lu days", ageSeconds / 86400UL);
  else if (ageSeconds >= 3600UL) snprintf(out, len, "No report from the printer for %lu h", ageSeconds / 3600UL);
  else snprintf(out, len, "No report from the printer for %lu min", ageSeconds / 60UL > 0 ? ageSeconds / 60UL : 1UL);
  return out;
}

// An AMS tray's row value: "Empty", "PLA · 65% left" (the printer's estimate), or "PLA · amount unknown".
inline char* trayAmountText(char* out, size_t len, const char* type, bool present, int remain) {
  if (!out || !len) return out;
  const char* name = type && type[0] ? type : "Filament";
  if (!present) snprintf(out, len, "Empty");
  else if (remain >= 0) snprintf(out, len, "%s · %d%% left", name, remain > 100 ? 100 : remain);
  else snprintf(out, len, "%s · amount unknown", name);
  return out;
}

inline char* calmStatusText(char* out, size_t len, const CalmStatus& c) {
  if (!out || !len) return out;
  const unsigned pct = c.percent > 100 ? 100U : c.percent;
  switch (c.state) {
    case CalmState::Printing:
      if (c.doneAt && c.doneAt[0]) snprintf(out, len, "Printing %u%% · done %s", pct, c.doneAt);
      else snprintf(out, len, "Printing %u%%", pct);
      break;
    case CalmState::Paused: snprintf(out, len, "Paused at %u%%", pct); break;
    case CalmState::TimerRunning: {
      const unsigned long t = c.timerSeconds, h = t / 3600UL, m = (t % 3600UL) / 60UL, sec = t % 60UL;
      if (h) snprintf(out, len, "Timer %lu:%02lu:%02lu left", h, m, sec);
      else snprintf(out, len, "Timer %lu:%02lu left", m, sec);
      break;
    }
    case CalmState::TimerDone: snprintf(out, len, "Timer done"); break;
    case CalmState::Attention: snprintf(out, len, "Printer needs attention"); break;
    case CalmState::Offline: snprintf(out, len, "Printer offline"); break;
    case CalmState::NoPrinter: snprintf(out, len, "No printer set up"); break;
    case CalmState::Finished: snprintf(out, len, "Print finished"); break;
    case CalmState::NoReadings: snprintf(out, len, "No printer readings"); break;
    case CalmState::Unknown: snprintf(out, len, "Printer state unknown"); break;
    case CalmState::Idle:
    default: snprintf(out, len, "Printer idle"); break;
  }
  return out;
}

}  // namespace tabs
}  // namespace ui
}  // namespace workshop
