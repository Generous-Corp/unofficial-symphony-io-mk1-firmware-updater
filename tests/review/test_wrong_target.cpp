// Final review, lens "wrong target": tests that demonstrate defects found by
// the review (reports/review-wrong-target.md). The first test is a control
// that passes; the others FAIL against the engine as reviewed, and are meant
// to: each states what SPEC requires and shows the engine doing otherwise.
//
// Expectations come from SPEC, not from the engine's output:
//   A.6 / D11  "an update applies to the selected unit only"; "this app keys
//              everything by location ID".
//   B.8 V1     the unit that returns is the one "at the unit's location".
//   E.4        a module image is chosen by board type and hardware revision;
//              the recovery flag exists for values that "may no longer be
//              readable" after a failed write.
//
// Nothing here, or in anything it links, can reach a USB device (make
// review-link-check).
#include <sys/stat.h>

#include <cstdio>
#include <exception>

#include "two_units.hpp"

using namespace es;
using namespace symfw;

namespace {

const uint32_t kLocationB = 0x01140000;

void showRun(const char* what, const FlowResult& f) {
  if (f.ok) std::printf("    %s: completed: %s\n", what, f.summary.c_str());
  else std::printf("    %s: stopped (%s): %s\n", what, toString(f.stop.where), f.stop.text().c_str());
}

struct Pair {
  std::unique_ptr<symsim::Unit> a, b;
  std::unique_ptr<wt::TwoUnits> transport;
  symref::FlashSnapshot beforeA, beforeB;
  Log log;
  ImageStore images;
  EngineOptions options;
  std::unique_ptr<Engine> engine;
  Pair(const symsim::UnitConfig& ca, symsim::UnitConfig cb, const std::string& name, uint32_t settleA = 0)
      : images(imageDir()) {
    ::mkdir("build", 0755);
    ::mkdir("build/review", 0755);
    cb.location = kLocationB;
    a.reset(new symsim::Unit(ca));
    b.reset(new symsim::Unit(cb));
    if (settleA) a->advanceMs(settleA);
    transport.reset(new wt::TwoUnits(*a, *b));
    beforeA = symref::snapshot(*a);
    beforeB = symref::snapshot(*b);
    log.open("build/review/" + name + ".log");
    options.location = ca.location;  // the person names unit A
    engine.reset(new Engine(*transport, log, images, options));
  }
  bool slot2OfAHolds(const Bytes& image) const {
    symref::FlashSnapshot now = symref::snapshot(*a);
    return now.fpga[2].size() >= image.size() && std::equal(image.begin(), image.end(), now.fpga[2].begin());
  }
};

// Unit A with a main FPGA image older than the list (version 72): a plain
// Update writes its main FPGA and its slot 2 module (AD16, version 6).
symsim::UnitConfig unitWithOldMain() {
  symsim::UnitConfig c = ownerUnit();
  c.mainFpga.image = symsim::makeFpgaImage(594450, 0x77);
  c.registry.addFpga(c.mainFpga.image, symsim::FpgaKind::Main, 0x72, "synthetic main FPGA image, version 72");
  return c;
}

}  // namespace

// Control: the rig itself. Two units attached, A named, nothing unusual: the
// run completes on A and B never receives a request.
TEST(control_two_units_update_touches_only_the_selected_unit) {
  Pair p(unitWithOldMain(), ownerUnit(), "wt-control");
  FlowResult f = p.engine->update(false);
  if (!f.ok) showRun("control", f);
  CHECK(f.ok);
  CHECK(p.slot2OfAHolds(file("optionfpga_ad16.bin")));
  CHECK(wt::touched(*p.a, p.beforeA).main && wt::touched(*p.a, p.beforeA).slot2);
  CHECK_EQ(p.b->trace().size(), 0);
  CHECK(!wt::touched(*p.b, p.beforeB).any());
}

// No request fails in this test. Unit A takes 15 s to appear after a restart
// (SPEC B.8 V1 allows up to 90 s; nothing on hardware says it is under 12 s).
// After A's main FPGA section the engine waits 12 s, sees one unit listed,
// the OTHER one, and goes on with it.
TEST(two_units_a_slow_return_never_moves_the_run_to_the_unit_that_was_not_selected) {
  symsim::UnitConfig ca = unitWithOldMain();
  ca.timing.resetToEnumerateAppMs = 15000;
  Pair p(ca, ownerUnit(), "wt-slow-return", 20000);
  FlowResult f = p.engine->update(false);
  showRun("update --location A", f);
  wt::Touched b = wt::touched(*p.b, p.beforeB);
  std::printf("    unit B (never selected): %zu requests received; flashes changed: main %d, slot 1 %d, slot 2 %d, XMOS %d\n",
              p.b->trace().size(), b.main, b.slot1, b.slot2, b.boot);
  // SPEC A.6 / D11: nothing is ever sent to a unit that was not selected.
  CHECK_EQ(p.b->trace().size(), 0);
  CHECK(!b.any());
  // A run reported as complete and verified wrote A's slot 2.
  CHECK(!f.ok || p.slot2OfAHolds(file("optionfpga_ad16.bin")));
}

// One fault: unit A loses power as it restarts after its module write. Unit B
// (already updated, as when two units are done one after the other) is still
// attached. The engine must not read B and call A verified.
TEST(two_units_power_loss_on_the_selected_unit_is_not_verified_from_the_other_unit) {
  symsim::UnitConfig cb = ownerUnit();
  cb.slot[1].flash.image = file("optionfpga_ad16.bin");
  Pair p(ownerUnit(), cb, "wt-power-loss");
  p.a->addFault(fault(symsim::Mode::Update, 0x40, 0xF0, symsim::FaultRule::Action::Vanish, true));
  FlowResult f = p.engine->flash(flashOf(Target::Slot2));
  showRun("flash slot2 --location A", f);
  std::printf("    unit A is %s; unit B received %zu requests\n", p.a->identity().present ? "on the bus" : "not on the bus",
              p.b->trace().size());
  CHECK(!p.a->identity().present);  // the fault did what the test says
  CHECK(!f.ok);                      // a unit that is not on the bus is not "Verified"
  CHECK(!f.fullyVerified);
  CHECK_EQ(p.b->trace().size(), 0);
}

// One fault: unit A loses power at the restart after the last XMOS image of
// Force Updates. The engine goes on with the FPGA sections on unit B.
TEST(two_units_force_update_never_writes_the_fpga_flashes_of_the_other_unit) {
  Pair p(ownerUnit(), ownerUnit(), "wt-force");
  p.a->addFault(fault(symsim::Mode::Update, 0x40, 0xF0, symsim::FaultRule::Action::Vanish, true, 5));
  FlowResult f = p.engine->update(true);
  showRun("update --force --location A", f);
  wt::Touched b = wt::touched(*p.b, p.beforeB);
  std::printf("    unit B (never selected): %zu requests received; flashes changed: main %d, slot 1 %d, slot 2 %d, XMOS %d\n",
              p.b->trace().size(), b.main, b.slot1, b.slot2, b.boot);
  CHECK(!p.a->identity().present);
  CHECK(!f.ok);
  CHECK_EQ(p.b->trace().size(), 0);
  CHECK(!b.any());
}

// The unit is healthy and reports slot 2 as an AD16 (board type 4). The
// recovery flag is given with values that say DA16 (type 5), for example the
// values of another unit or a typing error. The engine has the unit's own,
// readable answer and must not write another board's image over it.
TEST(recovery_values_that_contradict_a_board_type_the_unit_reports_are_refused) {
  Rig r(ownerUnit(), "wt-recovery");
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = q.haveRecorded = true;
  q.recordedType = 5;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_da16.bin";
  FlowResult f = r.eng().flash(q);
  showRun("flash slot2 --recovery --recorded type=5 --image optionfpga_da16.bin", f);
  CHECK_EQ(int(r.before.fpga[2].empty()), 0);
  CHECK(r.unit->config().slot[1].type == symsim::BoardType::AD16);  // what the unit is
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x21, 0x01), 0);
  CHECK(nothingWritten(r));
}

int main(int argc, char** argv) {
  ::mkdir("build", 0755);
  ::mkdir("build/engine", 0755);
  ::mkdir(es::kTmp, 0755);
  ::mkdir("build/review", 0755);
  if (!std::freopen("build/review/apogee-stderr.txt", "w", stderr)) return 2;
  if (es::imageDir().empty()) {
    std::printf("FAIL: Apogee's image folder was not found (set SYMFW_IMAGE_DIR)\n");
    return 1;
  }
  try {
    return t::runAll(argc > 1 ? argv[1] : nullptr);
  } catch (const std::exception& e) {
    std::printf("FAIL: %s\n", e.what());
    return 1;
  }
}
