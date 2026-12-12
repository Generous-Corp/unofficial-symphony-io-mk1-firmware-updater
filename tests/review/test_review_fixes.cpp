// Tests added with the corrections that followed the final reviews
// (reports/review-wrong-target.md, reports/review-tests-honest.md,
// reports/fixes-after-review.md). They cover what the reviews found without
// a test, or with a test for one path only:
//
//   location  SPEC A.6 / D11 / B.8 V1: the run stays with the device at the
//             selected unit's location in every wait (enter update mode, a
//             unit found in update mode, a unit attached while the selected
//             one restarts).
//   recovery  SPEC E.4: recorded values never override a usable value the
//             unit reports (flash status, revision of a module that runs).
//   d17       SPEC D17: the Mac is kept awake for a flow and quitting is
//             refused between B.5 D0 and the end of B.6, in the engine and in
//             the command-line tool.
//
// Expectations come from the SPEC sections named, not from the engine's
// output. Nothing here, or in anything it links, can reach a USB device
// (make review-link-check). build/symfw is never run; the tool tests run
// build/symfw-nohw, which has no real transport and no IOKit.
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>

#include "two_units.hpp"

using namespace es;
using namespace symfw;

namespace {

const uint32_t kLocationA = 0x01130000;  // the simulator's default (hardware 2026-12-11)
const uint32_t kLocationB = 0x01140000;
const char* const kDir = "build/review";

void show(const char* what, const FlowResult& f) {
  if (f.ok) std::printf("    %s: completed: %s\n", what, f.summary.c_str());
  else std::printf("    %s: stopped (%s): %s\n", what, toString(f.stop.where), f.stop.text().c_str());
}

// Two simulated units behind one transport, with a hook that runs before
// every wait of the engine (to do something to a unit at a chosen moment).
struct Two {
  std::unique_ptr<symsim::Unit> a, b;
  std::unique_ptr<wt::TwoUnits> both;
  std::unique_ptr<Tamper> tamper;
  symref::FlashSnapshot beforeA, beforeB;
  Log log;
  ImageStore images;
  EngineOptions options;
  std::vector<std::string> told;
  std::unique_ptr<Engine> engine;
  Two(const symsim::UnitConfig& ca, symsim::UnitConfig cb, const std::string& name, bool bStartsOff = false)
      : images(imageDir()) {
    ::mkdir("build", 0755);
    ::mkdir(kDir, 0755);
    cb.location = kLocationB;
    a.reset(new symsim::Unit(ca));
    b.reset(new symsim::Unit(cb));
    if (bStartsOff) b->powerOff();
    both.reset(new wt::TwoUnits(*a, *b));
    tamper.reset(new Tamper(*both));
    beforeA = symref::snapshot(*a);
    beforeB = symref::snapshot(*b);
    log.open(std::string(kDir) + "/" + name + ".log");
    options.tellUser = [this](const std::string& m) { told.push_back(m); };
  }
  Engine& eng() {
    if (!engine) engine.reset(new Engine(*tamper, log, images, options));
    return *engine;
  }
  bool bUntouched() const { return b->trace().empty() && !wt::touched(*b, beforeB).any(); }
};

}  // namespace

// ------------------------------------------------------------------ location

// SPEC B.3 row 4 as the original has it takes "a FFFF:FFFE location not in
// row 1's list". With a second unit that is the other unit. Here unit A is
// the only unit listed when it is selected; it loses power as it restarts
// into update mode, and during the wait the cable of unit B, which sits in
// update mode, is plugged into another port (B is running all along; the
// registry lists it from that moment). The engine must not take B for A
// (SPEC A.6 / D11).
TEST(location_enter_update_mode_never_takes_an_update_mode_device_at_another_location) {
  Two p(ownerUnit(), currentUnit(0), "fix-enter-other-location");
  CHECK(p.b->identity().present && p.b->mode() == symsim::Mode::Update);
  p.a->addFault(fault(symsim::Mode::App, 0x40, 0xF1, symsim::FaultRule::Action::Vanish, true));
  bool on = false;
  p.tamper->beforeSleep = [&](uint32_t) {
    if (countRequests(*p.a, 0x0C60, 0x40, 0xF1) == 1) on = true;
  };
  p.tamper->onList = [&](std::vector<DeviceInfo>& v) {
    if (on) return;
    for (size_t i = v.size(); i-- > 0;)
      if (v[i].location == kLocationB) v.erase(v.begin() + long(i));
  };
  // No --location: one unit is listed at selection.
  FlowResult f = p.eng().flash(flashOf(Target::Xmos, 3));
  show("flash xmos:hd, unit B plugged in, in update mode, during the wait", f);
  CHECK(on);
  CHECK(p.b->identity().present && p.b->mode() == symsim::Mode::Update);  // B is there, in update mode
  CHECK(!p.a->identity().present);
  CHECK(!f.ok && f.stop.where == Where::EnterGone);
  CHECK(has(f.stop.what, "01140000") && has(f.stop.what, "another unit"));
  CHECK(threeSentences(f.stop));
  CHECK_EQ(p.b->trace().size(), 0);
  CHECK(p.bUntouched());
}

// The same rule seen from one unit: an update-mode device that appears at a
// location other than the unit's is not followed, also when nothing else is
// attached (DISCREPANCIES D-F1: narrower than SPEC B.3 row 4). The unit is
// left in update mode with nothing sent to it there, and the stop says where
// the device appeared.
TEST(location_one_unit_whose_update_mode_appears_elsewhere_is_not_followed) {
  symsim::UnitConfig c = ownerUnit();
  c.updateModeLocation = kLocationB;
  Rig r(c, "fix-update-mode-elsewhere");
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  show("flash slot2, update mode at another location", f);
  CHECK(!f.ok && f.stop.where == Where::EnterGone);
  CHECK(has(f.stop.what, "no FFFF:FFFE device appeared at the unit's location 01130000"));
  CHECK(has(f.stop.what, "01140000"));
  CHECK(threeSentences(f.stop));
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 1);
  CHECK_EQ(updateModeOnly(traceOf(*r.unit)).size(), 0);  // nothing was sent to the device elsewhere
  CHECK(nothingWritten(r));
}

// A unit found in update mode is restarted with B.7 before anything is
// written (reports/stage-engine.md, X2). If it loses power there, the other
// unit must not receive the five XMOS images. The review reasoned this case
// from the code and did not run it.
TEST(location_a_unit_found_in_update_mode_is_never_swapped_for_the_other_unit) {
  for (int flow = 0; flow < 2; flow++) {
    Two p(currentUnit(0), ownerUnit(), flow ? "fix-update-start-flash" : "fix-update-start-update");
    CHECK(p.a->mode() == symsim::Mode::Update);
    p.a->addFault(fault(symsim::Mode::Update, 0x40, 0xF0, symsim::FaultRule::Action::Vanish, true));
    p.options.location = kLocationA;
    FlowResult f = flow ? p.eng().flash(flashOf(Target::Xmos, 3)) : p.eng().update(false);
    show(flow ? "flash xmos:hd --location A (A in update mode)" : "update --location A (A in update mode)", f);
    CHECK(!p.a->identity().present);
    CHECK(!f.ok && f.stop.where == Where::NotReturned);
    CHECK(has(f.stop.what, "at its location 01130000") && has(f.stop.what, "01140000") && has(f.stop.what, "another unit"));
    CHECK_EQ(p.told.size(), 1);  // B.8 V1: "switch the unit off and on", once
    CHECK_EQ(p.b->trace().size(), 0);
    CHECK(p.bUntouched());
    CHECK(!wt::touched(*p.a, p.beforeA).any());
  }
}

// One unit attached and selected without --location. It loses power at the
// restart after its module write, and during the wait another unit is
// switched on at another port. "Exactly one Symphony I/O is listed" is then
// true again, and that one is not the unit.
TEST(location_a_unit_attached_while_the_selected_unit_is_away_is_never_adopted) {
  symsim::UnitConfig cb = ownerUnit();
  cb.slot[1].flash.image = file("optionfpga_ad16.bin");  // B already holds what A is being given
  Two p(ownerUnit(), cb, "fix-attached-meanwhile", true);
  p.a->addFault(fault(symsim::Mode::Update, 0x40, 0xF0, symsim::FaultRule::Action::Vanish, true));
  bool on = false;
  p.tamper->beforeSleep = [&](uint32_t) {
    if (!on && countRequests(*p.a, 0xFFFF, 0x40, 0xF0) == 1) {
      on = true;
      p.b->powerOn();
    }
  };
  FlowResult f = p.eng().flash(flashOf(Target::Slot2));
  show("flash slot2, unit B switched on during the restart", f);
  CHECK(on && p.b->identity().present && p.b->mode() == symsim::Mode::App);
  CHECK(!p.a->identity().present);
  CHECK(!f.ok && f.stop.where == Where::NotReturned);
  CHECK(!f.fullyVerified);
  CHECK(has(f.stop.what, "01140000") && has(f.stop.what, "another unit"));
  CHECK_EQ(p.b->trace().size(), 0);
  CHECK(p.bUntouched());
}

// The stage-3 flows that write no image go through the same wait.
TEST(location_enter_leave_and_start_image_stay_with_the_selected_unit) {
  for (int flow = 0; flow < 2; flow++) {
    Two p(ownerUnit(), ownerUnit(), flow ? "fix-start-image-two" : "fix-enter-leave-two");
    p.a->addFault(fault(symsim::Mode::Update, 0x40, 0xF0, symsim::FaultRule::Action::Vanish, true));
    p.options.location = kLocationA;
    FlowResult f = flow ? p.eng().startImage(2) : p.eng().enterLeave();
    show(flow ? "start-image 2 --location A" : "enter-leave --location A", f);
    CHECK(!p.a->identity().present);
    CHECK(!f.ok && f.stop.where == Where::NotReturned);
    CHECK_EQ(p.b->trace().size(), 0);
    CHECK(p.bUntouched());
  }
}

// ------------------------------------------------------------------ recovery

// SPEC E.4 and D9: a flash that reports 512-byte pages gets the Safe file
// only. The unit here reports status B5 for slot 2 (a plausible status); the
// recovery values say B4 and name the normal file.
TEST(recovery_values_that_contradict_a_plausible_flash_status_are_refused) {
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].flash.page512 = true;
  Rig r(c, "fix-recovery-status");
  FlowResult now = r.eng().read();
  CHECK(now.ok && now.after.statusRead[1] && pageSizeFromStatus(now.after.status[1]) == PageSize::P512);  // what the unit is
  size_t reads = r.unit->trace().size();
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = q.haveRecorded = true;
  q.recordedType = 4;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult f = r.eng().flash(q);
  show("flash slot2 --recovery, recorded status B4, unit reports 512-byte pages", f);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  CHECK(has(f.stop.what, "512-byte pages") && has(f.stop.what, "recorded status B4"));
  CHECK(r.unit->trace().size() > reads);
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK(nothingWritten(r));
}

// SPEC A.3 item 5: board types 2 and 3 take optionfpga_p2 with hardware
// revision 7 and optionfpga_p3 otherwise. Slot 1 of the owner's unit is an
// AnalogAES board of revision 3 whose module runs (FPGA version 33), so its
// revision is the unit's own usable answer. Recovery values that say
// revision 7 and name the p2 file are refused.
TEST(recovery_values_that_contradict_the_revision_of_a_module_that_runs_are_refused) {
  Rig r(ownerUnit(), "fix-recovery-revision");
  CHECK(r.unit->config().slot[0].type == symsim::BoardType::AnalogAES && r.unit->config().slot[0].hardwareRev == 3);
  FlashRequest q = flashOf(Target::Slot1);
  q.recovery = q.haveRecorded = true;
  q.recordedType = 2;
  q.recordedRev = 7;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x33;
  q.explicitImage = "optionfpga_p2.bin";
  FlowResult f = r.eng().flash(q);
  show("flash slot1 --recovery, recorded revision 7, unit reports 3", f);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  CHECK(has(f.stop.what, "hardware revision 03") && has(f.stop.what, "optionfpga_p3") && has(f.stop.what, "optionfpga_p2"));
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK(nothingWritten(r));
}

// The case the review's test does not separate: the module does NOT run (its
// flash is blank, as after an interrupted write), so the unit reports no
// usable revision or version for it, and the board type, which the firmware
// decodes from the main FPGA, is the one thing it still reports. Recorded
// values for another board type are refused on that alone.
TEST(recovery_values_that_contradict_the_board_type_of_a_module_that_does_not_run_are_refused) {
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].flash.image.clear();
  Rig r(c, "fix-recovery-type-blank-module");
  FlowResult now = r.eng().read();
  CHECK(now.ok && now.after.boardType[1] == 4);       // still reported
  CHECK(!r.unit->app().moduleLoaded[1]);              // the module does not run
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = q.haveRecorded = true;
  q.recordedType = 5;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x09;
  q.explicitImage = "optionfpga_da16.bin";
  FlowResult f = r.eng().flash(q);
  show("flash slot2 --recovery type=5 on a blank AD16 module", f);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  CHECK(has(f.stop.what, "the unit reports slot 2 board type 4 now, and the recorded board type is 5"));
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK(nothingWritten(r));
  // With the recorded type the unit agrees with, the same blank module is written and verified.
  q.recordedType = 4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult g = r.eng().flash(q);
  if (!g.ok) show("recovery of the blank module with agreeing values", g);
  CHECK(g.ok && g.after.moduleFpga[1] == 0x0F);
}

// The use the flag exists for is unchanged: after an interrupted write the
// unit still reports the board type, the recorded values agree with it, and
// the module is written and verified.
TEST(recovery_values_that_agree_with_the_unit_still_recover_an_interrupted_write) {
  Rig r(ownerUnit(), "fix-recovery-agrees");
  symsim::FaultRule d = fault(symsim::Mode::Update, 0x21, 0x01, symsim::FaultRule::Action::Vanish);
  d.wValue = 2000;  // power lost at block 2000
  r.unit->addFault(d);
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok && f.stop.where == Where::MidDownload);
  r.unit->powerOn();
  r.unit->advanceMs(15000);
  CHECK(!r.unit->app().moduleLoaded[1]);
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = q.haveRecorded = true;
  q.recordedType = 4;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult g = r.eng().flash(q);
  if (!g.ok) show("recovery with agreeing values", g);
  CHECK(g.ok && g.fullyVerified);
  CHECK(g.after.moduleFpga[1] == 0x0F);
  symref::FlashSnapshot now = symref::snapshot(*r.unit);
  Bytes image = file("optionfpga_ad16.bin");
  CHECK(now.fpga[2].size() >= image.size() && std::equal(image.begin(), image.end(), now.fpga[2].begin()));
}

// A slot that the running main FPGA reports as empty is writable only when a
// complete earlier engine log proves that block 0 of that same slot was sent
// and the earlier run stopped before verification.
TEST(recovery_empty_slot_requires_a_complete_same_location_log) {
  Rig failed(ownerUnit(), "fix-recovery-log-source");
  symsim::FaultRule d = fault(symsim::Mode::Update, 0x21, 0x01, symsim::FaultRule::Action::Vanish);
  d.wValue = 2000;
  failed.unit->addFault(d);
  FlowResult first = failed.eng().flash(flashOf(Target::Slot2));
  CHECK(!first.ok && first.stop.where == Where::MidDownload);

  symsim::UnitConfig empty = ownerUnit();
  empty.slot[0].type = symsim::BoardType::None;
  empty.slot[1].flash.image.clear();
  Rig recovered(empty, "fix-recovery-log-positive");
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = true;
  q.recoveryFromLog = failed.logPath;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult positive = recovered.eng().flash(q);
  if (!positive.ok) show("empty-slot recovery from log", positive);
  CHECK(!positive.ok && positive.stop.where == Where::VerifyMismatch);
  CHECK(countRequests(*recovered.unit, 0xFFFF, 0x21, 0x01) > 0);

  symsim::UnitConfig otherLocation = empty;
  otherLocation.location = kLocationB;
  Rig wrongLocation(otherLocation, "fix-recovery-log-wrong-location");
  FlowResult location = wrongLocation.eng().flash(q);
  CHECK(!location.ok && location.stop.where == Where::Refusal);
  CHECK(has(location.stop.what, "recovery log was refused"));
  CHECK_EQ(countRequests(*wrongLocation.unit, 0x0C60, 0x40, 0xF1), 0);

  Rig wrongSlot(empty, "fix-recovery-log-wrong-slot");
  FlashRequest slot1 = q;
  slot1.target = Target::Slot1;
  FlowResult slot = wrongSlot.eng().flash(slot1);
  CHECK(!slot.ok && slot.stop.where == Where::Refusal);
  CHECK_EQ(countRequests(*wrongSlot.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK_EQ(countRequests(*wrongSlot.unit, 0xFFFF, 0x40, 0xF4), 0);
}

TEST(recovery_empty_slot_rejects_verified_missing_and_edited_logs) {
  symsim::UnitConfig empty = ownerUnit();
  empty.slot[0].type = symsim::BoardType::None;
  empty.slot[1].flash.image.clear();

  Rig verifiedSource(ownerUnit(), "fix-recovery-log-verified");
  FlowResult verified = verifiedSource.eng().flash(flashOf(Target::Slot2));
  CHECK(verified.ok && verified.fullyVerified);
  Rig verifiedTarget(empty, "fix-recovery-log-verified-target");
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = true;
  q.recoveryFromLog = verifiedSource.logPath;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult v = verifiedTarget.eng().flash(q);
  CHECK(!v.ok && v.stop.where == Where::Refusal);
  CHECK_EQ(countRequests(*verifiedTarget.unit, 0x0C60, 0x40, 0xF1), 0);

  Rig readOnly(empty, "fix-recovery-log-no-block0");
  CHECK(readOnly.eng().read().ok);
  Rig missingTarget(empty, "fix-recovery-log-missing-target");
  q.recoveryFromLog = readOnly.logPath;
  FlowResult m = missingTarget.eng().flash(q);
  CHECK(!m.ok && m.stop.where == Where::Refusal);
  CHECK_EQ(countRequests(*missingTarget.unit, 0x0C60, 0x40, 0xF1), 0);

  Rig failedSource(ownerUnit(), "fix-recovery-log-edit-source");
  symsim::FaultRule d = fault(symsim::Mode::Update, 0x21, 0x01, symsim::FaultRule::Action::Vanish);
  d.wValue = 2000;
  failedSource.unit->addFault(d);
  FlowResult stopped = failedSource.eng().flash(flashOf(Target::Slot2));
  CHECK(!stopped.ok && stopped.stop.where == Where::MidDownload);
  std::string edited = std::string(kDir) + "/fix-recovery-log-edited.log";
  {
    std::ifstream in(failedSource.logPath, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(!text.empty());
    if (!text.empty()) text.pop_back();
    std::ofstream out(edited, std::ios::binary);
    out << text;
  }
  Rig editedTarget(empty, "fix-recovery-log-edited-target");
  q.recoveryFromLog = edited;
  FlowResult e = editedTarget.eng().flash(q);
  CHECK(!e.ok && e.stop.where == Where::Refusal);
  CHECK(has(e.stop.what, "recovery log was refused"));
  CHECK_EQ(countRequests(*editedTarget.unit, 0x0C60, 0x40, 0xF1), 0);
}

TEST(recovery_micpre8_is_refused_before_enter_update_mode) {
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].type = symsim::BoardType::AD16;
  TRig r(c, "fix-recovery-micpre8");
  r.tamper.onReply = [](const Setup& s, const Bytes&, Transfer& t) {
    if (s.bmRequestType == 0xC0 && s.bRequest == 0xA1 && s.wIndex == 1 && t.io == Io::Ok && t.data.size() == 1)
      t.data[0] = 1;
  };
  FlashRequest q = flashOf(Target::Slot2);
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult normal = r.eng().flash(q);
  CHECK(!normal.ok && has(normal.stop.what, "reports board type 1 (MicPre8)"));
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 0);
  CHECK(threeSentences(normal.stop));
  q.recovery = q.haveRecorded = true;
  q.recordedType = 1;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  FlowResult recovery = r.eng().flash(q);
  CHECK(!recovery.ok && has(recovery.stop.what, "reports board type 1 (MicPre8)"));
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 0);
}

// ----------------------------------------------------------------------- D17

namespace {

// What the engine told its host, with the number of requests the simulated
// unit had received at that moment.
struct HostCalls {
  struct Call {
    char kind;  // 'A' keepAwake, 'W' writeWindow
    bool on;
    size_t requests;
  };
  std::vector<Call> calls;
  std::string awakeProblem;  // returned by keepAwake(true)
  void attach(Rig& r) {
    r.options.keepAwake = [this, &r](bool on) {
      calls.push_back({'A', on, r.unit->trace().size()});
      return on ? awakeProblem : std::string();
    };
    r.options.writeWindow = [this, &r](bool inside) {
      calls.push_back({'W', inside, r.unit->trace().size()});
      return std::string();
    };
  }
  size_t count(char kind, bool on) const {
    size_t n = 0;
    for (const Call& c : calls) n += c.kind == kind && c.on == on;
    return n;
  }
};

bool isUpd(const symsim::TraceEntry& t, uint8_t type, uint8_t req) {
  return t.vid == 0xFFFF && t.request.bmRequestType == type && t.request.bRequest == req;
}

// SPEC D17: "between B.5 D0 and the end of B.6". Checks, from the simulator's
// own record, that every window opens with block 0 as the next request and
// closes with 40 F0 as the last one, and that every DNLOAD and every
// end-sequence request of a written image lies inside a window. Returns the
// number of windows.
size_t checkWindows(const Rig& r, const HostCalls& h) {
  const std::vector<symsim::TraceEntry>& tr = r.unit->trace();
  std::vector<std::pair<size_t, size_t>> windows;
  bool open = false;
  size_t from = 0;
  for (const HostCalls::Call& c : h.calls) {
    if (c.kind != 'W') continue;
    CHECK(c.on != open);  // strictly alternating
    if (c.on) from = c.requests;
    else windows.push_back({from, c.requests});
    open = c.on;
  }
  CHECK(!open);
  for (const auto& w : windows) {
    CHECK(w.first < w.second && w.second <= tr.size());
    if (!(w.first < w.second && w.second <= tr.size())) continue;
    // Opens: the next request is block 0, and the one before it is the GETSTATE of B.4 row 11.
    CHECK(isUpd(tr[w.first], 0x21, 0x01) && tr[w.first].request.wValue == 0);
    CHECK(w.first > 0 && isUpd(tr[w.first - 1], 0xA1, 0x05));
    // Closes: the last request was 40 F0 (B.6 E4).
    CHECK(isUpd(tr[w.second - 1], 0x40, 0xF0));
    // Inside: update-mode requests only.
    bool onlyUpdate = true;
    for (size_t i = w.first; i < w.second; i++) onlyUpdate = onlyUpdate && tr[i].vid == 0xFFFF;
    CHECK(onlyUpdate);
  }
  // No DNLOAD and no 40 F3 / 40 F5 outside a window.
  size_t outside = 0;
  for (size_t i = 0; i < tr.size(); i++) {
    if (!(isUpd(tr[i], 0x21, 0x01) || isUpd(tr[i], 0x40, 0xF3) || isUpd(tr[i], 0x40, 0xF5))) continue;
    bool in = false;
    for (const auto& w : windows) in = in || (i >= w.first && i < w.second);
    if (!in) outside++;
  }
  CHECK_EQ(outside, 0);
  return windows.size();
}

}  // namespace

TEST(d17_quit_is_refused_from_block_0_to_the_end_sequence_and_the_mac_is_kept_awake) {
  {  // one FPGA image
    Rig r(ownerUnit(), "fix-d17-flash");
    HostCalls h;
    h.attach(r);
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(f.ok);
    CHECK_EQ(checkWindows(r, h), 1);
    // Kept awake from before the first request to after the last.
    CHECK(h.calls.size() == 4 && h.calls.front().kind == 'A' && h.calls.front().on && h.calls.front().requests == 0);
    CHECK(h.calls.back().kind == 'A' && !h.calls.back().on && h.calls.back().requests == r.unit->trace().size());
    CHECK_EQ(h.count('A', true), 1);
    CHECK_EQ(h.count('A', false), 1);
  }
  {  // Force Updates on the owner's unit: five XMOS images, the main FPGA and slot 2 (6 to F)
    Rig r(ownerUnit(), "fix-d17-force");
    HostCalls h;
    h.attach(r);
    FlowResult f = r.eng().update(true);
    CHECK(f.ok);
    size_t written = 0;
    for (const SectionResult& s : f.sections) written += s.outcome != SectionResult::Outcome::Skipped;
    CHECK_EQ(written, 7);
    CHECK_EQ(checkWindows(r, h), 7);
    CHECK_EQ(h.count('A', true), 1);
    CHECK_EQ(h.count('A', false), 1);
    CHECK(h.calls.front().kind == 'A' && h.calls.front().requests == 0 && h.calls.back().kind == 'A' && !h.calls.back().on);
  }
}

TEST(d17_a_stop_inside_the_write_closes_the_window_and_releases_the_mac) {
  Rig r(ownerUnit(), "fix-d17-stop");
  HostCalls h;
  h.attach(r);
  symsim::FaultRule d = fault(symsim::Mode::Update, 0x21, 0x01, symsim::FaultRule::Action::Fail);
  d.wValue = 3000;
  r.unit->addFault(d);
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok && f.stop.where == Where::MidDownload);
  CHECK(h.calls.size() == 4);
  if (h.calls.size() == 4) {
    CHECK(h.calls[0].kind == 'A' && h.calls[0].on);
    CHECK(h.calls[1].kind == 'W' && h.calls[1].on);
    const symsim::TraceEntry& next = r.unit->trace()[h.calls[1].requests];
    CHECK(isUpd(next, 0x21, 0x01) && next.request.wValue == 0);
    // Closed after the block that failed; nothing was sent after it.
    CHECK(h.calls[2].kind == 'W' && !h.calls[2].on && h.calls[2].requests == r.unit->trace().size());
    CHECK(isUpd(r.unit->trace().back(), 0x21, 0x01) && r.unit->trace().back().request.wValue == 3000);
    CHECK(h.calls[3].kind == 'A' && !h.calls[3].on);
  }
  // The log has the window and the three sentences, in that order.
  std::ifstream in(r.logPath);
  std::string line, all;
  long opened = -1, stop = -1, closed = -1, n = 0;
  while (std::getline(in, line)) {
    if (has(line, "D17: the write begins")) opened = n;
    if (has(line, "stop (mid-download)")) stop = n;
    if (has(line, "D17: the write has ended")) closed = n;
    n++;
  }
  CHECK(opened >= 0 && stop > opened && closed > stop);
}

TEST(d17_no_write_is_started_on_a_mac_that_cannot_be_kept_awake) {
  for (int flow = 0; flow < 3; flow++) {
    Rig r(ownerUnit(), std::string("fix-d17-not-awake-") + char('0' + flow));
    HostCalls h;
    h.awakeProblem = "the test host refuses the power assertion";
    h.attach(r);
    FlowResult f = flow == 0 ? r.eng().flash(flashOf(Target::Slot2)) : flow == 1 ? r.eng().update(true) : r.eng().update(false);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "could not be kept awake") && has(f.stop.what, "the test host refuses the power assertion"));
    CHECK(has(f.stop.condition, "Nothing was sent to the unit."));
    CHECK(threeSentences(f.stop));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0u);
    CHECK_EQ(h.count('A', true), 1);
    CHECK_EQ(h.count('A', false), 0);  // nothing was held, so nothing is released
    CHECK_EQ(h.count('W', true), 0);
  }
  // A flow that writes no image is not refused on that ground; the log says the Mac is not kept awake.
  Rig r(ownerUnit(), "fix-d17-not-awake-read");
  HostCalls h;
  h.awakeProblem = "the test host refuses the power assertion";
  h.attach(r);
  CHECK(r.eng().read().ok);
  std::ifstream in(r.logPath);
  std::stringstream ss;
  ss << in.rdbuf();
  CHECK(has(ss.str(), "D17: the Mac could NOT be kept awake: the test host refuses the power assertion"));
}

TEST(d17_flows_that_write_no_image_never_refuse_quitting) {
  for (int flow = 0; flow < 5; flow++) {
    Rig r(ownerUnit(), std::string("fix-d17-no-window-") + char('0' + flow));
    HostCalls h;
    h.attach(r);
    FlowResult f = flow == 0 ? r.eng().observe() : flow == 1 ? r.eng().read() : flow == 2 ? r.eng().enterLeave()
                   : flow == 3 ? r.eng().armLeave() : r.eng().startImage(2);
    CHECK(f.ok);
    CHECK_EQ(h.count('W', true) + h.count('W', false), 0);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x01), 0);
    // observe sends nothing and holds nothing; the others are kept awake for their length.
    CHECK_EQ(h.count('A', true), flow == 0 ? 0u : 1u);
    CHECK_EQ(h.count('A', false), flow == 0 ? 0u : 1u);
  }
}

// ------------------------------------------------- D17 in the command-line tool

namespace {

struct ToolRun {
  bool exited = false, signalled = false;
  int code = -1, signal = 0;
  std::string out;
};
// Runs build/symfw-nohw (never build/symfw) with the simulator transport.
// SYMFW_SIM_TEST_SIGNAL makes the tool raise a signal in itself at a named
// moment (engine/symfw.cpp: testSignal); it is read with --transport sim only.
ToolRun tool(const std::vector<std::string>& args, const std::string& testSignal) {
  ToolRun r;
  int fd[2];
  if (::pipe(fd) != 0) return r;
  pid_t pid = ::fork();
  if (pid < 0) return r;
  if (pid == 0) {
    ::dup2(fd[1], 1);
    ::dup2(fd[1], 2);
    ::close(fd[0]);
    ::close(fd[1]);
    ::unsetenv("SYMFW_IMAGES");
    ::setenv("SYMFW_LOG_DIR", kDir, 1);
    if (testSignal.empty()) ::unsetenv("SYMFW_SIM_TEST_SIGNAL");
    else ::setenv("SYMFW_SIM_TEST_SIGNAL", testSignal.c_str(), 1);
    std::vector<char*> argv;
    static char exe[] = "build/symfw-nohw";
    argv.push_back(exe);
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    ::execv(exe, argv.data());
    ::_exit(127);
  }
  ::close(fd[1]);
  char buf[4096];
  ssize_t n;
  while ((n = ::read(fd[0], buf, sizeof buf)) > 0) r.out.append(buf, size_t(n));
  ::close(fd[0]);
  int st = 0;
  if (::waitpid(pid, &st, 0) != pid) return r;
  r.exited = WIFEXITED(st);
  r.signalled = WIFSIGNALED(st);
  if (r.exited) r.code = WEXITSTATUS(st);
  if (r.signalled) r.signal = WTERMSIG(st);
  return r;
}
std::string ownerConfig() {
  std::string path = std::string(kDir) + "/fix-d17-owner.cfg";
  std::ofstream f(path);
  f << "# the owner's unit (SPEC F)\nslot1 = analogaes:3:optionfpga_p3.bin\nslot2 = ad16:1:synthetic:6\n";
  return path;
}
std::string slurpFile(const std::string& path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

}  // namespace

TEST(d17_tool_refuses_to_quit_while_an_image_is_being_written) {
  struct stat st;
  CHECK(::stat("build/symfw-nohw", &st) == 0);
  // The owner's unit, as tests/engine describes it for the tool.
  std::string base = std::string(kDir) + "/fix-d17-tool-";
  const std::string cfg = ownerConfig();
  // Control: without a signal the same command completes.
  {
    std::string log = base + "control.log";
    ToolRun r = tool({"flash", "--target", "slot2", "--confirm-target", "slot2", "--accept-one-way-write", "--transport", "sim",
                      "--sim-config", cfg, "--images", imageDir(), "--log", log}, "");
    CHECK(r.exited && r.code == 0);
    CHECK(has(r.out, "result: Verified: optionfpga_ad16.bin") && !has(r.out, "REFUSED"));
    CHECK(has(slurpFile(log), "no request to quit arrived during the write"));
  }
  struct { int sig; const char* name; } cases[] = {
      {SIGINT, "SIGINT (Ctrl-C)"}, {SIGTERM, "SIGTERM"}, {SIGHUP, "SIGHUP (terminal closed)"}, {SIGQUIT, "SIGQUIT"}};
  for (const auto& c : cases) {
    std::string log = base + std::to_string(c.sig) + ".log", report = base + std::to_string(c.sig) + ".txt";
    ToolRun r = tool({"flash", "--target", "slot2", "--confirm-target", "slot2", "--accept-one-way-write", "--transport", "sim",
                      "--sim-config", cfg, "--images", imageDir(), "--log", log, "--sim-report", report},
                     "window:" + std::to_string(c.sig));
    if (!(r.exited && r.code == 0)) std::printf("    signal %d: exited %d code %d signalled %d\n%s\n", c.sig, r.exited, r.code, r.signalled, r.out.c_str());
    // The tool was not ended by the signal; it finished the write and verified it.
    CHECK(r.exited && !r.signalled && r.code == 0);
    CHECK(has(r.out, "REFUSED: an image is being written to the unit"));
    CHECK(has(r.out, std::string("A request to quit (") + c.name + ") was refused while the image was being written"));
    CHECK(has(r.out, "result: Verified: optionfpga_ad16.bin"));
    // The refusal came after the window opened and before the result.
    CHECK(r.out.find("REFUSED") < r.out.find("result: Verified"));
    std::string text = slurpFile(log);
    CHECK(has(text, std::string("a request to quit (") + c.name + ") arrived during the write and was refused"));
    // The simulated unit's own account: slot 2 runs the new image.
    // 12 + 2 unique-id + 1 + 7 + 2 x 5339 + 2 + 11 + 2 unique-id requests is the clean run of SPEC B.2 to B.6 for this file: the
    // refused signal added nothing and removed nothing.
    std::string rep = slurpFile(report);
    CHECK(has(rep, "slot2_fpga_version: 0F") && has(rep, "slot2_block_erases: 128") &&
          has(rep, "requests: " + std::to_string(12 + 2 + 1 + 7 + 2 * 5339 + 2 + 11 + 2) + "\n"));
  }
  // Not tested here: Ctrl-Z (SIGTSTP), which the tool ignores during the write. A SIGTSTP raised in a process
  // without a terminal is discarded by the system whatever the tool does, so a test of it from here passes with
  // the handling removed (tried; reports/fixes-after-review.md).
}

TEST(d17_tool_still_quits_on_a_signal_outside_the_write) {
  std::string base = std::string(kDir) + "/fix-d17-tool-outside-";
  const std::string cfg = ownerConfig();
  for (int sig : {SIGINT, SIGTERM, SIGHUP}) {
    std::string log = base + std::to_string(sig) + ".log", report = base + std::to_string(sig) + ".txt";
    ::unlink(report.c_str());
    ToolRun r = tool({"flash", "--target", "slot2", "--confirm-target", "slot2", "--accept-one-way-write", "--transport", "sim",
                      "--sim-config", cfg, "--images", imageDir(), "--log", log, "--sim-report", report},
                     "start:" + std::to_string(sig));
    // Ended by that signal, before the flow started: nothing was sent.
    CHECK(r.signalled && r.signal == sig);
    CHECK(!has(r.out, "REFUSED") && !has(r.out, "result:"));
    std::string text = slurpFile(log);
    CHECK(!text.empty() && !has(text, "flow start"));
    struct stat st;
    CHECK(::stat(report.c_str(), &st) != 0);
  }
}

// ------------------------------------------------- a minor finding of the review

// reports/review-tests-honest.md, mutant s26: a version read whose data stage
// moved fewer bytes than asked for must stop the read (SPEC B.2 "Reply
// length"; "could not read the unit's version; nothing was changed"). The
// simulator's transport always reports the full length, so the reply is
// altered on its way to the engine: once the count alone, once the count and
// the data.
TEST(read_with_a_short_version_reply_is_a_stop) {
  for (int variant = 0; variant < 2; variant++) {
    TRig r(ownerUnit(), std::string("fix-short-read-") + char('0' + variant));
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (!isAppRead(s, 0xA0, 1)) return;  // B.2 row 3, main FPGA version, asked with wLength 3 (D-R1)
      t.transferred = 1;
      if (variant) t.data.resize(1);
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::AppRead);
    CHECK(has(f.stop.what, "Reading the main FPGA version failed") && has(f.stop.what, "1 byte(s)"));
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK_EQ(updateModeOnly(traceOf(*r.unit)).size(), 0);
    CHECK(nothingWritten(r));
  }
}
