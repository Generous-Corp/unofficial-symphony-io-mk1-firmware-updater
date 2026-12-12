// Stage 3 flow tests on the simulated unit: refusals, injected failures,
// the log, and the command-line tool.
//
// "What was written" is always taken from the simulator's own record (erase
// and program counters per flash, flash contents before and after), never
// from what the engine says it did.
#include <limits.h>
#include <sys/wait.h>

#include "support.hpp"

using namespace symfw;
using namespace es;
using symsim::FaultRule;
using symsim::Mode;

namespace {

typedef FaultRule::Action Act;

std::vector<Rq> readsEnter() {
  std::vector<Rq> v = specReads(0x000D, true, true, true);
  append(v, uniqueIdReads(0x000D));
  v.push_back(specEnter(0x000D));
  return v;
}
const Rq kF2 = upd(0x40, 0xF2, 0, 0), kF0 = upd(0x40, 0xF0, 0, 0);

size_t dnloads(const symsim::Unit& u) { return countRequests(u, 0xFFFF, 0x21, 0x01); }

bool fpgaUntouched(const Rig& r, symsim::FlashId id) {
  const symsim::At45& f = r.unit->fpgaFlash(id);
  int i = id == symsim::FlashId::MainFpga ? 0 : id == symsim::FlashId::Slot1Fpga ? 1 : 2;
  return f.blockErases == 0 && f.pagePrograms == 0 && symref::snapshot(*r.unit).fpga[i] == r.before.fpga[i];
}

// A folder of symbolic links to Apogee's files (no copies) in which one name
// points at a different file.
std::string linksWith(const std::string& name, const std::string& wrongName, const std::string& pointsTo) {
  std::string dir = std::string(kTmp) + "/" + name + "-links";
  ::mkdir(dir.c_str(), 0755);
  std::vector<std::string> names;
  for (const ImageSpec& s : imageTable()) names.push_back(s.file);
  names.push_back("UpdateVersionsList.plist");
  for (const std::string& n : names) {
    std::string src = imageDir() + "/" + (n == wrongName ? pointsTo : n);
    char real[PATH_MAX];
    if (!::realpath(src.c_str(), real)) return "";
    std::string link = dir + "/" + n;
    ::unlink(link.c_str());
    if (::symlink(real, link.c_str()) != 0) return "";
  }
  return dir;
}

}  // namespace

// ------------------------------------------- image type not confirmed (B.4 row 5)

TEST(image_type_not_confirmed_stops_before_block_0_and_touches_no_flash) {
  struct { const char* name; Act action; bool executes; } variants[] = {
      {"fail", Act::Fail, false},       {"timeout", Act::Timeout, false},   {"stall", Act::Stall, false},
      {"fail-executed", Act::Fail, true}, {"timeout-executed", Act::Timeout, true}, {"vanish", Act::Vanish, false}};
  const Target targets[3] = {Target::MainFpga, Target::Slot1, Target::Slot2};
  for (Target target : targets)
    for (auto& v : variants) {
      Rig r(ownerUnit(), std::string("f4-") + toString(target) + "-" + v.name);
      r.unit->addFault(fault(Mode::Update, 0x40, 0xF4, v.action, v.executes));
      FlowResult f = r.eng().flash(flashOf(target));
      CHECK(!f.ok);
      CHECK(f.stop.where == Where::BeforeWrite);
      CHECK(has(f.stop.what, "was not confirmed"));
      CHECK(threeSentences(f.stop));
      CHECK(has(f.stop.condition, "Nothing was written"));
      // From the simulator's record: no block 0, no DETACH, no flash touched.
      CHECK_EQ(dnloads(*r.unit), 0);
      CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x00), 0);
      CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 1);  // not sent a second time
      CHECK_EQ(r.transport->reEnumerations, 0);
      CHECK(nothingWritten(r));
      CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga) &&
            fpgaUntouched(r, symsim::FlashId::Slot2Fpga));
      CHECK(r.unit->bootFlash().factoryIntact());
      // Exactly what was sent: reads, enter, rows 2 and 4, the failed row 5, then B.7.
      uint8_t type = target == Target::MainFpga ? 1 : target == Target::Slot1 ? 2 : 3;
      std::vector<Rq> want = readsEnter();
      want.push_back(setConfig());
      want.push_back(getState());
      want.push_back(upd(0x40, 0xF4, type, 0));
      if (v.action != Act::Vanish) {
        want.push_back(kF2);
        want.push_back(kF0);
      }
      CHECK(sameRequests(traceOf(*r.unit), want, v.name));
      CHECK(auditClean(*r.unit));
      if (v.action != Act::Vanish) {
        CHECK(r.unit->mode() == Mode::App && r.unit->identity().pid == 0x000D);
        CHECK(has(f.stop.condition, "back in Symphony mode"));
      }
    }
}

// The control for the test above: the same unanswered image-type request,
// followed by what a careless host would send next. The simulator's record
// shows the module image going to the XMOS flash, so that record can tell a
// misdirected write from a correct one.
TEST(control_a_dnload_after_an_unconfirmed_image_type_lands_in_the_xmos_flash) {
  symsim::Unit u(ownerUnit());
  symref::FlashSnapshot before = symref::snapshot(u);
  u.addFault(fault(Mode::Update, 0x40, 0xF4, Act::Fail, false));
  u.advanceMs(12000);
  u.control(symsim::makeOut(0x40, 0xF1, 0, 0));
  u.advanceMs(12000);
  CHECK(u.identity().vid == 0xFFFF);
  CHECK(u.control(symsim::makeOut(0x40, 0xF4, 3, 0)).result != symsim::Result::Ok);
  u.advanceMs(200);
  u.control(symsim::makeOut(0x21, 0, 0, 0));
  u.hostReEnumerate();
  u.advanceMs(7000);
  Bytes image = file("optionfpga_ad16.bin");
  CHECK(u.control(symsim::makeOut(0x21, 1, 0, 0, Bytes(image.begin(), image.begin() + 64), 10000)).result == symsim::Result::Ok);
  symref::FlashSnapshot after = symref::snapshot(u);
  CHECK_EQ(u.fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);  // not where it was meant to go
  CHECK(after.fpga[2] == before.fpga[2]);
  CHECK(after.boot != before.boot);                                  // the XMOS flash was changed
}

// --------------------------------------------- selection left by an earlier run

TEST(control_an_xmos_dnload_after_a_stale_image_type_lands_in_the_module_flash) {
  symsim::Unit u(ownerUnit());
  u.advanceMs(12000);
  u.control(symsim::makeOut(0x40, 0xF1, 0, 0));
  u.advanceMs(12000);
  CHECK(u.control(symsim::makeOut(0x40, 0xF4, 3, 0)).result == symsim::Result::Ok);  // an earlier run stopped here
  u.advanceMs(60000);
  u.control(symsim::makeOut(0x21, 0, 0, 0));  // a later run that assumes the default selection
  u.hostReEnumerate();
  u.advanceMs(7000);
  Bytes image = file("SymphonyIOHDUpgrade.bin");
  u.control(symsim::makeOut(0x21, 1, 0, 0, Bytes(image.begin(), image.begin() + 64), 10000));
  CHECK(u.fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases > 0);  // the module's image is gone
}

TEST(unit_found_in_update_mode_is_restarted_before_any_write) {
  Rig r(ownerUnit(), "stale-f4");
  // An earlier, stopped run: entered update mode and selected the secondary module's flash.
  r.unit->advanceMs(12000);
  r.unit->control(symsim::makeOut(0x40, 0xF1, 0, 0));
  r.unit->advanceMs(20000);
  CHECK(r.unit->control(symsim::makeOut(0x40, 0xF4, 3, 0)).result == symsim::Result::Ok);
  r.unit->advanceMs(1000);
  CHECK(r.unit->bootloader().selectedFlash == symsim::FlashId::Slot2Fpga);
  size_t first = r.unit->trace().size();

  FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
  CHECK(f.ok);
  printStop(f);
  // The module flash the stale selection pointed at was not touched; the HD image is in the XMOS flash.
  CHECK(fpgaUntouched(r, symsim::FlashId::Slot2Fpga));
  CHECK(fpgaUntouched(r, symsim::FlashId::Slot1Fpga) && fpgaUntouched(r, symsim::FlashId::MainFpga));
  CHECK(bootHolds(*r.unit, file("SymphonyIOHDUpgrade.bin")));
  CHECK_EQ(r.unit->identity().pid, 0x000F);
  // First the bootloader is restarted (B.7), then the flow runs from app mode as usual.
  std::vector<Rq> want = {setConfig(), kF2, kF0};
  append(want, specReads(0x000D, true, true, true));
  append(want, uniqueIdReads(0x000D));
  want.push_back(specEnter(0x000D));
  append(want, specArm(0));
  append(want, specDownload(file("SymphonyIOHDUpgrade.bin")));
  append(want, specEnd(3));
  append(want, specReads(0x000F, false, true, true));
  append(want, uniqueIdReads(0x000F));
  CHECK(sameRequests(traceOf(*r.unit, first), want, "after a stale selection"));
  CHECK(auditClean(*r.unit));
}

TEST(unit_in_update_mode_with_no_startable_image_takes_an_xmos_image_but_no_fpga_image) {
  symsim::UnitConfig c = ownerUnit();
  c.xmosImages.clear();
  c.bootSelector = 0;
  {
    Rig r(c, "bare-fpga");
    CHECK(r.unit->identity().vid == 0xFFFF);
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "readable only in app mode"));
    CHECK_EQ(dnloads(*r.unit), 0);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 0);
    CHECK(nothingWritten(r));
    CHECK(auditClean(*r.unit));
  }
  {
    Rig r(c, "bare-xmos");
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 1));
    CHECK(f.ok);
    printStop(f);
    CHECK_EQ(r.unit->identity().pid, 0x000D);
    CHECK(bootHolds(*r.unit, file("SymphonyIOUpgrade.bin")));
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga) &&
          fpgaUntouched(r, symsim::FlashId::Slot2Fpga));
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 0);
    CHECK(auditClean(*r.unit));
  }
}

// --------------------------------------------------------- B.4 other rows

TEST(arm_failures_stop_before_block_0_and_leave_with_b7) {
  struct { const char* name; uint8_t type, req; uint64_t nth; const char* text; size_t wantAfterEnter; } cases[] = {
      {"set-configuration", 0x00, 0x09, 1, "row 2", 1},
      {"getstate-row-4", 0xA1, 0x05, 1, "row 4", 2},
      {"detach", 0x21, 0x00, 1, "row 6", 4},
      {"set-configuration-after", 0x00, 0x09, 2, "row 9", 5},
      {"getstate-row-11", 0xA1, 0x05, 2, "row 11", 7}};
  for (auto& c : cases)
    for (Act action : {Act::Fail, Act::Timeout, Act::Stall}) {
      Rig r(ownerUnit(), std::string("arm-") + c.name);
      r.unit->addFault(fault(Mode::Update, c.type, c.req, action, false, c.nth));
      FlowResult f = r.eng().flash(flashOf(Target::Slot2));
      CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
      CHECK(has(f.stop.what, c.text));
      CHECK(threeSentences(f.stop));
      CHECK_EQ(dnloads(*r.unit), 0);
      CHECK(nothingWritten(r));
      // The requests up to the failed one are the SPEC's, then 40 F2, 40 F0.
      std::vector<Rq> want = readsEnter();
      std::vector<Rq> arm = specArm(3);
      for (size_t i = 0; i < c.wantAfterEnter; i++) want.push_back(arm[i]);
      want.push_back(kF2);
      want.push_back(kF0);
      CHECK(sameRequests(traceOf(*r.unit), want, c.name));
      CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x00), c.wantAfterEnter >= 4 ? 1 : 0);  // DETACH never twice
      CHECK(auditClean(*r.unit));
      CHECK(r.unit->mode() == Mode::App);
    }
}

TEST(getstate_answers_other_than_expected_stop_the_flow) {
  {  // Row 4: the bootloader is not in appIDLE (an earlier run armed it).
    Rig r(ownerUnit(), "row4-state");
    r.unit->advanceMs(12000);
    r.unit->control(symsim::makeOut(0x40, 0xF1, 0, 0));
    r.unit->advanceMs(12000);
    r.unit->control(symsim::makeOut(0x21, 0, 0, 0));
    r.unit->hostReEnumerate();
    r.unit->advanceMs(7000);
    CHECK_EQ(r.unit->bootloader().dfuState, 2);
    size_t first = r.unit->trace().size();
    FlowResult f = r.eng().armLeave();
    CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
    CHECK(has(f.stop.what, "answered state 02 where 00"));
    std::vector<Rq> want = {setConfig(), getState(), kF2, kF0};
    CHECK(sameRequests(traceOf(*r.unit, first), want, "row 4 state"));
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x00), 1);  // only the earlier run's
    CHECK(nothingWritten(r));
  }
  {  // Row 11: the bus reset did not reach the bootloader inside its window (SPEC G.0-2).
    symsim::UnitConfig c = ownerUnit();
    c.timing.hostReEnumerateResets = 0;
    Rig r(c, "row11-state");
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
    CHECK(has(f.stop.what, "where 02 (dfuIDLE) was expected"));
    CHECK(has(f.stop.what, "row 11"));
    CHECK_EQ(dnloads(*r.unit), 0);
    CHECK(nothingWritten(r));
    std::vector<Rq> want = readsEnter();
    append(want, specArm(3));
    want.push_back(kF2);
    want.push_back(kF0);
    CHECK(sameRequests(traceOf(*r.unit), want, "row 11 state"));
    CHECK(auditClean(*r.unit));
  }
}

// --------------------------------------------------------------------- B.3

TEST(enter_update_mode_failures) {
  {  // The request fails and the unit stays: stop, never repeat it (D5).
    Rig r(ownerUnit(), "enter-fail");
    r.unit->addFault(fault(Mode::App, 0x40, 0xF1, Act::Fail, false));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::EnterNotLeft);
    CHECK(threeSentences(f.stop));
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 1);
    CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "enter failed"));
    CHECK(nothingWritten(r));
    CHECK(r.unit->mode() == Mode::App);
  }
  {  // A-F1-RACE: the request reports failure because the unit restarts first. Judged by the unit leaving.
    symsim::UnitConfig c = ownerUnit();
    c.assume.enterUpdateStatusCompletes = false;
    Rig r(c, "enter-race");
    FlowResult f = r.eng().enterLeave();
    CHECK(f.ok);
    printStop(f);
    long i = indexOf(*r.unit, 0x0C60, 0x40, 0xF1);
    CHECK(i >= 0 && r.unit->trace()[size_t(i)].reply.result != symsim::Result::Ok);
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 1);
    CHECK(auditClean(*r.unit));
  }
  {  // The unit leaves and never appears in update mode: 12 s + 30 s, then stop.
    Rig r(ownerUnit(), "enter-gone");
    r.unit->addFault(fault(Mode::App, 0x40, 0xF1, Act::Vanish, false));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::EnterGone);
    CHECK(threeSentences(f.stop));
    long i = indexOf(*r.unit, 0x0C60, 0x40, 0xF1);
    CHECK(i >= 0 && r.unit->nowUs() - r.unit->trace()[size_t(i)].startUs >= 42000000);
    CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "unit gone"));
    CHECK(nothingWritten(r));
  }
}

// --------------------------------------------------------------------- B.5

TEST(block_0_timeout_is_polled_not_resent) {
  // SPEC B.5 D0/S0: a slow erase outlasts the 10 s of block 0.
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].flash.blockEraseUs = 250000;  // 128 x 250 ms = 32 s
  Rig r(c, "slow-erase");
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(f.ok);
  printStop(f);
  const symsim::Unit& u = *r.unit;
  long d0 = indexOf(u, 0xFFFF, 0x21, 0x01);
  CHECK(d0 >= 0 && u.trace()[size_t(d0)].reply.result == symsim::Result::Timeout);
  // Block 0 went out once; the requests after it are GETSTATUS until one answers.
  size_t block0 = 0;
  for (const symsim::TraceEntry& t : u.trace())
    if (t.vid == 0xFFFF && t.request.bmRequestType == 0x21 && t.request.bRequest == 1 && t.request.wValue == 0 && t.request.wLength == 64) block0++;
  CHECK_EQ(block0, 1);
  size_t polls = 0;
  size_t i = size_t(d0) + 1;
  for (; i < u.trace().size() && u.trace()[i].request.bRequest == 3; i++) {
    polls++;
    if (u.trace()[i].reply.result == symsim::Result::Ok) break;
    CHECK(u.trace()[i].reply.result == symsim::Result::Timeout);
    // repeated every 10 s
    CHECK(u.trace()[i + 1].startUs - u.trace()[i].startUs >= 10000000);
  }
  CHECK(polls >= 2);
  CHECK(u.trace()[i].reply.data == (Bytes{0, 0, 0, 0, 5, 0}));
  CHECK(f.after.moduleFpga[1] == 0x0F);
  CHECK(auditClean(u));
  // The whole trace is the clean one plus the extra GETSTATUS polls.
  std::vector<Rq> want = readsEnter();
  append(want, specArm(3));
  std::vector<Rq> dl = specDownload(file("optionfpga_ad16.bin"));
  want.push_back(dl[0]);
  for (size_t k = 0; k < polls; k++) want.push_back(getStatus());
  want.insert(want.end(), dl.begin() + 2, dl.end());
  append(want, specEnd(0));
  append(want, specReads(0x000D, false, true, true));
  append(want, uniqueIdReads(0x000D));
  CHECK(sameRequests(traceOf(u), want, "slow erase"));
}

TEST(block_0_without_an_answer_for_180_s_stops) {
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].flash.blockEraseUs = 2000000;  // 128 x 2 s = 256 s
  Rig r(c, "erase-too-slow");
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok && f.stop.where == Where::Block0);
  CHECK(has(f.stop.what, "180 s"));
  CHECK(threeSentences(f.stop));
  const symsim::Unit& u = *r.unit;
  long d0 = indexOf(u, 0xFFFF, 0x21, 0x01);
  CHECK(d0 >= 0);
  CHECK_EQ(dnloads(u), 1);
  // Everything after block 0 is GETSTATUS, and the last one started less than 180 s after block 0.
  for (size_t i = size_t(d0) + 1; i < u.trace().size(); i++)
    CHECK(u.trace()[i].request.bmRequestType == 0xA1 && u.trace()[i].request.bRequest == 3);
  CHECK(u.trace().back().startUs - u.trace()[size_t(d0)].startUs < 180000000);
  CHECK(u.trace().back().endUs - u.trace()[size_t(d0)].startUs >= 180000000);
  // The engine says which flash is in what state, and leaves the others alone.
  CHECK(has(f.stop.condition, "secondary module"));
  CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF2), 0);
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF0), 0);
  CHECK(auditClean(u));
}

TEST(download_failures_stop_at_the_failed_request) {
  Bytes image = file("optionfpga_ad16.bin");
  const size_t all = specDownload(image).size();  // 2 x (5337 + 1 + 1)
  struct Case {
    const char* name;
    FaultRule rule;
    Where where;
    size_t dlRequests;  // download requests on the bus when it stops
    const char* text;
  };
  std::vector<Case> cases;
  {
    FaultRule d0 = fault(Mode::Update, 0x21, 0x01, Act::Fail);
    d0.wValue = 0;
    d0.wLength = 64;
    cases.push_back({"block-0-fails", d0, Where::Block0, 1, "Block 0"});
    FaultRule s0 = fault(Mode::Update, 0xA1, 0x03, Act::Stall);
    cases.push_back({"status-0-stalls", s0, Where::Block0, 2, "after block 0"});
    FaultRule d100 = fault(Mode::Update, 0x21, 0x01, Act::Fail);
    d100.wValue = 100;
    cases.push_back({"block-100-fails", d100, Where::MidDownload, 201, "Block 100 of 5338"});
    FaultRule d100t = fault(Mode::Update, 0x21, 0x01, Act::Timeout);
    d100t.wValue = 100;
    cases.push_back({"block-100-times-out", d100t, Where::MidDownload, 201, "Block 100 of 5338"});
    FaultRule s100 = fault(Mode::Update, 0xA1, 0x03, Act::Fail, false, 101);
    cases.push_back({"status-100-fails", s100, Where::MidDownload, 202, "after block 100"});
    FaultRule gone = fault(Mode::Update, 0x21, 0x01, Act::Vanish);
    gone.wValue = 2000;
    cases.push_back({"unplugged-at-block-2000", gone, Where::MidDownload, 4001, "Block 2000 of 5338"});
    FaultRule rem = fault(Mode::Update, 0x21, 0x01, Act::Fail);
    rem.wValue = 5337;
    cases.push_back({"remainder-block-fails", rem, Where::MidDownload, all - 3, "remainder block 5337 (50 bytes)"});
    FaultRule dz = fault(Mode::Update, 0x21, 0x01, Act::Fail);
    dz.wLength = 0;
    cases.push_back({"zero-length-block-fails", dz, Where::EndOfData, all - 1, "zero-length block"});
    FaultRule sz = fault(Mode::Update, 0xA1, 0x03, Act::Fail, false, 5339);
    cases.push_back({"last-status-fails", sz, Where::EndOfData, all, "after the zero-length block"});
  }
  for (Case& c : cases) {
    Rig r(ownerUnit(), std::string("dl-") + c.name);
    r.unit->addFault(c.rule);
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    CHECK(f.stop.where == c.where);
    if (!has(f.stop.what, c.text)) std::printf("    %s: %s\n", c.name, f.stop.what.c_str());
    CHECK(has(f.stop.what, c.text));
    CHECK(threeSentences(f.stop));
    // The bus shows the SPEC's requests up to the failed one and nothing after it:
    // no resend, no zero-length block, no end sequence, no leave.
    std::vector<Rq> want = readsEnter();
    append(want, specArm(3));
    std::vector<Rq> dl = specDownload(image);
    want.insert(want.end(), dl.begin(), dl.begin() + long(c.dlRequests));
    CHECK(sameRequests(traceOf(*r.unit), want, c.name));
    CHECK(auditClean(*r.unit));
    // Only the secondary module's flash is involved.
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
    CHECK(!written(r).xmosBootTouched);
    // SPEC E.6: the unit's condition and the next step name the module and the recorded values.
    CHECK(has(f.stop.condition, "secondary module"));
    CHECK(has(f.stop.next, "board type 4") && has(f.stop.next, "hardware revision 01") && has(f.stop.next, "flash status B4") &&
          has(f.stop.next, "FPGA version 06") && has(f.stop.next, "optionfpga_ad16.bin"));
  }
}

TEST(module_write_interrupted_then_recovered_with_the_recorded_values) {
  Rig r(ownerUnit(), "recover-slot2");
  FaultRule d = fault(Mode::Update, 0x21, 0x01, Act::Vanish);  // power lost at block 3000
  d.wValue = 3000;
  r.unit->addFault(d);
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok && f.stop.where == Where::MidDownload);
  // The person switches the unit on again.
  r.unit->powerOn();
  r.unit->advanceMs(15000);
  CHECK(r.unit->mode() == Mode::App);
  CHECK(!r.unit->app().moduleLoaded[1]);
  // Without the recovery values the engine works from what the unit reports now.
  FlowResult now = r.eng().read();
  CHECK(now.ok);
  CHECK(now.after.boardType[1] == 4 && now.after.moduleFpga[1] != 0x06 && now.after.moduleFpga[1] != 0x0F);
  // SPEC E.4 "recovery": the values recorded before the failed write.
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = true;
  q.haveRecorded = true;
  q.recordedType = 4;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult g = r.eng().flash(q);
  CHECK(g.ok);
  printStop(g);
  CHECK(g.sections.size() == 1 && g.sections[0].outcome == SectionResult::Outcome::Verified);
  CHECK(g.after.moduleFpga[1] == 0x0F);
  CHECK(r.unit->app().moduleLoaded[1]);
  CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
  CHECK(auditClean(*r.unit));
  // The flag without the values is refused.
  FlashRequest bad = flashOf(Target::Slot2);
  bad.recovery = true;
  size_t before = r.unit->trace().size();
  FlowResult h = r.eng().flash(bad);
  CHECK(!h.ok && h.stop.where == Where::Refusal);
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 2);  // the two runs above only
  CHECK(r.unit->trace().size() > before);                   // it did read
}

// --------------------------------------------------------------------- B.6

TEST(end_sequence_failures) {
  Bytes hd = file("SymphonyIOHDUpgrade.bin");
  struct { const char* name; uint8_t req; size_t endRequests; Where where; } cases[] = {
      {"set-restore-id", 0xF3, 1, Where::EndSequence},
      {"finalize", 0xF5, 2, Where::EndSequence},
      {"revert", 0xF2, 3, Where::EndSequence},
      {"reset", 0xF0, 4, Where::ResetNotTaken}};
  for (auto& c : cases) {
    Rig r(ownerUnit(), std::string("end-") + c.name);
    r.unit->addFault(fault(Mode::Update, 0x40, c.req, Act::Fail, false));
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok && f.stop.where == c.where);
    CHECK(threeSentences(f.stop));
    std::vector<Rq> want = readsEnter();
    append(want, specArm(0));
    append(want, specDownload(hd));
    std::vector<Rq> end = specEnd(3);
    want.insert(want.end(), end.begin(), end.begin() + long(c.endRequests));
    CHECK(sameRequests(traceOf(*r.unit), want, c.name));
    CHECK(auditClean(*r.unit));
    CHECK(r.unit->mode() == Mode::Update);  // still there; nothing more was sent
    if (c.where == Where::ResetNotTaken) {
      // Judged after 20 s by the unit still being present (B.6 E4).
      CHECK(r.unit->nowUs() - r.unit->trace().back().endUs >= 20000000);
      CHECK(has(f.stop.what, "still present in update mode"));
    }
  }
  {  // 40 F0 reports a failure but the unit took it: judged by the unit leaving, and verified.
    Rig r(ownerUnit(), "end-reset-lost-reply");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Fail, true));
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(f.ok);
    printStop(f);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF0), 1);
    CHECK_EQ(r.unit->identity().pid, 0x000F);
  }
  {  // FPGA end sequence: 40 F2 fails.
    Rig r(ownerUnit(), "end-fpga-revert");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF2, Act::Timeout, false));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::EndSequence);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF2), 1);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF0), 0);
    CHECK(has(f.stop.condition, "The image was written"));
  }
}

// --------------------------------------------------------------------- B.8

TEST(unit_that_returns_in_update_mode_or_not_at_all) {
  {  // The restore id names an image that is not there: the unit comes back in update mode.
    symsim::UnitConfig c = ownerUnit();
    c.xmosImages = {file("SymphonyIOUpgrade.bin")};
    c.bootSelector = 1;
    c.restoreId = 3;
    Rig r(c, "returns-in-update");
    FlowResult f = r.eng().enterLeave();
    CHECK(!f.ok && f.stop.where == Where::ReturnedInUpdateMode);
    CHECK(threeSentences(f.stop));
    CHECK(r.unit->mode() == Mode::Update);
    CHECK(nothingWritten(r));
    CHECK(auditClean(*r.unit));
    // Nothing was sent to the bootloader after it came back.
    CHECK(traceOf(*r.unit).back() == kF0);
  }
  {  // The unit loses power as it restarts. The engine asks for a power cycle once and carries on.
    Rig r(ownerUnit(), "power-cycle");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, true));
    r.options.tellUser = [&r](const std::string& m) {
      r.told.push_back(m);
      r.unit->powerOn();
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(f.ok);
    printStop(f);
    CHECK_EQ(r.told.size(), 1);
    CHECK(r.told.size() == 1 && has(r.told[0], "Switch the unit off and on"));
    CHECK(f.after.moduleFpga[1] == 0x0F);
    // It waited the full 90 s before asking.
    long f0 = indexOf(*r.unit, 0xFFFF, 0x40, 0xF0);
    CHECK(gapAfterMs(*r.unit, f0) >= 90000);
    CHECK(auditClean(*r.unit));
  }
  {  // Nobody switches it on: stop, with the three sentences.
    Rig r(ownerUnit(), "never-returns");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, true));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::NotReturned);
    CHECK_EQ(r.told.size(), 1);
    CHECK(threeSentences(f.stop));
    CHECK(r.unit->nowUs() - r.unit->trace().back().endUs >= 180000000);
  }
}

TEST(fpga_write_on_a_unit_whose_restore_id_names_another_mode) {
  // SPEC E.5 / B.6: the FPGA end sequence sends no 40 F3, so the unit starts
  // the image named by its stored restore id. Running Standalone, restore id 1.
  symsim::UnitConfig c = currentUnit(2);
  c.restoreId = 1;
  Rig r(c, "fpga-other-mode");
  CHECK_EQ(r.unit->identity().pid, 0x000E);
  FlowResult f = r.eng().flash(flashOf(Target::MainFpga));
  CHECK(f.ok);
  printStop(f);
  CHECK_EQ(r.unit->identity().pid, 0x000D);
  CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
  CHECK(f.sections.size() == 1 && has(f.sections[0].note, "now in Symphony mode") && has(f.sections[0].note, "Standalone"));
  CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF3), 0);
  CHECK(auditClean(*r.unit));
}

// --------------------------------------------------------------------- B.2

TEST(app_read_failures) {
  {  // A version read fails: stop; nothing after it.
    Rig r(ownerUnit(), "read-fails");
    symsim::FaultRule fr = fault(Mode::App, 0xC0, 0xA1, Act::Stall, false, 2);
    fr.count = 2;
    r.unit->addFault(fr);
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::AppRead);
    CHECK(has(f.stop.what, "slot 2 board type"));
    CHECK(threeSentences(f.stop));
    std::vector<Rq> all = specReads(0x000D, true, true, true);
    std::vector<Rq> want(all.begin(), all.begin() + 5);
    want.push_back(want.back());
    CHECK(sameRequests(traceOf(*r.unit), want, "read fails"));
    CHECK(nothingWritten(r));
  }
  {  // The running-image-id read (row 12) fails: logged, the product id stands in.
    Rig r(ownerUnit(), "a6-fails");
    r.unit->addFault(fault(Mode::App, 0xC0, 0xA6, Act::Fail));
    FlowResult f = r.eng().read();
    CHECK(f.ok);
    CHECK(!f.after.imageIdRead);
    CHECK(f.after.moduleFpga[1] == 0x06);
  }
  {  // The identify light request fails: a light only.
    Rig r(ownerUnit(), "identify-fails");
    r.unit->addFault(fault(Mode::App, 0x40, 0x33, Act::Fail));
    FlowResult f = r.eng().read();
    CHECK(f.ok);
    CHECK(f.after.have && f.after.mainFpga == 0x73);
  }
}

// --------------------------------------------------------- refusals in flows

TEST(preflight_holders_refuse_every_flow_that_sends) {
  SimHost h;
  h.holders.push_back({"process Maestro", "running"});
  for (int flow = 0; flow < 7; flow++) {
    Rig r(ownerUnit(), "holders-" + std::to_string(flow), h);
    FlowResult f = flow == 0 ? r.eng().read() : flow == 1 ? r.eng().enterLeave() : flow == 2 ? r.eng().armLeave()
                 : flow == 3 ? r.eng().plan(false) : flow == 4 ? r.eng().flash(flashOf(Target::Slot2))
                 : flow == 5 ? r.eng().update(false) : r.eng().startImage(2);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "Maestro"));
    CHECK(has(f.stop.next, "never stops, unloads or changes other software"));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
}

TEST(module_write_refusals_send_nothing_to_update_mode) {
  auto refused = [](Rig& r, const FlashRequest& q, const char* text) {
    FlowResult f = r.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    if (!has(f.stop.what, text)) std::printf("    got: %s\n", f.stop.what.c_str());
    CHECK(has(f.stop.what, text));
    CHECK(threeSentences(f.stop));
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK_EQ(updateModeOnly(traceOf(*r.unit)).size(), 0);
    CHECK(nothingWritten(r));
  };
  {  // empty slot
    symsim::UnitConfig c = ownerUnit();
    c.slot[1] = symsim::SlotConfig();
    Rig r(c, "refuse-empty-slot");
    refused(r, flashOf(Target::Slot2), "board type");
  }
  {  // MicPre8
    symsim::UnitConfig c = ownerUnit();
    c.slot[1] = symsim::SlotConfig();
    c.slot[1].type = symsim::BoardType::MicPre8;
    Rig r(c, "refuse-micpre");
    refused(r, flashOf(Target::Slot2), "board type");
  }
  {  // another board's image, the other family, a main FPGA image, an XMOS image, a file not in the table
    for (const char* name : {"optionfpga_da16.bin", "SafeFPGAoptionfpga_ad16.bin", "symphonyiomainfpga.bin",
                             "SymphonyIOUpgrade.bin", "something.bin"}) {
      Rig r(ownerUnit(), "refuse-wrong-image");
      FlashRequest q = flashOf(Target::Slot2);
      q.explicitImage = name;
      refused(r, q, name);
    }
  }
  {  // a module image named for the main FPGA
    Rig r(ownerUnit(), "refuse-module-on-main");
    FlashRequest q = flashOf(Target::MainFpga);
    q.explicitImage = "optionfpga_ad16.bin";
    refused(r, q, "optionfpga_ad16.bin");
  }
  {  // D9: a status byte that is not a plausible AT45DB321D status
    symsim::UnitConfig c = ownerUnit();
    c.slot[1].flash.image.clear();
    c.assume.boardObjectWhenModuleNotLoaded = false;  // the firmware then answers 0x00
    Rig r(c, "refuse-status-00");
    refused(r, flashOf(Target::Slot2), "status");
    // With the values recorded before, the same unit is written and verified (E.4 recovery).
    FlashRequest q = flashOf(Target::Slot2);
    q.recovery = q.haveRecorded = true;
    q.recordedType = 4;
    q.recordedRev = 1;
    q.recordedStatus = 0xB4;
    q.recordedVersion = 0x06;
    q.explicitImage = "optionfpga_ad16.bin";
    FlowResult g = r.eng().flash(q);
    CHECK(g.ok);
    printStop(g);
    CHECK(g.after.moduleFpga[1] == 0x0F);
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
  }
  {  // E.5: main FPGA does not read back: no module write
    symsim::UnitConfig c = ownerUnit();
    c.mainFpga.image.clear();
    Rig r(c, "refuse-main-blank");
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK(nothingWritten(r));
  }
  {  // no XMOS image with that id
    Rig r(ownerUnit(), "refuse-xmos-id");
    refused(r, flashOf(Target::Xmos, 5), "no XMOS image");
  }
  {  // no target
    Rig r(ownerUnit(), "refuse-no-target");
    refused(r, FlashRequest(), "No target");
  }
}

TEST(image_checks_refuse_before_anything_is_written) {
  {  // The file under a table name is another file: sha256.
    std::string dir = linksWith("wrong-ad16", "optionfpga_ad16.bin", "optionfpga_da16.bin");
    CHECK(!dir.empty());
    Rig r(ownerUnit(), "image-wrong", SimHost(), dir);
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "optionfpga_ad16.bin") && has(f.stop.what, "sha256"));
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK(nothingWritten(r));
    // E.1: before anything is sent or opened, as for update below.
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
    // Update checks all 19 before it sends or opens anything (E.1).
    Rig u(ownerUnit(), "image-wrong-update", SimHost(), dir);
    FlowResult g = u.eng().update(false);
    CHECK(!g.ok && g.stop.where == Where::Refusal);
    CHECK_EQ(u.unit->trace().size(), 0);
    CHECK_EQ(u.transport->opens, 0);
  }
  {  // The version list is not the 5.4c one.
    std::string dir = linksWith("wrong-list", "UpdateVersionsList.plist", "optionfpga_da16.bin");
    Rig u(ownerUnit(), "list-wrong-update", SimHost(), dir);
    FlowResult g = u.eng().update(false);
    CHECK(!g.ok && g.stop.where == Where::Refusal);
    CHECK(has(g.stop.what, "UpdateVersionsList.plist"));
    CHECK_EQ(u.unit->trace().size(), 0);
  }
  {  // No image folder at all.
    Rig u(ownerUnit(), "no-images", SimHost(), "");
    FlowResult g = u.eng().update(true);
    CHECK(!g.ok && g.stop.where == Where::Refusal);
    CHECK_EQ(u.unit->trace().size(), 0);
    Rig r(ownerUnit(), "no-images-flash", SimHost(), "");
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK(nothingWritten(r));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
}

// ---------------------------------------------------------------- discovery

TEST(discovery_refusals_open_nothing_and_send_nothing) {
  const uint32_t loc = 0x01130000;
  {  // nothing attached
    FakeRig r("disc-none");
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Discovery);
    CHECK(has(f.stop.what, "Could not find a Symphony I/O connected."));
    CHECK(r.nothingTouched());
  }
  {  // product id 0x0011 is never searched (SPEC B.1); other vendors are ignored
    FakeRig r("disc-0011");
    r.transport.devices = {fakeDevice(0x0C60, 0x0011, 0x1648, loc), fakeDevice(0x05AC, 0x000D, 0x0100, 0x02000000)};
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Discovery);
    CHECK(r.nothingTouched());
  }
  {  // two units: refused until one is named
    FakeRig r("disc-two");
    r.transport.devices = {fakeDevice(0x0C60, 0x000D, 0x1648, loc, 1), fakeDevice(0x0C60, 0x000F, 0x1648, 0x02100000, 2)};
    FlowResult f = r.eng().update(false);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "More than one Symphony I/O"));
    CHECK(r.nothingTouched());
    FakeRig n("disc-two-named");
    n.transport.devices = r.transport.devices;
    n.options.location = 0x02100000;
    n.eng().read();
    CHECK(n.transport.opens >= 1 && n.transport.opened.location == 0x02100000 && n.transport.opened.pid == 0x000F);
  }
  {  // another device listed at the unit's location
    FakeRig r("disc-same-location");
    r.transport.devices = {fakeDevice(0x0C60, 0x000D, 0x1648, loc, 1), fakeDevice(0x1234, 0x0001, 0x0100, loc, 2)};
    FlowResult f = r.eng().enterLeave();
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(r.nothingTouched());
  }
  {  // through a hub; not at high speed
    FakeRig r("disc-hub");
    r.transport.devices = {fakeDevice(0x0C60, 0x000D, 0x1648, loc)};
    r.transport.devices[0].throughHub = Tri::Yes;
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "hub"));
    CHECK(r.nothingTouched());
    FakeRig s("disc-speed");
    s.transport.devices = {fakeDevice(0x0C60, 0x000D, 0x1648, loc)};
    s.transport.devices[0].speed = Speed::Full;
    f = s.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "high speed"));
    CHECK(s.nothingTouched());
  }
  {  // a bootloader this tool was not built for: another release, or another descriptor
    for (int variant = 0; variant < 3; variant++) {
      for (int flow = 0; flow < 4; flow++) {
        FakeRig r("disc-bootloader");
        DeviceInfo d = fakeDevice(0xFFFF, 0xFFFE, variant == 0 ? 0x0009 : 0x0008, loc);
        if (variant == 1) d.configDescriptor[14] = 0xFF;  // interface class
        if (variant == 2) d.configDescriptor.clear();
        r.transport.devices = {d};
        FlowResult f = flow == 0 ? r.eng().enterLeave() : flow == 1 ? r.eng().flash(flashOf(Target::Xmos, 1))
                     : flow == 2 ? r.eng().leave() : r.eng().update(false);
        CHECK(!f.ok && f.stop.where == Where::UpdateDeviceUnknown);
        CHECK(has(f.stop.condition, "nothing was sent to it"));
        CHECK(r.nothingTouched());
      }
    }
  }
  {  // legacy product ids: found only with their product names (SPEC B.1), never written
    FakeRig r("disc-legacy");
    r.transport.devices = {fakeDevice(0x0C60, 0x0006, 0x0100, loc)};
    r.transport.devices[0].productName = "Symphony I/O : Symphony";
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 1));
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "legacy product id"));
    CHECK(r.nothingTouched());
    FakeRig u("disc-legacy-update");
    u.transport.devices = r.transport.devices;
    f = u.eng().update(true);
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "legacy product id"));
    CHECK(u.nothingTouched());
    FakeRig n("disc-legacy-name");
    n.transport.devices = {fakeDevice(0x0C60, 0x0006, 0x0100, loc)};
    n.transport.devices[0].productName = "Duet";
    f = n.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Discovery);
    CHECK(n.nothingTouched());
  }
  {  // another program holds the unit exclusively: reported, never seized, not retried
    FakeRig r("disc-exclusive");
    r.transport.devices = {fakeDevice(0x0C60, 0x000D, 0x1648, loc)};
    r.transport.openResult = Io::ExclusiveAccess;
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "does not take it over"));
    CHECK_EQ(r.transport.opens, 1);
    CHECK_EQ(r.transport.requests, 0);
  }
  {  // open fails otherwise: five tries (A:480-572), then stop
    FakeRig r("disc-open-fails");
    r.transport.devices = {fakeDevice(0x0C60, 0x000D, 0x1648, loc)};
    r.transport.openResult = Io::HostError;
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::AppRead);
    CHECK_EQ(r.transport.opens, 5);
    CHECK_EQ(r.transport.requests, 0);
  }
}

// ---------------------------------------------------------------------- plan

TEST(plan_reports_the_decisions_and_writes_nothing) {
  Rig r(ownerUnit(), "plan");
  FlowResult f = r.eng().plan(false);
  CHECK(f.ok);
  CHECK(f.summary == "Press Update to Proceed.");
  CHECK_EQ(f.sections.size(), 8);
  CHECK(f.decision.xmos == Mark::No && f.decision.main == Mark::No && f.decision.module[0].mark == Mark::No &&
        f.decision.module[1].mark == Mark::Yes);
  CHECK(f.sections.size() == 8 && f.sections[7].file == "optionfpga_ad16.bin" && has(f.sections[7].note, "Yes"));
    std::vector<Rq> want = specReads(0x000D, true, true, true);
  want.push_back(rq(0x0C60, 0x000D, 0x40, 0x33, 0, 0, 1, Bytes{0x00}));
  CHECK(sameRequests(traceOf(*r.unit), want, "plan"));
  CHECK(nothingWritten(r));
  Rig c(currentUnit(1), "plan-current");
  f = c.eng().plan(false);
  CHECK(f.ok && f.summary == "All Firmware Up to Date.");
  Rig u(currentUnit(0), "plan-update-mode");
  f = u.eng().plan(false);
  CHECK(f.ok && f.decision.xmos == Mark::Yes);
  CHECK_EQ(u.unit->trace().size(), 0);  // nothing is readable there; nothing is sent
}

// ----------------------------------------------------------------------- log

namespace {

// Before every request reaches the unit, the log on disk must already end
// with that request's unfinished line (SPEC R4; flushed per line).
class PeekTransport : public SimTransport {
 public:
  PeekTransport(symsim::Unit& unit, std::string logPath) : SimTransport(unit), path_(std::move(logPath)) {}
  unsigned checked = 0, bad = 0;
  Transfer control(const Setup& s, const Bytes& out, uint32_t a, uint32_t b) override {
    peek(setupBytes(s));
    return SimTransport::control(s, out, a, b);
  }

 private:
  void peek(const std::string& setupText) {
    std::ifstream f(path_, std::ios::binary);
    f.seekg(0, std::ios::end);
    long long size = f.tellg();
    long long from = size > 600 ? size - 600 : 0;
    f.seekg(from);
    std::string tail((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    size_t nl = tail.rfind('\n');
    std::string last = nl == std::string::npos ? tail : tail.substr(nl + 1);
    checked++;
    bool ok = last.size() > 2 && last[0] == 'R' && last[1] == ' ' && has(last, setupText) && has(last, "->") &&
              !has(last, "dur=");
    if (!ok) {
      if (bad < 3) std::printf("    log tail before request %s: [%s]\n", setupText.c_str(), last.c_str());
      bad++;
    }
  }
  std::string path_;
};

}  // namespace

TEST(log_every_request_is_on_disk_before_it_is_sent) {
  Rig r(ownerUnit(), "log-peek");
  PeekTransport* peek = new PeekTransport(*r.unit, r.logPath);
  r.transport.reset(peek);
  FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
  CHECK(f.ok);
  CHECK_EQ(peek->checked, r.unit->trace().size());
  CHECK(peek->checked > 3900);
  CHECK_EQ(peek->bad, 0);
}

TEST(log_alone_reconstructs_the_trace) {
  Rig r(ownerUnit(), "log-trace");
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(f.ok);
  ParsedLog p;
  std::string e;
  CHECK(parseLog(r.logPath, p, e));
  const std::vector<symsim::TraceEntry>& tr = r.unit->trace();
  CHECK_EQ(p.requests.size(), tr.size());
  size_t differences = 0;
  uint64_t lastT = 0;
  for (size_t i = 0; i < p.requests.size() && i < tr.size(); i++) {
    const LoggedRequest& l = p.requests[i];
    const symsim::TraceEntry& t = tr[i];
    const symsim::Request& q = t.request;
    bool same = l.complete && l.seq == i + 1 && l.vid == t.vid && l.pid == t.pid && l.setup.bmRequestType == q.bmRequestType &&
                l.setup.bRequest == q.bRequest && l.setup.wValue == q.wValue && l.setup.wIndex == q.wIndex &&
                l.setup.wLength == q.wLength && l.noDataMs == q.timeoutMs && l.completionMs == q.timeoutMs &&
                l.tUs == t.startUs && l.tUs >= lastT && l.durationUs == t.endUs - t.startUs &&
                (l.result == "OK") == (t.reply.result == symsim::Result::Ok) && l.transferred == t.reply.bytesTransferred;
    if (q.bmRequestType & 0x80) same = same && l.out.empty() && l.in == t.reply.data;
    else same = same && l.out == q.data && l.in.empty();
    lastT = l.tUs;
    if (!same && differences++ < 3) std::printf("    log request %zu differs from the simulator's record\n", i + 1);
  }
  CHECK_EQ(differences, 0);
  // Header: tool version and arguments. One line per decision, wait, state change; snapshots before and after.
  CHECK(p.header.size() >= 2 && p.header[0].first == "tool" && p.header[0].second == kToolVersion && p.header[1].first == "arguments");
  CHECK(p.lines.size() > 0 && p.lines[0] == "symfw-log 1");
  CHECK(p.count('D') >= 3);
  CHECK(p.count('W') >= 6);
  CHECK(p.count('S') >= 8);
  CHECK(p.count('P') >= 3);  // unit reports: before, before entering update mode, after
  CHECK_EQ(p.count('E'), 0);
  CHECK(p.count('A') >= 5);  // open, close, re-enumerate
  auto lineWith = [&](char kind, const std::string& text) {
    for (const std::string& l : p.lines)
      if (!l.empty() && l[0] == kind && has(l, text)) return true;
    return false;
  };
  CHECK(lineWith('D', "write optionfpga_ad16.bin to the secondary module flash"));
  CHECK(lineWith('D', "image family: normal"));
  CHECK(lineWith('A', "USBDeviceReEnumerate (once, D7) -> OK"));
  CHECK(lineWith('P', "before entering update mode"));
  CHECK(lineWith('S', "image type 3"));
  CHECK(lineWith('S', "bootloader state 02 (dfuIDLE)"));
  CHECK(lineWith('N', "B.8 V2/V3: optionfpga_ad16.bin: verified"));
}

TEST(log_of_a_stopped_run_has_the_failed_request_and_the_three_sentences) {
  Rig r(ownerUnit(), "log-stop");
  FaultRule d = fault(Mode::Update, 0x21, 0x01, Act::Timeout);
  d.wValue = 7;
  r.unit->addFault(d);
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok);
  ParsedLog p;
  std::string e;
  CHECK(parseLog(r.logPath, p, e));
  CHECK_EQ(p.requests.size(), r.unit->trace().size());
  CHECK(!p.requests.empty() && p.requests.back().result == "TIMEOUT" && p.requests.back().setup.wValue == 7 &&
        p.requests.back().durationUs == 10000000);
  CHECK_EQ(p.count('E'), 1);
  bool found = false;
  for (const std::string& l : p.lines)
    if (!l.empty() && l[0] == 'E') found = has(l, f.stop.what) && has(l, f.stop.condition) && has(l, f.stop.next);
  CHECK(found);
  // The E line is after the last request line, and nothing was sent after it.
  size_t lastR = 0, eLine = 0;
  for (size_t i = 0; i < p.lines.size(); i++) {
    if (!p.lines[i].empty() && p.lines[i][0] == 'R') lastR = i;
    if (!p.lines[i].empty() && p.lines[i][0] == 'E') eLine = i;
  }
  CHECK(eLine > lastR);
}

// ------------------------------------------------------- the command-line tool
// build/symfw-nohw only: the binary without the real transport and without
// IOKit. build/symfw is never run.

namespace {

struct CliRun {
  int status = -1;
  std::string out;
  std::vector<std::string> lines;
};
std::string shq(const std::string& s) { return "'" + s + "'"; }
CliRun cli(const std::string& args) {
  CliRun r;
  std::string cmd = "env -u SYMFW_IMAGES SYMFW_LOG_DIR=build/engine/tmp build/symfw-nohw " + args + " 2>&1";
  FILE* p = ::popen(cmd.c_str(), "r");
  if (!p) return r;
  char buf[4096];
  size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) r.out.append(buf, n);
  int st = ::pclose(p);
  r.status = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
  std::istringstream is(r.out);
  std::string line;
  while (std::getline(is, line)) r.lines.push_back(line);
  return r;
}
bool exists(const std::string& path) {
  struct stat st;
  return ::stat(path.c_str(), &st) == 0;
}
std::string slurp(const std::string& path) {
  std::ifstream f(path);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}
std::string writeConfig(const std::string& name, const std::string& text) {
  std::string path = std::string(kTmp) + "/" + name + ".cfg";
  std::ofstream f(path);
  f << text;
  return path;
}

}  // namespace

TEST(cli_refuses_the_real_transport_and_unguarded_writes) {
  CHECK(exists("build/symfw-nohw"));
  std::string log = std::string(kTmp) + "/cli-refused.log";
  ::unlink(log.c_str());
  // --transport real without the approval flag: refused before a log is even created.
  for (const char* sub : {"observe", "read", "enter-leave", "arm-leave", "plan", "update --confirm-update",
                          "flash --target slot2 --confirm-target slot2 --accept-one-way-write", "leave"}) {
    CliRun r = cli(std::string(sub) + " --transport real --log " + log);
    CHECK_EQ(r.status, 2);
    CHECK(has(r.out, "refused:") && has(r.out, "--i-have-owner-approval"));
    CHECK(!has(r.out, "log:"));
  }
  CHECK(!exists(log));
  // With the flag, this test binary still has no real transport in it.
  CliRun n = cli("observe --transport real --i-have-owner-approval --log " + log);
  CHECK_EQ(n.status, 2);
  CHECK(has(n.out, "built without the real transport"));
  // No transport named.
  CHECK_EQ(cli("read").status, 2);
  // Guard flags, on the simulator.
  std::string sim = " --transport sim --images " + shq(imageDir()) + " --log " + log;
  struct { const char* args; const char* text; } guarded[] = {
      {"flash --target slot2", "--confirm-target slot2"},
      {"flash --target slot2 --confirm-target slot1 --accept-one-way-write", "--confirm-target slot2"},
      {"flash --target slot2 --confirm-target slot2", "--accept-one-way-write"},
      {"flash --target slot1 --confirm-target slot1", "--accept-one-way-write"},
      {"flash --target main", "--confirm-target main"},
      {"flash --target xmos:hd", "--confirm-target xmos:hd"},
      {"flash --target xmos:bogus --confirm-target xmos:bogus", "flash needs --target"},
      {"flash", "flash needs --target"},
      {"flash --target main --confirm-target main --recovery", "--recovery"},
      {"update", "--confirm-update"},
      {"update --force", "--confirm-update"},
      {"start-image --id 2", "--confirm-start-image"},
      {"start-image --id 7 --confirm-start-image", "--id 1..4"}};
  ::unlink(log.c_str());
  for (auto& g : guarded) {
    CliRun r = cli(std::string(g.args) + sim);
    CHECK_EQ(r.status, 2);
    if (!has(r.out, g.text)) std::printf("    [%s] -> %s", g.args, r.out.c_str());
    CHECK(has(r.out, "refused:") && has(r.out, g.text));
  }
  CHECK(!exists(log));  // refused before anything was created or touched
  CHECK_EQ(cli("bogus --transport sim").status, 2);
  CHECK_EQ(cli("read --transport sim --no-such-option").status, 2);
}

TEST(cli_dry_run_prints_the_requests_and_sends_nothing) {
  std::string log = std::string(kTmp) + "/cli-dry.log";
  std::string report = std::string(kTmp) + "/cli-dry-report.txt";
  ::unlink(report.c_str());
  // Even a dry run is refused for --transport real without the approval flag.
  CliRun r = cli("flash --target slot2 --dry-run --transport real --log " + log);
  CHECK(r.status == 2 && has(r.out, "--i-have-owner-approval"));
  // Dry run needs no guard flags and opens nothing.
  r = cli("flash --target slot2 --image optionfpga_ad16.bin --dry-run --transport sim --images " + shq(imageDir()) +
          " --log " + log + " --sim-report " + report);
  CHECK_EQ(r.status, 0);
  CHECK(!r.lines.empty() && r.lines[0] == "log: " + log);
  CHECK(has(r.out, "nothing is opened and nothing is sent"));
  CHECK(has(r.out, "optionfpga_ad16.bin passes sha256, size and structure checks"));
  // SPEC B.4 / B.5 numbers for this file: type 3; 5337 full blocks, 50-byte block 5337 (0x14D9), zero-length 5338 (0x14DA).
  CHECK(has(r.out, "FFFF:FFFE  40 F4 03 00 00 00 00 00"));
  CHECK(has(r.out, "FFFF:FFFE  21 00 00 00 00 00 00 00"));
  CHECK(has(r.out, "FFFF:FFFE  21 01 D9 14 00 00 32 00"));
  CHECK(has(r.out, "FFFF:FFFE  21 01 DA 14 00 00 00 00"));
  CHECK(has(r.out, "for n = 1 .. 5336"));
  CHECK(!has(r.out, "40 F3"));
  CHECK(!exists(report));
  ParsedLog p;
  std::string e;
  CHECK(parseLog(log, p, e));
  CHECK_EQ(p.requests.size(), 0);
  // XMOS HD: no image type; 1952 blocks, zero-length 1953 (0x07A1); end id 3.
  r = cli("flash --target xmos:hd --dry-run --transport sim --log " + log);
  CHECK_EQ(r.status, 0);
  CHECK(!has(r.out, "40 F4"));
  CHECK(has(r.out, "FFFF:FFFE  21 01 A1 07 00 00 00 00"));
  CHECK(has(r.out, "FFFF:FFFE  40 F3 03 00 00 00 00 00"));
  CHECK(has(r.out, "FFFF:FFFE  40 F5 00 00 00 00 00 00"));
  // Ethernet: end id 1 (SPEC A.5).
  r = cli("flash --target xmos:ethernet --dry-run --transport sim --log " + log);
  CHECK(r.status == 0 && has(r.out, "FFFF:FFFE  40 F3 01 00 00 00 00 00") && has(r.out, "21 01 CD 07 00 00 00 00"));
  for (const char* sub : {"observe", "read", "enter-leave", "arm-leave", "plan", "update", "leave", "start-image --id 2"}) {
    r = cli(std::string(sub) + " --dry-run --transport sim --log " + log);
    CHECK_EQ(r.status, 0);
    CHECK(!r.lines.empty() && r.lines[0] == "log: " + log);
    CHECK(has(r.out, "nothing is opened and nothing is sent"));
  }
  // A dry run with a wrong image file is refused.
  std::string dir = linksWith("cli-wrong", "optionfpga_ad16.bin", "optionfpga_da16.bin");
  r = cli("flash --target slot2 --image optionfpga_ad16.bin --dry-run --transport sim --images " + shq(dir) + " --log " + log);
  CHECK(r.status == 2 && has(r.out, "sha256"));
}

TEST(cli_flash_on_the_simulator_prints_log_path_first_and_verifies) {
  std::string cfg = writeConfig("cli-owner", "# the owner's unit\nslot1 = analogaes:3:optionfpga_p3.bin\nslot2 = ad16:1:synthetic:6\n");
  std::string log = std::string(kTmp) + "/cli-flash.log";
  std::string report = std::string(kTmp) + "/cli-flash-report.txt";
  std::string common = " --transport sim --sim-config " + cfg + " --images " + shq(imageDir());
  CliRun r = cli("flash --target slot2 --confirm-target slot2 --accept-one-way-write" + common + " --log " + log + " --sim-report " + report);
  CHECK_EQ(r.status, 0);
  CHECK(!r.lines.empty() && r.lines[0] == "log: " + log);
  CHECK(has(r.out, "Updating SecondaryIO FPGA... optionfpga_ad16.bin -> verified"));
  CHECK(has(r.out, "result: Verified: optionfpga_ad16.bin on the secondary module flash."));
  std::string rep = slurp(report);
  CHECK(has(rep, "slot2_fpga_version: 0F") && has(rep, "main_block_erases: 0") && has(rep, "slot1_block_erases: 0") &&
        has(rep, "slot2_block_erases: 128") && has(rep, "factory_intact: 1") && has(rep, "pid: 000D"));
  ParsedLog p;
  std::string e;
  CHECK(parseLog(log, p, e));
  // 12 reads + 2 unique-id reads + enter + 7 arm + 2 x 5339 download + 2 end + 11 reads + 2 unique-id reads.
  CHECK_EQ(p.requests.size(), 12 + 2 + 1 + 7 + 2 * 5339 + 2 + 11 + 2);
  bool args = false;
  for (auto& h : p.header)
    if (h.first == "arguments") args = has(h.second, "flash --target slot2 --confirm-target slot2 --accept-one-way-write");
  CHECK(args);

  // read, plan and observe through the tool.
  r = cli("read" + common + " --log " + log);
  CHECK(r.status == 0 && has(r.out, "result: Read:"));
  r = cli("plan" + common + " --log " + log);
  CHECK(r.status == 0 && has(r.out, "Press Update to Proceed.") && has(r.out, "optionfpga_ad16.bin"));
  r = cli("observe" + common + " --log " + log);
  CHECK(r.status == 0 && has(r.out, "device: 0C60:000D") && has(r.out, "no request was sent"));
  r = cli("update --confirm-update" + common + " --log " + log + " --sim-report " + report);
  CHECK_EQ(r.status, 0);
  CHECK(has(r.out, "100 %  Update Complete!!") && has(r.out, "Every section written was verified"));
  CHECK(has(slurp(report), "slot2_fpga_version: 0F"));

  // A stopped run: exit status 1 and the three sentences.
  std::string bad = writeConfig("cli-fault", "slot1 = analogaes:3:optionfpga_p3.bin\nslot2 = ad16:1:synthetic:6\n"
                                             "fault = mode=update type=40 request=f4 action=fail\n");
  r = cli("flash --target slot2 --confirm-target slot2 --accept-one-way-write --transport sim --sim-config " + bad +
          " --images " + shq(imageDir()) + " --log " + log + " --sim-report " + report);
  CHECK_EQ(r.status, 1);
  CHECK(!r.lines.empty() && r.lines[0] == "log: " + log);
  CHECK(has(r.out, "STOPPED") && has(r.out, "  what: ") && has(r.out, "  unit: ") && has(r.out, "  next: "));
  CHECK(has(r.out, "was not confirmed"));
  rep = slurp(report);
  CHECK(has(rep, "slot2_block_erases: 0") && has(rep, "slot2_page_programs: 0") && has(rep, "slot2_fpga_version: 06") &&
        has(rep, "xmos_sector_erases: ") && has(rep, "factory_intact: 1"));
  // The simulator needs the image folder; without it the tool refuses.
  r = cli("read --transport sim --sim-config " + cfg + " --log " + log);
  CHECK(r.status == 2 && has(r.out, "--images"));
}

// ------------------------------------------------- composite flow stops (R5)

TEST(update_stops_at_the_first_failed_section_and_runs_no_later_section) {
  // Force Updates from HD mode (SPEC A.5: Symphony, Standalone, USB Audio, Ethernet, HD, then main FPGA).
  // Block 50 of the second image fails.
  Rig r(currentUnit(3), "force-stop");
  FaultRule d = fault(Mode::Update, 0x21, 0x01, Act::Fail, false, 2);
  d.wValue = 50;
  r.unit->addFault(d);
  FlowResult f = r.eng().update(true);
  CHECK(!f.ok && f.stop.where == Where::MidDownload);
  CHECK(has(f.stop.what, "Block 50 of 2040"));  // SymphonyIOStandaloneUpgrade.bin, SPEC B.5
  CHECK(threeSentences(f.stop));
  CHECK(has(f.stop.condition, "header id 2") && has(f.stop.condition, "factory image are intact"));
  // One section completed and was verified; nothing was started after the failure.
  CHECK_EQ(f.sections.size(), 1);
  CHECK(f.sections.size() == 1 && f.sections[0].file == "SymphonyIOUpgrade.bin" &&
        f.sections[0].outcome == SectionResult::Outcome::Verified);
  const symsim::Unit& u = *r.unit;
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF3), 1);
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF4), 0);
  CHECK_EQ(countRequests(u, 0x0C60, 0x40, 0xF1), 2);
  const symsim::TraceEntry& last = u.trace().back();
  CHECK(last.vid == 0xFFFF && last.request.bmRequestType == 0x21 && last.request.bRequest == 1 && last.request.wValue == 50);
  // The image of the mode the unit was in (written last) is still there, as are the factory image and the FPGA flashes.
  CHECK(bootHolds(u, file("SymphonyIOHDUpgrade.bin")));
  CHECK(u.bootFlash().factoryIntact());
  CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga) &&
        fpgaUntouched(r, symsim::FlashId::Slot2Fpga));
  CHECK(auditClean(u));
  // SPEC E.3: after a power cycle the unit starts, and the update can be run again to the end.
  r.unit->powerCycle();
  r.unit->advanceMs(15000);
  CHECK(r.unit->identity().present);
  FlowResult again = r.eng().update(true);
  CHECK(again.ok);
  printStop(again);
  CHECK(bootHolds(u, file("SymphonyIOStandaloneUpgrade.bin")));
  CHECK(auditClean(u));
}

TEST(a_module_image_is_never_accepted_for_the_other_slot_or_another_flash) {
  // The owner's unit: slot 1 takes optionfpga_p3.bin, slot 2 optionfpga_ad16.bin.
  struct { Target target; const char* image; } wrong[] = {
      {Target::Slot1, "optionfpga_ad16.bin"}, {Target::Slot2, "optionfpga_p3.bin"}, {Target::Slot2, "optionfpga_p2.bin"},
      {Target::MainFpga, "optionfpga_p3.bin"}, {Target::MainFpga, "optionfpga_ad16.bin"},
      {Target::Slot1, "symphonyiomainfpga.bin"}, {Target::Slot1, "SafeFPGAoptionfpga_p3.bin"},
      {Target::MainFpga, "SafeFPGAsymphonyiomainfpga.bin"}, {Target::Xmos, "optionfpga_ad16.bin"},
      {Target::Slot2, "SymphonyIOHDUpgrade.bin"}};
  for (auto& w : wrong) {
    Rig r(ownerUnit(), "wrong-flash");
    FlashRequest q = flashOf(w.target, w.target == Target::Xmos ? 3 : 0);
    q.explicitImage = w.image;
    FlowResult f = r.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK_EQ(updateModeOnly(traceOf(*r.unit)).size(), 0);
    CHECK(nothingWritten(r));
  }
  // The recovery flag does not open that door either: another board's image, or a main FPGA image.
  for (const char* image : {"optionfpga_p3.bin", "optionfpga_da16.bin", "symphonyiomainfpga.bin", "SymphonyIOUpgrade.bin"}) {
    Rig r(ownerUnit(), "wrong-flash-recovery");
    FlashRequest q = flashOf(Target::Slot2);
    q.recovery = q.haveRecorded = true;
    q.recordedType = 4;
    q.recordedRev = 1;
    q.recordedStatus = 0xB4;
    q.recordedVersion = 0x06;
    q.explicitImage = image;
    FlowResult f = r.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK(nothingWritten(r));
  }
  {  // recorded 512-byte pages: the normal file is refused even with the flag
    Rig r(ownerUnit(), "wrong-family-recovery");
    FlashRequest q = flashOf(Target::Slot2);
    q.recovery = q.haveRecorded = true;
    q.recordedType = 4;
    q.recordedRev = 1;
    q.recordedStatus = 0xB5;
    q.recordedVersion = 0x06;
    q.explicitImage = "optionfpga_ad16.bin";
    FlowResult f = r.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "512-byte pages"));
    CHECK(nothingWritten(r));
    q.recordedStatus = 0x00;  // not a plausible status
    Rig s(ownerUnit(), "wrong-status-recovery");
    f = s.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "not a plausible status"));
    CHECK(nothingWritten(s));
  }
}
