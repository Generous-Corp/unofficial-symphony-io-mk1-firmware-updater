// Stage 4 (c), the stops that come AFTER the unit was told to restart:
// not-returned, returned-in-update-mode, verify-mismatch and reset-not-taken.
//
// One failed request with a person at the unit never ends in the first three
// (the fault-injection table shows where its cases stop). They need either
// nobody at the unit (test_faults.cpp runs that variant wherever the engine
// asks for the unit to be switched off and on) or a unit in a condition that
// no single failed request produces. This file produces each of them and
// holds the engine's second sentence against the simulator: what it says was
// written is in the flash, what it says was not written left every flash as
// it was, and the mode it names is the mode the unit is in.
//
// The rule checked throughout (SPEC E.6): the second sentence states the
// unit's condition, and what this run put on its flashes is part of that.
#include "common.hpp"

using namespace symfw;
using namespace es;
using namespace cmp;

namespace {

typedef symsim::FaultRule::Action Act;
using symsim::Mode;

bool fpgaHoldsFile(const symsim::Unit& u, symsim::FlashId id, const std::string& name) {
  Bytes image = file(name);
  return !image.empty() && u.fpgaFlash(id).linear(0, image.size()) == image;
}
bool fpgaAsBefore(const Rig& r, int k) { return symref::snapshot(*r.unit).fpga[k] == r.before.fpga[k]; }
bool bootPartAsBefore(const Rig& r) {
  return std::equal(r.unit->bootFlash().mem.begin(), r.unit->bootFlash().mem.begin() + symsim::BootFlash::kBootPartitionSize,
                    r.before.boot.begin());
}
bool allAsBefore(const Rig& r) { return bootPartAsBefore(r) && fpgaAsBefore(r, 0) && fpgaAsBefore(r, 1) && fpgaAsBefore(r, 2); }
void show(const FlowResult& f) { std::printf("    %s: %s\n", toString(f.stop.where), f.stop.text().c_str()); }

// A unit whose Symphony image is present and does not start (one byte wrong,
// in this test's memory): boot selector 1, so the factory image runs.
symsim::UnitConfig symphonyImageBad() {
  symsim::UnitConfig c = currentUnit(1);
  for (symsim::Bytes& img : c.xmosImages)
    if (img.size() >= 4096 && symsim::xmosHeaderWord(img.data(), 4) == 1) img[img.size() / 2] ^= 0x01;
  return c;
}

// A unit that acknowledges 40 F0 and does not restart: the request is
// answered with success and not passed on to the simulated unit.
class NoRestart : public Tamper {
 public:
  explicit NoRestart(Transport& inner) : Tamper(inner) {}
  unsigned swallowed = 0;
  Transfer control(const Setup& s, const Bytes& out, uint32_t a, uint32_t b) override {
    uint16_t vid = 0, pid = 0;
    if (s.bmRequestType == 0x40 && s.bRequest == 0xF0 && in.handleIdentity(vid, pid) == Io::Ok && vid == 0xFFFF) {
      swallowed++;
      Transfer t;
      t.io = Io::Ok;
      return t;
    }
    return Tamper::control(s, out, a, b);
  }
};

}  // namespace

// ------------------------------------------------------------ not-returned
//
// The unit loses power at the last request of the end sequence (40 F0),
// before or after executing it, and nobody switches it back on. By then the
// image is in the flash. The sentence must say so, not only that the unit is
// not on the bus.
TEST(stops_not_returned_says_what_was_written) {
  struct Case {
    const char* name;
    int flow;  // 0 flash slot 2, 1 plain Update (the same one section), 2 flash the HD image
    bool executes;
  };
  const Case cases[] = {{"flash slot 2, power lost before 40 F0", 0, false}, {"flash slot 2, power lost after 40 F0", 0, true},
                        {"update, power lost before 40 F0", 1, false},       {"update, power lost after 40 F0", 1, true},
                        {"flash HD image, power lost before 40 F0", 2, false}, {"flash HD image, power lost after 40 F0", 2, true}};
  for (const Case& c : cases) {
    Rig r(ownerUnit(), "stops-not-returned");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, c.executes));
    FlowResult f = c.flow == 0 ? r.eng().flash(flashOf(Target::Slot2)) : c.flow == 1 ? r.eng().update(false)
                                                                                      : r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok);
    if (f.stop.where != Where::NotReturned) show(f);
    CHECK(f.stop.where == Where::NotReturned);
    CHECK(threeSentences(f.stop));
    // The engine asked, once, and nobody acted.
    CHECK_EQ(r.told.size(), 1);
    CHECK(!r.told.empty() && has(r.told[0], "Switch the unit off and on"));
    // Where the unit is.
    CHECK(has(f.stop.condition, "The unit has not come back on the bus."));
    CHECK(!r.unit->identity().present);
    // What was written, against the flash.
    if (c.flow == 2) {
      CHECK(has(f.stop.condition, "SymphonyIOHDUpgrade.bin was written to the XMOS flash"));
      CHECK(bootHolds(*r.unit, file("SymphonyIOHDUpgrade.bin")));
      CHECK(fpgaAsBefore(r, 0) && fpgaAsBefore(r, 1) && fpgaAsBefore(r, 2));
    } else {
      if (!has(f.stop.condition, "optionfpga_ad16.bin was written to the secondary module flash")) show(f);
      CHECK(has(f.stop.condition, "optionfpga_ad16.bin was written to the secondary module flash"));
      CHECK(fpgaHoldsFile(*r.unit, symsim::FlashId::Slot2Fpga, "optionfpga_ad16.bin"));
      CHECK(!fpgaAsBefore(r, 2));
      CHECK(fpgaAsBefore(r, 0) && fpgaAsBefore(r, 1) && bootPartAsBefore(r));
    }
    CHECK(!has(f.stop.condition, "Nothing was written"));
    // The third sentence, followed: the unit is switched on and read.
    CHECK(has(f.stop.next, "Switch the unit off and on, then read its versions"));
    r.unit->clearFaults();
    r.unit->powerCycle();
    r.unit->advanceMs(15000);
    FlowResult rd = r.eng().read();
    CHECK(rd.ok);
    if (c.flow != 2) CHECK_EQ(int(rd.before.moduleFpga[1]), 0x0F);
  }
  // The same loss of power where nothing was written: B.7 alone.
  for (int flow = 0; flow < 3; flow++)
    for (bool executes : {false, true}) {
      Rig r(flow == 0 ? currentUnit(0) : ownerUnit(), "stops-not-returned-nothing-written");
      r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, executes));
      FlowResult f = flow == 0 ? r.eng().leave() : flow == 1 ? r.eng().enterLeave() : r.eng().armLeave();
      CHECK(!f.ok);
      if (f.stop.where != Where::NotReturned) show(f);
      CHECK(f.stop.where == Where::NotReturned);
      CHECK(has(f.stop.condition, "Nothing was written. The unit has not come back on the bus."));
      CHECK(!r.unit->identity().present);
      CHECK(allAsBefore(r));
      CHECK(threeSentences(f.stop));
    }
  // Start image: no image is written, and the sentence says what was done.
  for (bool executes : {false, true}) {
    Rig r(ownerUnit(), "stops-not-returned-start-image");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, executes));
    FlowResult f = r.eng().startImage(3);
    CHECK(!f.ok && f.stop.where == Where::NotReturned);
    CHECK(has(f.stop.condition, "the unit was told to start image 3"));
    CHECK(has(f.stop.condition, "The unit has not come back on the bus."));
    CHECK(!has(f.stop.condition, "was written"));
    CHECK(allAsBefore(r));
    CHECK_EQ(r.unit->bootFlash().restoreId(), 3);
  }
}

// --------------------------------------------------- returned-in-update-mode

TEST(stops_returned_in_update_mode_says_what_was_written) {
  {  // After a write. The Ethernet test image is ended with image id 1; this unit's Symphony image does not start.
    Rig r(symphonyImageBad(), "stops-update-return-written");
    symsim::Unit* u = r.unit.get();
    r.options.tellUser = [u](const std::string& m) {
      if (has(m, "Switch the unit off and on")) u->powerCycle();
    };
    CHECK(r.unit->mode() == Mode::Update);
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 6));
    CHECK(!f.ok);
    if (f.stop.where != Where::ReturnedInUpdateMode) show(f);
    CHECK(f.stop.where == Where::ReturnedInUpdateMode);
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "EthernetFunctionalTestUpgrade.bin was written to the XMOS flash"));
    CHECK(bootHolds(*r.unit, file("EthernetFunctionalTestUpgrade.bin")));
    CHECK(has(f.stop.condition, "it is in update mode"));
    CHECK(r.unit->mode() == Mode::Update && r.unit->identity().present);
    CHECK(fpgaAsBefore(r, 0) && fpgaAsBefore(r, 1) && fpgaAsBefore(r, 2));
    CHECK(r.unit->bootFlash().factoryIntact());
    CHECK(auditClean(*r.unit));
  }
  {  // Nothing written: leaving update mode on the same unit brings it straight back.
    Rig r(symphonyImageBad(), "stops-update-return-nothing-written");
    FlowResult f = r.eng().leave();
    CHECK(!f.ok);
    if (f.stop.where != Where::ReturnedInUpdateMode) show(f);
    CHECK(f.stop.where == Where::ReturnedInUpdateMode);
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "Nothing was written. The unit could not start the image; it is in update mode"));
    CHECK(!has(f.stop.condition, "was written to"));
    CHECK(r.unit->mode() == Mode::Update && r.unit->identity().present);
    CHECK(allAsBefore(r));
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x01), 0);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x00), 0);
  }
}

// ----------------------------------------------------------- verify-mismatch

TEST(stops_verify_mismatch_says_what_was_written) {
  {  // After a write that is in the flash: the unit answers another module version than the one written.
    TRig t(ownerUnit(), "stops-mismatch-written");
    bool written = false;
    t.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& x) {
      if (isDnload(s)) written = true;
      if (written && isAppRead(s, 0xA0, 3) && x.io == Io::Ok && !x.data.empty()) x.data[0] = 0x06;
    };
    FlowResult f = t.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    if (f.stop.where != Where::VerifyMismatch) show(f);
    CHECK(f.stop.where == Where::VerifyMismatch);
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.what, "module FPGA version 06"));
    CHECK(has(f.stop.condition, "optionfpga_ad16.bin was written to the secondary module flash"));
    CHECK(fpgaHoldsFile(*t.unit, symsim::FlashId::Slot2Fpga, "optionfpga_ad16.bin"));
    CHECK(fpgaAsBefore(t, 0) && fpgaAsBefore(t, 1) && bootPartAsBefore(t));
    CHECK(has(f.stop.condition, "The unit is running in Symphony mode."));
    CHECK(t.unit->mode() == Mode::App);
    CHECK_EQ(t.unit->identity().pid, 0x000D);
  }
  {  // After an XMOS image: the unit returns in the mode written and reports another version.
    TRig t(ownerUnit(), "stops-mismatch-xmos");
    bool written = false;
    t.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& x) {
      if (isDnload(s)) written = true;
      if (written && isAppRead(s, 0xA0, 0) && x.io == Io::Ok && x.data.size() == 3) x.data[2] = 0x45;
    };
    FlowResult f = t.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok);
    if (f.stop.where != Where::VerifyMismatch) show(f);
    CHECK(f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.condition, "SymphonyIOHDUpgrade.bin was written to the XMOS flash"));
    CHECK(bootHolds(*t.unit, file("SymphonyIOHDUpgrade.bin")));
    CHECK(has(f.stop.condition, "The unit is running in Pro Tools HD mode."));
    CHECK(t.unit->mode() == Mode::App);
    CHECK_EQ(t.unit->identity().pid, 0x000F);
    CHECK(threeSentences(f.stop));
  }
  {  // Nothing written: enter and leave update mode, and a value reads differently afterwards.
    for (int flow = 0; flow < 2; flow++) {
      TRig t(ownerUnit(), "stops-mismatch-nothing-written");
      bool left = false;
      t.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& x) {
        if (s.bmRequestType == 0x40 && s.bRequest == 0xF0) left = true;
        if (left && isAppRead(s, 0xA0, 1) && x.io == Io::Ok && !x.data.empty()) x.data[0] = 0x72;
      };
      FlowResult f = flow == 0 ? t.eng().enterLeave() : t.eng().armLeave();
      CHECK(!f.ok);
      if (f.stop.where != Where::VerifyMismatch) show(f);
      CHECK(f.stop.where == Where::VerifyMismatch);
      CHECK(threeSentences(f.stop));
      CHECK(has(f.stop.condition, "Nothing was written. The unit is running in Symphony mode."));
      CHECK(!has(f.stop.condition, "was written to"));
      CHECK(allAsBefore(t));
      CHECK(t.unit->mode() == Mode::App);
      CHECK_EQ(t.unit->identity().pid, 0x000D);
    }
  }
}

// ----------------------------------------------------------- reset-not-taken
//
// 40 F0 is acknowledged and the unit does not restart.
TEST(stops_reset_not_taken_says_what_was_written) {
  {  // After B.7 alone nothing was written, and the sentence must not say an image was.
    for (int flow = 0; flow < 3; flow++) {
      Rig r(flow == 0 ? currentUnit(0) : ownerUnit(), "stops-no-restart-nothing-written");
      NoRestart nr(*r.transport);
      Engine e(nr, r.log, r.images, r.options);
      FlowResult f = flow == 0 ? e.leave() : flow == 1 ? e.enterLeave() : e.armLeave();
      CHECK(!f.ok);
      if (f.stop.where != Where::ResetNotTaken) show(f);
      CHECK(f.stop.where == Where::ResetNotTaken);
      CHECK_EQ(nr.swallowed, 1);
      CHECK(threeSentences(f.stop));
      CHECK(has(f.stop.condition, "Nothing was written. The unit is still in update mode."));
      CHECK(!has(f.stop.condition, "image was written") && !has(f.stop.condition, "was written to"));
      CHECK(allAsBefore(r));
      CHECK(r.unit->mode() == Mode::Update && r.unit->identity().present);
      CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x01), 0);
    }
  }
  {  // After a module image: it is in the flash and the sentence names it.
    Rig r(ownerUnit(), "stops-no-restart-written");
    NoRestart nr(*r.transport);
    Engine e(nr, r.log, r.images, r.options);
    FlowResult f = e.flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    if (f.stop.where != Where::ResetNotTaken) show(f);
    CHECK(f.stop.where == Where::ResetNotTaken);
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "optionfpga_ad16.bin was written to the secondary module flash"));
    CHECK(has(f.stop.condition, "The unit is still in update mode."));
    CHECK(fpgaHoldsFile(*r.unit, symsim::FlashId::Slot2Fpga, "optionfpga_ad16.bin"));
    CHECK(fpgaAsBefore(r, 0) && fpgaAsBefore(r, 1) && bootPartAsBefore(r));
    CHECK(r.unit->mode() == Mode::Update && r.unit->identity().present);
  }
  {  // Start image: no image written; what was asked of the unit is named.
    Rig r(ownerUnit(), "stops-no-restart-start-image");
    NoRestart nr(*r.transport);
    Engine e(nr, r.log, r.images, r.options);
    FlowResult f = e.startImage(3);
    CHECK(!f.ok && f.stop.where == Where::ResetNotTaken);
    CHECK(has(f.stop.condition, "the unit was told to start image 3"));
    CHECK(has(f.stop.condition, "The unit is still in update mode."));
    CHECK(!has(f.stop.condition, "was written"));
    CHECK(allAsBefore(r));
    CHECK(r.unit->mode() == Mode::Update);
  }
}

// ------------------------------------------- the clause about the restart
//
// A stop after completed work says how the work ended. An independent review
// found "the unit was told to restart" in a case where 40 F0 had failed
// without reaching the unit. The clause now follows what the host saw, and
// is held here against the simulator's record of that 40 F0.
namespace {
// The last 40 F0 sent to the update-mode device: 1 acknowledged, 0 not, -1 none sent.
int lastRestartAcked(const symsim::Unit& u) {
  for (size_t j = u.trace().size(); j-- > 0;) {
    const symsim::TraceEntry& t = u.trace()[j];
    if (t.vid == 0xFFFF && t.request.bmRequestType == 0x40 && t.request.bRequest == 0xF0) return t.reply.result == symsim::Result::Ok ? 1 : 0;
  }
  return -1;
}
const char* const kTold = "the unit was told to restart";
const char* const kNotAcked = "the request to restart (40 F0) was sent but not acknowledged";
}  // namespace

TEST(stops_restart_clause_is_what_the_host_saw) {
  // 1. The reviewer's case: the HD image is written, 40 F0 fails and never reaches the unit.
  for (Act act : {Act::Fail, Act::Timeout, Act::Stall}) {
    Rig r(ownerUnit(), "stops-restart-clause-xmos");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, act, false));
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok);
    if (f.stop.where != Where::ResetNotTaken) show(f);
    CHECK(f.stop.where == Where::ResetNotTaken);
    CHECK_EQ(lastRestartAcked(*r.unit), 0);
    CHECK(has(f.stop.condition, std::string("SymphonyIOHDUpgrade.bin was written to the XMOS flash and ") + kNotAcked));
    CHECK(!has(f.stop.condition, kTold));
    CHECK(has(f.stop.condition, "The unit is still in update mode."));
    CHECK(r.unit->mode() == Mode::Update && r.unit->identity().present);
    CHECK(bootHolds(*r.unit, file("SymphonyIOHDUpgrade.bin")));
    CHECK(threeSentences(f.stop));
  }
  // 2. A module image, the same failure.
  {
    Rig r(ownerUnit(), "stops-restart-clause-module");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Fail, false));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::ResetNotTaken);
    CHECK_EQ(lastRestartAcked(*r.unit), 0);
    CHECK(has(f.stop.condition, std::string("optionfpga_ad16.bin was written to the secondary module flash and ") + kNotAcked));
    CHECK(!has(f.stop.condition, kTold));
    CHECK(fpgaHoldsFile(*r.unit, symsim::FlashId::Slot2Fpga, "optionfpga_ad16.bin"));
  }
  // 3. The unit acknowledges 40 F0 and does not restart: "told to restart" is what happened.
  {
    Rig r(ownerUnit(), "stops-restart-clause-acked");
    NoRestart nr(*r.transport);
    Engine e(nr, r.log, r.images, r.options);
    FlowResult f = e.flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::ResetNotTaken);
    CHECK_EQ(nr.swallowed, 1u);
    CHECK(has(f.stop.condition, std::string("optionfpga_ad16.bin was written to the secondary module flash and ") + kTold));
    CHECK(!has(f.stop.condition, "not acknowledged"));
  }
  // 4. Power lost at 40 F0, nobody switches the unit on: the clause is what the simulator answered.
  for (bool executes : {false, true}) {
    Rig r(ownerUnit(), "stops-restart-clause-vanish");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, executes));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::NotReturned);
    int acked = lastRestartAcked(*r.unit);
    CHECK(acked == 0 || acked == 1);
    CHECK_EQ(has(f.stop.condition, kTold), acked == 1);
    CHECK_EQ(has(f.stop.condition, kNotAcked), acked == 0);
  }
  // 5. Start image, power lost at 40 F0.
  for (bool executes : {false, true}) {
    Rig r(ownerUnit(), "stops-restart-clause-start-image");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, executes));
    FlowResult f = r.eng().startImage(3);
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::NotReturned);
    int acked = lastRestartAcked(*r.unit);
    CHECK(acked == 0 || acked == 1);
    CHECK(has(f.stop.condition, "the unit was told to start image 3 (Pro Tools HD mode)"));
    CHECK_EQ(has(f.stop.condition, ") and to restart"), acked == 1);
    CHECK_EQ(has(f.stop.condition, kNotAcked), acked == 0);
  }
  // 6. B.7 after a stop with nothing written (GETSTATE fails at B.4 row 4),
  //    and the unit loses power at the 40 F0 of that leave.
  for (bool executes : {false, true}) {
    Rig r(ownerUnit(), "stops-restart-clause-leave");
    r.unit->addFault(fault(Mode::Update, 0xA1, 0x05, Act::Fail, false));
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, executes));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    if (f.stop.where != Where::BeforeWrite) show(f);
    CHECK(f.stop.where == Where::BeforeWrite);
    int acked = lastRestartAcked(*r.unit);
    CHECK(acked == 0 || acked == 1);
    CHECK(has(f.stop.condition, "Nothing was written; "));
    CHECK(has(f.stop.condition, "has not come back on the bus"));
    CHECK_EQ(has(f.stop.condition, kTold), acked == 1);
    CHECK_EQ(has(f.stop.condition, kNotAcked), acked == 0);
    CHECK(!r.unit->identity().present);
    CHECK(allAsBefore(r));
    CHECK(threeSentences(f.stop));
  }
}
