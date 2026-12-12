#include "engine.hpp"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace symfw {

const char* const kToolVersion = "symfw 0.1.0";

// SPEC B.1 row 3 (hardware 2026-12-11).
const uint8_t kUpdateConfigDescriptor[25] = {0x09, 0x02, 0x19, 0x00, 0x01, 0x01, 0x00, 0xC0, 0x32,
                                             0x09, 0x04, 0x00, 0x01, 0x00, 0xFE, 0x01, 0x00, 0x00,
                                             0x07, 0x21, 0x07, 0xFA, 0x00, 0x40, 0x00};

const char* toString(Where w) {
  switch (w) {
    case Where::None: return "none";
    case Where::Refusal: return "refusal";
    case Where::Discovery: return "discovery";
    case Where::AppRead: return "app-read";
    case Where::EnterNotLeft: return "enter-not-left";
    case Where::EnterGone: return "enter-gone";
    case Where::UpdateDeviceUnknown: return "update-device-unknown";
    case Where::BeforeWrite: return "before-write";
    case Where::Block0: return "block-0";
    case Where::MidDownload: return "mid-download";
    case Where::EndOfData: return "end-of-data";
    case Where::EndSequence: return "end-sequence";
    case Where::ResetNotTaken: return "reset-not-taken";
    case Where::ReturnedInUpdateMode: return "returned-in-update-mode";
    case Where::NotReturned: return "not-returned";
    case Where::VerifyMismatch: return "verify-mismatch";
    case Where::LeaveFailed: return "leave-failed";
  }
  return "?";
}

namespace {

bool isUpdate(const DeviceInfo& d) { return d.vid == kVidUpdate && d.pid == kPidUpdate; }
bool isCurrentApp(const DeviceInfo& d) { return d.vid == kVidApp && imageIdOfPid(d.pid) != 0; }
// SPEC B.1 row 1: the legacy ids are accepted only with these product names
// (S:157-206; A:376-478).
bool isLegacyApp(const DeviceInfo& d) {
  if (d.vid != kVidApp) return false;
  if (d.pid == 0x0006) return d.productName == "Symphony I/O : Symphony" || d.productName == "SymphonyIO USB 2.0 Audio";
  if (d.pid == 0x0008) return d.productName == "Symphony I/O : Standalone";
  if (d.pid == 0x0009) return d.productName == "Symphony I/O : Pro Tools HD";
  return false;
}
bool isSymphony(const DeviceInfo& d) { return isUpdate(d) || isCurrentApp(d) || isLegacyApp(d); }

std::string devText(const DeviceInfo& d) {
  return hex16(d.vid) + ":" + hex16(d.pid) + " release " + hex16(d.bcdDevice) + " at location " + hex32(d.location);
}

std::string ioText(const Transfer& t) {
  if (!t.native) return toString(t.io);
  return std::string(toString(t.io)) + " native=0x" + hex32(t.native) + " (" + nativeErrorName(t.native) + ")";
}

// SPEC B.4 row 3 / D4: interface class 0xFE subclass 0x01 in the
// configuration descriptor bytes.
bool hasDfuInterface(const Bytes& cfg) {
  size_t i = 0;
  while (i + 2 <= cfg.size()) {
    uint8_t len = cfg[i], type = cfg[i + 1];
    if (len < 2 || i + len > cfg.size()) return false;
    if (type == 0x04 && len >= 9 && cfg[i + 5] == 0xFE && cfg[i + 6] == 0x01) return true;
    i += len;
  }
  return false;
}

Setup setup(uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t length) {
  Setup s;
  s.bmRequestType = type;
  s.bRequest = req;
  s.wValue = value;
  s.wIndex = index;
  s.wLength = length;
  return s;
}

std::string targetWords(Target t, uint32_t endId) {
  switch (t) {
    case Target::Xmos: return "XMOS image (end-sequence id " + std::to_string(endId) + ")";
    case Target::MainFpga: return "main FPGA image";
    case Target::Slot1: return "primary module FPGA image";
    case Target::Slot2: return "secondary module FPGA image";
    default: return "image";
  }
}

// SPEC E.4, last clause of the second item: with the recovery flag and the
// values recorded before a failed write, an explicitly named image is judged
// by those recorded values, not by the rule applied to what the unit reports
// now (after a failed module write the unit may report no status for either
// slot). `r` already holds the recorded values for `slot`.
std::string refuseRecoveryImage(const Reads& r, int slot, const ImageSpec* image) {
  if (!image || image->kind != ImageKind::Module) return "the file is not a module FPGA image";
  if (!boardInstalled(r.boardType[slot]))
    return "the recorded board type " + std::to_string(int(r.boardType[slot])) + " has no module image";
  if (r.mainFpga == 0x00 || r.mainFpga == 0xFF)
    return "the main FPGA version does not read back (" + hex8(r.mainFpga) + "); module sections must not run until it does";
  PageSize page = pageSizeFromStatus(r.status[slot]);
  if (page == PageSize::Unknown) return "the recorded flash status byte " + hex8(r.status[slot]) + " is not a plausible status";
  std::string key = moduleImageKey(r.boardType[slot], r.hwRev[slot]);
  if (key != image->key)
    return "the recorded board type and hardware revision give the image key " + key + ", which is not this file's";
  if (page == PageSize::P512 && !image->safe)
    return "the recorded flash status says 512-byte pages, for which only the Safe file is written";
  return "";
}

// SPEC E.4: the recovery flag exists because, after a failed module write,
// values "may no longer be readable". It does not let a typed value replace
// one the unit reports now. Three things the unit can still report usably:
//  - the board type: decoded from the running main FPGA's BoardCfg1 register
//    (APP SymphonyIOMainFPGA.cpp:296-379), not from the module, so a type of
//    2..7 stands whatever state the module's own FPGA is in;
//  - the flash status byte, when it has the AT45DB321D pattern (D9);
//  - the hardware revision, which comes from the module's FPGA (APP
//    SymphonyIOAnalogFPGA.cpp:174, through the board object,
//    SymphonyIOMainController.cpp:459-480): only when that module runs, that
//    is when its FPGA version reads as something other than 00 or FF and its
//    flash status is plausible.
// Returns the contradiction, or an empty string.
std::string recordedContradictsUnit(const Reads& now, int slot, const FlashRequest& q) {
  const std::string name = "slot " + std::to_string(slot + 1);
  if (boardInstalled(now.boardType[slot]) && now.boardType[slot] != q.recordedType)
    return "the unit reports " + name + " board type " + std::to_string(int(now.boardType[slot])) +
           " now, and the recorded board type is " + std::to_string(int(q.recordedType));
  PageSize reported = now.statusRead[slot] ? pageSizeFromStatus(now.status[slot]) : PageSize::Unknown;
  PageSize recorded = pageSizeFromStatus(q.recordedStatus);
  if (reported != PageSize::Unknown && recorded != PageSize::Unknown && reported != recorded)
    return "the unit reports " + name + " flash status " + hex8(now.status[slot]) + " (" + toString(reported) +
           "-byte pages) now, and the recorded status " + hex8(q.recordedStatus) + " says " + toString(recorded) + "-byte pages";
  bool moduleRuns = now.moduleRead[slot] && now.moduleFpga[slot] != 0x00 && now.moduleFpga[slot] != 0xFF &&
                    reported != PageSize::Unknown;
  if (boardInstalled(now.boardType[slot]) && moduleRuns && now.revRead[slot] &&
      moduleImageKey(now.boardType[slot], now.hwRev[slot]) != moduleImageKey(q.recordedType, q.recordedRev))
    return "the unit reports " + name + " hardware revision " + hex8(now.hwRev[slot]) + " from a module that runs, which gives the image key " +
           moduleImageKey(now.boardType[slot], now.hwRev[slot]) + ", and the recorded revision " + hex8(q.recordedRev) + " gives " +
           moduleImageKey(q.recordedType, q.recordedRev);
  return "";
}

}  // namespace

Engine::Engine(Transport& transport, Log& log, ImageStore& images, EngineOptions options)
    : t_(transport), log_(log), images_(images), opt_(std::move(options)) {}

// ------------------------------------------------------------------ plumbing

void Engine::note(char kind, const std::string& text) { log_.line(kind, t_.nowUs(), text); }
void Engine::decision(const std::string& what, const std::string& why) { note('D', what + " | reason: " + why); }
void Engine::state(const std::string& text) { note('S', text); }
void Engine::wait(uint32_t ms, const std::string& why) {
  if (ms == 0) return;
  note('W', std::to_string(ms) + " ms: " + why);
  t_.sleepMs(ms);
}

std::string Engine::conditionText(Where where) const {
  auto incomplete = [&]() -> std::string {
    switch (dl_.target) {
      case Target::Xmos:
        return "The mode image with header id " + std::to_string(dl_.image ? dl_.image->headerId : 0) +
               " is erased or incomplete; the other mode images and the factory image are intact, and the unit "
               "starts in update mode if that image is the selected one, otherwise in its restore image.";
      case Target::Slot1:
        return "The primary module's FPGA image is erased or incomplete and the module does not work; the "
               "secondary module is disabled as well while it is in this state; the XMOS images and the main "
               "FPGA are untouched.";
      case Target::Slot2:
        return "The secondary module's FPGA image is erased or incomplete and the module does not work; the XMOS "
               "images and the main FPGA are untouched.";
      case Target::MainFpga:
        return "The main FPGA image is erased or incomplete; the unit starts its XMOS image but passes no audio "
               "and reports no modules; the XMOS images and the module flashes are untouched.";
      default: return "The image on the unit is incomplete.";
    }
  };
  bool inUpdate = haveUnit_ && isUpdate(unit_);
  // What this run has put on the unit so far: every image whose blocks were
  // all acknowledged and whose end sequence was sent, or nothing.
  const std::string sent = done_.empty() ? std::string("Nothing was written. ") : doneText() + " ";
  switch (where) {
    case Where::None: return "";
    case Where::Refusal:
    case Where::Discovery:
      if (dl_.block0Sent && !dl_.allDataAcked) return incomplete();
      if (inUpdate) return "Nothing was written; the unit is in update mode.";
      return done_.empty() ? "Nothing was sent that changes the unit." : doneText() + " Nothing else was sent that changes the unit.";
    case Where::AppRead: return done_.empty() ? "Nothing was changed." : doneText() + " Nothing else was changed.";
    case Where::EnterNotLeft: return "The unit did not enter update mode; nothing was changed.";
    case Where::EnterGone:
      return "The unit left its normal mode and has not appeared in update mode; nothing was written.";
    case Where::UpdateDeviceUnknown:
      return "This unit's update mode is not the one this tool was built for (bootloader release 0.0.8 with the "
             "known descriptor); nothing was sent to it and nothing was written.";
    case Where::BeforeWrite: return "Nothing was written; the unit is in update mode.";
    case Where::Block0:
      return "The old image has been erased or partly erased and the new one is not written. " + incomplete();
    case Where::MidDownload:
      return "Writing stopped at block " + std::to_string(dl_.lastBlock) + " of " + std::to_string(dl_.blocksTotal) +
             "; the image on the unit is incomplete. " + incomplete();
    case Where::EndOfData:
      return "All data was sent but the unit did not confirm the end of the image. " + incomplete();
    case Where::EndSequence: return "The image was written; the unit has not been told to start it.";
    // The four stops below come after the unit was told to restart: by the end
    // sequence of a section, by "start image", or by B.7 with nothing written.
    // Each first says which of these it was (SPEC E.6: the condition of the
    // unit includes what this run put on it), then where the unit is now.
    case Where::ResetNotTaken: return sent + "The unit is still in update mode.";
    case Where::ReturnedInUpdateMode:
      return sent + "The unit could not start the image; it is in update mode and can be updated again.";
    case Where::NotReturned: return sent + "The unit has not come back on the bus.";
    case Where::VerifyMismatch:
      return sent + (haveUnit_ && !inUpdate
                         ? std::string("The unit is running in ") + modeName(imageIdOfPid(unit_.pid)) + " mode."
                         : "The unit's mode is not known.");
    case Where::LeaveFailed: return "Nothing was written; the unit may still be in update mode.";
  }
  return "";
}

// How a piece of completed work ended: with 40 F0 acknowledged, or with 40 F0
// sent and no acknowledgement seen (the unit may or may not have received it;
// a unit that restarts within 50 ms can also answer with an error, B.6 E4).
std::string Engine::restartClause(Io f0, bool afterStartImage) {
  if (f0 == Io::Ok) return afterStartImage ? " and to restart" : " and the unit was told to restart";
  return std::string(afterStartImage ? "; " : " and ") + "the request to restart (40 F0) was sent but not acknowledged (" + toString(f0) + ")";
}

std::string Engine::doneText() const {
  std::string s = "This run had already completed: ";
  for (size_t i = 0; i < done_.size(); i++) s += (i ? "; " : "") + done_[i];
  return s + ".";
}

std::string Engine::nextText(Where where) const {
  auto afterIncomplete = [&]() -> std::string {
    switch (dl_.target) {
      case Target::Xmos:
        return "Switch the unit off and on, then write this image again; this can be repeated.";
      case Target::Slot1:
      case Target::Slot2: {
        int i = dl_.target == Target::Slot1 ? 0 : 1;
        return "Restart the unit, then run this module section again with the values recorded before the write "
               "(board type " + std::to_string(int(reads_.boardType[i])) + ", hardware revision " +
               hex8(reads_.hwRev[i]) + ", flash status " + hex8(reads_.status[i]) + ", FPGA version " +
               hex8(reads_.moduleFpga[i]) + ", image " + (dl_.image ? dl_.image->file : "?") + ").";
      }
      case Target::MainFpga:
        return "Restart the unit and run the main FPGA section again; do not run a module section until the main "
               "FPGA version reads back.";
      default: return "Restart the unit and run the flow again.";
    }
  };
  switch (where) {
    case Where::None: return "";
    case Where::Refusal:
      if (dl_.block0Sent && !dl_.allDataAcked) return afterIncomplete();
      return "Correct what is named and run the command again.";
    case Where::Discovery: return "Connect the unit directly to this Mac, switch it on, wait 15 s and try again.";
    case Where::AppRead: return "Check that nothing else is using the unit and try again.";
    case Where::EnterNotLeft: return "Restart the unit and try again.";
    case Where::EnterGone:
      return "Switch it off and on; it starts in the mode it last ran in if its restore setting is valid.";
    case Where::UpdateDeviceUnknown: return "Switch the unit off and on.";
    case Where::BeforeWrite: return "Switch the unit off and on; nothing was written.";
    case Where::Block0:
    case Where::MidDownload:
    case Where::EndOfData: return afterIncomplete();
    case Where::EndSequence:
      return "Switch the unit off and on (it starts its previous restore image), then run the update again.";
    case Where::ResetNotTaken: return "Switch the unit off and on.";
    case Where::ReturnedInUpdateMode: return "Run the update again.";
    case Where::NotReturned: return "Switch the unit off and on, then read its versions.";
    case Where::VerifyMismatch: return "Do not continue with further sections; read the versions again and compare with this log.";
    case Where::LeaveFailed: return "Switch the unit off and on; nothing was written.";
  }
  return "";
}

Stop Engine::makeStop(Where where, const std::string& what) const {
  Stop s;
  s.where = where;
  s.what = what;
  s.condition = conditionText(where);
  s.next = nextText(where);
  return s;
}

void Engine::fail(Where where, const std::string& what, bool tryLeave) {
  Failure f;
  f.stop = makeStop(where, what);
  f.tryLeave = tryLeave;
  throw f;
}

Transfer Engine::request(uint16_t vid, uint16_t pid, const Setup& s, const Bytes& out, uint32_t timeoutMs) {
  uint16_t hv = 0, hp = 0;
  Io id = t_.handleIdentity(hv, hp);
  if (id != Io::Ok) {
    // The handle no longer has a device behind it: nothing can be sent.
    note('A', "request " + setupBytes(s) + " not sent: the open handle reports " + toString(id));
    Transfer x;
    x.io = id == Io::NotOpen ? Io::NotOpen : Io::NoDevice;
    return x;
  }
  std::string refusal = guard_.check(hv, hp, vid, pid, s, out.size(), timeoutMs, timeoutMs, t_.nowUs());
  if (!refusal.empty()) {
    decision("request " + setupBytes(s) + " to " + hex16(hv) + ":" + hex16(hp) + " NOT sent", refusal);
    fail(Where::Refusal, "The engine refused to send request " + setupBytes(s) + ": " + refusal + ".",
         haveUnit_ && isUpdate(unit_) && !dl_.block0Sent);
  }
  const bool pureAppRead = !isUpdate(unit_) && (s.bmRequestType & 0x80) &&
                           (s.bmRequestType & 0x60) == 0x40 && out.empty() &&
                           (s.bRequest == 0xA0 || s.bRequest == 0xA1 || s.bRequest == 0xF2 ||
                            s.bRequest == 0xF3 || s.bRequest == 0xA6 || s.bRequest == 0xD0);
  for (int attempt = 0; attempt < (pureAppRead ? 2 : 1); attempt++) {
    if (attempt) {
      wait(500, "one app-mode read retry after a stall or timeout");
      note('N', "retrying pure app-mode read " + setupBytes(s) + " once after " +
                       (attempt == 1 ? std::string("the prior transport failure") : std::string("failure")));
    }
    log_.requestBegin(t_.nowUs(), hv, hp, s, out, timeoutMs, timeoutMs);
    Transfer r = t_.control(s, out, timeoutMs, timeoutMs);
    log_.requestEnd(r);
    guard_.sent(hv, s, r.io);
    if (r.io != Io::Ok) note('N', "transport failure for request " + setupBytes(s) + ": " + ioText(r));
    if (attempt == 0 && pureAppRead && (r.io == Io::Stall || r.io == Io::Timeout)) continue;
    return r;
  }
  Transfer impossible;
  impossible.io = Io::TransferError;
  return impossible;
}

Transfer Engine::configure() {
  uint16_t hv = 0, hp = 0;
  Setup s = setup(0x00, 9, 1, 0, 0);
  Io id = t_.handleIdentity(hv, hp);
  if (id != Io::Ok) {
    note('A', "SET_CONFIGURATION(1) not sent: the open handle reports " + std::string(toString(id)));
    Transfer x;
    x.io = Io::NoDevice;
    return x;
  }
  std::string refusal = guard_.check(hv, hp, kVidUpdate, kPidUpdate, s, 0, opt_.waits.requestTimeoutMs,
                                     opt_.waits.requestTimeoutMs, t_.nowUs());
  if (!refusal.empty()) {
    decision("SET_CONFIGURATION(1) NOT sent", refusal);
    fail(Where::Refusal, "The engine refused to send SET_CONFIGURATION(1): " + refusal + ".", false);
  }
  note('A', "SetConfiguration(1) begins; IOUSBLib SetConfiguration has no timeout argument");
  log_.requestBegin(t_.nowUs(), hv, hp, s, {}, opt_.waits.requestTimeoutMs, opt_.waits.requestTimeoutMs);
  Transfer r = t_.setConfiguration(1);
  log_.requestEnd(r);
  note('A', "SetConfiguration(1) returned " + std::string(toString(r.io)) +
                 (r.native ? " native=0x" + hex32(r.native) + " (" + nativeErrorName(r.native) + ")" : ""));
  return r;
}

FlowResult Engine::run(const char* flowName, const std::function<void(FlowResult&)>& body) {
  FlowResult result;
  guard_ = Guard();
  haveUnit_ = false;
  unit_ = DeviceInfo();
  unitLocation_ = 0;
  othersAtReturn_.clear();
  windowOpen_ = false;
  awakeAsked_ = awakeHeld_ = false;
  awakeProblem_.clear();
  appPidBefore_ = 0;
  haveUniqueId_ = false;
  uniqueIdBefore_ = 0;
  reads_ = Reads();
  dl_ = DownloadState();
  recoveryImage_ = nullptr;
  done_.clear();
  xmosDone_ = xmosLeft_ = 0;
  state(std::string("flow start: ") + flowName);
  // SPEC D17: the Mac is kept awake for the whole flow. observe sends nothing.
  if (std::string(flowName) != "observe") {
    if (opt_.keepAwake) {
      awakeAsked_ = true;
      awakeProblem_ = opt_.keepAwake(true);
      awakeHeld_ = awakeProblem_.empty();
      note('A', awakeHeld_ ? "D17: the Mac is kept awake until this flow ends"
                           : "D17: the Mac could NOT be kept awake: " + awakeProblem_);
    } else {
      note('N', "D17: the program hosting the engine supplied no way to keep the Mac awake; nothing prevents sleep during this flow");
    }
  }
  try {
    body(result);
    result.ok = true;
  } catch (Failure& f) {
    recover(f, result);
    // SPEC E.3 gives "run the update again" as the recovery for an XMOS
    // image. The original's rule (A.3 item 1, GUI:1348-1458) marks the XMOS
    // images from the version of the image that is running, so once the unit
    // runs a current image a plain Update no longer writes the others, even
    // one that is erased. Say what does write them. DISCREPANCIES D-C3.
    if (xmosLeft_ > 0 && (xmosDone_ > 0 || (dl_.target == Target::Xmos && dl_.block0Sent))) {
      std::string& n = f.stop.next;
      if (!n.empty() && n.back() == '.') n.pop_back();
      n += "; " + std::to_string(xmosLeft_) + " of the five XMOS images were not completed in this run, and a plain Update "
           "decides from the running image's version alone, so use Force Updates to write them.";
    }
    result.ok = false;
    result.stop = f.stop;
    note('E', std::string("stop (") + toString(f.stop.where) + "): " + f.stop.text());
  }
  closeUnit();
  closeWriteWindow();
  if (awakeAsked_) {
    std::string problem = awakeHeld_ ? opt_.keepAwake(false) : std::string();
    if (awakeHeld_) note('A', problem.empty() ? "D17: the Mac is no longer kept awake" : "D17: releasing the keep-awake request failed: " + problem);
    awakeAsked_ = awakeHeld_ = false;
  }
  if (reads_.have && !result.after.have && result.ok) result.after = reads_;
  state(std::string("flow end: ") + flowName + (result.ok ? " completed" : " stopped"));
  return result;
}

// SPEC R5: after a stop the engine does only what the row's text says. For
// the rows of B.4 that is B.7 (leave without writing).
void Engine::recover(Failure& f, FlowResult&) {
  if (!f.tryLeave || !haveUnit_ || !isUpdate(unit_) || dl_.block0Sent) return;
  decision("leave update mode without writing (B.7)", "the failed step's recovery is B.7 and nothing was written");
  try {
    if (!t_.isOpen()) {
      Io io = t_.open(unit_);
      note('A', std::string("open ") + devText(unit_) + " -> " + toString(io));
      if (io != Io::Ok) throw Failure();
    }
    Io restart = sendLeave();
    uint64_t since = t_.nowUs(), old = unit_.sessionId;
    closeUnit();
    DeviceInfo d;
    uint64_t seen = 0;
    Returned r = waitReturn(since, old, opt_.waits.returnMinMs, opt_.waits.returnMaxMs, d, seen);
    if (r == Returned::App) {
      adopt(d, seen, true);
      f.stop.condition = std::string("Nothing was written; the unit was restarted and is back in ") +
                         modeName(imageIdOfPid(d.pid)) + " mode.";
      f.stop.next = "Run the command again.";
    } else if (r == Returned::Update) {
      adopt(d, seen, true);
      guard_.newBootloaderSession(true);
      f.stop.condition = "Nothing was written; the unit restarted and is in update mode again.";
      f.stop.next = "Switch the unit off and on; nothing was written.";
    } else {
      f.stop.condition = restart == Io::Ok
                             ? "Nothing was written; the unit was told to restart and has not come back on the bus."
                             : std::string("Nothing was written; the request to restart (40 F0) was sent but not acknowledged (") +
                                   toString(restart) + "), and the unit has not come back on the bus.";
      f.stop.next = "Switch the unit off and on; nothing was written.";
    }
  } catch (Failure&) {
    f.stop.condition = "Nothing was written; the unit could not be told to leave update mode.";
    f.stop.next = "Switch the unit off and on; nothing was written.";
  }
}

// ----------------------------------------------------------------- discovery

std::vector<DeviceInfo> Engine::units(const std::vector<DeviceInfo>& all) const {
  std::vector<DeviceInfo> out;
  for (const DeviceInfo& d : all)
    if (isSymphony(d)) out.push_back(d);
  return out;
}

bool Engine::knownUpdateDevice(const DeviceInfo& d, std::string& why) const {
  if (!d.registryError.empty()) {
    why = d.registryError;
    return false;
  }
  if (d.bcdDevice != kBootloaderRelease) {
    why = "its release number is " + hex16(d.bcdDevice) + ", not 0008";
    return false;
  }
  if (d.configDescriptor.size() != sizeof kUpdateConfigDescriptor ||
      std::memcmp(d.configDescriptor.data(), kUpdateConfigDescriptor, sizeof kUpdateConfigDescriptor) != 0) {
    why = "its configuration descriptor is not the known one (" + hexBytes(d.configDescriptor) + ")";
    return false;
  }
  return true;
}

// SPEC E.1. With refuse == false (observe) findings are only reported.
void Engine::preflight(FlowResult& result, bool refuse) {
  result.holders = t_.holders();
  for (const HolderFinding& h : result.holders) {
    result.findings.push_back("can hold the unit: " + h.what + " (" + h.detail + ")");
    note('N', "preflight: found " + h.what + " (" + h.detail + ")");
  }
  if (result.holders.empty()) note('N', "preflight: no Apogee software or Maestro helper found that can hold the unit");
  if (refuse && !result.holders.empty()) {
    std::string list;
    for (const HolderFinding& h : result.holders) list += (list.empty() ? "" : ", ") + h.what;
    Failure f;
    f.stop.where = Where::Refusal;
    f.stop.what = "Software that can hold the unit was found on this Mac: " + list + ".";
    f.stop.condition = "Nothing was sent to the unit.";
    f.stop.next = "Quit or remove it yourself, then run the command again; this tool never stops, unloads or "
                  "changes other software.";
    throw f;
  }
}

std::string Engine::othersText(const std::vector<DeviceInfo>& listed) const {
  std::string s;
  for (const DeviceInfo& d : listed)
    if (isSymphony(d) && d.location != unitLocation_) s += (s.empty() ? "" : "; ") + devText(d);
  return s;
}

DeviceInfo Engine::selectUnit(FlowResult& result) {
  std::vector<DeviceInfo> all = t_.listDevices();
  std::vector<DeviceInfo> found = units(all);
  result.devices = found;
  for (const DeviceInfo& d : found) note('N', "discovery: " + devText(d) + " \"" + d.productName + "\"");
  if (opt_.location) {
    std::vector<DeviceInfo> at;
    for (const DeviceInfo& d : found)
      if (d.location == opt_.location) at.push_back(d);
    found = at;
  }
  if (found.empty()) fail(Where::Discovery, "Could not find a Symphony I/O connected.");
  if (found.size() > 1) {
    std::string list;
    for (const DeviceInfo& d : found) list += (list.empty() ? "" : "; ") + devText(d);
    fail(Where::Refusal, "More than one Symphony I/O is attached (" + list + "); name one with --location.");
  }
  DeviceInfo d = found[0];
  if (!d.registryError.empty())
    fail(Where::Discovery, "The selected device cannot be identified: " + d.registryError + ".");
  size_t sameLocation = 0;
  for (const DeviceInfo& o : all)
    if (o.location == d.location) sameLocation++;
  if (sameLocation > 1)
    fail(Where::Refusal, "More than one device is listed at the unit's location " + hex32(d.location) +
                             "; the device is not a Symphony I/O in a state this tool knows.");
  if (d.throughHub == Tri::Yes || (d.speed != Speed::Unknown && d.speed != Speed::High)) {
    Failure f;
    f.stop.where = Where::Refusal;
    f.stop.what = d.throughHub == Tri::Yes ? "The unit is connected through a hub." : "The unit is not connected at high speed.";
    f.stop.condition = "Nothing was sent to the unit.";
    f.stop.next = "Connect the unit directly to a port of this Mac and run the command again.";
    throw f;
  }
  if (d.throughHub == Tri::Unknown || d.speed == Speed::Unknown)
    note('N', "preflight: hub or speed could not be determined from the registry; not refused on that ground");
  if (isUpdate(d)) {
    std::string why;
    if (!knownUpdateDevice(d, why)) {
      unit_ = d;
      haveUnit_ = true;
      fail(Where::UpdateDeviceUnknown, "The device in update mode at location " + hex32(d.location) +
                                           " was not accepted: " + why + ".");
    }
  }
  unitLocation_ = d.location;
  state("unit selected: " + devText(d) + (isUpdate(d) ? " (update mode)" : " (app mode)"));
  std::string others = othersText(units(all));
  if (!others.empty())
    note('N', "another Symphony I/O is attached (" + others + "); this run is for the unit at location " + hex32(unitLocation_) +
                  " only and nothing is sent to any other (A.6, D11)");
  return d;
}

void Engine::requireImages(const std::vector<const ImageSpec*>& needed) {
  for (const ImageSpec* s : needed) {
    const Bytes* b = nullptr;
    std::string e;
    if (!images_.load(*s, b, e)) {
      Failure f;
      f.stop.where = Where::Refusal;
      f.stop.what = "Image check failed: " + e + ".";
      f.stop.condition = conditionText(Where::Refusal);
      f.stop.next = "Point --images at the Resources folder of the 5.4c updater; a file that fails its check is never sent.";
      throw f;
    }
    note('N', std::string("image verified (sha256, size, structure): ") + s->file);
  }
}

void Engine::adopt(const DeviceInfo& d, uint64_t firstSeenUs, bool restarted) {
  // SPEC A.6 / D11: the run stays with the unit that was selected.
  if (unitLocation_ == 0) unitLocation_ = d.location;
  if (d.location != unitLocation_)
    fail(Where::Refusal, "The engine refused to continue with the device " + devText(d) + ": the unit selected for this run is at location " +
                             hex32(unitLocation_) + ", and a device at another location is another unit.");
  unit_ = d;
  haveUnit_ = true;
  if (restarted) guard_.setNotBefore(firstSeenUs + uint64_t(opt_.waits.settleAfterAppearMs) * 1000);
}

void Engine::settle() {
  uint64_t now = t_.nowUs();
  if (now < guard_.notBefore())
    wait(uint32_t((guard_.notBefore() - now + 999) / 1000),
         "R2: no request within 12 s of the unit appearing (a just-started unit holds its first request)");
}

void Engine::openUnit() {
  for (int i = 0; i < opt_.waits.openTries; i++) {
    Io io = t_.open(unit_);
    note('A', "open " + devText(unit_) + " (not seized) -> " + toString(io));
    if (io == Io::Ok) return;
    if (io == Io::ExclusiveAccess) {
      // 06 section 6.2 item 3: never seize; report and stop.
      Failure f;
      f.stop.where = Where::Refusal;
      f.stop.what = "Another program has the unit open exclusively; this tool does not take it over.";
      f.stop.condition = conditionText(isUpdate(unit_) ? Where::BeforeWrite : Where::AppRead);
      f.stop.next = "Quit the program that is using the unit (Maestro, an audio application, Apogee's software) "
                    "yourself, then run the command again.";
      throw f;
    }
    if (i + 1 < opt_.waits.openTries) wait(opt_.waits.openRetryMs, "before the next open attempt (A:480-572 tries 5 times)");
  }
  if (isUpdate(unit_))
    fail(Where::BeforeWrite, "The unit in update mode could not be opened (B.4 row 1).", false);
  fail(Where::AppRead, "The unit could not be opened.");
}

void Engine::closeUnit() {
  if (t_.isOpen()) {
    t_.close();
    note('A', "close");
  }
}

// ---------------------------------------------------------------------- D17

// SPEC D17: quitting is refused while a flow is between B.5 D0 and the end of
// B.6. The engine marks the two moments in the log and tells its host.
void Engine::openWriteWindow() {
  if (windowOpen_) return;
  windowOpen_ = true;
  std::string said = opt_.writeWindow ? opt_.writeWindow(true) : std::string();
  note('S', std::string("D17: the write begins; quitting is refused until the end sequence has been sent") +
                (opt_.writeWindow ? "" : " (the program hosting the engine supplied no way to refuse it)") +
                (said.empty() ? "" : " | " + said));
}

// Never throws: it also runs while a stop is being reported.
void Engine::closeWriteWindow() {
  if (!windowOpen_) return;
  windowOpen_ = false;
  try {
    std::string said = opt_.writeWindow ? opt_.writeWindow(false) : std::string();
    note('S', "D17: the write has ended; quitting is possible again" + (said.empty() ? std::string() : " | " + said));
  } catch (...) {
  }
}

// flash and update: no write is started on a Mac that could not be kept awake.
void Engine::requireAwake(const char* flow) {
  if (!awakeAsked_ || awakeHeld_) return;
  Failure f;
  f.stop.where = Where::Refusal;
  f.stop.what = std::string("The ") + flow + " was refused: the Mac could not be kept awake (" + awakeProblem_ +
                "), and a Mac that sleeps during a write leaves the image on the unit incomplete.";
  f.stop.condition = "Nothing was sent to the unit.";
  f.stop.next = "Correct what is named and run the command again.";
  throw f;
}

// ---------------------------------------------------------------------- B.2

void Engine::identify(bool on) {
  if (!haveUnit_ || isUpdate(unit_) || !t_.isOpen()) return;
  Transfer x = request(kVidApp, unit_.pid, setup(0x40, 0x33, 0, 0, 1), Bytes{uint8_t(on ? 1 : 0)},
                       opt_.waits.requestTimeoutMs);
  if (x.io != Io::Ok)
    decision("continue", std::string("the identify light request failed (") + ioText(x) + "); it is a light only");
}

Reads Engine::readVersions(bool identifyOn) {
  uint16_t pid = unit_.pid;
  Reads r;
  r.pid = pid;
  auto rd = [&](uint8_t req, uint16_t index, uint16_t length, const char* what) -> Bytes {
    Setup s = setup(0xC0, req, 0, index, length);
    Transfer x = request(kVidApp, pid, s, {}, opt_.waits.requestTimeoutMs);
    if (x.io != Io::Ok || x.transferred != length || x.data.size() != length)
      fail(Where::AppRead, std::string("Reading the ") + what + " failed (request " + setupBytes(s) + ": " +
                               ioText(x) + ", " + std::to_string(x.transferred) + " byte(s)); could not read "
                               "the unit's version.");
    return x.data;
  };
  if (identifyOn) identify(true);
  Bytes v = rd(0xA0, 0, 3, "XMOS version");
  std::copy(v.begin(), v.end(), r.xmos);
  r.mainFpga = rd(0xA0, 1, 3, "main FPGA version")[0];
  r.boardType[0] = rd(0xA1, 0, 1, "slot 1 board type")[0];
  r.boardType[1] = rd(0xA1, 1, 1, "slot 2 board type")[0];
  r.have = true;
  bool canReport = canReportPageSize(r.xmos);
  // GUI:1028-1069: status only for installed slots, only when the unit can report it.
  for (int i = 0; i < 2; i++) {
    if (!boardInstalled(r.boardType[i]) || !canReport) continue;
    r.status[i] = rd(uint8_t(0xF2 + i), 0, 1, i ? "slot 2 flash status" : "slot 1 flash status")[0];
    r.statusRead[i] = true;
  }
  // GUI:1071-1179: per installed slot, hardware revision then FPGA version.
  for (int i = 0; i < 2; i++) {
    if (!boardInstalled(r.boardType[i])) continue;
    r.hwRev[i] = rd(0xA0, uint16_t(5 + i), 3, i ? "slot 2 hardware revision" : "slot 1 hardware revision")[0];
    r.revRead[i] = true;
    r.moduleFpga[i] = rd(0xA0, uint16_t(2 + i), 3, i ? "secondary module FPGA version" : "primary module FPGA version")[0];
    r.moduleRead[i] = true;
  }
  // Row 12 (D8). Read only; a failure is logged and the PID stands in.
  Transfer a6 = request(kVidApp, pid, setup(0xC0, 0xA6, 0, 0, 1), {}, opt_.waits.requestTimeoutMs);
  if (a6.io == Io::Ok && a6.transferred == 1 && a6.data.size() == 1) {
    r.imageIdRead = true;
    r.imageId = a6.data[0];
  } else {
    decision("continue with the product id as the mode",
             std::string("the running-image-id read failed (") + toString(a6.io) + ")");
  }
  note('P', "unit reports: " + describe(r));
  return r;
}

uint64_t Engine::readUniqueId() {
  auto part = [&](uint16_t index) -> uint32_t {
    Setup s = setup(0xC0, 0xD0, 0, index, 4);
    Transfer x = request(kVidApp, unit_.pid, s, {}, opt_.waits.requestTimeoutMs);
    if (x.io != Io::Ok || x.transferred != 4 || x.data.size() != 4)
      fail(Where::AppRead, "Reading the unit unique id (C0 D0 index " + std::to_string(index) + ") failed (" +
                               ioText(x) + "); the unit identity could not be recorded.");
    return (uint32_t(x.data[0]) << 24) | (uint32_t(x.data[1]) << 16) | (uint32_t(x.data[2]) << 8) | x.data[3];
  };
  uint64_t id = (uint64_t(part(4) & 0xFFFFFF00u) << 32) | part(5);
  note('P', "unit unique id recorded: 0x" + hex32(uint32_t(id >> 32)) + hex32(uint32_t(id)));
  return id;
}

// ---------------------------------------------------------------------- B.3

void Engine::enterUpdateMode() {
  if (!reads_.have)
    fail(Where::Refusal, "Entering update mode was refused: the unit's versions and board types were not read "
                         "first (they cannot be read once a write has failed).");
  std::vector<DeviceInfo> base = t_.listDevices();
  std::string locs;
  for (const DeviceInfo& d : base)
    if (isUpdate(d)) locs += (locs.empty() ? "" : ", ") + hex32(d.location);
  note('N', "B.3 row 1: update-mode devices before: " + (locs.empty() ? std::string("none") : locs));
  note('P', "before entering update mode: " + describe(reads_));
  uniqueIdBefore_ = readUniqueId();
  haveUniqueId_ = true;
  appPidBefore_ = unit_.pid;
  uint64_t oldSession = unit_.sessionId;
  uint32_t appLoc = unit_.location;
  uint64_t t0 = t_.nowUs();
  Setup s = setup(0x40, 0xF1, 0, 0, 0);
  Transfer x = request(kVidApp, unit_.pid, s, {}, opt_.waits.requestTimeoutMs);
  if (x.io != Io::Ok)
    decision("judge by whether the unit leaves app mode; the request is not repeated (D5)",
             std::string("enter update mode returned ") + ioText(x) + "; the unit restarts while the status stage is pending");
  closeUnit();
  state("enter update mode sent; waiting for the unit to appear as FFFF:FFFE");

  const uint64_t minUs = t0 + uint64_t(opt_.waits.settleAfterAppearMs) * 1000;
  const uint64_t deadline = minUs + uint64_t(opt_.waits.enterExtraMs) * 1000;
  bool found = false;
  DeviceInfo dev;
  uint64_t firstSeen = 0;
  std::string elsewhere;  // update-mode devices that appeared at other locations (never taken)
  note('W', "at least 12 s (DFUF:164), then up to 30 s more for a FFFF:FFFE device at location " + hex32(appLoc));
  for (;;) {
    std::vector<DeviceInfo> now = t_.listDevices();
    bool appStill = false;
    const DeviceInfo* cand = nullptr;
    size_t atLocation = 0;
    for (const DeviceInfo& d : now) {
      if (d.sessionId == oldSession && d.vid == kVidApp) appStill = true;
      if (!isUpdate(d)) continue;
      // SPEC A.6 / D11 / B.8 V1: the unit is the device at the unit's own
      // location. The original also takes an update-mode device at any
      // location that was not listed before (DFUF:52-70, 170-172; SPEC B.3
      // row 4); with a second unit attached that device can be the other
      // unit, so it is never taken (DISCREPANCIES D-F1).
      if (d.location != appLoc) {
        bool listedBefore = false;
        for (const DeviceInfo& b : base)
          if (b.sessionId == d.sessionId) listedBefore = true;
        if (!listedBefore && elsewhere.find(hex32(d.location)) == std::string::npos) {
          elsewhere += (elsewhere.empty() ? "" : ", ") + hex32(d.location);
          note('N', "an update-mode device appeared at location " + hex32(d.location) + ", which is not the unit's location " +
                        hex32(appLoc) + "; it is another unit and nothing is sent to it");
        }
        continue;
      }
      atLocation++;
      cand = &d;
    }
    if (atLocation != 1) cand = nullptr;  // E.1: more than one device at the unit's location is not a state this tool knows
    uint64_t t = t_.nowUs();
    if (cand) {
      if (!found || cand->sessionId != dev.sessionId) firstSeen = t;
      found = true;
      dev = *cand;
    } else {
      found = false;
    }
    if (found && t >= minUs && t >= firstSeen + uint64_t(opt_.waits.settleAfterAppearMs) * 1000) break;
    if (!found && t >= minUs && x.io != Io::Ok && appStill)
      fail(Where::EnterNotLeft, "Enter update mode (request " + setupBytes(s) + ") returned " + ioText(x) +
                                    " and the unit is still present in app mode after 12 s.");
    if (!found && t >= deadline) {
      if (appStill)
        fail(Where::EnterNotLeft, "Enter update mode (request " + setupBytes(s) +
                                      ") was sent and the unit is still present in app mode.");
      fail(Where::EnterGone, "After enter update mode (request " + setupBytes(s) + ") no FFFF:FFFE device appeared at the unit's location " +
                                 hex32(appLoc) + " within 42 s" +
                                 (elsewhere.empty() ? std::string() : " (an update-mode device appeared at " + elsewhere +
                                                                          "; a device at another location is another unit and was not touched)") +
                                 ".");
    }
    t_.sleepMs(opt_.waits.pollMs);
  }
  note('N', "update-mode device appeared: " + devText(dev));
  adopt(dev, firstSeen, true);
  guard_.newBootloaderSession(true);
  std::string why;
  if (!knownUpdateDevice(dev, why))
    fail(Where::UpdateDeviceUnknown, "The device that appeared in update mode was not accepted: " + why + ".");
  state("unit is in update mode at location " + hex32(dev.location) + " (a new enumeration seen by this run, taken as a new bootloader session)");
}

// ---------------------------------------------------------------------- B.4

void Engine::arm(Target target, ImageKind kind, int throughRow) {
  const uint32_t to = opt_.waits.requestTimeoutMs;
  settle();
  // Row 1.
  openUnit();
  // Row 2.
  Transfer c = configure();
  if (c.io != Io::Ok)
    fail(Where::BeforeWrite, std::string("SET_CONFIGURATION(1) failed (B.4 row 2: ") + ioText(c) + ").", true);
  // Row 3 (D4).
  if (!hasDfuInterface(unit_.configDescriptor))
    fail(Where::BeforeWrite, "The update-mode device has no interface of class FE subclass 01 in its descriptor (B.4 row 3).", true);
  if (throughRow <= 3) return;
  // Row 4 (D6).
  Setup getState = setup(0xA1, 5, 0, 0, 1);
  Transfer g = request(kVidUpdate, kPidUpdate, getState, {}, to);
  if (g.io != Io::Ok || g.transferred != 1 || g.data.size() != 1)
    fail(Where::BeforeWrite, std::string("GETSTATE (request ") + setupBytes(getState) + ") got no reply (" +
                                 ioText(g) + "): the bootloader is not answering class requests on wIndex 0 (B.4 row 4).", true);
  if (g.data[0] != 0x00)
    fail(Where::BeforeWrite, "GETSTATE answered state " + hex8(g.data[0]) + " where 00 (appIDLE) was expected (B.4 row 4).", true);
  state("bootloader state 00 (appIDLE)");
  if (throughRow <= 4) return;

  guard_.declareDownload(target, kind);
  // Row 5: FPGA targets only. Never sent for XMOS images (DFUF:183-185).
  uint8_t type = imageTypeOf(target);
  if (type != 0) {
    Setup f4 = setup(0x40, 0xF4, type, 0, 0);
    Transfer x = request(kVidUpdate, kPidUpdate, f4, {}, to);
    if (x.io != Io::Ok)
      fail(Where::BeforeWrite, std::string("The image-type request for the ") + toString(target) + " (" +
                                   setupBytes(f4) + ") was not confirmed (" + ioText(x) +
                                   "), so no download was started (B.4 row 5).", true);
    state(std::string("image type ") + std::to_string(int(type)) + " (" + toString(target) + ") acknowledged");
    wait(opt_.waits.afterImageTypeMs, "the bootloader acknowledges first and acts 50 ms later (B.4 row 5)");
  } else {
    decision("no image-type request", "XMOS image: the bootloader selects the XMOS flash when it starts and the original sends none");
  }
  // Row 6.
  Setup detach = setup(0x21, 0, 0, 0, 0);
  Transfer d = request(kVidUpdate, kPidUpdate, detach, {}, to);
  if (d.io != Io::Ok)
    fail(Where::BeforeWrite, std::string("DETACH (request ") + setupBytes(detach) + ") failed (" + toString(d.io) +
                                 "); it is never sent a second time in one bootloader session (B.4 row 6).", true);
  // Row 7 (D7: once).
  Io re = t_.reEnumerate();
  note('A', std::string("USBDeviceReEnumerate (once, D7) -> ") + toString(re));
  if (re != Io::Ok)
    fail(Where::BeforeWrite, std::string("USBDeviceReEnumerate failed (B.4 row 7: ") + toString(re) + ").", true);
  // Row 8.
  uint32_t loc = unit_.location;
  closeUnit();
  wait(opt_.waits.afterDetachReopenMs, "B.4 row 8 (DFUF:201), then reopen at the same location");
  DeviceInfo again;
  bool have = false;
  for (const DeviceInfo& x : t_.listDevices())
    if (isUpdate(x) && x.location == loc) {
      again = x;
      have = true;
    }
  if (!have) {
    // E.6: the condition sentence says what the registry shows now, not what
    // the unit was before the wait.
    Failure f;
    f.stop.where = Where::BeforeWrite;
    f.stop.what = "After DETACH and re-enumeration no FFFF:FFFE device is at location " + hex32(loc) + " (B.4 row 8).";
    // Only a device at the unit's location is the unit (A.6, D11).
    std::vector<DeviceInfo> seen = units(t_.listDevices());
    const DeviceInfo* now = nullptr;
    for (const DeviceInfo& x : seen)
      if (x.location == loc) now = &x;
    if (now && !isUpdate(*now)) {
      f.stop.condition = "Nothing was written; the unit is no longer in update mode: it is listed as " + devText(*now) +
                         (isCurrentApp(*now) ? std::string(" (") + modeName(imageIdOfPid(now->pid)) + " mode)" : std::string()) +
                         ", so it restarted during the wait.";
      f.stop.next = "Wait 15 s, read its versions and compare them with this log, then run the command again.";
      unit_ = *now;
    } else {
      std::string others = othersText(seen);
      f.stop.condition = "Nothing was written; the unit is not listed on the bus at its location " + hex32(loc) +
                         (others.empty() ? std::string(".") : "; listed at another location, and for that reason not taken to be this unit: " + others + ".");
      f.stop.next = "Switch the unit off and on; nothing was written.";
      haveUnit_ = false;
    }
    note('N', "B.4 row 8: " + f.stop.condition);
    throw f;
  }
  std::string why;
  if (!knownUpdateDevice(again, why))
    fail(Where::UpdateDeviceUnknown, "The device that returned after re-enumeration was not accepted: " + why + ".");
  unit_ = again;  // same bootloader run: the session facts in the guard stand
  openUnit();
  // Row 9: twice (DFUF:209 and A:1190).
  for (int i = 0; i < 2; i++) {
    Transfer c2 = configure();
    if (c2.io != Io::Ok)
      fail(Where::BeforeWrite, std::string("SET_CONFIGURATION(1) after re-enumeration failed (B.4 row 9: ") + toString(c2.io) + ").", true);
  }
  // Row 10 (A:1184).
  uint16_t hv = 0, hp = 0;
  if (t_.handleIdentity(hv, hp) != Io::Ok || hv != kVidUpdate || hp != kPidUpdate || !hasDfuInterface(unit_.configDescriptor))
    fail(Where::BeforeWrite, "The reopened device is not FFFF:FFFE with the DFU interface (B.4 row 10).", true);
  // Row 11 (D6).
  Transfer g2 = request(kVidUpdate, kPidUpdate, getState, {}, to);
  if (g2.io != Io::Ok || g2.transferred != 1 || g2.data.size() != 1)
    fail(Where::BeforeWrite, std::string("GETSTATE before block 0 got no reply (") + ioText(g2) + "; B.4 row 11).", true);
  if (g2.data[0] != 0x02) {
    std::string meaning = g2.data[0] <= 1 ? "the reset did not arrive inside the bootloader's window"
                                          : g2.data[0] == 0x0A ? "the bootloader is in its error state" : "unexpected state";
    fail(Where::BeforeWrite, "GETSTATE before block 0 answered " + hex8(g2.data[0]) + " where 02 (dfuIDLE) was expected: " +
                                 meaning + " (B.4 row 11).", true);
  }
  guard_.noteArmed();
  state("bootloader state 02 (dfuIDLE): armed, nothing erased or written yet");
}

// ---------------------------------------------------------------------- B.7

// Returns how 40 F0 ended: Ok, or NoDevice (the unit was gone when the
// request completed, or before it arrived; the host cannot tell which).
Io Engine::sendLeave() {
  const uint32_t to = opt_.waits.requestTimeoutMs;
  Setup f2 = setup(0x40, 0xF2, 0, 0, 0), f0 = setup(0x40, 0xF0, 0, 0, 0);
  Transfer a = request(kVidUpdate, kPidUpdate, f2, {}, to);
  if (a.io != Io::Ok)
    fail(Where::LeaveFailed, std::string("Leaving update mode failed at request ") + setupBytes(f2) + " (" + ioText(a) + ").");
  wait(opt_.waits.afterRevertMs, "B.7");
  Transfer b = request(kVidUpdate, kPidUpdate, f0, {}, to);
  if (b.io != Io::Ok && b.io != Io::NoDevice)
    fail(Where::LeaveFailed, std::string("Leaving update mode failed at request ") + setupBytes(f0) + " (" + ioText(b) + ").");
  state("leave update mode sent (40 F2, 40 F0); the unit restarts into the image named by its restore id");
  return b.io;
}

// ---------------------------------------------------------------------- B.5

void Engine::download(const ImageSpec& image, const Bytes& bytes, Target target) {
  const uint32_t to = opt_.waits.dnloadTimeoutMs;
  const uint32_t size = uint32_t(bytes.size());
  const uint32_t N = size / 64, rem = size % 64;
  dl_.blocksTotal = N + (rem ? 1 : 0);
  Setup getStatus = setup(0xA1, 3, 0, 0, 6);
  auto block = [&](uint32_t n, uint32_t offset, uint32_t length) {
    Setup s = setup(0x21, 1, uint16_t(n), 0, uint16_t(length));
    return request(kVidUpdate, kPidUpdate, s, Bytes(bytes.begin() + offset, bytes.begin() + offset + length), to);
  };
  auto statusIs = [&](const Transfer& x, uint8_t st) {
    static const uint8_t z[4] = {0, 0, 0, 0};
    return x.io == Io::Ok && x.transferred == 6 && x.data.size() == 6 && std::memcmp(x.data.data(), z, 4) == 0 &&
           x.data[4] == st && x.data[5] == 0;
  };
  auto status = [&](Where w, uint8_t st, const std::string& after) {
    Transfer x = request(kVidUpdate, kPidUpdate, getStatus, {}, to);
    if (!statusIs(x, st))
      fail(w, "GETSTATUS after " + after + " answered " + (x.io == Io::Ok ? hexBytes(x.data) : std::string(ioText(x))) +
                  " where 00 00 00 00 " + hex8(st) + " 00 was expected.");
  };

  state(std::string("download of ") + image.file + " to the " + toString(target) + ": " + std::to_string(size) +
        " bytes, " + std::to_string(N) + " full blocks" + (rem ? ", remainder block of " + std::to_string(rem) + " bytes" : "") +
        ", zero-length block number " + std::to_string(N + 1));

  // D0. The erase happens inside this request (BL dfu.xc:42-155).
  dl_.block0Sent = true;
  dl_.lastBlock = 0;
  uint64_t t0 = t_.nowUs();
  Transfer d0 = block(0, 0, 64);
  uint64_t d0ReturnedUs = t_.nowUs() - t0;
  if (d0.io == Io::Timeout) {
    decision("block 0 is not resent; poll GETSTATUS", "block 0 timed out; the erase runs inside it and a second block 0 would be appended");
  } else if (d0.io != Io::Ok || d0.transferred != 64) {
    fail(Where::Block0, std::string("Block 0 (request 21 01 00 00 00 00 40 00) failed: ") + ioText(d0) + ".");
  }
  // S0: may be repeated on timeout every 10 s until 180 s after D0 was sent.
  uint64_t firstStatusAnsweredUs = 0;
  for (;;) {
    uint64_t ts = t_.nowUs();
    Transfer x = request(kVidUpdate, kPidUpdate, getStatus, {}, to);
    if (statusIs(x, 5)) {
      firstStatusAnsweredUs = t_.nowUs() - t0;
      break;
    }
    if (x.io == Io::Timeout) {
      uint64_t now = t_.nowUs();
      if (now - t0 >= uint64_t(opt_.waits.block0DeadlineMs) * 1000)
        fail(Where::Block0, "GETSTATUS after block 0 got no reply within 180 s of block 0.");
      uint64_t next = ts + uint64_t(opt_.waits.block0PollMs) * 1000;
      if (now < next) wait(uint32_t((next - now) / 1000), "B.5 S0: repeat GETSTATUS every 10 s");
      continue;
    }
    fail(Where::Block0, "GETSTATUS after block 0 answered " + (x.io == Io::Ok ? hexBytes(x.data) : std::string(ioText(x))) +
                            " where 00 00 00 00 05 00 was expected.");
  }
  if (opt_.downloadProgress) opt_.downloadProgress(1, dl_.blocksTotal);
  note('N', "block-0 DNLOAD returned after " + std::to_string(d0ReturnedUs) +
                 " us; first GETSTATUS answered after " + std::to_string(firstStatusAnsweredUs) +
                 " us (erase timing measurement)");
  // Dn, Sn.
  for (uint32_t n = 1; n < N; n++) {
    dl_.lastBlock = n;
    Transfer x = block(n, n * 64, 64);
    if (x.io != Io::Ok || x.transferred != 64)
      fail(Where::MidDownload, "Block " + std::to_string(n) + " of " + std::to_string(dl_.blocksTotal) +
                                   " failed (" + ioText(x) + "); it is not resent and the zero-length block is not sent.");
    status(Where::MidDownload, 5, "block " + std::to_string(n));
    if (opt_.downloadProgress) opt_.downloadProgress(n + 1, dl_.blocksTotal);
  }
  // DN: only when size % 64 != 0; not padded (A:1143-1152).
  if (rem) {
    dl_.lastBlock = N;
    Transfer x = block(N, N * 64, rem);
    if (x.io != Io::Ok || x.transferred != rem)
      fail(Where::MidDownload, "The remainder block " + std::to_string(N) + " (" + std::to_string(rem) + " bytes) failed (" +
                                   ioText(x) + ").");
    status(Where::MidDownload, 5, "the remainder block");
    if (opt_.downloadProgress) opt_.downloadProgress(dl_.blocksTotal, dl_.blocksTotal);
  }
  // DZ: block number N + 1 in every case (A:1155-1156).
  Setup dz = setup(0x21, 1, uint16_t(N + 1), 0, 0);
  Transfer z = request(kVidUpdate, kPidUpdate, dz, {}, to);
  if (z.io != Io::Ok)
    fail(Where::EndOfData, std::string("The zero-length block (request ") + setupBytes(dz) + ") failed (" + ioText(z) + ").");
  // SZ.
  status(Where::EndOfData, 2, "the zero-length block");
  dl_.allDataAcked = true;
  state("all blocks acknowledged; bootloader back in state 02 (dfuIDLE)");
  note('N', "the replies prove the sequence was accepted, not that the flash holds the image (B.5); verification follows the restart");
}

// ---------------------------------------------------------------------- B.6

// Returns how the last request, 40 F0, ended. Anything but Ok is still judged
// by whether the unit leaves update mode (B.6 E4), but a stop sentence must
// not say the unit was told to restart when the request was not acknowledged.
Io Engine::endSequence(Target target, uint32_t endId) {
  const uint32_t to = opt_.waits.requestTimeoutMs;
  auto vendor = [&](uint8_t req, uint16_t value, const char* row) {
    Setup s = setup(0x40, req, value, 0, 0);
    Transfer x = request(kVidUpdate, kPidUpdate, s, {}, to);
    if (x.io != Io::Ok)
      fail(Where::EndSequence, std::string("End-sequence request ") + setupBytes(s) + " (" + row + ") failed (" + ioText(x) + ").");
  };
  if (target == Target::Xmos) {
    vendor(0xF3, uint16_t(endId), "B.6 E1, set restore id");
    wait(opt_.waits.afterRestoreIdMs, "B.6 E1");
    vendor(0xF5, 0, "B.6 E2, finalize boot partition");
    wait(opt_.waits.afterFinalizeMs, "B.6 E2 (A:1004)");
  } else {
    decision("no 40 F3 in the FPGA end sequence", "as the original (A:1246-1255); the unit starts the image named by its stored restore id");
  }
  vendor(0xF2, 0, "B.6 E3, copy restore id to boot selector");
  wait(opt_.waits.afterRevertMs, "B.6 E3");
  Setup f0 = setup(0x40, 0xF0, 0, 0, 0);
  Transfer x = request(kVidUpdate, kPidUpdate, f0, {}, to);
  if (x.io != Io::Ok)
    decision("judge the restart by whether the unit leaves update mode within 20 s (B.6 E4)",
             std::string("40 F0 returned ") + ioText(x) + "; the unit restarts 50 ms after acknowledging");
  state(x.io == Io::Ok ? "end sequence sent; the unit restarts" : "end sequence sent; 40 F0 was not acknowledged");
  return x.io;
}

// ---------------------------------------------------------------------- B.8

Engine::Returned Engine::waitReturn(uint64_t sinceUs, uint64_t oldSession, uint32_t minMs, uint32_t maxMs,
                                    DeviceInfo& out, uint64_t& firstSeenUs) {
  const uint64_t minUs = sinceUs + uint64_t(minMs) * 1000;
  const uint64_t maxUs = sinceUs + uint64_t(maxMs) * 1000;
  const uint64_t stillUs = sinceUs + uint64_t(opt_.waits.resetTakenMs) * 1000;
  bool found = false;
  DeviceInfo dev;
  uint64_t seen = 0;
  for (;;) {
    std::vector<DeviceInfo> now = units(t_.listDevices());
    const DeviceInfo* cand = nullptr;
    bool oldThere = false;
    size_t atLocation = 0;
    for (const DeviceInfo& d : now) {
      // SPEC B.8 V1: "at the unit's location". A.6 / D11: everything is keyed
      // by location and an update applies to the selected unit only. A
      // Symphony I/O anywhere else is another unit: it is not looked at, also
      // when it is the only one listed (the selected unit may be slow to
      // enumerate, or off).
      if (d.location != unitLocation_) continue;
      if (d.sessionId == oldSession) {
        oldThere = true;
        continue;
      }
      atLocation++;
      cand = &d;
    }
    if (atLocation != 1) cand = nullptr;
    uint64_t t = t_.nowUs();
    if (cand) {
      if (!found || cand->sessionId != dev.sessionId) seen = t;
      found = true;
      dev = *cand;
    } else {
      found = false;
    }
    if (found && t >= minUs) {
      out = dev;
      firstSeenUs = seen;
      return isUpdate(dev) ? Returned::Update : Returned::App;
    }
    if (oldThere && t >= stillUs) return Returned::StillThere;
    if (!found && t >= maxUs) {
      std::string others = othersText(now);
      othersAtReturn_ = others.empty() ? std::string()
                                       : " A Symphony I/O is listed at another location (" + others +
                                             "); it is another unit, and nothing was read from it or sent to it.";
      note('N', "no Symphony I/O is listed at the unit's location " + hex32(unitLocation_) +
                    (others.empty() ? std::string() : "; listed elsewhere and not this run's unit: " + others));
      return Returned::Absent;
    }
    t_.sleepMs(opt_.waits.pollMs);
  }
}

bool Engine::awaitAppMode(uint64_t sinceUs, uint64_t oldSession, uint16_t expectPid, bool otherModeAllowed,
                          const std::string& context, bool updateReturnAllowed) {
  note('W', "B.8 V1: at least 12 s (GUI:1290), at most 90 s for the unit to leave update mode and appear in app mode");
  DeviceInfo d;
  uint64_t seen = 0;
  Returned r = waitReturn(sinceUs, oldSession, opt_.waits.returnMinMs, opt_.waits.returnMaxMs, d, seen);
  if (r == Returned::StillThere)
    fail(Where::ResetNotTaken, "After " + context + " the unit is still present in update mode after 20 s (B.6 E4).");
  if (r == Returned::Absent) {
    std::string msg = "The unit has not appeared. Switch the unit off and on.";
    note('N', "B.8 V1: " + msg + " Waiting once more.");
    if (opt_.tellUser) opt_.tellUser(msg);
    r = waitReturn(t_.nowUs(), oldSession, 0, opt_.waits.returnMaxMs, d, seen);
    if (r == Returned::Absent || r == Returned::StillThere)
      fail(Where::NotReturned, "After " + context + " the unit did not appear on the bus at its location " + hex32(unitLocation_) +
                                   ", also after the request to switch it off and on." + othersAtReturn_);
  }
  if (r == Returned::Update) {
    adopt(d, seen, true);
    guard_.newBootloaderSession(true);
    std::string why;
    if (!knownUpdateDevice(d, why)) fail(Where::UpdateDeviceUnknown, "The device that appeared in update mode was not accepted: " + why + ".");
    if (updateReturnAllowed) {
      state("the unit restarted into update mode: " + devText(d) + "; a new enumeration seen by this run, taken as a new bootloader session");
      return false;
    }
    fail(Where::ReturnedInUpdateMode, "After " + context + " the unit appeared in update mode again (B.8 V1).");
  }
  adopt(d, seen, true);
  state("unit is back in app mode: " + devText(d));
  if (!isCurrentApp(d))
    fail(Where::VerifyMismatch, "After " + context + " the unit appeared with product id " + hex16(d.pid) + ", which is not one of the four current modes.");
  if (expectPid && d.pid != expectPid) {
    if (otherModeAllowed)
      decision("continue to the version read",
               std::string("the unit returned in ") + modeName(imageIdOfPid(d.pid)) + " mode, not the " +
                   modeName(imageIdOfPid(expectPid)) + " mode it was in; after an FPGA write it starts the image named by its "
                   "restore id (E.5); the front panel changes the mode");
    else
      note('N', "the unit returned with product id " + hex16(d.pid) + " where " + hex16(expectPid) + " was expected; verification decides");
  }
  settle();
  openUnit();
  return true;
}

void Engine::verifyAfter(const ImageSpec& image, Target target, uint32_t endId, const Reads& before, const Reads& after,
                         SectionResult& s) {
  auto mismatch = [&](const std::string& got, const std::string& want) {
    fail(Where::VerifyMismatch, "The unit runs but reports " + got + " where " + want + " was written.");
  };
  auto unchanged = [&](bool same, const std::string& what, const std::string& got, const std::string& was) {
    if (!same)
      fail(Where::VerifyMismatch, "The unit runs but reports " + what + " " + got + " where " + was +
                                      " was read before the write of the " + targetWords(target, endId) + ".");
  };
  auto ver3 = [](const uint8_t* v) { return hex8(v[0]) + "." + hex8(v[1]) + "." + hex8(v[2]); };
  if (target == Target::Xmos) {
    uint16_t wantPid = pidOfImageId(endId);
    if (unit_.pid != wantPid)
      mismatch("product id " + hex16(unit_.pid) + " (" + modeName(imageIdOfPid(unit_.pid)) + " mode)",
               "image id " + std::to_string(endId) + " (" + modeName(endId) + " mode, product id " + hex16(wantPid) + ")");
    // The Ethernet test image is ended with id 1, so the image that starts is
    // the unit's Symphony image, whatever its version is at that moment (in
    // the original's order it may not have been rewritten yet): its version
    // says nothing about the image just sent.
    if (image.headerId != 6 && std::memcmp(after.xmos, image.version, 3) != 0)
      mismatch("version " + ver3(after.xmos), "1.6.48");
    if (after.imageIdRead && after.imageId != endId)
      mismatch("running image id " + std::to_string(int(after.imageId)), "id " + std::to_string(endId));
    if (image.headerId == 6) {
      // B.8 V3. The end sequence names id 1, so the Symphony image started.
      s.outcome = SectionResult::Outcome::SentUnconfirmable;
      s.note = "sent, the unit cannot confirm it (the Ethernet test image never runs; the unit started image id 1)";
    } else {
      s.outcome = SectionResult::Outcome::Verified;
      if (!after.imageIdRead) s.note = "running image id could not be read; verified by product id and version";
    }
    if (before.have && std::memcmp(before.xmos, image.version, 3) == 0)
      s.note += std::string(s.note.empty() ? "" : "; ") +
                "the version before the write equals the version written: a matching version proves only that a "
                "startable image of that version is present";
  } else {
    int slot = target == Target::Slot1 ? 0 : target == Target::Slot2 ? 1 : -1;
    std::string otherSlotNote;
    if (target == Target::MainFpga) {
      if (after.mainFpga != image.version[0]) mismatch("main FPGA version " + hex8(after.mainFpga), hex8(image.version[0]));
    } else {
      if (!after.moduleRead[slot])
        mismatch(std::string("no FPGA version for slot ") + std::to_string(slot + 1) + " (board type " +
                     std::to_string(int(after.boardType[slot])) + ")", hex8(image.version[0]));
      if (after.moduleFpga[slot] != image.version[0])
        mismatch("module FPGA version " + hex8(after.moduleFpga[slot]) + " for slot " + std::to_string(slot + 1), hex8(image.version[0]));
      unchanged(after.mainFpga == before.mainFpga, "main FPGA version", hex8(after.mainFpga), hex8(before.mainFpga));
    }
    unchanged(std::memcmp(after.xmos, before.xmos, 3) == 0, "XMOS version", ver3(after.xmos), ver3(before.xmos));
    // A main FPGA that did not read back before the write (SPEC E.5: erased or
    // incomplete) reports no modules (the firmware decodes board types from the
    // running main FPGA). Rewriting it is the recovery E.6 names; boards that
    // appear afterwards were not changed by this write.
    const bool mainWasDown = target == Target::MainFpga && (before.mainFpga == 0x00 || before.mainFpga == 0xFF);
    for (int i = 0; i < 2; i++) {
      if (mainWasDown && before.boardType[i] == 0 && after.boardType[i] != 0) {
        otherSlotNote += std::string(otherSlotNote.empty() ? "" : "; ") + "slot " + std::to_string(i + 1) +
                         " reported no board while the main FPGA did not read back and reports board type " +
                         std::to_string(int(after.boardType[i])) + " now";
        continue;
      }
      unchanged(after.boardType[i] == before.boardType[i], "slot " + std::to_string(i + 1) + " board type",
                std::to_string(int(after.boardType[i])), std::to_string(int(before.boardType[i])));
      if (i == slot) continue;
      bool same = after.moduleRead[i] == before.moduleRead[i] && after.moduleFpga[i] == before.moduleFpga[i];
      // A slot that reported no version before the write (its module was not
      // running, as happens to both slots while one module's image is
      // incomplete) and reports one now was not damaged by this write.
      bool hadNone = !before.moduleRead[i] || before.moduleFpga[i] == 0x00 || before.moduleFpga[i] == 0xFF;
      if (!same && hadNone && after.moduleRead[i]) {
        otherSlotNote = "slot " + std::to_string(i + 1) + " reported no FPGA version before the write (" +
                        hex8(before.moduleFpga[i]) + ") and reports " + hex8(after.moduleFpga[i]) + " now";
        continue;
      }
      unchanged(same, "slot " + std::to_string(i + 1) + " FPGA version", hex8(after.moduleFpga[i]), hex8(before.moduleFpga[i]));
    }
    s.outcome = SectionResult::Outcome::Verified;
    if (!otherSlotNote.empty()) s.note = otherSlotNote;
    uint8_t was = target == Target::MainFpga ? before.mainFpga : before.moduleFpga[slot];
    if (was == image.version[0])
      s.note += std::string(s.note.empty() ? "" : "; ") + "the version before the write equals the version written: a matching version proves only that a "
               "loadable image of that version is present";
    if (appPidBefore_ && unit_.pid != appPidBefore_)
      s.note += std::string(s.note.empty() ? "" : "; ") + "the unit is now in " + modeName(imageIdOfPid(unit_.pid)) +
                " mode (it was in " + modeName(imageIdOfPid(appPidBefore_)) + " mode); the front panel changes it";
  }
  note('N', std::string("B.8 V2/V3: ") + image.file + ": " +
                (s.outcome == SectionResult::Outcome::Verified ? "verified" : "sent, cannot be confirmed") +
                (s.note.empty() ? "" : " (" + s.note + ")"));
}

// A unit found in update mode: this run did not see its bootloader start, so
// what flash it has selected is not known (a 40 F4 from an earlier, stopped
// run stays in force until the unit restarts). Restart it with B.7 first.
// The original sends nothing here; see reports/stage-engine.md.
void Engine::ensureFreshUpdateSession() {
  if (!haveUnit_ || !isUpdate(unit_) || guard_.session().witnessedFromStart) return;
  decision("restart the bootloader with B.7 before anything is written",
           "the unit was found in update mode, so its flash selection is not known to this run");
  arm(Target::None, ImageKind::Xmos, 3);
  sendLeave();
  uint64_t since = t_.nowUs(), old = unit_.sessionId;
  closeUnit();
  DeviceInfo d;
  uint64_t seen = 0;
  Returned r = waitReturn(since, old, opt_.waits.returnMinMs, opt_.waits.returnMaxMs, d, seen);
  if (r == Returned::Absent) {
    std::string msg = "The unit has not appeared. Switch the unit off and on.";
    note('N', msg);
    if (opt_.tellUser) opt_.tellUser(msg);
    r = waitReturn(t_.nowUs(), old, 0, opt_.waits.returnMaxMs, d, seen);
  }
  if (r == Returned::StillThere) fail(Where::ResetNotTaken, "After leave update mode (40 F2, 40 F0) the unit is still present in update mode after 20 s.");
  if (r == Returned::Absent)
    fail(Where::NotReturned, "After leave update mode the unit did not appear on the bus at its location " + hex32(unitLocation_) + "." + othersAtReturn_);
  adopt(d, seen, true);
  if (r == Returned::Update) {
    guard_.newBootloaderSession(true);
    std::string why;
    if (!knownUpdateDevice(d, why)) fail(Where::UpdateDeviceUnknown, "The device that appeared in update mode was not accepted: " + why + ".");
    state("the unit restarted into update mode again (no startable restore image); a new enumeration seen by this run, taken as a new bootloader session");
    return;
  }
  state("the unit restarted into app mode: " + devText(d));
  settle();
  openUnit();
  reads_ = readVersions(true);
}

void Engine::leaveAndReturn(FlowResult& result, bool compare) {
  sendLeave();
  uint64_t since = t_.nowUs(), old = unit_.sessionId;
  closeUnit();
  awaitAppMode(since, old, appPidBefore_, true, "leaving update mode (40 F2, 40 F0)");
  reads_ = readVersions(false);
  if (haveUniqueId_) {
    uint64_t afterId = readUniqueId();
    if (afterId != uniqueIdBefore_)
      fail(Where::VerifyMismatch, "A different unit is at this port (unique id 0x" + hex32(uint32_t(afterId >> 32)) +
                                      hex32(uint32_t(afterId)) + ", expected 0x" + hex32(uint32_t(uniqueIdBefore_ >> 32)) +
                                      hex32(uint32_t(uniqueIdBefore_)) + ").");
  }
  result.after = reads_;
  if (!compare) return;
  const Reads& a = result.before;
  const Reads& b = result.after;
  bool same = a.pid == b.pid && std::memcmp(a.xmos, b.xmos, 3) == 0 && a.mainFpga == b.mainFpga;
  for (int i = 0; i < 2; i++)
    same = same && a.boardType[i] == b.boardType[i] && a.hwRev[i] == b.hwRev[i] && a.moduleFpga[i] == b.moduleFpga[i] &&
           a.status[i] == b.status[i];
  // B.2 row 12 is "log and continue": an id that could not be read on one
  // side is not a difference.
  same = same && (!a.imageIdRead || !b.imageIdRead || a.imageId == b.imageId);
  if (!same)
    fail(Where::VerifyMismatch, "After leaving update mode the unit reports [" + describe(b) + "] where [" + describe(a) +
                                    "] was read before; nothing was written by this flow.");
  note('N', "the unit reports the same values as before entering update mode");
}

SectionResult Engine::runSection(const ImageSpec& image, Target target, uint32_t endId, FlowResult&,
                                 const std::string& label, bool updateReturnAllowed) {
  SectionResult s;
  s.name = label;
  s.file = image.file;
  s.target = target;
  s.endId = endId;
  s.outcome = SectionResult::Outcome::Failed;
  state("section start: " + label + " (" + image.file + " to the " + toString(target) + ")");
  if (opt_.sectionWrite) opt_.sectionWrite(label, target, image.file);
  requireImages({&image});
  const Bytes* bytes = nullptr;
  std::string e;
  images_.load(image, bytes, e);
  std::string refusal;
  if (target == Target::Xmos) refusal = refuseXmosWrite(&image, endId, *bytes);
  else if (target == Target::MainFpga) refusal = refuseMainWrite(reads_, &image);
  else if (&image == recoveryImage_) refusal = refuseRecoveryImage(reads_, target == Target::Slot1 ? 0 : 1, &image);
  else refusal = refuseModuleWrite(reads_, target == Target::Slot1 ? 0 : 1, &image);
  if (!refusal.empty()) {
    decision("refuse " + label, refusal);
    fail(Where::Refusal, "The write of " + std::string(image.file) + " to the " + toString(target) + " was refused: " + refusal + ".",
         haveUnit_ && isUpdate(unit_));
  }
  Reads before = reads_;
  dl_ = DownloadState();
  dl_.target = target;
  dl_.image = &image;
  dl_.endId = endId;
  if (!isUpdate(unit_)) {
    enterUpdateMode();
  } else {
    appPidBefore_ = 0;
    note('N', "the unit is already in update mode: B.3 is skipped");
  }
  arm(target, image.kind, 11);
  // SPEC D17: from here to the end of B.6. A stop inside closes the window
  // when the flow ends (run()), after its three sentences are in the log.
  openWriteWindow();
  download(image, *bytes, target);
  Io restart = endSequence(target, endId);
  closeWriteWindow();
  done_.push_back(std::string(image.file) + " was written to the " + toString(target) + restartClause(restart, false));
  uint64_t since = t_.nowUs(), old = unit_.sessionId;
  closeUnit();
  wait(opt_.waits.afterResetMs, "B.6 E5 (A:1238)");
  // SPEC D15 and A.2 keep the original's fixed sleeps as minimums. After an
  // XMOS image its worker thread sleeps 5 s more (GUI:361) before the window
  // counts its 12 s (GUI:492 and the like), so the original's next request
  // comes no sooner than 4 + 5 + 12 s after 40 F0. The 12 s follow in
  // awaitAppMode, counted from when the unit is first seen after this wait.
  if (target == Target::Xmos) wait(opt_.waits.afterXmosSectionMs, "after an XMOS image, as the original's worker thread (GUI:361)");
  uint16_t expectPid = target == Target::Xmos ? pidOfImageId(endId) : appPidBefore_;
  if (!awaitAppMode(since, old, expectPid, target != Target::Xmos, std::string("the end sequence of ") + image.file,
                    updateReturnAllowed)) {
    // Only the Ethernet test image, and only when the Symphony image is the
    // next section of this run: its end sequence names image id 1 (A.5), and
    // a unit whose Symphony image is missing or not startable comes back in
    // update mode. The original does not look and writes the Symphony image
    // next (GUI:212-266); stopping here would leave no way to write it with
    // an update, because every run would stop at this section again.
    decision("continue with the Symphony image from update mode",
             "the Ethernet test image's end sequence starts image id 1, which this unit could not start; the Symphony "
             "image (id 1) is the next section of this run");
    s.outcome = SectionResult::Outcome::SentUnconfirmable;
    s.note = "sent, the unit cannot confirm it; it returned to update mode because its Symphony image (id 1) did not "
             "start, and that image is written next";
    dl_ = DownloadState();
    state("section end: " + label + " (unit in update mode)");
    return s;
  }
  Reads after = readVersions(false);
  if (haveUniqueId_) {
    uint64_t afterId = readUniqueId();
    if (afterId != uniqueIdBefore_)
      fail(Where::VerifyMismatch, "A different unit is at this port (unique id 0x" + hex32(uint32_t(afterId >> 32)) +
                                      hex32(uint32_t(afterId)) + ", expected 0x" + hex32(uint32_t(uniqueIdBefore_ >> 32)) +
                                      hex32(uint32_t(uniqueIdBefore_)) + ").");
  }
  reads_ = after;
  verifyAfter(image, target, endId, before, after, s);
  dl_ = DownloadState();
  state("section end: " + label);
  return s;
}

// --------------------------------------------------------------------- flows

FlowResult Engine::observe() {
  return run("observe", [&](FlowResult& r) {
    preflight(r, false);
    std::vector<DeviceInfo> all = t_.listDevices();
    r.devices = units(all);
    for (const DeviceInfo& d : r.devices) {
      std::string line = devText(d) + (isUpdate(d) ? " (update mode)" : std::string(" (") + (isLegacyApp(d) ? "legacy id" : modeName(imageIdOfPid(d.pid))) + ")");
      note('N', "observe: " + line);
      std::string why;
      if (isUpdate(d) && !knownUpdateDevice(d, why)) r.findings.push_back("update-mode device at " + hex32(d.location) + " would be refused: " + why);
      if (d.throughHub == Tri::Yes) r.findings.push_back("unit at " + hex32(d.location) + " is connected through a hub");
      if (d.speed != Speed::Unknown && d.speed != Speed::High) r.findings.push_back("unit at " + hex32(d.location) + " is not at high speed");
      size_t same = 0;
      for (const DeviceInfo& o : all)
        if (o.location == d.location) same++;
      if (same > 1) r.findings.push_back("more than one device is listed at location " + hex32(d.location));
    }
    for (const std::string& f : r.findings) note('N', "observe finding: " + f);
    r.summary = std::to_string(r.devices.size()) + " Symphony I/O device(s) found; no request was sent.";
  });
}

FlowResult Engine::read() {
  return run("read", [&](FlowResult& r) {
    preflight(r, true);
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    if (isUpdate(d))
      fail(Where::Refusal, "The unit is in update mode: its versions cannot be read there (the read requests of app mode are writes in update mode).");
    settle();
    openUnit();
    reads_ = readVersions(true);
    r.before = r.after = reads_;
    r.decision = decide(reads_);
    identify(false);
    r.summary = "Read: " + describe(reads_) + ".";
  });
}

FlowResult Engine::plan(bool force) {
  return run("plan", [&](FlowResult& r) {
    preflight(r, true);
    std::vector<std::string> bad;
    if (!images_.verifyAll(bad))
      for (const std::string& b : bad) r.findings.push_back("image check failed: " + b);
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    uint32_t running = 0;
    if (isUpdate(d)) {
      r.decision = decideUpdateMode();
    } else {
      settle();
      openUnit();
      reads_ = readVersions(true);
      r.before = r.after = reads_;
      r.decision = decide(reads_);
      if (force) applyForce(r.decision);
      identify(false);
      running = imageIdOfPid(d.pid);
    }
    const Decision& dec = r.decision;
    for (const XmosSection& x : xmosOrder(running)) {
      SectionResult s;
      s.name = std::string("Updating ") + x.image->label + "...";
      s.file = x.image->file;
      s.target = Target::Xmos;
      s.endId = x.endId;
      s.note = std::string(dec.xmos == Mark::Yes ? "would be written" : "skipped") + ": " + dec.xmosReason;
      r.sections.push_back(s);
    }
    SectionResult m;
    m.name = "Updating Main FPGA...";
    m.target = Target::MainFpga;
    m.file = dec.mainImage ? dec.mainImage->file : "";
    m.note = std::string(toString(dec.main)) + ": " + dec.mainReason;
    r.sections.push_back(m);
    for (int i = 0; i < 2; i++) {
      SectionResult s;
      s.name = i ? "Updating SecondaryIO FPGA..." : "Updating PrimaryIO FPGA...";
      s.target = i ? Target::Slot2 : Target::Slot1;
      s.file = dec.module[i].image ? dec.module[i].image->file : "";
      s.note = std::string(toString(dec.module[i].mark)) + ": " + dec.module[i].reason;
      if (dec.module[i].mark == Mark::Yes && reads_.have) {
        std::string why = refuseModuleWrite(reads_, i, dec.module[i].image);
        if (!why.empty()) s.note += "; WOULD BE REFUSED: " + why;
      }
      r.sections.push_back(s);
    }
    for (const SectionResult& s : r.sections) decision("plan: " + s.name + " " + s.file, s.note);
    decision(std::string("image family: ") + (dec.safe ? "Safe" : "normal"), dec.safeReason);
    r.summary = dec.anyYes() || force ? "Press Update to Proceed." : "All Firmware Up to Date.";
  });
}

FlowResult Engine::enterLeave() {
  return run("enter-leave", [&](FlowResult& r) {
    preflight(r, true);
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    if (!isUpdate(d)) {
      settle();
      openUnit();
      reads_ = readVersions(true);
      r.before = reads_;
      enterUpdateMode();
    } else {
      note('N', "the unit is already in update mode: B.3 is skipped and there are no values to compare afterwards");
    }
    arm(Target::None, ImageKind::Xmos, 4);
    leaveAndReturn(r, r.before.have);
    r.summary = "enter-leave downloaded no image and touched no firmware image, but rewrote the boot-setting sector "
                "(selector 0, then restored); the unit is back in " + std::string(modeName(imageIdOfPid(unit_.pid))) +
                " mode" + (r.before.have ? " with the values read before." : ".");
  });
}

FlowResult Engine::armLeave() {
  return run("arm-leave", [&](FlowResult& r) {
    preflight(r, true);
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    if (!isUpdate(d)) {
      settle();
      openUnit();
      reads_ = readVersions(true);
      r.before = reads_;
      enterUpdateMode();
    } else {
      note('N', "the unit is already in update mode: B.3 is skipped and there are no values to compare afterwards");
    }
    arm(Target::Xmos, ImageKind::Xmos, 11);
    leaveAndReturn(r, r.before.have);
    r.summary = "arm-leave downloaded no image and touched no firmware image, but rewrote the boot-setting sector "
                "(selector 0, then restored), and ran flash init; the unit is back in " +
                std::string(modeName(imageIdOfPid(unit_.pid))) + " mode" + (r.before.have ? " with the values read before." : ".");
  });
}

FlowResult Engine::leave() {
  return run("leave", [&](FlowResult& r) {
    preflight(r, true);
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    if (!isUpdate(d)) fail(Where::Refusal, "The unit is not in update mode; there is nothing to leave.");
    arm(Target::None, ImageKind::Xmos, 3);
    leaveAndReturn(r, false);
    r.summary = "Left update mode; the unit is in " + std::string(modeName(imageIdOfPid(unit_.pid))) + " mode.";
  });
}

FlowResult Engine::startImage(uint32_t id) {
  return run("start-image", [&](FlowResult& r) {
    if (id < 1 || id > 4) fail(Where::Refusal, "Start image was refused: the id must be 1 to 4.");
    preflight(r, true);
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    if (!isUpdate(d)) {
      settle();
      openUnit();
      reads_ = readVersions(true);
      r.before = reads_;
      enterUpdateMode();
    }
    arm(Target::None, ImageKind::Xmos, 3);
    const uint32_t to = opt_.waits.requestTimeoutMs;
    Setup f3 = setup(0x40, 0xF3, uint16_t(id), 0, 0), f2 = setup(0x40, 0xF2, 0, 0, 0), f0 = setup(0x40, 0xF0, 0, 0, 0);
    Transfer a = request(kVidUpdate, kPidUpdate, f3, {}, to);
    if (a.io != Io::Ok) fail(Where::BeforeWrite, std::string("Start image: request ") + setupBytes(f3) + " failed (" + ioText(a) + ").", true);
    wait(opt_.waits.afterRestoreIdMs, "B.6 E1");
    Transfer b = request(kVidUpdate, kPidUpdate, f2, {}, to);
    if (b.io != Io::Ok) fail(Where::LeaveFailed, std::string("Start image: request ") + setupBytes(f2) + " failed (" + ioText(b) + ").");
    wait(opt_.waits.afterRevertMs, "B.6 E3");
    Transfer c = request(kVidUpdate, kPidUpdate, f0, {}, to);
    if (c.io != Io::Ok && c.io != Io::NoDevice)
      fail(Where::LeaveFailed, std::string("Start image: request ") + setupBytes(f0) + " failed (" + ioText(c) + ").");
    done_.push_back("the unit was told to start image " + std::to_string(id) + " (" + modeName(id) + " mode)" + restartClause(c.io, true));
    uint64_t since = t_.nowUs(), old = unit_.sessionId;
    closeUnit();
    awaitAppMode(since, old, pidOfImageId(id), false, "start image " + std::to_string(id));
    reads_ = readVersions(false);
    r.after = reads_;
    if (unit_.pid != pidOfImageId(id) || (reads_.imageIdRead && reads_.imageId != id))
      fail(Where::VerifyMismatch, "The unit runs but reports product id " + hex16(unit_.pid) + " and image id " +
                                      std::to_string(int(reads_.imageId)) + " where image " + std::to_string(id) + " was to start.");
    r.summary = std::string("The unit started image ") + std::to_string(id) + " (" + modeName(id) + " mode).";
  });
}

FlowResult Engine::flash(const FlashRequest& q) {
  return run("flash", [&](FlowResult& r) {
    requireAwake("write");
    preflight(r, true);
    // E.1: every image this command could send is checked before anything is
    // opened or sent. An XMOS file and an explicitly named file are known
    // now; for an FPGA target the rule picks the file from what the unit
    // reports, so every file of that kind is checked.
    {
      std::vector<const ImageSpec*> candidates;
      if (q.target == Target::Xmos) {
        const ImageSpec* x = findXmosImage(q.xmosHeaderId);
        if (!x) fail(Where::Refusal, "There is no XMOS image with header id " + std::to_string(q.xmosHeaderId) + " in the table.");
        if (!q.explicitImage.empty() && q.explicitImage != x->file)
          fail(Where::Refusal, "The image named (" + q.explicitImage + ") is not the table's file for that id (" + x->file + ").");
        candidates.push_back(x);
      } else if (q.target == Target::MainFpga || q.target == Target::Slot1 || q.target == Target::Slot2) {
        if (!q.explicitImage.empty()) {
          const ImageSpec* named = findImage(q.explicitImage);
          if (!named) fail(Where::Refusal, "The image named (" + q.explicitImage + ") is not in the table of section C.");
          candidates.push_back(named);
        } else {
          ImageKind kind = q.target == Target::MainFpga ? ImageKind::MainFpga : ImageKind::Module;
          for (const ImageSpec& s : imageTable())
            if (s.kind == kind) candidates.push_back(&s);
        }
      } else {
        fail(Where::Refusal, "No target was given.");
      }
      requireImages(candidates);
    }
    DeviceInfo d = selectUnit(r);
    adopt(d, t_.nowUs(), true);
    if (isLegacyApp(d)) fail(Where::Refusal, "The unit enumerates with a legacy product id; this tool does not write to such units.");
    if (isUpdate(d)) {
      ensureFreshUpdateSession();
    } else {
      settle();
      openUnit();
      reads_ = readVersions(true);
    }
    if (reads_.have) {
      r.before = reads_;
      if (reads_.imageIdRead && reads_.imageId != imageIdOfPid(unit_.pid))
        fail(Where::Refusal, "The unit enumerates as " + hex16(unit_.pid) + " but reports running image id " +
                                 std::to_string(int(reads_.imageId)) + "; nothing is written to a unit that disagrees with itself.");
    }
    const ImageSpec* image = nullptr;
    uint32_t endId = 0;
    std::string label;
    if (q.target == Target::Xmos) {
      image = findXmosImage(q.xmosHeaderId);
      if (!image) fail(Where::Refusal, "There is no XMOS image with header id " + std::to_string(q.xmosHeaderId) + " in the table.", isUpdate(unit_));
      if (!q.explicitImage.empty() && q.explicitImage != image->file)
        fail(Where::Refusal, "The image named (" + q.explicitImage + ") is not the table's file for that id (" + image->file + ").", isUpdate(unit_));
      endId = image->endId;
      label = std::string("Updating ") + image->label + "...";
    } else if (q.target == Target::MainFpga || q.target == Target::Slot1 || q.target == Target::Slot2) {
      if (!reads_.have)
        fail(Where::Refusal, "An FPGA image cannot be chosen while the unit is in update mode: board types, versions and "
                             "flash status are readable only in app mode.", true);
      int slot = q.target == Target::Slot1 ? 0 : q.target == Target::Slot2 ? 1 : -1;
      FlashRequest effective = q;
      if (slot >= 0 && q.recovery) {
        // Types 0 and 1 are answers from the running main FPGA too. Type 1
        // is MicPre8 and has no module image. Type 0 is empty and is safe to
        // recover only from an engine log that proves a prior failed write.
        if (reads_.boardType[slot] == 1)
          fail(Where::Refusal, "The module write was refused: slot " + std::to_string(slot + 1) +
                                   " reports board type 1 (MicPre8), which is not a writable module slot.");
        if (reads_.boardType[slot] == 0 && q.recoveryFromLog.empty() && !q.haveRecoveryRecord)
          fail(Where::Refusal, "The module write was refused: slot " + std::to_string(slot + 1) +
                                   " reports board type 0 (empty), and typed recovery values are not evidence of a failed write.");
        if (!q.recoveryFromLog.empty() && !q.haveRecoveryRecord) {
          RecoveryRecord record;
          std::string error;
          if (!parseRecoveryLog(q.recoveryFromLog, record, error))
            fail(Where::Refusal, "The recovery log was refused: " + error + ".");
          effective.haveRecoveryRecord = true;
          effective.recoveryRecord = record;
        }
        if (effective.haveRecoveryRecord) {
          const RecoveryRecord& record = effective.recoveryRecord;
          if (record.location != unitLocation_ || record.slot != slot)
            fail(Where::Refusal, "The recovery log was refused: it records slot " + std::to_string(record.slot + 1) +
                                     " at location " + hex32(record.location) + ", not slot " + std::to_string(slot + 1) +
                                     " at this unit's location " + hex32(unitLocation_) + ".");
          if (q.haveRecorded && (q.recordedType != record.boardType || q.recordedRev != record.hardwareRevision ||
                                 q.recordedStatus != record.flashStatus || q.recordedVersion != record.moduleVersion))
            fail(Where::Refusal, "The recovery values were refused: --recorded does not agree with the engine log.");
          effective.haveRecorded = true;
          effective.recordedType = record.boardType;
          effective.recordedRev = record.hardwareRevision;
          effective.recordedStatus = record.flashStatus;
          effective.recordedVersion = record.moduleVersion;
        }
        if (!effective.haveRecorded)
          fail(Where::Refusal, "The recovery flag needs the values recorded before the failed write.");
        std::string contradiction = recordedContradictsUnit(reads_, slot, effective);
        if (!contradiction.empty()) {
          decision("refuse the recorded values for slot " + std::to_string(slot + 1), contradiction);
          fail(Where::Refusal, "The recovery values were refused: " + contradiction +
                                   ". Recorded values stand in only for what the unit can no longer report; they never "
                                   "override what it reports.");
        }
        decision("use the recorded values for slot " + std::to_string(slot + 1),
                 "recovery: board type " + std::to_string(int(effective.recordedType)) + ", revision " + hex8(effective.recordedRev) +
                     ", flash status " + hex8(effective.recordedStatus) + ", FPGA version " + hex8(effective.recordedVersion) +
                     " replace what the unit reports now (" + describe(reads_) + ")");
        reads_.boardType[slot] = effective.recordedType;
        reads_.hwRev[slot] = effective.recordedRev;
        reads_.revRead[slot] = true;
        reads_.status[slot] = effective.recordedStatus;
        reads_.statusRead[slot] = true;
        reads_.moduleFpga[slot] = effective.recordedVersion;
        reads_.moduleRead[slot] = true;
      } else if (slot >= 0 && reads_.boardType[slot] == 1) {
        fail(Where::Refusal, "The module write was refused: slot " + std::to_string(slot + 1) +
                                 " reports board type 1 (MicPre8), which is not a writable module slot.");
      } else if (slot >= 0 && reads_.boardType[slot] == 0) {
        fail(Where::Refusal, "The module write was refused: slot " + std::to_string(slot + 1) +
                                 " reports board type 0 (empty), and an empty slot is never selected for writing.");
      }
      Decision dec = decide(reads_);
      r.decision = dec;
      image = slot < 0 ? dec.mainImage : dec.module[slot].image;
      decision(std::string("image family: ") + (dec.safe ? "Safe" : "normal"), dec.safeReason);
      if (!q.explicitImage.empty()) {
        const ImageSpec* named = findImage(q.explicitImage);
        if (!named) fail(Where::Refusal, "The image named (" + q.explicitImage + ") is not in the table of section C.");
        bool byRecorded = slot >= 0 && q.recovery;
        std::string why = slot < 0 ? refuseMainWrite(reads_, named)
                          : byRecorded ? refuseRecoveryImage(reads_, slot, named) : refuseModuleWrite(reads_, slot, named);
        if (!why.empty()) fail(Where::Refusal, "The image named (" + q.explicitImage + ") was refused: " + why + ".");
        if (byRecorded) {
          recoveryImage_ = named;
          const ImageSpec* rule = dec.module[slot].image;
          decision(std::string("accept ") + named->file + " for slot " + std::to_string(slot + 1),
                   std::string("recovery: the image named agrees with the recorded board type, revision and flash status") +
                       (rule == named ? "" : std::string("; the rule applied to what the unit reports now gives ") +
                                                 (rule ? rule->file : "no image") + " (" + dec.safeReason + ")"));
        }
        image = named;
      }
      if (!image) {
        std::string why = slot < 0 ? "no main FPGA image could be chosen" : refuseModuleWrite(reads_, slot, nullptr);
        fail(Where::Refusal, "No image can be chosen for the " + std::string(toString(q.target)) + ": " + why + ".");
      }
      label = q.target == Target::MainFpga ? "Updating Main FPGA..." : slot == 0 ? "Updating PrimaryIO FPGA..." : "Updating SecondaryIO FPGA...";
      if (slot >= 0)
        note('N', "this write is one-way: nothing can be read out of the unit, so the module's present image cannot be put back");
    } else {
      fail(Where::Refusal, "No target was given.");
    }
    decision(std::string("write ") + image->file + " to the " + toString(q.target), "flash command for this target");
    SectionResult s = runSection(*image, q.target, endId, r, label);
    r.sections.push_back(s);
    r.after = reads_;
    r.fullyVerified = s.outcome == SectionResult::Outcome::Verified;
    r.summary = s.outcome == SectionResult::Outcome::Verified
                    ? std::string("Verified: ") + image->file + " on the " + toString(q.target) + "."
                    : std::string(image->file) + ": sent, the unit cannot confirm it.";
    if (!s.note.empty()) r.summary += " Note: " + s.note + ".";
  });
}

FlowResult Engine::update(bool force) {
  return run(force ? "force-update" : "update", [&](FlowResult& r) {
    requireAwake("update");
    preflight(r, true);
    // E.1: every image is checked before anything is sent.
    std::vector<const ImageSpec*> all;
    for (const ImageSpec& s : imageTable()) all.push_back(&s);
    requireImages(all);
    std::string list = images_.checkVersionsList();
    if (!list.empty()) fail(Where::Refusal, "Image check failed: " + list + ".");
    DeviceInfo d0 = selectUnit(r);
    adopt(d0, t_.nowUs(), true);
    if (isLegacyApp(d0)) fail(Where::Refusal, "The unit enumerates with a legacy product id; this tool does not write to such units.");

    Decision dec;
    bool deferred = false;  // FPGA rows decided from a read taken after the XMOS sections
    if (isUpdate(d0)) {
      dec = decideUpdateMode();
      deferred = true;
      ensureFreshUpdateSession();
      if (reads_.have) r.before = reads_;
    } else {
      settle();
      openUnit();
      reads_ = readVersions(true);
      r.before = reads_;
      if (reads_.imageIdRead && reads_.imageId != imageIdOfPid(unit_.pid))
        fail(Where::Refusal, "The unit enumerates as " + hex16(unit_.pid) + " but reports running image id " +
                                 std::to_string(int(reads_.imageId)) + "; nothing is written to a unit that disagrees with itself.");
      dec = decide(reads_);
      if (force) applyForce(dec);
      deferred = !dec.canReport;
    }
    r.decision = dec;
    decision(std::string("XMOS images (all five): ") + toString(dec.xmos), dec.xmosReason);
    decision(std::string("main FPGA: ") + toString(dec.main), dec.mainReason);
    for (int i = 0; i < 2; i++)
      decision(std::string(i ? "secondary" : "primary") + " module: " + toString(dec.module[i].mark), dec.module[i].reason);
    decision(std::string("image family: ") + (dec.safe ? "Safe" : "normal"), dec.safeReason);
    if (dec.safe && !isUpdate(d0))
      note('N', "the Safe image set applies to the whole unit, as in the original (GUI:949-974)");

    bool unknown = dec.main == Mark::Unknown || dec.module[0].mark == Mark::Unknown || dec.module[1].mark == Mark::Unknown;
    if (!dec.anyYes() && !unknown) {
      identify(false);
      r.after = reads_;
      r.fullyVerified = true;
      r.summary = "All Firmware Up to Date.";
      if (opt_.status) opt_.status(100, r.summary);
      return;
    }

    static const int kProgress[9] = {0, 11, 22, 33, 44, 55, 66, 77, 100};
    int step = 0;
    auto progress = [&](const std::string& text) {
      if (opt_.status) opt_.status(kProgress[std::min(step, 8)], text);
      note('S', "status: " + text + " (" + std::to_string(kProgress[std::min(step, 8)]) + " %)");
      step++;
    };
    auto skipped = [&](const std::string& label, const std::string& file, Target t, const std::string& why) {
      SectionResult s;
      s.name = label;
      s.file = file;
      s.target = t;
      s.outcome = SectionResult::Outcome::Skipped;
      s.note = why;
      decision("skip " + label, why);
      r.sections.push_back(s);
      if (opt_.sectionDone) opt_.sectionDone(s, reads_);
    };

    uint32_t running = isUpdate(unit_) ? 0 : imageIdOfPid(unit_.pid);
    decision(std::string("XMOS order for a unit in ") + (running ? modeName(running) : "update") + " mode",
             "the image of the mode the unit is in goes last (A.5, GUI:212-266)");
    const std::vector<XmosSection> xmosOrderRef = xmosOrder(running);
    for (const XmosSection& x : xmosOrderRef) {
      std::string label = std::string("Updating ") + x.image->label + "...";
      progress(label);
      if (dec.xmos != Mark::Yes) {
        skipped(label, x.image->file, Target::Xmos, "not marked Yes: " + dec.xmosReason);
        continue;
      }
      if (xmosLeft_ == 0 && xmosDone_ == 0) xmosLeft_ = int(xmosOrderRef.size());
      // The Ethernet test image followed directly by the Symphony image (the
      // orders for a unit in Symphony mode or update mode).
      const std::vector<XmosSection>& order = xmosOrderRef;
      size_t at = size_t(&x - &xmosOrderRef[0]);
      bool symphonyNext = x.image->headerId == 6 && at + 1 < order.size() && order[at + 1].endId == 1 &&
                          order[at + 1].image->headerId == 1;
      r.sections.push_back(runSection(*x.image, Target::Xmos, x.endId, r, label, symphonyNext));
      if (opt_.sectionDone) opt_.sectionDone(r.sections.back(), reads_);
      xmosDone_++;
      xmosLeft_--;
    }

    // Main FPGA. The mark is the one made at the start (or made now when it
    // could not be made then); the file is chosen when the section starts
    // (GUI:645-648).
    progress("Updating Main FPGA...");
    if (!reads_.have) fail(Where::Refusal, "The FPGA sections cannot be decided: the unit's versions could not be read.");
    Decision fresh = decide(reads_);
    Mark mainMark = force ? Mark::Yes : (deferred || dec.main == Mark::Unknown) ? fresh.main : dec.main;
    if (deferred || dec.main == Mark::Unknown)
      decision(std::string("main FPGA: ") + toString(mainMark), "decided now: " + fresh.mainReason);
    if (mainMark == Mark::Unknown)
      fail(Where::Refusal, "The main FPGA section cannot be decided: " + fresh.mainReason + ".");
    if (mainMark == Mark::Yes) {
      r.sections.push_back(runSection(*fresh.mainImage, Target::MainFpga, 0, r, "Updating Main FPGA..."));
      if (opt_.sectionDone) opt_.sectionDone(r.sections.back(), reads_);
    } else {
      skipped("Updating Main FPGA...", fresh.mainImage->file, Target::MainFpga, "not marked Yes: " + fresh.mainReason);
    }

    for (int i = 0; i < 2; i++) {
      std::string label = i ? "Updating SecondaryIO FPGA..." : "Updating PrimaryIO FPGA...";
      progress(label);
      fresh = decide(reads_);
      const ModuleDecision& now = fresh.module[i];
      const ModuleDecision& then = dec.module[i];
      Mark mark = then.mark;
      if (deferred || then.mark == Mark::Unknown) {
        mark = now.mark;
        if (force && now.doNotForce) mark = Mark::No;
        decision(std::string(i ? "secondary" : "primary") + " module: " + toString(mark), "decided now: " + now.reason);
      }
      if (mark == Mark::Unknown)
        fail(Where::Refusal, std::string("The ") + (i ? "secondary" : "primary") + " module section cannot be decided: " + now.reason + ".");
      if (mark != Mark::Yes) {
        skipped(label, now.image ? now.image->file : "", i ? Target::Slot2 : Target::Slot1,
                mark == Mark::NotApplicable ? "no module image applies: " + now.reason : "not marked Yes: " + now.reason);
        continue;
      }
      if (!now.image || (then.image && then.mark == Mark::Yes && !deferred && then.image != now.image))
        fail(Where::Refusal, std::string("The image chosen for the ") + (i ? "secondary" : "primary") + " module at the start (" +
                                 (then.image ? then.image->file : "none") + ") is not the one the rule gives now (" +
                                 (now.image ? now.image->file : "none") + ").");
      if (!opt_.moduleWritesAccepted)
        fail(Where::Refusal, std::string("The write of ") + now.image->file + " to the " + (i ? "secondary" : "primary") +
                                 " module was refused: a module write is one-way (the module's present image cannot be "
                                 "read out or put back) and it was not accepted before the update started.");
      note('N', "this write is one-way: nothing can be read out of the unit, so the module's present image cannot be put back");
      r.sections.push_back(runSection(*now.image, i ? Target::Slot2 : Target::Slot1, 0, r, label));
      if (opt_.sectionDone) opt_.sectionDone(r.sections.back(), reads_);
    }

    progress("Update Complete!!");
    identify(false);
    r.after = reads_;
    bool unconfirmable = false, wrote = false;
    for (const SectionResult& s : r.sections) {
      if (s.outcome == SectionResult::Outcome::SentUnconfirmable) unconfirmable = true;
      if (s.outcome != SectionResult::Outcome::Skipped) wrote = true;
    }
    r.fullyVerified = !unconfirmable;
    if (!wrote) r.summary = "All Firmware Up to Date.";
    else if (unconfirmable)
      r.summary = "Update finished. Every section that the unit can confirm was verified; the Ethernet test image was "
                  "sent, the unit cannot confirm it, so the run as a whole is not fully verified.";
    else r.summary = "Update finished. Every section written was verified.";
    r.summary += " Restart the unit's software if it does not see the unit.";
  });
}

// ------------------------------------------------------------------ dry run

std::vector<std::string> plannedRequests(const char* flowName, Target target, const ImageSpec* image, uint32_t endId) {
  std::vector<std::string> out;
  std::string flow = flowName;
  auto app = [&](const std::string& s) { out.push_back("0C60:<pid>  " + s); };
  auto upd = [&](const std::string& s) { out.push_back("FFFF:FFFE  " + s); };
  auto act = [&](const std::string& s) { out.push_back("           " + s); };
  auto reads = [&]() {
    act("wait until the unit has been present for 12 s (R2)");
    app("40 33 00 00 00 00 01 00 | 01   identify light on");
    app("C0 A0 00 00 00 00 03 00        XMOS version");
    app("C0 A0 00 00 01 00 03 00        main FPGA version");
    app("C0 A1 00 00 00 00 01 00        slot 1 board type");
    app("C0 A1 00 00 01 00 01 00        slot 2 board type");
    app("C0 F2 00 00 00 00 01 00        slot 1 flash status (installed slot, unit can report it)");
    app("C0 F3 00 00 00 00 01 00        slot 2 flash status (same condition)");
    app("C0 A0 00 00 05 00 03 00        slot 1 hardware revision (installed slot)");
    app("C0 A0 00 00 02 00 03 00        primary module FPGA version");
    app("C0 A0 00 00 06 00 03 00        slot 2 hardware revision (installed slot)");
    app("C0 A0 00 00 03 00 03 00        secondary module FPGA version");
    app("C0 A6 00 00 00 00 01 00        running image id");
  };
  auto rereads = [&]() {
    act("wait for the unit in app mode: at least 12 s, at most 90 s; then 12 s after it appeared");
    act("the reads above again, without the identify request");
  };
  auto enter = [&]() {
    app("40 F1 00 00 00 00 00 00        enter update mode, once");
    act("wait 12 s, then up to 30 s more for FFFF:FFFE; check release 0008 and the descriptor");
  };
  auto rows13 = [&]() {
    act("open the device (not seized)");
    upd("00 09 01 00 00 00 00 00        SET_CONFIGURATION(1)");
    act("descriptor check: interface class FE subclass 01");
  };
  auto getState = [&](const char* expect) { upd(std::string("A1 05 00 00 00 00 01 00        GETSTATE, expect ") + expect); };
  auto armRest = [&]() {
    uint8_t type = imageTypeOf(target);
    if (type) {
      upd("40 F4 " + hex8(type) + " 00 00 00 00 00        image type: " + toString(target));
      act("wait 200 ms");
    }
    upd("21 00 00 00 00 00 00 00        DETACH, once");
    act("USBDeviceReEnumerate, once; close; wait 7 s; reopen at the same location");
    upd("00 09 01 00 00 00 00 00        SET_CONFIGURATION(1)");
    upd("00 09 01 00 00 00 00 00        SET_CONFIGURATION(1)");
    getState("02 (dfuIDLE)");
  };
  auto leaveRows = [&]() {
    upd("40 F2 00 00 00 00 00 00        copy restore id to boot selector");
    act("wait 200 ms");
    upd("40 F0 00 00 00 00 00 00        restart");
  };
  if (flow == "observe") {
    act("registry and host inspection only; no request is sent");
  } else if (flow == "read" || flow == "plan") {
    reads();
    app("40 33 00 00 00 00 01 00 | 00   identify light off");
  } else if (flow == "enter-leave" || flow == "arm-leave") {
    reads();
    enter();
    rows13();
    getState("00 (appIDLE)");
    if (flow == "arm-leave") armRest();
    leaveRows();
    rereads();
  } else if (flow == "flash" && image) {
    uint32_t size = image->size, N = size / 64, rem = size % 64;
    reads();
    enter();
    rows13();
    getState("00 (appIDLE)");
    armRest();
    upd("21 01 00 00 00 00 40 00 | bytes 0..63 of " + std::string(image->file) + ", timeouts 10000/10000 ms");
    upd("A1 03 00 00 00 00 06 00        GETSTATUS, expect 00 00 00 00 05 00 (repeated on timeout until 180 s after block 0)");
    out.push_back("FFFF:FFFE  21 01 <n lo> <n hi> 00 00 40 00 | for n = 1 .. " + std::to_string(N - 1) +
                  ", each followed by GETSTATUS expecting 00 00 00 00 05 00");
    if (rem)
      upd("21 01 " + hex8(uint8_t(N & 0xFF)) + " " + hex8(uint8_t(N >> 8)) + " 00 00 " + hex8(uint8_t(rem)) + " 00 | the last " +
          std::to_string(rem) + " bytes (block " + std::to_string(N) + "), then GETSTATUS");
    upd("21 01 " + hex8(uint8_t((N + 1) & 0xFF)) + " " + hex8(uint8_t((N + 1) >> 8)) + " 00 00 00 00        zero-length block, number " +
        std::to_string(N + 1));
    upd("A1 03 00 00 00 00 06 00        GETSTATUS, expect 00 00 00 00 02 00");
    if (target == Target::Xmos) {
      upd("40 F3 " + hex8(uint8_t(endId)) + " 00 00 00 00 00        set restore id " + std::to_string(endId));
      act("wait 200 ms");
      upd("40 F5 00 00 00 00 00 00        finalize boot partition");
      act("wait 13 s");
    }
    leaveRows();
    act("wait 4 s");
    if (target == Target::Xmos) act("wait 5 s");
    rereads();
    act("verify: the version read back equals the version written; other targets unchanged");
  } else if (flow == "update") {
    reads();
    act("decide (A.3, A.4); then for each section marked Yes, in the order of A.5:");
    act("  the requests of `flash --dry-run` for that section, starting at 'enter update mode'");
    act("which sections are marked depends on what the unit reports; run `plan` to see them");
  }
  return out;
}

}  // namespace symfw
