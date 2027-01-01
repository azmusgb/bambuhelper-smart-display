// Host smoke test for firmware/platform/localai/workshop_localai_feed_core.hpp (Workshop OS 12.3.10): backoff,
// freshness, rotation, which cards the calm screen shows, and what settings are accepted.
#include "../firmware/platform/localai/workshop_localai_feed_core.hpp"

#include <cstdio>
#include <cstring>
#include <string>

using namespace workshop::localai;
static int failures = 0, checks = 0;
#define CHECK(c, what) do { ++checks; if (!(c)) { ++failures; std::printf("FAIL %s\n", what); } } while (0)

// Whole UTF-8 characters only: no lead byte without all its continuation bytes, no stray continuation byte.
static bool validUtf8(const char* s) {
  const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
  while (*p) {
    const unsigned char c = *p;
    const int n = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
    if (n < 0) return false;
    ++p;
    for (int k = 0; k < n; ++k, ++p)
      if ((*p & 0xC0) != 0x80) return false;
  }
  return true;
}

static Need need(const char* id, Tone tone, const char* title) {
  Need n{};
  setNeed(n, id, tone, title, "", "pi");
  return n;
}

// 26 Oct 2026: the feed's `needs` (Pi Hub's one list) and the Print lab cards.
static void checkNeedsAndLab() {
  {  // home_top_two_in_order: Pi Hub's order, as sent (it already ranks bad > attention > warn)
    const Need n[3] = {need("pi:disk", Tone::Bad, "Disk full"), need("printer:plate", Tone::Warning, "Clear the plate"),
                       need("localai:approval:7", Tone::Attention, "Approve the update")};
    int8_t out[2] = {9, 9};
    bool fromNeeds = false;
    uint8_t others = 9;
    CHECK(homeSummaryTop(n, 3, true, nullptr, 0, out, fromNeeds, others) == 2 && out[0] == 0 && out[1] == 1 && fromNeeds,
          "home_top_two_in_order: the first two needs, in Pi Hub's order");
    CHECK(others == 1, "home_top_two_in_order: one more");
    CHECK(homeSummaryTop(n, 3, true, nullptr, 0, out, fromNeeds, others, nullptr, 9) == 2 && others == 7,
          "home_more_counts_pi_hub: \"+N more\" counts Pi Hub's whole list (needsCount), not the six sent");
    CHECK(homeSummaryTop(n, 3, true, nullptr, 0, out, fromNeeds, others, nullptr, 2) == 2 && others == 1,
          "home_more_counts_pi_hub: a count below what was sent counts what was sent");
  }
  {  // home_top_falls_back_to_cards: no needs (Pi Hub not answering) -> cards, ranked bad > attention > warning > busy > ok
    Card c[5] = {};
    c[0].tone = Tone::Ok; c[1].tone = Tone::Warning; c[2].tone = Tone::Busy; c[3].tone = Tone::Attention; c[4].tone = Tone::Info;
    int8_t out[2] = {9, 9};
    bool fromNeeds = true;
    uint8_t others = 9;
    CHECK(homeSummaryTop(nullptr, 0, false, c, 5, out, fromNeeds, others) == 2 && out[0] == 3 && out[1] == 1 && !fromNeeds && others == 0,
          "home_top_falls_back_to_cards: attention, then the warning");
    c[2].tone = Tone::Bad;
    CHECK(homeSummaryTop(nullptr, 0, false, c, 5, out, fromNeeds, others) == 2 && out[0] == 2 && out[1] == 3 && others == 1,
          "home_top_falls_back_to_cards: bad first; the warning left over is one more");
    c[1].tone = Tone::Info; c[2].tone = Tone::Busy; c[3].tone = Tone::Info;
    CHECK(homeSummaryTop(nullptr, 0, false, c, 5, out, fromNeeds, others) == 1 && out[0] == 2 && out[1] == -1 && others == 0,
          "home_top_falls_back_to_cards: work under way beats All clear, and All clear is never a second row");
    c[2].tone = Tone::Info;
    CHECK(homeSummaryTop(nullptr, 0, false, c, 5, out, fromNeeds, others) == 1 && out[0] == 0 && out[1] == -1,
          "home_top_falls_back_to_cards: nothing wrong: All clear");
    c[0].tone = Tone::Info;
    CHECK(homeSummaryTop(nullptr, 0, false, c, 5, out, fromNeeds, others) == 0 && out[0] == -1 && out[1] == -1,
          "home_top_falls_back_to_cards: information only: nothing");
    CHECK(homeSummaryTop(nullptr, 0, false, nullptr, 0, out, fromNeeds, others) == 0 && out[0] == -1 && !fromNeeds, "no needs, no cards");
    // needs_present_but_empty: Pi Hub answered and nothing needs you: All clear, never Local AI's cards instead.
    c[0].tone = Tone::Attention; c[1].tone = Tone::Warning;
    CHECK(homeSummaryTop(nullptr, 0, true, c, 5, out, fromNeeds, others) == 0 && out[0] == -1 && out[1] == -1 && fromNeeds && others == 0,
          "needs_present_but_empty: Pi Hub's empty list wins over the cards");
    const Need none[1] = {};
    CHECK(homeSummaryTop(none, 0, true, c, 5, out, fromNeeds, others) == 0 && fromNeeds, "needs_present_but_empty: an empty array too");
    CHECK(homeSummaryTop(none, 0, false, c, 5, out, fromNeeds, others) == 2 && out[0] == 0 && !fromNeeds,
          "needs absent (Pi Hub not answering): the cards");
  }
  {  // others_counts_the_rest
    Need n[kMaxNeeds];
    for (uint8_t i = 0; i < kMaxNeeds; ++i) n[i] = need("pi:x", Tone::Warning, "Something");
    int8_t out[2];
    bool fromNeeds = false;
    uint8_t others = 0;
    CHECK(homeSummaryTop(n, kMaxNeeds, true, nullptr, 0, out, fromNeeds, others) == 2 && others == kMaxNeeds - 2, "others_counts_the_rest: six needs, +4 more");
    CHECK(homeSummaryTop(n, 1, true, nullptr, 0, out, fromNeeds, others) == 1 && out[0] == 0 && out[1] == -1 && others == 0, "others_counts_the_rest: one need, no second row");
    Card c[4] = {};
    c[0].tone = Tone::Attention; c[1].tone = Tone::Warning; c[2].tone = Tone::Warning; c[3].tone = Tone::Busy;
    CHECK(homeSummaryTop(n, 0, false, c, 4, out, fromNeeds, others) == 2 && out[0] == 0 && out[1] == 1 && others == 1,
          "others_counts_the_rest: cards: the problems not shown");
  }
  {  // needs_utf8_cut: six needs with long UTF-8 titles and details; each copy ends on a character boundary
    struct Guarded { Need n[kMaxNeeds]; unsigned char tail[8]; } g;
    memset(&g, 0, sizeof(g));
    memset(g.tail, 0xA5, sizeof(g.tail));
    char title[128] = "", detail[512] = "", id[80] = "";
    for (int i = 0; i < 24; ++i) strcat(title, "\xC3\xA9");          // 24 x "e acute": 48 bytes
    strcat(title, "\xE2\x80\xA6");                                   // and the cut mark
    for (int i = 0; i < 90; ++i) strcat(detail, "\xF0\x9F\x94\xA5");  // 90 x a 4-byte emoji: 360 bytes
    for (int i = 0; i < 70; ++i) strcat(id, "a");
    for (uint8_t i = 0; i < kMaxNeeds; ++i) setNeed(g.n[i], id, toneFrom("bad"), title, detail, "localai-long-source");
    bool ok = true;
    for (uint8_t i = 0; i < kMaxNeeds; ++i) {
      ok = ok && strlen(g.n[i].title) < sizeof(g.n[i].title) && validUtf8(g.n[i].title);
      ok = ok && strlen(g.n[i].detail) < sizeof(g.n[i].detail) && validUtf8(g.n[i].detail);
      ok = ok && strlen(g.n[i].id) < sizeof(g.n[i].id) && strlen(g.n[i].source) < sizeof(g.n[i].source);
      ok = ok && g.n[i].tone == Tone::Bad;
    }
    CHECK(ok, "needs_utf8_cut: every field fits and is whole UTF-8");
    CHECK(strlen(g.n[0].title) == 42 && strlen(g.n[0].detail) == 160, "needs_utf8_cut: as many whole characters as fit");
    bool tail = true;
    for (size_t i = 0; i < sizeof(g.tail); ++i) tail = tail && g.tail[i] == 0xA5;
    CHECK(tail, "needs_utf8_cut: nothing written past the list");
    char small[4];
    copyUtf8(small, sizeof(small), "ab\xC3\xA9");
    CHECK(!strcmp(small, "ab"), "needs_utf8_cut: a 2-byte character that does not fit is left out whole");
    copyUtf8(small, sizeof(small), "abc");
    CHECK(!strcmp(small, "abc"), "needs_utf8_cut: ASCII fills the buffer");
    copyUtf8(small, sizeof(small), nullptr);
    CHECK(!small[0], "needs_utf8_cut: nothing in, nothing out");
    CHECK(toneFrom("warn") == Tone::Warning && toneFrom("warning") == Tone::Warning, "Pi Hub's warn is a warning");
  }
  {  // lab_card_takes_printing_extra_row
    CHECK(shownKind("lab"), "lab cards are shown");
    Card c[3] = {};
    strcpy(c[0].kind, "needs"); c[0].tone = Tone::Attention;
    strcpy(c[1].kind, "lab"); c[1].tone = Tone::Attention; strcpy(c[1].ask, "lab-judge"); strcpy(c[1].run, "PR-021-01");
    strcpy(c[2].kind, "lab"); c[2].tone = Tone::Busy; strcpy(c[2].title, "Lab \xC2\xB7 E-021");
    CHECK(sizeof(c[1].run) >= 16 && !strcmp(c[1].run, "PR-021-01") && !strcmp(c[1].ask, "lab-judge"), "the judge card keeps its run and ask");
    CHECK(printingExtraIndex(c, 3) == 2, "lab_card_takes_printing_extra_row: the busy lab card");
    c[2].tone = Tone::Ok;
    CHECK(printingExtraIndex(c, 3) == -1, "lab_card_takes_printing_extra_row: no busy lab card, no lab row");
    CHECK(printingExtraIndex(c, 0) == -1 && printingExtraIndex(nullptr, 3) == -1, "no cards, no lab row");
    strcpy(c[1].id, "judge-PR-021-01");
    CHECK(isJudgeCard(c[1]) && !isJudgeCard(c[0]) && !isJudgeCard(c[2]), "the judge card is the lab card that asks lab-judge for a run");
    c[1].run[0] = 0;
    CHECK(!isJudgeCard(c[1]), "no run, no Judge it");
  }
  {  // later_hides_judge_card: Later hides the judge card on this display for 2 h; the rest of the list moves up
    const Need n[4] = {need("pi:disk", Tone::Bad, "Disk full"), need("localai:judge-PR-021-01", Tone::Attention, "Judge E-021"),
                       need("printer:plate", Tone::Warning, "Clear the plate"), need("localai:needs-2", Tone::Attention, "Approve")};
    int8_t out[2] = {9, 9};
    bool fromNeeds = false;
    uint8_t others = 9;
    CHECK(homeSummaryTop(n, 4, true, nullptr, 0, out, fromNeeds, others, "judge-PR-021-01") == 2 && out[0] == 0 && out[1] == 2 && others == 1,
          "later_hides_judge_card: Pi Hub's list without the judge item, in its order");
    CHECK(homeSummaryTop(n, 4, true, nullptr, 0, out, fromNeeds, others, "") == 2 && out[1] == 1 && others == 2 &&
              homeSummaryTop(n, 4, true, nullptr, 0, out, fromNeeds, others, nullptr) == 2 && out[1] == 1,
          "later_hides_judge_card: nothing hidden, nothing changes");
    CHECK(homeSummaryTop(n + 1, 1, true, nullptr, 0, out, fromNeeds, others, "judge-PR-021-01") == 0 && fromNeeds && out[0] == -1,
          "later_hides_judge_card: only the judge item: All clear here");
    Card c[3] = {};
    c[0].tone = Tone::Attention; strcpy(c[0].id, "judge-PR-021-01");
    c[1].tone = Tone::Warning; strcpy(c[1].id, "watch-1");
    c[2].tone = Tone::Busy;
    CHECK(homeSummaryTop(nullptr, 0, false, c, 3, out, fromNeeds, others, "judge-PR-021-01") == 2 && out[0] == 1 && out[1] == 2 && others == 0,
          "later_hides_judge_card: the cards without it");
    // The calm screen's rotation skips it too: shown position k is card calmIndex(k, hidden).
    CHECK(calmIndex(0, 1) == 0 && calmIndex(1, 1) == 2 && calmIndex(2, 1) == 3 && calmIndex(0, 0) == 1 && calmIndex(3, -1) == 3,
          "later_hides_judge_card: the calm rotation steps over the hidden card");
  }
}

static Card card(const char* kind) {
  Card c{};
  copyUtf8(c.kind, sizeof(c.kind), kind);
  return c;
}

// 31 Oct 2026: a fixture beside this source file (tests/fixtures/<name>), so the smoke runs from any directory when
// built with the source's full path (as the validator does).
static std::string fixturePath(const char* name) {
  const std::string self = __FILE__;
  const size_t slash = self.find_last_of("/\\");
  return (slash == std::string::npos ? std::string(".") : self.substr(0, slash)) + "/fixtures/" + name;
}

// The `"kind"` values of a fixture's `cards` array, in order (a plain scan: no JSON library on the host). Stops at the
// next top-level key, so `needs` and `images` (which have no kind) are never read. false when the file can't be read
// (31 Oct 2026: then it says so, apart from a mismatch).
static bool fixtureKinds(const std::string& path, std::string kinds[], size_t max, size_t& n) {
  n = 0;
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) { std::printf("FAIL cannot read %s\n", path.c_str()); return false; }
  std::string body;
  char buf[1024];
  size_t got;
  while ((got = std::fread(buf, 1, sizeof(buf), f)) > 0) body.append(buf, got);
  std::fclose(f);
  const size_t start = body.find("\"cards\": [");
  const size_t end = body.find("\n  \"needs\":", start);
  if (start == std::string::npos || end == std::string::npos) return false;
  for (size_t at = body.find("\"kind\": \"", start); at != std::string::npos && at < end;
       at = body.find("\"kind\": \"", at + 1)) {
    const size_t from = at + 9, to = body.find('"', from);
    if (to == std::string::npos || n >= max) return false;
    kinds[n++] = body.substr(from, to - from);
  }
  return true;
}

// 31 Oct 2026: idle Home's rows as drawn (homeTop): picked where the feed lives, so the UI never copies the snapshot.
static void checkHomeTop() {
  HomeTop t;
  const Need n[3] = {need("pi:disk", Tone::Bad, "Disk full"), need("localai:watch-1", Tone::Attention, "Watch it"),
                     need("printer:plate", Tone::Warning, "Clear the plate")};
  Card c[3] = {};
  copyUtf8(c[0].kind, sizeof(c[0].kind), "weather");
  copyUtf8(c[1].kind, sizeof(c[1].kind), "watch"); copyUtf8(c[1].id, sizeof(c[1].id), "watch-1"); c[1].tone = Tone::Attention;
  copyUtf8(c[2].kind, sizeof(c[2].kind), "running"); c[2].tone = Tone::Busy;
  homeTop(n, 3, true, c, 3, nullptr, 5, t);
  CHECK(t.rows == 2 && t.fromNeeds && t.others == 3, "home_top: Pi Hub's first two, +3 more (needsCount 5)");
  CHECK(!strcmp(t.row[0].kind, "needs") && !strcmp(t.row[0].title, "Disk full") && !strcmp(t.row[0].id, "pi:disk") &&
        t.row[0].tone == Tone::Bad && t.row[0].percent == 255 && t.card[0] == -1, "home_top: a need becomes a needs row, no card");
  CHECK(t.card[1] == 1 && !strcmp(t.row[1].title, "Watch it"), "home_top: localai:<id> opens the tab at that card");
  homeTop(n, 3, true, c, 3, "watch-1", 0, t);
  CHECK(t.rows == 2 && !strcmp(t.row[1].id, "printer:plate") && t.card[1] == -1, "home_top: Later hides the judge item");
  homeTop(nullptr, 0, false, c, 3, nullptr, 0, t);
  CHECK(t.rows == 2 && !t.fromNeeds && t.card[0] == 1 && t.card[1] == 2 && !strcmp(t.row[0].kind, "watch"), "home_top: cards, best first");
  homeTop(n, 0, true, c, 3, nullptr, 0, t);
  CHECK(t.rows == 0 && t.fromNeeds && t.card[0] == -1 && t.card[1] == -1 && !t.row[0].kind[0] && !t.row[1].kind[0],
        "home_top: an empty list leaves both rows empty (All clear is the UI's)");
}

// 31 Dec 2026: Pi Hub said "No picture from the printer camera" while this display's own Camera page showed one. A warning
// this display has just disproved is left out here, and nowhere else; every other warning opens a sheet that says it in
// full, with the button that does something about it.
static void checkWarnings() {
  // The sheet that says a warning in full needs its whole title: 26 characters here, up to 40 from Pi Hub.
  const Need blind = need("pi:Failure detection", Tone::Attention, "Failure detection is blind");
  CHECK(!strcmp(blind.title, "Failure detection is blind"), "a warning's title is kept whole");
  const char* longest = "A warning whose title is forty letters..";
  CHECK(strlen(longest) == 40 && !strcmp(need("pi:x", Tone::Warning, longest).title, longest), "up to 40 characters");
  const char* cam = "pi:Printer camera";  // as Pi Hub sends it: "pi:" and the record's name (hub/needs.py, _hub_item)
  Need n[3] = {need(cam, Tone::Warning, "Printer camera"), need("pi:source:hms:0300-0200", Tone::Bad, "Nozzle clogged"),
               need("pi:lab:print-lab:E-021", Tone::Attention, "E-021: Judge the print")};
  setNeed(n[0], cam, Tone::Warning, n[0].title, "Neither camera bridge has a picture.", "Pi Hub");
  CHECK(isCameraNeed(n[0].id) && isCameraNeed(cam) && !isCameraNeed(n[1].id) && !isCameraNeed("pi:Printer") && !isCameraNeed("pi:Printer camera 2") && !isCameraNeed(nullptr),
        "the camera's warning, by its id");

  HomeTop t;
  homeTop(n, 3, true, nullptr, 0, nullptr, 3, t);
  CHECK(t.rows == 2 && !strcmp(t.row[0].title, "No camera picture") && t.others == 1, "the camera's warning in words that fit the row");
  CHECK(!strcmp(t.row[0].text, "Neither camera bridge has a picture."), "and its cause as sent");
  // The title says there is no picture, so its words start at the cause (31 Dec 2026: the cause was cut off).
  const char* said = "No picture from the printer camera. LAN Only Liveview is off on the printer, and the Mac bridge has no picture.";
  setNeed(n[0], cam, Tone::Warning, "Printer camera", said, "Pi Hub");
  CHECK(!strcmp(n[0].detail, said), "a warning's words are kept whole");
  homeTop(n, 3, true, nullptr, 0, nullptr, 3, t);
  CHECK(!strcmp(t.row[0].text, "LAN Only Liveview is off on the printer, and the Mac bridge has no picture."), "Home's row starts at the cause");
  setNeed(n[2], "pi:lab:print-lab:E-021", Tone::Attention, "E-021: Judge the print", "No picture from the printer camera. Look at the print.", "Print lab");
  CHECK(!strcmp(needWords(n[2]), "No picture from the printer camera. Look at the print."), "only the camera's warning is shortened");
  setNeed(n[0], cam, Tone::Warning, "Printer camera", "No picture from the printer camera.", "Pi Hub");
  CHECK(!strcmp(needWords(n[0]), "No picture from the printer camera."), "with no cause it says what it was sent");
  char words[kDetailLen];
  std::string longest160(159, 'a');
  longest160 += '.';
  setNeed(n[1], "pi:source:hms:0300-0200", Tone::Bad, "Nozzle clogged", longest160.c_str(), "Pi Hub");
  needDetail(n, 3, n[1].id, words, sizeof(words));
  CHECK(longest160 == words, "the sheet gets up to 160 characters");
  // Home's two lines can hold all of a row's text, so a text the row had to cut says so.
  std::string many;
  while (many.size() < 150) many += "seven77 ";
  many += "end.";
  setNeed(n[1], "pi:source:hms:0300-0200", Tone::Bad, "Nozzle clogged", many.c_str(), "Pi Hub");
  homeTop(n, 3, true, nullptr, 0, nullptr, 3, t);
  const std::string row = t.row[1].text;
  CHECK(row.size() > 90 && row.size() < sizeof(t.row[1].text) && row.compare(row.size() - 10, 10, "seven77\xE2\x80\xA6") == 0,
        "a text longer than a row ends at a word, with an ellipsis");
  needDetail(n, 3, "pi:gone", words, sizeof(words));
  CHECK(!words[0], "nothing for a warning that went away");
  needDetail(n, 3, "", words, sizeof(words));
  CHECK(!words[0], "nor for a card without an id");
  homeTop(n, 3, true, nullptr, 0, nullptr, 3, t, true);
  CHECK(t.rows == 2 && !strcmp(t.row[0].title, "Nozzle clogged") && !strcmp(t.row[1].id, "pi:lab:print-lab:E-021") && t.others == 0,
        "this display has a picture: the warning is left out and not counted");
  homeTop(n, 1, true, nullptr, 0, nullptr, 4, t, true);
  CHECK(t.rows == 0 && t.fromNeeds && t.others == 3, "the ones Pi Hub didn't send still count");
  int8_t out[2];
  bool fromNeeds = false;
  uint8_t others = 9;
  CHECK(homeSummaryTop(n, 3, true, nullptr, 0, out, fromNeeds, others, nullptr, 0, true) == 2 && out[0] == 1 && out[1] == 2 && others == 0,
        "the same choice for the list");

  // A print to judge opens its sheet from Home: Pi Hub names the run in the need's id, the card carries it.
  Card lab[2] = {card("weather"), card("lab")};
  copyUtf8(lab[1].ask, sizeof(lab[1].ask), "lab-judge");
  copyUtf8(lab[1].run, sizeof(lab[1].run), "E-021");
  homeTop(n, 3, true, lab, 2, nullptr, 3, t, true);
  CHECK(t.card[0] == -1 && t.card[1] == 1, "the print to judge is linked to its card");
  copyUtf8(lab[1].run, sizeof(lab[1].run), "E-02");
  homeTop(n, 3, true, lab, 2, nullptr, 3, t, true);
  CHECK(t.card[1] == -1, "another run's card isn't");

  CHECK(!pictureFresh(5000, 0), "no picture yet");
  CHECK(pictureFresh(5000, 4000) && pictureFresh(1000 + kPictureFreshMs - 1, 1000) && !pictureFresh(1000 + kPictureFreshMs, 1000), "a picture counts for half an hour");
  CHECK(pictureFresh(500, 0xFFFFFF00UL), "over the clock's wrap");

  CHECK(needGo(n[0].id) == NeedGo::Camera && needGo(n[1].id) == NeedGo::Printer, "camera and printer errors have a page here");
  CHECK(needGo("pi:Failure detection") == NeedGo::Camera && !isCameraNeed("pi:Failure detection"),
        "nothing watches the print: the camera is one tap away, and a picture here doesn't make it untrue");
  CHECK(needGo("pi:The printer is paused") == NeedGo::None && needGo("localai:x") == NeedGo::None && needGo("") == NeedGo::None && needGo(nullptr) == NeedGo::None,
        "nothing is offered for a warning this display can do nothing about");

  // The third tab's card: what is still true here, never "Needs you" over a warning this display left out.
  Card c = card("needs");
  copyUtf8(c.id, sizeof(c.id), "needs-1");
  copyUtf8(c.title, sizeof(c.title), "Needs you");
  copyUtf8(c.text, sizeof(c.text), "No picture from the printer camera");
  c.tone = Tone::Attention;
  Card shown = c;
  homeTop(n, 1, true, nullptr, 0, nullptr, 1, t, true);
  needsCard(shown, t);
  CHECK(!strcmp(shown.title, "All clear") && shown.tone == Tone::Ok && !strcmp(shown.text, "Nothing about printing needs you."), "nothing left: all clear");
  CHECK(cardTap(shown, true, false) == CardTap::None, "and nothing to open");
  shown = c;
  homeTop(n, 3, true, nullptr, 0, nullptr, 3, t, true);
  needsCard(shown, t);
  CHECK(!strcmp(shown.title, "Needs you") && !strcmp(shown.text, "Nozzle clogged") && cardTap(shown, true, false) == CardTap::Need, "else the first one left, and a tap opens it");
  CHECK(needsOpens(shown, t) == &t.row[0], "the warning that opens is the one it names, in full");
  Card unread = card("needs");
  copyUtf8(unread.id, sizeof(unread.id), "needs-unread");
  unread.tone = Tone::Info;
  homeTop(n, 0, true, nullptr, 0, nullptr, 0, t);
  needsCard(unread, t);
  CHECK(!strcmp(unread.id, "needs-unread") && unread.tone == Tone::Info && cardTap(unread, true, false) == CardTap::None, "\"Printer not read\" stays as sent");
  shown = c;
  homeTop(nullptr, 0, false, nullptr, 0, nullptr, 0, t);
  needsCard(shown, t);
  CHECK(!strcmp(shown.title, "Needs you"), "without Pi Hub's list the card is as sent");
  CHECK(cardTap(shown, true, false) == CardTap::Need && needsOpens(shown, t) == &shown, "and a tap opens its own words, never nothing");
  unread.tone = Tone::Attention;
  homeTop(n, 3, true, nullptr, 0, nullptr, 3, t, true);
  needsCard(unread, t);
  CHECK(cardTap(unread, true, false) == CardTap::Need && needsOpens(unread, t) == &unread, "nor another warning when the card kept its own words");
}

// Display on Pi Hub, step 2: the second backend, its key, pictures, and the eight-card cap.
static void checkPiHub() {
  CHECK(backendFrom(nullptr) == Backend::LocalAi && backendFrom("") == Backend::LocalAi &&
        backendFrom("pihub") == Backend::PiHub && backendFrom("PiHub") == Backend::LocalAi, "backend ids");
  CHECK(!strcmp(backendId(Backend::LocalAi), "localai") && !strcmp(backendId(Backend::PiHub), "pihub"), "backend names");
  CHECK(!strcmp(backendInfo(Backend::PiHub).keyHeader, "X-Hub-Display-Key") &&
        !strcmp(backendInfo(Backend::PiHub).caPath, "/home-ca.crt") &&
        !strcmp(backendInfo(Backend::PiHub).defaultName, "home.home.arpa"), "pi hub connection");
  CHECK(!strcmp(backendInfo(Backend::PiHub).label, "Pi Hub") && !strcmp(backendInfo(Backend::PiHub).defaultAddress, "10.0.0.80"),
        "pi hub label and address");
  CHECK(!strcmp(backendInfo(Backend::LocalAi).label, "Local AI") && !strcmp(backendInfo(Backend::LocalAi).keyHeader, "X-LocalAI-Display-Key") &&
        !strcmp(backendInfo(Backend::LocalAi).caPath, "/localai-ca.crt") && !strcmp(backendInfo(Backend::LocalAi).defaultAddress, "10.0.0.81") &&
        !strcmp(backendInfo(Backend::LocalAi).defaultName, "localai.home.arpa"), "local ai connection");

  // key_per_backend
  const char* hub = "hubd_AbC-_0123456789abcdefghijklmnopq";  // 5 + 32
  const char* wsd = "wsd_" "0123456789abcdef0123456789abcdef0123456789abcdef";
  CHECK(validKeyFor(Backend::PiHub, hub), "hub key ok");
  CHECK(!validKeyFor(Backend::LocalAi, hub), "hub key not for Local AI");
  CHECK(validKeyFor(Backend::LocalAi, wsd), "wsd key for Local AI");
  CHECK(!validKeyFor(Backend::PiHub, wsd), "wsd key not for hub");
  CHECK(!validHubKey(nullptr) && !validHubKey(""), "no hub key");
  CHECK(!validHubKey("hubd_AbC-_0123456789abcdefghijklmnop"), "31 chars");
  CHECK(!validHubKey("hubd_AbC-_0123456789abcdefghijklmno+q"), "not url-safe");
  CHECK(!validHubKey("hubd_AbC-_0123456789abcdefghijklmnopqr"), "33 chars");

  CHECK(kMaxCards == 8, "eight cards");
  CHECK(shownKind("printer") && shownKind("ai") && !shownKind("image"), "printer and ai cards are shown");

  // What a tap on a card opens. Everything else it says is already on the row: no chevron, no pressed outline.
  Card judge = card("lab");
  copyUtf8(judge.ask, sizeof(judge.ask), "lab-judge");
  CHECK(cardTap(judge, true, false) == CardTap::None, "a lab card without a run has no sheet");
  copyUtf8(judge.run, sizeof(judge.run), "PR-021-01");
  CHECK(cardTap(judge, true, false) == CardTap::Judge, "Judge it opens its sheet");
  CHECK(cardTap(card("printer"), true, true) == CardTap::Printer, "a plate that waits: Printer, where Clear plate is");
  CHECK(cardTap(card("printer"), true, false) == CardTap::None, "else the printer card only tells");
  CHECK(cardTap(card("status"), false, false) == CardTap::Pair, "not set up: pair");
  CHECK(cardTap(card("status"), true, false) == CardTap::None, "not answering: the row says why");
  const char* quiet[] = {"needs", "weather", "lab", "running", "playing", "ai", "done"};
  for (const char* k : quiet) CHECK(cardTap(card(k), true, true) == CardTap::None, k);

  // pihub_sample_all_kept: kinds from tests/fixtures/pihub_feed_v2_pc_asleep.json, in order
  const char* asleep[] = {"needs", "printer", "lab", "home", "playing", "materials", "weather", "ai"};
  uint8_t idx[16];
  CHECK(keepCards(asleep, 8, idx) == 8 && idx[1] == 1 && idx[7] == 7, "asleep: all eight kept");
  // cap_drops_tail: pc_awake order (Pi Hub's real order: watch, running, done, image, disk)
  const char* awake[] = {"needs", "printer", "lab", "home", "playing", "materials", "weather", "watch", "running", "done", "image", "disk"};
  CHECK(keepCards(awake, 12, idx) == 8 && idx[7] == 7, "awake: household first, then one AI card");
  const char* withImage[] = {"needs", "image", "bogus", "weather"};
  CHECK(keepCards(withImage, 4, idx) == 2 && idx[0] == 0 && idx[1] == 3, "image and unknown kinds skipped, indexes kept");
  CHECK(keepCards(nullptr, 0, idx) == 0 && keepCards(withImage, 0, idx) == 0, "nothing in, nothing kept");
  static_assert(sizeof(Card) * kMaxCards <= 1900, "eight cards stay in the snapshot budget");

  // fixtures_match_the_arrays: the fixtures are Pi Hub's real feed; the arrays above can't drift from them
  std::string kinds[16];
  size_t n = 0;
  bool ok = fixtureKinds(fixturePath("pihub_feed_v2_pc_asleep.json"), kinds, 16, n) && n == 8;
  for (size_t i = 0; ok && i < n; ++i) ok = kinds[i] == asleep[i];
  CHECK(ok, "pc_asleep fixture kinds match");
  ok = fixtureKinds(fixturePath("pihub_feed_v2_pc_awake.json"), kinds, 16, n) && n == 12;
  for (size_t i = 0; ok && i < n; ++i) ok = kinds[i] == awake[i];
  CHECK(ok, "pc_awake fixture kinds match");
}

// Clear plate is offered only while Pi Hub's own printer card says the plate waits; the card's id says which state it
// reads ("printer-finished", "printer-failed"), and "-stale" when that reading is old.
static void checkPlate() {
  Card c[2] = {};
  std::strcpy(c[0].kind, "needs"); std::strcpy(c[0].id, "printer-failed");
  std::strcpy(c[1].kind, "printer"); std::strcpy(c[1].id, "printer-finished");
  CHECK(plateFrom(c, 2, true) == Plate::Finished, "a finished print waits for the plate");
  std::strcpy(c[1].id, "printer-failed");
  CHECK(plateFrom(c, 2, true) == Plate::Failed, "a failed print waits for the plate");
  CHECK(plateFrom(c, 1, true) == Plate::Unknown, "only the printer's card says so");
  CHECK(plateFrom(c, 2, false) == Plate::Unknown, "an old feed says nothing");
  std::strcpy(c[1].id, "printer-finished-stale");
  CHECK(plateFrom(c, 2, true) == Plate::Unknown, "Pi Hub's old reading of the printer says nothing");
  const char* gone[] = {"printer-idle", "printer-printing", "printer-paused"};
  for (const char* id : gone) { std::strcpy(c[1].id, id); CHECK(plateFrom(c, 2, true) == Plate::NotWaiting, id); }
  const char* unread[] = {"printer-offline", "printer-unknown", "printer-", ""};
  for (const char* id : unread) { std::strcpy(c[1].id, id); CHECK(plateFrom(c, 2, true) == Plate::Unknown, "a state Pi Hub can't read says nothing"); }
  CHECK(plateFrom(nullptr, 0, true) == Plate::Unknown, "no cards");
  CHECK(plateWaits(Plate::Finished) && plateWaits(Plate::Failed) && !plateWaits(Plate::NotWaiting) && !plateWaits(Plate::Unknown), "what waits");

  // The red alert for a failed print ends when the plate is cleared, on this display or anywhere else.
  bool waited = false;
  CHECK(!plateCleared(waited, Plate::NotWaiting), "the feed still shows the print from before it failed");
  CHECK(!plateCleared(waited, Plate::Unknown) && !plateCleared(waited, Plate::Failed), "waiting now");
  CHECK(!plateCleared(waited, Plate::Unknown), "Pi Hub away: not cleared");
  CHECK(plateCleared(waited, Plate::NotWaiting) && !waited, "it waited, and no longer does");

  // How a Clear plate request went, in words. Never "cleared" without the service's yes, and a request that was sent
  // and got no answer may have worked.
  char w[96];
  CHECK(clearAccepted(200) && clearAccepted(202) && !clearAccepted(0) && !clearAccepted(409) && !clearAccepted(502), "only a 2xx is a yes");
  clearWords(w, sizeof(w), 409, true, "The printer is busy with another command.", "Pi Hub");
  CHECK(!std::strcmp(w, "The printer is busy with another command."), "the service's own words");
  clearWords(w, sizeof(w), 0, true, "Pi Hub answered HTTP 0.", "Pi Hub");
  CHECK(!std::strcmp(w, "Pi Hub didn't say if it worked. Check the printer before you try again."), "sent, no answer: unknown");
  clearWords(w, sizeof(w), 0, false, "Waiting for Wi-Fi.", "Pi Hub");
  CHECK(!std::strcmp(w, "Waiting for Wi-Fi."), "never sent: why not");
  clearWords(w, sizeof(w), 0, false, "", "Pi Hub");
  CHECK(!std::strcmp(w, "Nothing was sent."), "never empty");
}

// 31 Dec 2026: the clock stayed "Not set yet" for hours because internet time never arrived, while Pi Hub answered every
// minute with its own time in the Date header.
static void checkClock() {
  CHECK(httpDateEpoch("Thu, 31 Dec 2026 06:22:16 GMT") == 1798698136UL, "a Date header is read");
  CHECK(httpDateEpoch(" Thu, 31 Dec 2026 06:22:16 GMT\r") == 1798698136UL, "with the header's own space and line end");
  CHECK(httpDateEpoch("Tue, 29 Feb 2028 00:00:00 GMT") == 1835395200UL, "a leap day");
  CHECK(httpDateEpoch("Wed, 01 Mar 2028 00:00:00 GMT") == 1835481600UL, "the day after it");
  CHECK(httpDateEpoch("Thu, 01 Jan 1970 00:00:00 GMT") == 0, "a server without a clock is not believed");
  CHECK(httpDateEpoch("Thu, 31 Dec 2026 24:22:16 GMT") == 0, "no such hour");
  CHECK(httpDateEpoch("Thu, 31 Foo 2026 06:22:16 GMT") == 0, "no such month");
  CHECK(httpDateEpoch("Thu, 30 Feb 2026 06:22:16 GMT") == 0, "no such day");
  CHECK(httpDateEpoch("Thu, 31 Dec 2026 06:22:16 EST") == 0, "only GMT");
  CHECK(httpDateEpoch("2026-12-31T06:22:16Z") == 0, "another format");
  CHECK(httpDateEpoch("") == 0 && httpDateEpoch(nullptr) == 0, "nothing sent");
  const uint32_t t = 1798698136UL;
  CHECK(takeServerTime(4085, t, ClockFrom::None), "an unset clock takes the server's time");
  CHECK(!takeServerTime(4085, 0, ClockFrom::None), "but not when the server gave none");
  CHECK(!takeServerTime(t + 5, t, ClockFrom::Server), "a few seconds apart: left alone");
  CHECK(takeServerTime(t + 90, t, ClockFrom::Server), "drifted ahead: set again");
  CHECK(takeServerTime(t - 90, t, ClockFrom::Server), "drifted behind: set again");
  CHECK(!takeServerTime(t + 90, t, ClockFrom::Internet), "internet time is never overruled");
}

int main() {
  CHECK(nextDelayMs(0) == 60000UL, "a minute after an answer");
  CHECK(nextDelayMs(1) == 120000UL && nextDelayMs(2) == 240000UL && nextDelayMs(3) == 480000UL, "doubling backoff");
  CHECK(nextDelayMs(4) == kMaxBackoffMs && nextDelayMs(200) == kMaxBackoffMs, "capped at 10 minutes");

  CHECK(!fresh(1000, 0), "never fetched is not fresh");
  CHECK(fresh(600000UL + 5, 5) && !fresh(600000UL + 6, 5), "10 minutes fresh");
  CHECK(fresh(10, 0xFFFFFFF0UL), "fresh across millis() wrap");

  CHECK(rotationIndex(0, 3) == 0 && rotationIndex(8000, 3) == 1 && rotationIndex(24000, 3) == 0, "8 s per card");
  CHECK(rotationIndex(12345, 0) == 0, "no cards, index 0");

  CHECK(shownKind("needs") && shownKind("watch") && shownKind("running") && shownKind("weather") && shownKind("materials"), "text cards shown");
  CHECK(!shownKind("image") && !shownKind("") && !shownKind(nullptr) && !shownKind("other"), "image and unknown cards skipped");
  CHECK(toneFrom("attention") == Tone::Attention && toneFrom("ok") == Tone::Ok && toneFrom("nope") == Tone::Info && toneFrom(nullptr) == Tone::Info, "tones");

  CHECK(validKey("wsd_0123456789abcdef0123456789abcdef0123456789abcdef"), "a display key");
  CHECK(!validKey("wsd_0123456789ABCDEF0123456789abcdef0123456789abcdef"), "uppercase refused");
  CHECK(!validKey("wsc_0123456789abcdef0123456789abcdef0123456789abcdef"), "other key kinds refused");
  CHECK(!validKey("wsd_0123") && !validKey(nullptr), "short or missing refused");

  CHECK(validPrivateIp("10.0.0.81") && validPrivateIp("192.168.1.2") && validPrivateIp("172.16.0.1") && validPrivateIp("172.31.255.254"), "private IPs");
  CHECK(!validPrivateIp("8.8.8.8") && !validPrivateIp("172.32.0.1") && !validPrivateIp("10.0.0") && !validPrivateIp("10.0.0.256"), "public or malformed refused");
  CHECK(!validPrivateIp("10.0.0.21x") && !validPrivateIp("") && !validPrivateIp(nullptr) && !validPrivateIp("10..0.1"), "junk refused");

  CHECK(validTlsName("localai.home.arpa"), "the certificate name");
  CHECK(!validTlsName("localhost") && !validTlsName("LocalAI.home.arpa") && !validTlsName("a b.c") && !validTlsName(".x.y") && !validTlsName(""), "names refused");

  {  // 12.6
    CHECK(shownKind("done") && shownKind("disk"), "finished work and the disk are shown");
    CHECK(shownKind("playing") && shownKind("home"), "12.8: Now playing and the Pi hub's issue are shown");
    CHECK(validPage("localai") && validPage("camera") && validPage("printer") && !validPage("settings") && !validPage(nullptr), "pages a message may open");
    CHECK(!validPage("image"), "the picture gallery is gone");
    CHECK(messageIsNew(5, 4, 0, 0) && !messageIsNew(4, 4, 0, 0), "newer than the last shown");
    CHECK(messageIsNew(9, 0, 1000, 1100) && !messageIsNew(9, 0, 1000, 1200) && !messageIsNew(9, 0, 0, 1100), "after a restart: the last 2 minutes only");
  }
  // Home at a glance: the house line and the header's weather.
  {
    Card c[4] = {};
    c[0].tone = Tone::Ok; c[1].tone = Tone::Warning; c[2].tone = Tone::Info; c[3].tone = Tone::Busy;
    uint8_t others = 9;
    CHECK(homeSummaryIndex(c, 4, others) == 1 && others == 0, "a warning beats All clear and work under way");
    c[3].tone = Tone::Attention;
    CHECK(homeSummaryIndex(c, 4, others) == 3 && others == 1, "attention first, the warning counted as one more");
    c[1].tone = Tone::Info; c[3].tone = Tone::Info;
    CHECK(homeSummaryIndex(c, 4, others) == 0 && others == 0, "nothing wrong: All clear");
    c[0].tone = Tone::Info;
    CHECK(homeSummaryIndex(c, 4, others) == -1, "information only: no house line");
    CHECK(homeSummaryIndex(c, 0, others) == -1, "no cards");
    char w[24];
    weatherShort(w, sizeof(w), "Right now in Lake Wylie: 66 degrees and sunny.");
    CHECK(!strcmp(w, "66\xC2\xB0 Sunny"), "66 degrees and sunny");
    weatherShort(w, sizeof(w), "Right now in Lake Wylie: -3 degrees and light snow.");
    CHECK(!strcmp(w, "-3\xC2\xB0 Light snow"), "below zero, two words");
    weatherShort(w, sizeof(w), "It is 71 degrees.");
    CHECK(!strcmp(w, "71\xC2\xB0"), "no sky");
    weatherShort(w, sizeof(w), "Weather is not set up.");
    CHECK(w[0] == 0, "no number: nothing");
    weatherShort(w, sizeof(w), nullptr);
    CHECK(w[0] == 0, "no text");
  }
  checkNeedsAndLab();
  checkPiHub();
  checkHomeTop();
  checkWarnings();
  checkPlate();
  checkClock();
  std::printf("localai-feed smoke: %s (%d checks)\n", failures ? "FAIL" : "PASS", checks);
  return failures ? 1 : 0;
}
