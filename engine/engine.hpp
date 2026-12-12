// The flashing engine: SPEC sections B, C, D, E over an abstract Transport.
//
// Every flow stops at the first failure (SPEC R5) and returns the three
// sentences of SPEC E.6: what failed, the unit's condition, what to do next.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "decide.hpp"
#include "guard.hpp"
#include "images.hpp"
#include "log.hpp"
#include "transport.hpp"

namespace symfw {

extern const char* const kToolVersion;

// SPEC B.1 row 3: the update-mode configuration descriptor measured on
// hardware 2026-12-11, and the only bootloader release accepted (E.2).
extern const uint8_t kUpdateConfigDescriptor[25];
constexpr uint16_t kBootloaderRelease = 0x0008;

// Waits, in milliseconds. Sources in SPEC B.3 to B.8.
struct Waits {
  uint32_t settleAfterAppearMs = 12000;   // R2; DFUF:164
  uint32_t enterExtraMs = 30000;          // B.3 row 4
  uint32_t afterImageTypeMs = 200;        // B.4 row 5
  uint32_t afterDetachReopenMs = 7000;    // B.4 row 8; DFUF:201
  uint32_t afterRestoreIdMs = 200;        // B.6 E1
  uint32_t afterFinalizeMs = 13000;       // B.6 E2; A:1004
  uint32_t afterRevertMs = 200;           // B.6 E3
  uint32_t afterResetMs = 4000;           // B.6 E5; A:1238
  uint32_t afterXmosSectionMs = 5000;     // D15, A.2: the XMOS thread's sleep(5), GUI:361
  uint32_t resetTakenMs = 20000;          // B.6 E4
  uint32_t returnMinMs = 12000;           // B.8 V1; GUI:1290
  uint32_t returnMaxMs = 90000;           // B.8 V1
  uint32_t block0PollMs = 10000;          // B.5 S0
  uint32_t block0DeadlineMs = 180000;     // B.5 S0
  uint32_t pollMs = 250;                  // registry polling, sends nothing
  uint32_t requestTimeoutMs = 5000;       // R2
  uint32_t dnloadTimeoutMs = 10000;       // A:911-912
  int openTries = 5;                      // A:480-572
  uint32_t openRetryMs = 1000;
};

// Where a flow stopped; the unit-condition and recovery sentences are
// derived from this and from what had been sent (SPEC E.6).
enum class Where {
  None,
  Refusal,            // E.1 to E.5: nothing was sent for the refused step
  Discovery,          // no unit / ambiguous
  AppRead,            // B.2
  EnterNotLeft,       // B.3 row 3
  EnterGone,          // B.3 row 4
  UpdateDeviceUnknown,// B.1 row 3 / B.3 row 5
  BeforeWrite,        // B.4, nothing erased yet
  Block0,             // B.5 D0, S0
  MidDownload,        // B.5 Dn, Sn, DN
  EndOfData,          // B.5 DZ, SZ
  EndSequence,        // B.6 E1 to E3
  ResetNotTaken,      // B.6 E4
  ReturnedInUpdateMode, // B.8 V1
  NotReturned,        // B.8 V1
  VerifyMismatch,     // B.8 V2
  LeaveFailed,        // B.7
};
const char* toString(Where w);

struct Stop {
  Where where = Where::None;
  std::string what;       // sentence 1
  std::string condition;  // sentence 2
  std::string next;       // sentence 3
  std::string text() const { return what + " " + condition + " " + next; }
};

struct SectionResult {
  std::string name;        // "Updating HD..." style label without the dots
  std::string file;
  Target target = Target::None;
  uint32_t endId = 0;
  enum class Outcome { Skipped, Verified, SentUnconfirmable, Failed } outcome = Outcome::Skipped;
  std::string note;
};

struct FlowResult {
  bool ok = false;
  Stop stop;                       // meaningful when !ok
  Reads before, after;             // B.2 snapshots (have == false if not taken)
  Decision decision;
  std::vector<SectionResult> sections;
  std::vector<DeviceInfo> devices; // observe
  std::vector<HolderFinding> holders;
  std::vector<std::string> findings;  // preflight findings, human text
  std::string summary;             // one or more sentences for the user
  bool fullyVerified = false;
};

struct FlashRequest {
  Target target = Target::None;
  uint32_t xmosHeaderId = 0;       // Target::Xmos: 1, 2, 3, 4 or 6 (Ethernet test)
  std::string explicitImage;       // optional file name; must agree with the rule
  // SPEC E.4 "recovery": the slot's values recorded before a failed write,
  // used only for values the unit can no longer report. A reported board type
  // of 0 (empty) may use these values only when they came from a complete,
  // stopped engine log of an earlier failed write at this same location and
  // slot. A reported MicPre8 (type 1) is never a writable module slot. For
  // reported types 2..7, the unit's answer remains authoritative.
  bool recovery = false;
  bool haveRecorded = false;
  uint8_t recordedType = 0, recordedRev = 0, recordedStatus = 0, recordedVersion = 0;
  std::string recoveryFromLog;
  bool haveRecoveryRecord = false;
  RecoveryRecord recoveryRecord;
};

struct EngineOptions {
  uint32_t location = 0;           // 0: the only unit attached
  Waits waits;
  // Called with text for the person at the unit (e.g. "switch the unit off
  // and on"). The simulator tests use it to act on the simulated unit.
  std::function<void(const std::string&)> tellUser;
  // Progress in percent of the nine sections (SPEC A.1) and status text (A.5).
  std::function<void(int, const std::string&)> status;
  // SPEC D17. Both belong to the program that hosts the engine; the engine
  // says when. Neither sends anything to the unit.
  // keepAwake(true) is called once before a flow sends its first request and
  // keepAwake(false) once when the flow has ended. It returns an empty string
  // when the Mac is being kept awake (or released), otherwise the reason it
  // could not be. flash and update refuse to start when it could not be.
  std::function<std::string(bool on)> keepAwake;
  // writeWindow(true) is called immediately before block 0 of a download
  // (B.5 D0) and writeWindow(false) when the end sequence (B.6) has been sent
  // or the section has stopped. Between the two the host must refuse to quit.
  // The text returned is written to the log (for example "a request to quit
  // was refused"); it may be empty.
  std::function<std::string(bool inside)> writeWindow;

  // Hooks for a program that shows progress (the app). Each is optional and
  // only observes: none is consulted for a decision and none sends anything.
  // sectionWrite: a section of update() whose image is to be written begins
  // (the checks before the write follow; a refusal still stops it).
  std::function<void(const std::string& label, Target target, const std::string& file)> sectionWrite;
  // sectionDone: a section of update() was written and verified, or skipped.
  // `now` is what the unit reports after it (the latest B.2 result).
  std::function<void(const SectionResult& section, const Reads& now)> sectionDone;
  // downloadProgress: a data block of B.5 was acknowledged (1 .. blocks).
  std::function<void(uint32_t block, uint32_t blocks)> downloadProgress;

  // Guard flag of the app, as --accept-one-way-write is for `symfw flash`:
  // when false, update() refuses to write a module FPGA (the module's
  // present image cannot be read out or put back). symfw leaves it true.
  bool moduleWritesAccepted = true;
};

class Engine {
 public:
  Engine(Transport& transport, Log& log, ImageStore& images, EngineOptions options);

  // SPEC F stage 1: registry and host inspection only. Sends nothing.
  FlowResult observe();
  // SPEC B.2.
  FlowResult read();
  // SPEC F stage 3: B.3, B.4 rows 1 to 4, B.7, then B.8 V1 and a read.
  FlowResult enterLeave();
  // SPEC F stage 4: B.3, B.4 complete (XMOS: no row 5), B.7, V1 and a read.
  FlowResult armLeave();
  // Reads and decides; writes nothing.
  FlowResult plan(bool force);
  // One target (SPEC B.9 rows 1 and 2) with verification.
  FlowResult flash(const FlashRequest& request);
  // The composite Update / Force Updates flow (SPEC A.3 to A.5).
  FlowResult update(bool force);
  // SPEC B.9 "Leave update mode".
  FlowResult leave();
  // SPEC B.9 "Start image (id)", tool only.
  FlowResult startImage(uint32_t id);

  const Guard& guard() const { return guard_; }

 private:
  struct Failure {
    Stop stop;
    bool tryLeave = false;  // B.7 is the prescribed next step
  };
  struct DownloadState {
    Target target = Target::None;
    const ImageSpec* image = nullptr;
    uint32_t endId = 0;
    bool block0Sent = false;
    bool allDataAcked = false;   // SZ answered dfuIDLE
    uint32_t blocksTotal = 0;
    uint32_t lastBlock = 0;
  };

  // --- plumbing
  void note(char kind, const std::string& text);
  void decision(const std::string& what, const std::string& why);
  void state(const std::string& text);
  void wait(uint32_t ms, const std::string& why);
  [[noreturn]] void fail(Where where, const std::string& what, bool tryLeave = false);
  Stop makeStop(Where where, const std::string& what) const;
  Transfer request(uint16_t vid, uint16_t pid, const Setup& setup, const Bytes& out, uint32_t timeoutMs);
  Transfer configure();
  FlowResult run(const char* flowName, const std::function<void(FlowResult&)>& body);
  void recover(Failure& f, FlowResult& result);

  // --- steps
  void preflight(FlowResult& result, bool refuse);
  std::vector<DeviceInfo> units(const std::vector<DeviceInfo>& all) const;
  DeviceInfo selectUnit(FlowResult& result);
  bool knownUpdateDevice(const DeviceInfo& d, std::string& why) const;
  void requireImages(const std::vector<const ImageSpec*>& needed);
  void adopt(const DeviceInfo& d, uint64_t firstSeenUs, bool restarted);
  void settle();
  void openUnit();
  void closeUnit();
  Reads readVersions(bool identifyOn);
  uint64_t readUniqueId();
  void identify(bool on);
  void enterUpdateMode();
  void arm(Target target, ImageKind kind, int throughRow);
  Io sendLeave();
  void download(const ImageSpec& image, const Bytes& bytes, Target target);
  Io endSequence(Target target, uint32_t endId);
  // Waits for the unit to come back after a restart: a Symphony I/O of a new
  // enumeration AT THE UNIT'S LOCATION (SPEC B.8 V1, A.6, D11). A device at
  // any other location is another unit and is never returned, whatever else
  // is or is not on the bus.
  enum class Returned { App, Update, Absent, StillThere };
  Returned waitReturn(uint64_t sinceUs, uint64_t oldSession, uint32_t minMs, uint32_t maxMs, DeviceInfo& out,
                      uint64_t& firstSeenUs);
  // Returns false only when `updateReturnAllowed` and the unit came back in
  // update mode (accepted as the known bootloader, a new enumeration seen by this run).
  bool awaitAppMode(uint64_t sinceUs, uint64_t oldSession, uint16_t expectPid, bool otherModeAllowed,
                    const std::string& context, bool updateReturnAllowed = false);
  void ensureFreshUpdateSession();
  void leaveAndReturn(FlowResult& result, bool compare);
  SectionResult runSection(const ImageSpec& image, Target target, uint32_t endId, FlowResult& result,
                           const std::string& label, bool updateReturnAllowed = false);
  void verifyAfter(const ImageSpec& image, Target target, uint32_t endId, const Reads& before, const Reads& after,
                   SectionResult& section);
  std::string conditionText(Where where) const;
  std::string nextText(Where where) const;
  // Symphony I/O devices listed at a location other than the unit's.
  std::string othersText(const std::vector<DeviceInfo>& listed) const;
  // SPEC D17.
  void openWriteWindow();
  void closeWriteWindow();
  void requireAwake(const char* flow);

  Transport& t_;
  Log& log_;
  ImageStore& images_;
  EngineOptions opt_;
  Guard guard_;

  // The unit this run works on.
  bool haveUnit_ = false;
  DeviceInfo unit_;            // current enumeration
  // The location of the unit that was selected. Set once per flow, at
  // selection, and never changed: the unit is the device at this location in
  // either mode (both modes of the test unit appear at one location, hardware
  // 2026-12-11; a location ID names a port, not a device). adopt() refuses
  // any device elsewhere.
  uint32_t unitLocation_ = 0;
  std::string othersAtReturn_;  // other units listed when the unit was last found absent
  bool awakeAsked_ = false, awakeHeld_ = false;
  std::string awakeProblem_;
  bool haveUniqueId_ = false;
  uint64_t uniqueIdBefore_ = 0;
  bool windowOpen_ = false;
  uint16_t appPidBefore_ = 0;  // mode recorded before the current section (B.3 row 2)
  Reads reads_;                // latest B.2 result
  DownloadState dl_;
  const ImageSpec* recoveryImage_ = nullptr;  // accepted by the recovery flag for this flow (E.4)
  // What this flow has completed on the unit so far (an image written and
  // the unit told to start it; a start-image request accepted). A stop after
  // that must not say that nothing was changed (SPEC E.6).
  std::vector<std::string> done_;
  std::string doneText() const;
  static std::string restartClause(Io f0, bool afterStartImage);
  // Update flow: XMOS images of this run verified so far, and still to do.
  // A stop that leaves some unwritten after at least one was written or
  // begun must say that a plain Update may not write them (it decides from
  // the running image's version alone, SPEC A.3 item 1).
  int xmosDone_ = 0, xmosLeft_ = 0;
};

// The requests of a clean run, as the SPEC tables give them, for --dry-run.
// One line per request in SPEC notation ("VVVV:PPPP  setup | data length").
std::vector<std::string> plannedRequests(const char* flow, Target target, const ImageSpec* image, uint32_t endId);

}  // namespace symfw
