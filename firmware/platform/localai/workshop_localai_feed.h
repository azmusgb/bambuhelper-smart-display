#pragma once

// Workshop OS 12.3.10: Local AI cards for the calm idle screen (rules: workshop_localai_feed_core.hpp).
// 31 Oct 2026: the same feed from Local AI or Pi Hub, whichever the display is paired with (see Backend).

#include "workshop_localai_feed_core.hpp"

#include <cstddef>
#include <cstdint>

namespace workshop {
namespace lab {
struct Sheet;  // the Judge it sheet (workshop_lab_judge.hpp)
}
}  // namespace workshop

struct WorkshopLocalAiFeedSnapshot {
    workshop::localai::Card cards[workshop::localai::kMaxCards]{};
    std::uint8_t count{0};
    // 26 Oct 2026: Pi Hub's one "Needs you" list as Local AI passes it on (feed `needs`); needsFromPi is false when
    // the feed came without it (Pi Hub not answering), and Home falls back to the cards.
    workshop::localai::Need needs[workshop::localai::kMaxNeeds]{};
    std::uint8_t needCount{0};
    bool needsFromPi{false};
    std::uint16_t needsTotal{0};  // the feed's needsCount (Pi Hub's whole list; at most six are sent), for "+N more"
    bool configured{false};
    bool busy{false};
    std::uint32_t lastSuccessAtMs{0};
    std::uint32_t lastAttemptAtMs{0};
    std::uint8_t failures{0};
    // 31 Oct 2026: which service the cards come from, and the feed's ai.available (-1 the feed didn't say, as Local AI
    // never does; 0 the AI is away; 1 it is there).
    workshop::localai::Backend backend{workshop::localai::Backend::LocalAi};
    std::int8_t aiAvailable{-1};
    char status[96]{};
};

// 26 Oct 2026: the snapshot's small fields, for the UI's many "is it set up / fresh / how many" questions; the whole
// snapshot (about 3 KB: eight cards and six needs, 31 Oct 2026) is copied only where the cards or needs themselves are
// read. 31 Oct 2026: busy and failures too, so the portal's status route reads this and one card at a time.
struct WorkshopLocalAiFeedStatus {
    bool configured{false};
    bool busy{false};
    std::uint8_t failures{0};
    std::uint32_t lastSuccessAtMs{0};
    std::uint8_t count{0};
    std::uint8_t needCount{0};
    bool needsFromPi{false};
    workshop::localai::Backend backend{workshop::localai::Backend::LocalAi};
    std::int8_t aiAvailable{-1};
    workshop::localai::ClockFrom clockFrom{workshop::localai::ClockFrom::None};  // 31 Dec 2026: what set the clock
    char status[96]{};
};

// 31 Oct 2026: what idle Home draws from the feed, chosen under the feed's lock (workshop::localai::homeTop): its two
// rows, whether the cards are fresh and Pi Hub's list came with them, how many fresh cards, and the header's weather.
// About 480 bytes, instead of the whole snapshot.
struct WorkshopLocalAiFeedHome {
    workshop::localai::HomeTop top{};
    bool fresh{false};
    bool needsFromPi{false};
    std::uint8_t count{0};  // fresh cards (0 when stale)
    char weather[24]{};     // "66° Sunny"; empty without a fresh weather card
};

// What the UI reads of the task's work besides the cards. One request at a time runs on the feed's task.
struct WorkshopLocalAiExtras {
    bool live{false};            // the long poll is working (news in about 2 s)
    // 12.7: pairing from the touchscreen
    bool pairBusy{false};
    bool pairOk{false};
    std::uint32_t pairSeq{0};
    char pairStatus[96]{};
    // 26 Oct 2026: the Judge it sheet (GET /api/display/lab/judge, POST /api/display/lab/verdict): a flag while one
    // runs, a counter of finished ones, the HTTP status and Local AI's words when it said no.
    bool judgeBusy{false};
    bool judgeOk{false};
    std::uint16_t judgeCode{0};
    std::uint32_t judgeSeq{0};
    bool verdictBusy{false};
    bool verdictOk{false};
    std::uint16_t verdictCode{0};
    std::uint32_t verdictSeq{0};
    char judgeStatus[96]{};  // the last judge or verdict request's error, whole characters
};

void workshopLocalAiFeedBegin();
void workshopLocalAiFeedLoop();
// address: the service's IPv4 address; tlsName: the name on its certificate; key: its display key (Local AI: wsd_,
// Pi Hub: hubd_); caPem: its CA certificate (PEM); backend: which service it is (31 Oct 2026). False when any is not
// acceptable; nothing is saved then.
bool workshopLocalAiFeedConfigure(const char* address, const char* tlsName, const char* key, const char* caPem,
                                  workshop::localai::Backend backend = workshop::localai::Backend::LocalAi);
void workshopLocalAiFeedClear();
WorkshopLocalAiFeedSnapshot workshopLocalAiFeedSnapshot();
WorkshopLocalAiFeedStatus workshopLocalAiFeedStatus();
// Card `i` of the last feed into *out; false when there is no such card.
bool workshopLocalAiFeedCard(std::uint8_t i, workshop::localai::Card* out);
// 31 Oct 2026: idle Home's rows into *out, leaving out the card Later hid (`hiddenCardId`, nullptr for none); the
// weather only when `withWeather`.
// `pictureHere`: this display had a picture from the printer camera itself a short while ago (localai::homeTop).
void workshopLocalAiFeedHome(const char* hiddenCardId, bool withWeather, bool pictureHere, WorkshopLocalAiFeedHome* out);
// 31 Dec 2026: all the words of the warning with this id (workshop::localai::needDetail); empty when it is gone.
void workshopLocalAiFeedNeedDetail(const char* id, char* out, size_t len);
WorkshopLocalAiExtras workshopLocalAiFeedExtras();
// 12.6: the oldest message Local AI left that the UI hasn't taken; false when there is none.
bool workshopLocalAiFeedTakeMessage(workshop::localai::Message* out);
// 26 Oct 2026: Judge it. Asks Local AI for the sheet of the judge card's `run` (false when not set up, busy, or not a
// run id); copies the last sheet read into *out (false while a read runs or none came); sends a verdict body made by
// workshop::lab::LabJudge::beginSend under its `requestId` (at most 4 KB; false when busy). Accepted means Local AI
// answered 2xx naming that id, whatever the request's status (a resent id answers with its current one).
bool workshopLocalAiFeedJudgeLoad(const char* run);
bool workshopLocalAiFeedJudgeSheet(workshop::lab::Sheet* out);
bool workshopLocalAiFeedJudgeSend(const char* body, const char* requestId);
// Clear plate through the paired service, which checks the printer's state, then clears the plate and its errors in
// Bambuddy. Sent once, never again by itself; false (nothing sent) when not set up or one is already on its way.
struct WorkshopLocalAiClear {
    bool busy{false};
    bool ok{false};          // the last one: the service said yes
    std::uint32_t seq{0};    // counts finished requests
    char status[96]{};       // why the last one didn't go through
};
bool workshopLocalAiFeedClearPrinter();
WorkshopLocalAiClear workshopLocalAiFeedClearState();
// Whether the plate waits to be cleared, from the last fresh feed (workshop::localai::plateFrom).
workshop::localai::Plate workshopLocalAiFeedPlate();
// 12.7: pairs with Local AI at `address` with the 6-digit code it shows (Services › Workshop display › Pair display);
// on success the settings are saved as by the portal. False when the address or code is not acceptable, or busy.
// 31 Oct 2026: or with Pi Hub (backend PiHub), the same way: its CA, its certificate name, its key.
bool workshopLocalAiFeedPair(const char* address, const char* code,
                             workshop::localai::Backend backend = workshop::localai::Backend::LocalAi);
// The saved address ("" when not set up).
void workshopLocalAiFeedAddress(char* out, std::size_t len);
// 31 Oct 2026: how many pairings have finished, and (when `busy` is given) whether one runs, without copying the
// extras.
std::uint32_t workshopLocalAiFeedPairSeq(bool* busy);
// 31 Oct 2026: the saved backend (Local AI when not set up).
workshop::localai::Backend workshopLocalAiFeedBackend();
// Free entries in the default NVS partition (32 bytes each), for the portal's status.
std::size_t workshopLocalAiFeedNvsFreeEntries();
