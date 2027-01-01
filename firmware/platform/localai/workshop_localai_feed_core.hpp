#pragma once

// Workshop OS 12.3.10: rules for the cards on the calm idle screen.
//
// Plain C++11, no Arduino, so tests/workshop_os12_localai_feed_smoke.cpp checks them on the host. The service
// (workshop_localai_feed.cpp) fetches GET /api/display/feed from Local AI (docs: LocalAI docs/WORKSHOP-DISPLAY.md ›
// Local AI cards) or, since the display can pair with Pi Hub instead, from Pi Hub (same feed v2, same rules; only the
// connection differs: see Backend); the calm screen draws one card at a time from what these functions say.

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace workshop {
namespace localai {

static const uint8_t kMaxCards = 8;  // Pi Hub: seven household cards and one AI card (Local AI sends fewer)
static const uint32_t kPollMs = 60000UL;           // one request a minute while it answers
static const uint32_t kMaxBackoffMs = 600000UL;     // 10 minutes when it doesn't (Local AI down, PC off)
static const uint32_t kFreshMs = 600000UL;          // cards older than this are not shown
static const uint32_t kRotateMs = 8000UL;           // one card at a time, 8 s each
static const size_t kTitleLen = 44;                 // a warning's title from Pi Hub, up to 40 characters; other titles up to 24
static const size_t kTextLen = 112;                 // and lines to 90
static const size_t kDetailLen = 164;               // a warning's words from Pi Hub, up to 160: its sheet says all of them

enum class Tone : uint8_t { Info = 0, Ok, Attention, Warning, Busy, Bad };  // Bad: 26 Oct 2026, Pi Hub's needs

struct Card {
  char kind[12];
  char title[kTitleLen];
  char text[kTextLen];
  Tone tone;
  char id[32];    // 12.6 (feed v2): the same while the card means the same thing
  char ask[10];   // "lab-judge" on a Judge it card, else unused here
  uint32_t at;    // epoch seconds, 0 when not known
  uint8_t percent;  // 12.8: how far a "playing" card is in (or how full a disk is), 0-100; 255 when not given
  char run[16];   // 26 Oct 2026: a lab card's run ("PR-021-01"); the Judge it sheet asks Local AI about it
};

// 26 Oct 2026: one item of the feed's `needs` list: Pi Hub's one "Needs you" list (Pi issues, Local AI's attention
// cards, the newest print event), ranked bad > attention > warn and passed on by Local AI as it is. Absent when Pi
// Hub doesn't answer; the display then falls back to the cards.
static const uint8_t kMaxNeeds = 6;
struct Need {
  char id[32];      // stable while the item means the same thing ("printer:plate", "localai:<card id>")
  char title[kTitleLen];
  char detail[kDetailLen];
  char source[12];  // "pi", "localai", "printer"
  Tone tone;
};

// Copies `in` into out[len], cut on a UTF-8 character boundary: Local AI cuts in characters, so a title of 24
// two-byte characters is 48 bytes and must lose whole characters, never half of one. Always terminates.
inline void copyUtf8(char* out, size_t len, const char* in) {
  if (!out || !len) return;
  out[0] = 0;
  if (!in) return;
  size_t i = 0;
  while (in[i]) {
    const unsigned char c = (unsigned char)in[i];
    const size_t n = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 0;
    if (!n) break;  // a stray continuation byte or not UTF-8: stop here
    size_t k = 1;
    while (k < n && ((unsigned char)in[i + k] & 0xC0) == 0x80) ++k;
    if (k < n || i + n >= len) break;  // cut short in the input, or doesn't fit whole
    memcpy(out + i, in + i, n);
    i += n;
  }
  out[i] = 0;
}

inline void setNeed(Need& n, const char* id, Tone tone, const char* title, const char* detail, const char* source) {
  copyUtf8(n.id, sizeof(n.id), id);
  copyUtf8(n.title, sizeof(n.title), title);
  copyUtf8(n.detail, sizeof(n.detail), detail);
  copyUtf8(n.source, sizeof(n.source), source);
  n.tone = tone;
}

inline Tone toneFrom(const char* s) {
  if (!s) return Tone::Info;
  if (!strcmp(s, "ok")) return Tone::Ok;
  if (!strcmp(s, "attention")) return Tone::Attention;
  if (!strcmp(s, "warning")) return Tone::Warning;
  if (!strcmp(s, "busy")) return Tone::Busy;
  if (!strcmp(s, "bad")) return Tone::Bad;       // 26 Oct 2026: Pi Hub's tones
  if (!strcmp(s, "warn")) return Tone::Warning;
  return Tone::Info;
}

// Which service the display pairs with, and how it talks to it: the feed is the same, the connection is not.
enum class Backend : uint8_t { LocalAi = 0, PiHub = 1 };
struct BackendInfo {
  const char* label;           // what the screens call it
  const char* keyHeader;       // the request header that carries the display key
  const char* caPath;          // where the service serves its CA certificate over plain HTTP (port 80), for pairing
  const char* defaultAddress;  // its address on the home network
  const char* defaultName;     // the TLS name its certificate carries
};
inline const BackendInfo& backendInfo(Backend b) {
  static const BackendInfo kLocalAi = {"Local AI", "X-LocalAI-Display-Key", "/localai-ca.crt", "10.0.0.81", "localai.home.arpa"};
  static const BackendInfo kPiHub = {"Pi Hub", "X-Hub-Display-Key", "/home-ca.crt", "10.0.0.80", "home.home.arpa"};
  return b == Backend::PiHub ? kPiHub : kLocalAi;
}
// The settings value: "pihub" or anything else (not set, "", a typo) for Local AI, what every display did before.
inline Backend backendFrom(const char* s) { return s && !strcmp(s, "pihub") ? Backend::PiHub : Backend::LocalAi; }
inline const char* backendId(Backend b) { return b == Backend::PiHub ? "pihub" : "localai"; }

// Cards the display can draw: text only (no image card).
inline bool shownKind(const char* kind) {
  return kind && (!strcmp(kind, "needs") || !strcmp(kind, "watch") || !strcmp(kind, "running") || !strcmp(kind, "weather") ||
                  !strcmp(kind, "done") || !strcmp(kind, "disk") ||  // 12.6: finished work and the fullest disk
                  !strcmp(kind, "playing") || !strcmp(kind, "home") ||  // 12.8: Plex on the Pi, and the Pi hub's issue
                  !strcmp(kind, "materials") ||  // LocalAI Materials: active spools & inventory health
                  !strcmp(kind, "printer") || !strcmp(kind, "ai") ||  // Pi Hub: the printer's state, and "AI unavailable — PC asleep"
                  !strcmp(kind, "lab"));  // 26 Oct 2026: the Print lab card (printing) and its Judge it nudge
}

// Which of the feed's cards the display keeps, in feed order: the ones it can draw, at most kMaxCards. Pi Hub sends the
// household cards first, so a full feed loses AI cards from the tail, never the house. `outIndex` holds at least
// kMaxCards entries; returns how many were kept.
inline uint8_t keepCards(const char* const* kinds, uint8_t n, uint8_t* outIndex) {
  if (!kinds || !outIndex) return 0;
  uint8_t kept = 0;
  for (uint8_t i = 0; i < n && kept < kMaxCards; ++i)
    if (shownKind(kinds[i])) outIndex[kept++] = i;
  return kept;
}

// Wait before the next request: a minute after an answer; after failures 2, 4, 8 minutes, then 10.
inline uint32_t nextDelayMs(uint8_t failures) {
  if (!failures) return kPollMs;
  uint32_t d = kPollMs;
  for (uint8_t i = 0; i < failures && d < kMaxBackoffMs; ++i) d *= 2;
  return d > kMaxBackoffMs ? kMaxBackoffMs : d;
}

inline bool fresh(uint32_t nowMs, uint32_t fetchedAtMs) {
  return fetchedAtMs != 0 && (uint32_t)(nowMs - fetchedAtMs) <= kFreshMs;
}

inline uint8_t rotationIndex(uint32_t nowMs, uint8_t count) {
  return count ? (uint8_t)((nowMs / kRotateMs) % count) : 0;
}

// The display key Local AI's host/workshop-display/set-key.sh makes: "wsd_" and 48 lowercase hex digits.
inline bool validKey(const char* k) {
  if (!k || strncmp(k, "wsd_", 4) != 0 || strlen(k) != 52) return false;
  for (const char* p = k + 4; *p; ++p)
    if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return false;
  return true;
}

// The display key Pi Hub makes for a display: "hubd_" and 32 URL-safe characters (letters, digits, '-', '_').
inline bool validHubKey(const char* k) {
  if (!k || strncmp(k, "hubd_", 5) != 0 || strlen(k) != 37) return false;
  for (const char* p = k + 5; *p; ++p)
    if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' || *p == '_')) return false;
  return true;
}
inline bool validKeyFor(Backend b, const char* k) { return b == Backend::PiHub ? validHubKey(k) : validKey(k); }

// A dotted IPv4 address on a private network (10/8, 172.16/12, 192.168/16): Local AI's address on the home network.
inline bool validPrivateIp(const char* s) {
  if (!s) return false;
  unsigned a[4] = {0, 0, 0, 0};
  int part = 0, digits = 0;
  for (const char* p = s;; ++p) {
    if (*p >= '0' && *p <= '9') {
      a[part] = a[part] * 10 + (unsigned)(*p - '0');
      if (++digits > 3 || a[part] > 255) return false;
    } else if (*p == '.' || *p == 0) {
      if (!digits) return false;
      if (*p == 0) break;
      if (++part > 3) return false;
      digits = 0;
    } else {
      return false;
    }
  }
  if (part != 3) return false;
  return a[0] == 10 || (a[0] == 172 && a[1] >= 16 && a[1] <= 31) || (a[0] == 192 && a[1] == 168);
}

// The TLS name Local AI's certificate carries (Caddy issues one per name): letters, digits, '-' and '.', e.g.
// "localai.home.arpa". The display connects to the IP address and checks the certificate against this name, since
// the ESP32's TLS library can't match an IP address in a certificate.
inline bool validTlsName(const char* s) {
  if (!s || !*s || strlen(s) > 63 || s[0] == '.' || s[0] == '-') return false;
  bool dot = false;
  for (const char* p = s; *p; ++p) {
    const char c = *p;
    if (c == '.') { dot = true; continue; }
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return dot;
}

// How much a card's tone matters on Home: bad, attention (needs you), warning (worth a look), busy (work under way),
// ok (All clear); information cards (weather, disks, music, finished work) 0: they stay on the Local AI tab.
inline uint8_t toneRank(Tone t) {
  return t == Tone::Bad ? 5 : t == Tone::Attention ? 4 : t == Tone::Warning ? 3 : t == Tone::Busy ? 2 : t == Tone::Ok ? 1 : 0;
}

// Home at a glance: Home's house line. Of the cards, the one that matters most. -1 when no card qualifies. `others`
// counts the remaining problem cards (bad, attention, warning), for "+1 more".
inline int8_t homeSummaryIndex(const Card* cards, uint8_t n, uint8_t& others) {
  others = 0;
  int8_t best = -1;
  uint8_t bestRank = 0, problems = 0;
  for (uint8_t i = 0; i < n; ++i) {
    const uint8_t rank = toneRank(cards[i].tone);
    if (rank >= 3) ++problems;
    if (rank > bestRank) { bestRank = rank; best = (int8_t)i; }
  }
  if (bestRank >= 3) others = (uint8_t)(problems - 1);
  return best;
}

// 26 Oct 2026: idle Home's two "Needs you" rows. With Pi Hub's list (`needsPresent`: the feed had `needs`): its first
// two items in its order (every screen shows the same list from the top), `others` = the rest; an empty list means
// nothing needs you (0 rows, fromNeeds true: All clear, never Local AI's cards). Without it: the cards, best first (bad > attention >
// warning > busy > ok; the earlier card on a tie); the second row only for work under way or worse (All clear is
// never under a problem), `others` = the problem cards not shown. Returns how many rows (0-2); unused out[] are -1.
// `hiddenCardId` (Later on the Judge it sheet): that Local AI card, and Pi Hub's "localai:<id>" item for it, are left
// out on this display only; the rest of the list moves up. `needsTotal` (the feed's needsCount: Pi Hub's whole list,
// of which at most six are sent) makes "+N more" count the items not sent too; 0 when the feed didn't say.
//
// 31 Dec 2026: `pictureHere`: this display had a picture from the printer camera itself a short while ago, so Pi Hub's
// "Printer camera" warning is left out here too, and not counted. By the id Pi Hub gives it: "pi:" and the record's name
// (hub/needs.py, _hub_item; its tests/test_display_feed.py has the same id).
static const char kCameraNeedId[] = "pi:Printer camera";
static const char kWatcherNeedId[] = "pi:Failure detection";  // nothing watches the print: the camera isn't reaching Bambuddy
static const uint32_t kPictureFreshMs = 30UL * 60UL * 1000UL;
inline bool isCameraNeed(const char* id) { return id && !strcmp(id, kCameraNeedId); }
// `lastAt` is the millis() of the last picture drawn, 0 for none since the start.
inline bool pictureFresh(uint32_t now, uint32_t lastAt) { return lastAt && (uint32_t)(now - lastAt) < kPictureFreshMs; }

// What this display can do about a warning: open the camera, or the printer's page for one of its own errors. For
// anything else the sheet only says it in full.
enum class NeedGo : uint8_t { None = 0, Camera, Printer };
inline NeedGo needGo(const char* id) {
  if (isCameraNeed(id) || (id && !strcmp(id, kWatcherNeedId))) return NeedGo::Camera;
  return id && !strncmp(id, "pi:source:hms:", 14) ? NeedGo::Printer : NeedGo::None;
}

inline bool hiddenItem(const char* id, const char* hidden, bool fromPi) {
  if (!hidden || !hidden[0] || !id) return false;
  if (fromPi) return !strncmp(id, "localai:", 8) && !strcmp(id + 8, hidden);
  return !strcmp(id, hidden);
}

inline uint8_t homeSummaryTop(const Need* needs, uint8_t n, bool needsPresent, const Card* cards, uint8_t nc, int8_t out[2],
                              bool& fromNeeds, uint8_t& others, const char* hiddenCardId = nullptr, uint16_t needsTotal = 0,
                              bool pictureHere = false) {
  out[0] = out[1] = -1;
  others = 0;
  fromNeeds = needsPresent;
  if (fromNeeds) {
    if (!needs || !n) return 0;
    uint8_t shown = 0, total = 0;
    for (uint8_t i = 0; i < n; ++i) {
      if (hiddenItem(needs[i].id, hiddenCardId, true) || (pictureHere && isCameraNeed(needs[i].id))) continue;
      ++total;
      if (shown < 2) out[shown++] = (int8_t)i;
    }
    const unsigned unsent = needsTotal > n ? (unsigned)(needsTotal - n) : 0U;
    others = (uint8_t)(total - shown + unsent > 255U ? 255U : total - shown + unsent);
    return shown;
  }
  if (!cards) return 0;
  uint8_t ranks[2] = {0, 0}, problems = 0;
  for (uint8_t i = 0; i < nc; ++i) {
    if (hiddenItem(cards[i].id, hiddenCardId, false)) continue;
    const uint8_t r = toneRank(cards[i].tone);
    if (r >= 3) ++problems;
    if (r > ranks[0]) { out[1] = out[0]; ranks[1] = ranks[0]; out[0] = (int8_t)i; ranks[0] = r; }
    else if (r > ranks[1]) { out[1] = (int8_t)i; ranks[1] = r; }
  }
  if (ranks[1] < 2) { out[1] = -1; ranks[1] = 0; }
  const uint8_t shown = (uint8_t)((ranks[0] >= 3) + (ranks[1] >= 3));
  others = (uint8_t)(problems - shown);
  return (uint8_t)((out[0] >= 0) + (out[1] >= 0));
}

// 31 Dec 2026: a warning's words. The camera's title says there is no picture, so its words start at the cause: Home's row
// had room for one of the two and showed the first.
inline const char* needWords(const Need& n) {
  static const char kNoPicture[] = "No picture from the printer camera. ";
  const size_t len = sizeof(kNoPicture) - 1;
  return isCameraNeed(n.id) && !strncmp(n.detail, kNoPicture, len) && n.detail[len] ? n.detail + len : n.detail;
}

// A need's words on a Home row: a text longer than the row's ends at a word, with an ellipsis, since Home has the room to
// show all of what the row holds.
inline void rowWords(char* out, size_t len, const char* in) {
  copyUtf8(out, len, in);
  if (strlen(in) < len) return;
  copyUtf8(out, len - 3, in);
  if (char* space = strrchr(out, ' ')) *space = 0;
  strcat(out, "\xE2\x80\xA6");
}

// The words of the warning with this id, for its sheet (a card holds the first kTextLen of them); empty when it is gone.
inline void needDetail(const Need* needs, uint8_t nn, const char* id, char* out, size_t len) {
  if (!out || !len) return;
  out[0] = 0;
  for (uint8_t i = 0; needs && id && id[0] && i < nn; ++i)
    if (!strcmp(needs[i].id, id)) { copyUtf8(out, len, needWords(needs[i])); return; }
}

// 31 Oct 2026: idle Home's two rows as the UI draws them, chosen where the feed keeps its cards and needs, so the UI
// never copies the whole feed (about 3 KB) onto the 8 KB loop task: homeSummaryTop's rows, a need turned into a
// "needs" row card, and card[k] the Local AI tab's row for row k (-1 when it has none: Pi Hub's "localai:<card id>"
// items open the tab at that card, "pi:lab:<project>:<run>" at the card that asks to judge that run). Unused rows are
// empty with card -1.
struct HomeTop {
  Card row[2];
  int8_t card[2];
  uint8_t rows;
  uint8_t others;
  bool fromNeeds;
};
inline void homeTop(const Need* needs, uint8_t nn, bool needsPresent, const Card* cards, uint8_t nc, const char* hiddenCardId,
                    uint16_t needsTotal, HomeTop& t, bool pictureHere = false) {
  t = HomeTop{};
  t.card[0] = t.card[1] = -1;
  int8_t idx[2];
  t.rows = homeSummaryTop(needs, nn, needsPresent, cards, nc, idx, t.fromNeeds, t.others, hiddenCardId, needsTotal, pictureHere);
  for (uint8_t k = 0; k < t.rows; ++k) {
    Card& c = t.row[k];
    if (!t.fromNeeds) { c = cards[idx[k]]; t.card[k] = idx[k]; continue; }
    const Need& n = needs[idx[k]];
    copyUtf8(c.kind, sizeof(c.kind), "needs");
    copyUtf8(c.title, sizeof(c.title), isCameraNeed(n.id) ? "No camera picture" : n.title);
    rowWords(c.text, sizeof(c.text), needWords(n));
    copyUtf8(c.id, sizeof(c.id), n.id);
    c.tone = n.tone;
    c.percent = 255;
    const char* cardId = !strncmp(n.id, "localai:", 8) ? n.id + 8 : nullptr;
    for (uint8_t i = 0; cardId && i < nc; ++i)
      if (cards[i].id[0] && !strcmp(cards[i].id, cardId)) { t.card[k] = (int8_t)i; break; }
    const char* run = !strncmp(n.id, "pi:lab:", 7) ? strrchr(n.id, ':') + 1 : nullptr;
    for (uint8_t i = 0; run && run[0] && i < nc; ++i)
      if (!strcmp(cards[i].kind, "lab") && !strcmp(cards[i].ask, "lab-judge") && !strcmp(cards[i].run, run)) { t.card[k] = (int8_t)i; break; }
  }
}

// 31 Dec 2026: the third tab's "Needs you" card, from the same list as Home's rows, so it never names a warning this
// display left out. As sent when the feed had no list, or when Pi Hub couldn't read the printer.
inline bool needsFromList(const Card& c, const HomeTop& t) {
  return !strcmp(c.kind, "needs") && t.fromNeeds && strcmp(c.id, "needs-unread") != 0;
}
inline void needsCard(Card& c, const HomeTop& t) {
  if (!needsFromList(c, t)) return;
  if (t.rows) { copyUtf8(c.text, sizeof(c.text), t.row[0].title); return; }
  if (t.others) {  // the ones left were not sent: nothing to open here
    snprintf(c.text, sizeof(c.text), "%u more on Pi Hub", (unsigned)t.others);
    c.tone = Tone::Info;
    return;
  }
  copyUtf8(c.title, sizeof(c.title), "All clear");
  copyUtf8(c.text, sizeof(c.text), "Nothing about printing needs you.");
  c.tone = Tone::Ok;
}

// What a tap on that card opens: the warning it names, or the card itself while it says its own words.
inline const Card* needsOpens(const Card& c, const HomeTop& t) { return needsFromList(c, t) && t.rows ? &t.row[0] : &c; }

// The calm screen's rotation without the card Later hid (`hidden`, its index; -1 for none): shown position k is card
// calmIndex(k, hidden).
inline uint8_t calmIndex(uint8_t k, int8_t hidden) {
  return hidden >= 0 && k >= (uint8_t)hidden ? (uint8_t)(k + 1) : k;
}

// 26 Oct 2026: the Print lab card's Judge it nudge ("Judge E-021", ask "lab-judge", its run): a tap opens the stepped
// Judge it sheet (firmware/platform/ui/lab_judge.hpp).
inline bool isJudgeCard(const Card& c) {
  return !strcmp(c.kind, "lab") && !strcmp(c.ask, "lab-judge") && c.run[0];
}

// What a tap on a card of the third tab opens: the Judge it sheet, pairing while nothing is paired, Printer while its
// plate waits to be cleared, or (31 Dec 2026) the first warning's own sheet. Nothing else: the row already says all there
// is, and it draws no chevron.
enum class CardTap : uint8_t { None = 0, Judge, Pair, Printer, Need };
inline CardTap cardTap(const Card& c, bool configured, bool plateIsWaiting) {
  if (isJudgeCard(c)) return CardTap::Judge;
  if (!strcmp(c.kind, "status") && !configured) return CardTap::Pair;
  if (!strcmp(c.kind, "needs") && toneRank(c.tone) >= 3) return CardTap::Need;
  return !strcmp(c.kind, "printer") && plateIsWaiting ? CardTap::Printer : CardTap::None;
}

// 26 Oct 2026: the printing Home's extra row: the Print lab card while its run prints (busy), else -1 (the row shows
// the top need as before).
inline int8_t printingExtraIndex(const Card* cards, uint8_t n) {
  if (!cards) return -1;
  for (uint8_t i = 0; i < n; ++i)
    if (!strcmp(cards[i].kind, "lab") && cards[i].tone == Tone::Busy) return (int8_t)i;
  return -1;
}

// Home at a glance: the header's weather from the weather card's sentence ("Right now in Lake Wylie: 66 degrees and sunny.")
// as "66° Sunny". Empty when the sentence has no "<number> degrees".
inline void weatherShort(char* out, size_t len, const char* text) {
  if (!out || !len) return;
  out[0] = 0;
  if (!text) return;
  const char* deg = strstr(text, " degrees");
  if (!deg) return;
  const char* num = deg;
  while (num > text && ((num[-1] >= '0' && num[-1] <= '9') || num[-1] == '-')) --num;
  if (num == deg) return;
  char sky[24] = "";
  const char* and_ = strstr(deg, " and ");
  if (and_) {
    size_t k = 0;
    for (const char* p = and_ + 5; *p && *p != '.' && *p != ',' && k + 1 < sizeof(sky); ++p) sky[k++] = *p;
    sky[k] = 0;
    if (sky[0] >= 'a' && sky[0] <= 'z') sky[0] = (char)(sky[0] - 'a' + 'A');
  }
  snprintf(out, len, sky[0] ? "%.*s\xC2\xB0 %s" : "%.*s\xC2\xB0", (int)(deg - num), num, sky);
}

// Whether the printer waits for its plate to be cleared, from Pi Hub's printer card: its id names the state it reads, and
// Pi Hub says finished or failed only while Bambuddy waits for the plate. Unknown for an old feed, an old reading
// ("-stale"), a printer Pi Hub can't read, or no such card.
enum class Plate : uint8_t { Unknown = 0, NotWaiting, Finished, Failed };
inline Plate plateFrom(const Card* cards, uint8_t n, bool isFresh) {
  for (uint8_t i = 0; cards && isFresh && i < n; ++i) {
    if (strcmp(cards[i].kind, "printer") != 0) continue;
    const char* id = cards[i].id;
    if (!strcmp(id, "printer-finished")) return Plate::Finished;
    if (!strcmp(id, "printer-failed")) return Plate::Failed;
    if (!strcmp(id, "printer-idle") || !strcmp(id, "printer-printing") || !strcmp(id, "printer-paused")) return Plate::NotWaiting;
    return Plate::Unknown;
  }
  return Plate::Unknown;
}
inline bool plateWaits(Plate p) { return p == Plate::Finished || p == Plate::Failed; }
// True once when a plate that waited no longer does: cleared here, in Pi Hub or in Bambuddy. `waited` is the caller's.
inline bool plateCleared(bool& waited, Plate now) {
  if (plateWaits(now)) waited = true;
  if (!waited || now != Plate::NotWaiting) return false;
  waited = false;
  return true;
}

// How a Clear plate request went. `code` is its HTTP status (0: no answer), `sent` whether it left the display. Sent and
// not answered is not a failure: it may have worked, so nobody is told to just try again.
static const uint32_t kClearSettleMs = 45000UL;  // Pi Hub reads the printer every 30 s
inline bool clearAccepted(int code) { return code >= 200 && code <= 299; }
inline void clearWords(char* out, size_t len, int code, bool sent, const char* why, const char* service) {
  if (sent && !code) snprintf(out, len, "%s didn't say if it worked. Check the printer before you try again.", service);
  else copyUtf8(out, len, why && why[0] ? why : "Nothing was sent.");
}

// 12.6: messages Local AI leaves for the display (feed v2 `messages`): a banner, maybe a chime, maybe one action.
static const uint8_t kMaxMessages = 4;
static const size_t kMessageTextLen = 124;
enum class Action : uint8_t { None = 0, Timer, Show };
struct Message {
  uint64_t seq;   // only grows (Local AI's milliseconds)
  char title[kTitleLen];
  char text[kMessageTextLen];
  Tone tone;
  bool chime;
  Action action;
  uint16_t minutes;  // Timer
  char page[10];     // Show: localai, camera, printer
};
inline bool validPage(const char* p) {
  return p && (!strcmp(p, "localai") || !strcmp(p, "camera") || !strcmp(p, "printer"));
}
// Whether a message is new enough to show: newer than the last shown, and (just after a restart, when nothing has been
// shown yet) made in the last 2 minutes, so a restart doesn't replay a quarter of an hour of banners.
inline bool messageIsNew(uint64_t seq, uint64_t lastShown, uint32_t atEpoch, uint32_t nowEpoch) {
  if (seq <= lastShown) return false;
  if (lastShown) return true;
  return atEpoch && nowEpoch && nowEpoch >= atEpoch && nowEpoch - atEpoch <= 120;
}

// 31 Dec 2026: the clock. Internet time (SNTP) sets it when it arrives. Until then the display uses the Date header of
// the backend's answers, which come over a connection whose certificate was checked.
static const uint32_t kClockSetEpoch = 1700000000UL;  // earlier than this: the clock was never set
static const uint32_t kClockDriftS = 30UL;
enum class ClockFrom : uint8_t { None = 0, Server, Internet };
inline const char* clockFromName(ClockFrom f) {
  return f == ClockFrom::Internet ? "internet" : f == ClockFrom::Server ? "server" : "none";
}

// "Thu, 31 Dec 2026 06:22:16 GMT" (RFC 9110) as epoch seconds; 0 for anything else, or a time before kClockSetEpoch.
inline uint32_t httpDateEpoch(const char* v) {
  if (!v) return 0;
  while (*v == ' ') ++v;
  char month[4] = "", zone[4] = "";
  int day = 0, year = 0, h = 0, m = 0, sec = 0;
  if (sscanf(v, "%*3[A-Za-z], %2d %3[A-Za-z] %4d %2d:%2d:%2d %3[A-Z]", &day, month, &year, &h, &m, &sec, zone) != 7) return 0;
  static const char kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
  const char* at = strlen(month) == 3 ? strstr(kMonths, month) : nullptr;
  if (!at || (at - kMonths) % 3 || strcmp(zone, "GMT")) return 0;
  const int mon = (int)(at - kMonths) / 3;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  static const uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (year < 2023 || year > 2099 || h < 0 || h > 23 || m < 0 || m > 59 || sec < 0 || sec > 60) return 0;
  if (day < 1 || day > kDays[mon] + (mon == 1 && leap ? 1 : 0)) return 0;
  uint32_t days = 0;
  for (int y = 1970; y < year; ++y) days += (y % 4 == 0 && y % 100 != 0) || y % 400 == 0 ? 366 : 365;
  for (int k = 0; k < mon; ++k) days += kDays[k] + (k == 1 && leap ? 1 : 0);
  days += (uint32_t)(day - 1);
  const uint32_t t = days * 86400UL + (uint32_t)h * 3600UL + (uint32_t)m * 60UL + (uint32_t)sec;
  return t >= kClockSetEpoch ? t : 0;
}

// Whether the clock (`now`, set by `from`) should take the server's time.
inline bool takeServerTime(uint32_t now, uint32_t server, ClockFrom from) {
  if (!server || from == ClockFrom::Internet) return false;
  if (now < kClockSetEpoch) return true;
  return (now > server ? now - server : server - now) > kClockDriftS;
}

// 12.6: the display's heartbeat to Local AI, and how long a long poll may wait.
static const uint32_t kHeartbeatMs = 300000UL;
static const uint32_t kEventsHoldMs = 30000UL;

}  // namespace localai
}  // namespace workshop
