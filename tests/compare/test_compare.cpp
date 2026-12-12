// Stage 4 (a), (b), (e): Apogee's host code and the engine, side by side.
//
// For every flow of cmp::allFlows():
//   (a) Apogee's code with interface objects present, and the engine, on
//       simulated units built from the same configuration. The request traces
//       are aligned and every difference must be matched to a SPEC deviation
//       number (or to X1 / X2, see common.hpp); the flashes, boot selector and
//       restore id must end byte-identical.
//   (b) Apogee's code with no interface object (current macOS) writes nothing;
//       the engine's run above wrote and verified.
//   (e) A second run of each side gives the same trace, request for request,
//       reply for reply, microsecond for microsecond.
//
// Expected section lists (which files, in which order) are written in
// common.hpp from SPEC A.3 to A.5 and section C, not taken from either run.
#include "DFU_functions.h"
#include "common.hpp"
#include "shim/iokit_shim.hpp"

using namespace symfw;
using namespace es;
using namespace cmp;

namespace {

bool sameEvents(const std::vector<Ev>& a, const std::vector<Ev>& b, const char* what) {
  if (a.size() != b.size()) {
    std::printf("    %s: %zu requests in the first run, %zu in the second\n", what, a.size(), b.size());
    return false;
  }
  for (size_t i = 0; i < a.size(); i++) {
    const Ev& x = a[i];
    const Ev& y = b[i];
    if (!(x.rq == y.rq) || x.timeoutMs != y.timeoutMs || x.startUs != y.startUs || x.endUs != y.endUs || x.result != y.result ||
        x.in != y.in) {
      std::printf("    %s: request %zu differs between two runs: %s\n", what, i, line(x).c_str());
      return false;
    }
  }
  return true;
}

size_t hostResets(const symref::FlowRun& run) {
  size_t n = 0;
  for (const symref::Call& c : run.calls)
    if (c.api == "USBDeviceReEnumerate" || c.api == "ResetDevice") n++;
  return n;
}

// True when the flash a section wrote starts with the file's bytes (FPGA), or
// holds the file as an image (XMOS).
bool holdsFile(const symsim::Unit& u, const std::string& name, int fpgaIndex) {
  Bytes image = file(name);
  if (image.empty()) return false;
  if (fpgaIndex < 0) return bootHolds(u, image);
  const symsim::FlashId ids[3] = {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga};
  return u.fpgaFlash(ids[fpgaIndex]).linear(0, image.size()) == image;
}

void compareFlow(const Flow& f) {
  Row row;
  row.flow = f.name;
  row.what = f.what;
  const bool startedInUpdate = f.unit.bootSelector == 0;

  // ---- (a) present mode against the engine
  symref::FlowRun theirs = runTheirs(f, true);
  row.theirOutcome = symref::toString(theirs.outcome);
  CHECK(theirs.outcome == symref::Outcome::Success);
  CHECK_EQ(theirs.mainThreadCallsDuringWorker, 0);
  Ours ours = runOurs(f, "a");
  CHECK(ours.result.ok);
  printStop(ours.result);

  std::vector<Ev> eo = eventsOf(*ours.rig->unit), et = eventsOf(*theirs.unit);
  row.ours = eo.size();
  row.theirs = et.size();
  Diff d = compareTraces(eo, et, startedInUpdate);
  for (size_t i = 0; i < d.unmatched.size() && i < 12; i++) std::printf("    UNMATCHED: %s\n", d.unmatched[i].c_str());
  if (d.unmatched.size() > 12) std::printf("    ... and %zu more unmatched differences\n", d.unmatched.size() - 12);
  CHECK(d.clean());
  CHECK_EQ(d.shorterIntervals, 0);
  for (const std::string& s : d.shorter) std::printf("    shorter interval than the original: %s\n", s.c_str());

  // Sections: the files SPEC A.3 to A.5 give for this unit, in order, on both sides.
  std::vector<std::string> theirFiles;
  for (const symref::Section& s : theirs.sections) {
    theirFiles.push_back(s.file);
    CHECK(s.passed && s.returnCode == 0);
  }
  CHECK(theirFiles == f.writes);
  CHECK(ours.wrote == f.writes);
  if (!(ours.wrote == f.writes)) {
    std::printf("    engine wrote:");
    for (const std::string& s : ours.wrote) std::printf(" %s", s.c_str());
    std::printf("\n");
  }
  row.sections = f.writes.size();

  // D7: host port calls that are not requests. The original makes five per
  // section: A:1347 USBDeviceReEnumerate; A:1354 ResetDevice(), which is
  // ResetDevice and USBDeviceReEnumerate (A:1010-1015); and ResetDevice()
  // again at the end (A:1241 or A:1253), two more calls. The engine makes one
  // (B.4 row 7).
  size_t theirResets = hostResets(theirs), ourResets = ours.rig->transport->reEnumerations;
  CHECK_EQ(ourResets, f.writes.size());
  CHECK_EQ(theirResets, 5 * f.writes.size());
  if (theirResets > ourResets) d.by["D7"] += theirResets - ourResets;

  // Every label used is a SPEC deviation that can change a clean trace, or X1 / X2.
  static const std::set<std::string> allowed = {"D2", "D3", "D5", "D6", "D7", "D8", "D14", "D15", "D16", "M4", "X1", "X2"};
  for (const auto& kv : d.by) CHECK(allowed.count(kv.first) == 1);
  // A clean run never repeats "enter update mode". Unique-id reads are the
  // engine's M4 identity check before leaving app mode.
  CHECK_EQ(d.by.count("D5"), 0);
  // D2: exactly the one request the original sends at launch to a unit in app mode.
  CHECK_EQ(d.by["D2"], startedInUpdate ? 0 : 1);
  // D6: two GETSTATE per section written.
  CHECK_EQ(d.by["D6"], 2 * f.writes.size());
  // D8: one running-image-id read per pass of version reads the engine makes
  // in app mode: one when the unit is selected and one after every section.
  // (For a unit found in update mode the first pass belongs to X2.) Where
  // each one sits is checked by the comparison rule itself.
  CHECK_EQ(d.by["D8"], f.writes.size() + (startedInUpdate ? 0 : 1));
  CHECK_EQ(d.by.count("X2"), startedInUpdate ? 1 : 0);
  row.by = d.by;
  row.unmatched = d.unmatched.size();

  // The unit ends the same: every flash byte, the boot selector, the restore id, the mode.
  symref::FlashSnapshot mine = symref::snapshot(*ours.rig->unit);
  bool fpgaEqual = true;
  for (int i = 0; i < 3; i++) fpgaEqual = fpgaEqual && mine.fpga[i] == theirs.after.fpga[i];
  CHECK(fpgaEqual);
  CHECK(mine.boot == theirs.after.boot);
  row.flashesEqual = fpgaEqual && mine.boot == theirs.after.boot;
  const symsim::BootFlash& bo = ours.rig->unit->bootFlash();
  const symsim::BootFlash& bt = theirs.unit->bootFlash();
  CHECK_EQ(bo.bootSelector(), bt.bootSelector());
  CHECK_EQ(bo.restoreId(), bt.restoreId());
  row.selectorEqual = bo.bootSelector() == bt.bootSelector() && bo.restoreId() == bt.restoreId();
  row.selector = bo.bootSelector();
  row.restore = bo.restoreId();
  CHECK(ours.rig->unit->mode() == symsim::Mode::App && theirs.unit->mode() == symsim::Mode::App);
  CHECK_EQ(ours.rig->unit->identity().pid, theirs.unit->identity().pid);
  row.pid = ours.rig->unit->identity().pid;
  // Independent of both runs: each written flash holds the shipped file, and
  // it is the flash the flow names (for a module: the slot given with the
  // flow, written from the unit's configuration). The simulator's erase and
  // program counters show that this run wrote it, and that it wrote no FPGA
  // flash the flow does not name; so a file that the other slot held all
  // along cannot satisfy the check.
  bool fpgaExpected[3] = {false, false, false};
  size_t moduleAt = 0;
  for (const std::string& name : f.writes) {
    const ImageSpec* spec = findImage(name);
    CHECK(spec != nullptr);
    if (!spec) continue;
    if (spec->kind == ImageKind::Xmos) {
      CHECK(holdsFile(*ours.rig->unit, name, -1));
    } else if (spec->kind == ImageKind::MainFpga) {
      CHECK(holdsFile(*ours.rig->unit, name, 0));
      fpgaExpected[0] = true;
    } else {
      CHECK(moduleAt < f.moduleSlots.size());
      if (moduleAt >= f.moduleSlots.size()) continue;
      int slot = f.moduleSlots[moduleAt++];
      CHECK(slot == 1 || slot == 2);
      CHECK(holdsFile(*ours.rig->unit, name, slot));
      fpgaExpected[slot] = true;
    }
  }
  CHECK_EQ(moduleAt, f.moduleSlots.size());
  {
    const symsim::FlashId ids[3] = {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga};
    for (int k = 0; k < 3; k++)
      for (const symsim::Unit* u : {ours.rig->unit.get(), theirs.unit.get()}) {
        const symsim::At45& flash = u->fpgaFlash(ids[k]);
        if (fpgaExpected[k]) {
          CHECK(flash.blockErases > 0 && flash.pagePrograms > 0);
        } else {
          CHECK_EQ(flash.blockErases, 0);
          CHECK_EQ(flash.pagePrograms, 0);
        }
      }
  }
  CHECK(auditClean(*ours.rig->unit));

  // ---- (b) no interface object: the original writes nothing, the engine wrote
  symref::FlowRun absent = runTheirs(f, false);
  row.theirAbsentOutcome = symref::toString(absent.outcome);
  row.theirsAbsent = absent.unit->trace().size();
  CHECK(absent.outcome == symref::Outcome::Success || absent.outcome == symref::Outcome::Stuck);
  size_t dnloads = 0, detaches = 0;
  for (const symsim::TraceEntry& t : absent.unit->trace()) {
    if (t.vid == 0xFFFF && t.request.bmRequestType == 0x21 && t.request.bRequest == 1) dnloads++;
    if (t.vid == 0xFFFF && t.request.bmRequestType == 0x21 && t.request.bRequest == 0) detaches++;
  }
  CHECK_EQ(dnloads, 0);
  CHECK_EQ(detaches, 0);
  bool untouched = std::equal(absent.after.boot.begin(), absent.after.boot.begin() + symsim::BootFlash::kBootPartitionSize,
                              absent.before.boot.begin());
  for (int i = 0; i < 3; i++) untouched = untouched && absent.after.fpga[i] == absent.before.fpga[i];
  CHECK(untouched);
  row.absentWroteNothing = untouched && dnloads == 0;
  CHECK(absent.unit->mode() == symsim::Mode::Update);
  // The engine, on the same unit, changed every flash the flow is meant to change.
  bool changed = false;
  symref::FlashSnapshot before = ours.rig->before;
  for (int i = 0; i < 3; i++) changed = changed || mine.fpga[i] != before.fpga[i];
  changed = changed || !std::equal(mine.boot.begin(), mine.boot.begin() + symsim::BootFlash::kBootPartitionSize, before.boot.begin());
  // A Force run rewrites identical bytes; there the erase and program counters show the write.
  uint64_t programs = ours.rig->unit->bootFlash().pagePrograms;
  for (symsim::FlashId id : {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga})
    programs += ours.rig->unit->fpgaFlash(id).pagePrograms;
  CHECK(changed || programs > 1000);
  bool allConfirmed = true;
  for (const SectionResult& s : ours.result.sections) {
    if (s.outcome == SectionResult::Outcome::Skipped) continue;
    bool ethernet = s.file == "EthernetFunctionalTestUpgrade.bin";
    allConfirmed = allConfirmed && (s.outcome == SectionResult::Outcome::Verified ||
                                    (ethernet && s.outcome == SectionResult::Outcome::SentUnconfirmable));
  }
  CHECK(allConfirmed);

  // ---- (e) determinism
  Ours again = runOurs(f, "e");
  bool detOurs = sameEvents(eo, eventsOf(*again.rig->unit), "engine");
  CHECK(detOurs);
  symref::FlowRun theirsAgain = runTheirs(f, true);
  bool detTheirs = sameEvents(et, eventsOf(*theirsAgain.unit), "original");
  CHECK(detTheirs);
  symref::FlashSnapshot second = symref::snapshot(*again.rig->unit);
  bool sameFlash = second.boot == mine.boot;
  for (int i = 0; i < 3; i++) sameFlash = sameFlash && second.fpga[i] == mine.fpga[i];
  CHECK(sameFlash);
  row.deterministic = detOurs && detTheirs && sameFlash;

  rows().push_back(row);
}

// One named test per flow.
std::vector<Flow>& flows() {
  static std::vector<Flow> f = allFlows();
  return f;
}
template <int N>
void flowTest() {
  if (size_t(N) < flows().size()) compareFlow(flows()[size_t(N)]);
}
typedef void (*Fn)();
template <int... I>
std::vector<Fn> table(std::integer_sequence<int, I...>) {
  return {&flowTest<I>...};
}

}  // namespace

namespace cmp {
// Called from main before the tests run: the flow list needs the image files.
void registerCompareTests() {
  static std::vector<std::string> names;
  std::vector<Fn> fns = table(std::make_integer_sequence<int, 64>());
  if (flows().size() > fns.size()) throw std::runtime_error("more flows than test slots");
  names.reserve(flows().size());
  for (size_t i = 0; i < flows().size(); i++) {
    names.push_back("compare_" + flows()[i].name);
    for (char& c : names.back())
      if (c == '-') c = '_';
    t::cases().push_back({names.back().c_str(), fns[i]});
  }
}
}  // namespace cmp

// The comparison itself must be able to fail: a trace with one request
// changed, added or removed is reported as unmatched.
TEST(compare_rules_reject_a_changed_trace) {
  Flow f = flows()[0];
  symref::FlowRun theirs = runTheirs(f, true);
  Ours ours = runOurs(f, "neg");
  std::vector<Ev> eo = eventsOf(*ours.rig->unit), et = eventsOf(*theirs.unit);
  CHECK(compareTraces(eo, et, false).clean());
  size_t firstDn = 0;
  for (size_t i = 0; i < eo.size(); i++)
    if (isDnload(eo[i])) {
      firstDn = i;
      break;
    }
  CHECK(firstDn > 0);
  {  // one data byte of one block
    std::vector<Ev> m = eo;
    m[firstDn + 200].rq.out[5] ^= 0x01;
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a block number
    std::vector<Ev> m = eo;
    m[firstDn + 200].rq.s[2] ^= 0x01;
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a block sent twice
    std::vector<Ev> m = eo;
    m.insert(m.begin() + long(firstDn) + 200, eo[firstDn + 200]);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a block left out
    std::vector<Ev> m = eo;
    m.erase(m.begin() + long(firstDn) + 200);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // the image-type request for the other slot
    std::vector<Ev> m = eo;
    bool done = false;
    for (Ev& e : m)
      if (isUpd(e) && is(e, 0x40, 0xF4)) {
        e.rq.s[2] = 2;
        done = true;
      }
    CHECK(done);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // an extra GETSTATE in the middle of the download
    std::vector<Ev> m = eo;
    Ev g = eo[firstDn - 1];
    CHECK(isGetState(g));
    m.insert(m.begin() + long(firstDn) + 200, g);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a second pass of version reads after the section (each request is a read; D14 must not absorb it)
    std::vector<Ev> m = eo;
    size_t a6 = 0;
    for (size_t i = m.size(); i-- > 0;)
      if (is(m[i], 0xC0, 0xA6)) {
        a6 = i;
        break;
      }
    CHECK(a6 > firstDn);
    size_t first = a6;
    while (first > 0 && isB2Read(m[first - 1])) first--;
    CHECK(a6 - first >= 4);
    std::vector<Ev> pass(m.begin() + long(first), m.begin() + long(a6) + 1);
    m.insert(m.begin() + long(a6) + 1, pass.begin(), pass.end());
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // one version read repeated after the section
    std::vector<Ev> m = eo;
    size_t a6 = 0;
    for (size_t i = m.size(); i-- > 0;)
      if (is(m[i], 0xC0, 0xA6)) {
        a6 = i;
        break;
      }
    m.insert(m.begin() + long(a6), m[a6 - 1]);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // one version read of the pass after the section left out
    std::vector<Ev> m = eo;
    size_t a6 = 0;
    for (size_t i = m.size(); i-- > 0;)
      if (is(m[i], 0xC0, 0xA6)) {
        a6 = i;
        break;
      }
    m.erase(m.begin() + long(a6) - 1);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // an update-mode 0xF1
    std::vector<Ev> m = eo;
    Ev x = eo[firstDn - 1];
    x.rq = upd(0x40, 0xF1, 0, 0);
    m.insert(m.begin() + long(firstDn), x);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // an app-mode write the original does not send
    std::vector<Ev> m = eo;
    Ev x = eo[1];
    x.rq = rq(0x0C60, 0x000D, 0x40, 0xA6, 2, 0, 0);
    m.insert(m.begin() + 2, x);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a second "enter update mode" from the engine
    std::vector<Ev> m = eo;
    size_t f1 = 0;
    for (size_t i = 0; i < eo.size(); i++)
      if (isApp(eo[i]) && is(eo[i], 0x40, 0xF1)) f1 = i;
    m.insert(m.begin() + long(f1), eo[f1]);
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a shorter timeout than the original's
    std::vector<Ev> m = eo;
    m[firstDn + 200].timeoutMs = 5000;
    CHECK(!compareTraces(m, et, false).clean());
  }
  {  // a shorter wait than the original's: the 7 s after DETACH
    std::vector<Ev> m = eo;
    size_t detach = 0;
    for (size_t i = 0; i < eo.size(); i++)
      if (isUpd(eo[i]) && is(eo[i], 0x21, 0x00)) detach = i;
    for (size_t i = detach + 1; i < m.size(); i++) {
      m[i].startUs -= 3000000;
      m[i].endUs -= 3000000;
    }
    Diff d = compareTraces(m, et, false);
    CHECK(d.shorterIntervals > 0);
  }
}

// (a) asks for every one of the shipped images. Each flow test above checks
// that both sides wrote exactly the files of its `writes` list; this test
// checks that those lists together are the image directory: every *.bin file
// there is written in at least one compared flow, and no flow names a file
// that is not there.
#include <dirent.h>
#include <set>
namespace {
TEST(compare_flows_write_every_shipped_image) {
  std::set<std::string> shipped, written;
  if (DIR* d = opendir(es::imageDir().c_str())) {
    while (dirent* e = readdir(d)) {
      std::string n = e->d_name;
      if (n.size() > 4 && n.compare(n.size() - 4, 4, ".bin") == 0) shipped.insert(n);
    }
    closedir(d);
  }
  for (const Flow& f : flows())
    for (const std::string& w : f.writes) written.insert(w);
  CHECK_EQ(shipped.size(), size_t(19));
  for (const std::string& s : shipped)
    if (!written.count(s)) {
      std::printf("    shipped image written in no compared flow: %s\n", s.c_str());
      CHECK(false);
    }
  for (const std::string& w : written)
    if (!shipped.count(w)) {
      std::printf("    flow names a file that is not shipped: %s\n", w.c_str());
      CHECK(false);
    }
  CHECK_EQ(written.size(), shipped.size());
}
}  // namespace

// SPEC A.3 item 5: board types 2 (AnalogAES) and 3 (Optical) take
// optionfpga_p2 with hardware revision 7 and optionfpga_p3 with any other.
// All four combinations are written in a compared flow, in each slot, normal
// and Safe.
namespace {
TEST(compare_flows_cover_both_revisions_of_both_8x8_boards) {
  std::map<std::string, size_t> seen;  // "type/rev7?/file" -> flows
  for (const Flow& f : flows()) {
    size_t at = 0;
    for (const std::string& w : f.writes) {
      const ImageSpec* spec = findImage(w);
      if (!spec || spec->kind != ImageKind::Module) continue;
      if (at >= f.moduleBoards.size()) break;
      std::pair<int, int> b = f.moduleBoards[at++];
      if (b.first != 2 && b.first != 3) continue;
      seen[std::to_string(b.first) + (b.second == 7 ? "/7/" : "/other/") + w]++;
    }
  }
  for (int type : {2, 3})
    for (const char* family : {"", "SafeFPGA"}) {
      CHECK(seen[std::to_string(type) + "/7/" + family + "optionfpga_p2.bin"] >= 2);
      CHECK(seen[std::to_string(type) + "/other/" + family + "optionfpga_p3.bin"] >= 2);
      // and never the other way round
      CHECK_EQ(seen.count(std::to_string(type) + "/7/" + family + "optionfpga_p3.bin"), 0);
      CHECK_EQ(seen.count(std::to_string(type) + "/other/" + family + "optionfpga_p2.bin"), 0);
    }
}

// --------------------------------------------------------------- start image
//
// The engine's "start image <id>" (SPEC B.7, B.9) against its counterpart in
// Apogee's code, DFUClass::SymphonyIOSetImage (DFUF:416-480; A:1257-1327),
// which the shipped window never calls and which is therefore driven directly
// through ref/, as stage 2 does.
//
// Expected, from the source and the SPEC tables, not from either run:
//   original   40 F1 to the app-mode device (S:209-250), sleep 12 s
//              (DFUF:441), SET_CONFIGURATION (A:628 from SupportsDFU), 40 F3
//              <id>, 40 F2, 40 F0 (A:1257-1327). Nothing else.
//   engine     SPEC B.9 "Start image": B.3 (whose row 2 needs the reads of
//              B.2 first), B.4 rows 1 to 3, E1, E3, E4, B.8 V1 and V2.
// Differences and their labels:
//   X3   the engine's identify request and version reads before "enter update
//        mode". SPEC B.3 row 2 requires them; the original's SetImage reads
//        nothing. Section D has no number for it (in the window's flows the
//        original has read the versions itself by then).
//   D14  the engine's version reads after the unit returned (B.8 V2).
//   D8   the running-image-id read that ends that pass.
//   D15  a wait that is longer in the engine; D16 a timeout that is longer.
// Every request to the update-mode device must be the same on both sides, in
// the same order: none added, none missing.
struct StartSide {
  std::vector<Ev> ev;
  symref::FlashSnapshot after;
  uint32_t selector = 0, restore = 0;
  uint16_t pid = 0;
  symsim::Mode mode = symsim::Mode::Off;
  int returnCode = 0;
  size_t portCalls = 0;
};
StartSide theirStartImage(const symsim::UnitConfig& cfg, uint32_t id, bool interfaceObjectsPresent) {
  StartSide r;
  symsim::Unit u(cfg);
  symref::ShimConfig shim;
  shim.interfaceObjects = interfaceObjectsPresent ? symref::InterfaceObjects::Present : symref::InterfaceObjects::Absent;
  symref::attach(u, shim);
  symref::clearCalls();
  DFUClass dfu;
  r.returnCode = dfu.SymphonyIOSetImage(id, false, cfg.location);
  for (const symref::Call& c : symref::calls())
    if (c.api == "USBDeviceReEnumerate" || c.api == "ResetDevice") r.portCalls++;
  symref::detach();
  u.advanceMs(15000);
  r.ev = eventsOf(u);
  r.after = symref::snapshot(u);
  r.selector = u.bootFlash().bootSelector();
  r.restore = u.bootFlash().restoreId();
  r.pid = u.identity().pid;
  r.mode = u.mode();
  return r;
}

void compareStartImage(uint32_t runningId, uint32_t id) {
  const symsim::UnitConfig cfg = currentUnit(runningId);
  const uint16_t pidBefore = pidOfImageId(runningId), pidAfter = pidOfImageId(id);
  StartRow row;
  row.runningId = runningId;
  row.id = id;
  std::string tag = "start-" + std::to_string(runningId) + "-" + std::to_string(id);

  StartSide theirs = theirStartImage(cfg, id, true);
  CHECK_EQ(theirs.returnCode, 0);
  CHECK_EQ(theirs.portCalls, 0);  // SelectFirmwareID's ResetDevice is compiled out (A:1315-1325)
  Rig rig(cfg, "cmp-" + tag);
  FlowResult f = rig.eng().startImage(id);
  printStop(f);
  CHECK(f.ok);
  CHECK_EQ(rig.transport->reEnumerations, 0);
  std::vector<Ev> eo = eventsOf(*rig.unit);
  const std::vector<Ev>& et = theirs.ev;
  row.ours = eo.size();
  row.theirs = et.size();

  // The original, from the source.
  std::vector<Rq> wantTheirs = {specEnter(pidBefore), setConfig(), upd(0x40, 0xF3, uint16_t(id), 0), upd(0x40, 0xF2, 0, 0),
                                upd(0x40, 0xF0, 0, 0)};
  std::vector<Rq> gotTheirs;
  for (const Ev& e : et) gotTheirs.push_back(e.rq);
  CHECK(sameRequests(gotTheirs, wantTheirs, "SymphonyIOSetImage"));
  // The engine, from SPEC B.9: reads, the same five requests, reads.
  const bool slot1 = cfg.slot[0].type != symsim::BoardType::None, slot2 = cfg.slot[1].type != symsim::BoardType::None;
  std::vector<Rq> before = specReads(pidBefore, true, slot1, slot2), after = specReads(pidAfter, false, slot1, slot2);
  std::vector<Rq> wantOurs = before;
  append(wantOurs, uniqueIdReads(pidBefore));
  append(wantOurs, wantTheirs);
  append(wantOurs, after);
  std::vector<Rq> gotOurs;
  for (const Ev& e : eo) gotOurs.push_back(e.rq);
  bool oursAsSpec = sameRequests(gotOurs, wantOurs, "start image");
  CHECK(oursAsSpec);

  // Differences, request by request.
  Diff d;
  size_t common = 0;
  if (oursAsSpec && gotTheirs == wantTheirs) {
    for (size_t i = 0; i < eo.size(); i++) {
      if (i < before.size()) {
        d.by["X3"]++;
      } else if (i < before.size() + uniqueIdReads(pidBefore).size()) {
        d.by["M4"]++;
      } else if (i < before.size() + uniqueIdReads(pidBefore).size() + wantTheirs.size()) {
        size_t j = i - before.size() - uniqueIdReads(pidBefore).size();
        common++;
        const Ev& a = eo[i];
        const Ev& b = et[j];
        if (a.timeoutMs > b.timeoutMs) d.by["D16"]++;
        if (a.timeoutMs < b.timeoutMs) d.unmatched.push_back("timeout shorter than the original's on " + line(a));
        if (a.result != b.result || a.in != b.in) d.unmatched.push_back("same request, different reply: " + line(a));
        if (j > 0) {
          uint64_t mine = a.startUs - eo[i - 1].endUs, orig = b.startUs - et[j - 1].endUs;
          if (mine > orig + 1000) d.by["D15"]++;
          if (mine + 1000 < orig) d.unmatched.push_back("shorter wait than the original's before " + line(a));
          // DFUF:441: sleep(SYMIO_BOOT_DELAY_SECONDS) between "enter update mode" and the bootloader.
          if (j == 1) CHECK(orig >= 12000000 && mine >= 12000000);
        }
      } else if (is(eo[i], 0xC0, 0xA6)) {
        d.by["D8"]++;
      } else {
        d.by["D14"]++;
      }
    }
  } else {
    d.unmatched.push_back("one of the two traces is not the expected one");
  }
  for (const std::string& u : d.unmatched) std::printf("    UNMATCHED: %s\n", u.c_str());
  CHECK(d.clean());
  CHECK_EQ(common, 5);
  CHECK_EQ(d.by["X3"], before.size());
  CHECK_EQ(d.by["M4"], uniqueIdReads(pidBefore).size());
  CHECK_EQ(d.by["D8"], 1);
  CHECK_EQ(d.by["D14"], after.size() - 1);
  // SPEC B.6 E1 and E3: the engine waits 200 ms after 40 F3 and after 40 F2
  // (the bootloader acknowledges first and acts afterwards). The original
  // has no wait there (A:970-986, A:934-950), so the rule above, which only
  // rejects a wait shorter than the original's, does not cover these two.
  CHECK(gapAfterMs(*rig.unit, indexOf(*rig.unit, 0xFFFF, 0x40, 0xF3)) >= 200);
  CHECK(gapAfterMs(*rig.unit, indexOf(*rig.unit, 0xFFFF, 0x40, 0xF2)) >= 200);
  // No update-mode request on one side only.
  CHECK_EQ(updateModeOnly(gotOurs).size(), 4);
  CHECK(updateModeOnly(gotOurs) == updateModeOnly(gotTheirs));
  row.by = d.by;
  row.unmatched = d.unmatched.size();

  // The unit ends the same: mode, boot selector, restore id, every flash byte.
  symref::FlashSnapshot mine = symref::snapshot(*rig.unit);
  bool flashes = mine.boot == theirs.after.boot;
  for (int k = 0; k < 3; k++) flashes = flashes && mine.fpga[k] == theirs.after.fpga[k];
  CHECK(flashes);
  for (int k = 0; k < 3; k++) CHECK(mine.fpga[k] == rig.before.fpga[k]);  // start image writes no image
  CHECK(std::equal(mine.boot.begin(), mine.boot.begin() + symsim::BootFlash::kBootPartitionSize, rig.before.boot.begin()));
  const symsim::BootFlash& b = rig.unit->bootFlash();
  CHECK_EQ(b.bootSelector(), id);
  CHECK_EQ(b.restoreId(), id);
  CHECK_EQ(theirs.selector, id);
  CHECK_EQ(theirs.restore, id);
  CHECK(rig.unit->mode() == symsim::Mode::App && theirs.mode == symsim::Mode::App);
  CHECK_EQ(rig.unit->identity().pid, pidAfter);
  CHECK_EQ(theirs.pid, pidAfter);
  row.stateEqual = flashes && b.bootSelector() == theirs.selector && b.restoreId() == theirs.restore &&
                   rig.unit->identity().pid == theirs.pid;
  row.selector = b.bootSelector();
  row.restore = b.restoreId();
  row.pid = rig.unit->identity().pid;
  CHECK(auditClean(*rig.unit));

  // (b) No interface object: the original sends nothing after SET_CONFIGURATION,
  // returns 0 all the same, and leaves the unit in update mode.
  StartSide absent = theirStartImage(cfg, id, false);
  row.theirsAbsent = absent.ev.size();
  CHECK_EQ(absent.returnCode, 0);
  std::vector<Rq> gotAbsent, wantAbsent = {specEnter(pidBefore), setConfig()};
  for (const Ev& e : absent.ev) gotAbsent.push_back(e.rq);
  CHECK(sameRequests(gotAbsent, wantAbsent, "SymphonyIOSetImage, no interface object"));
  CHECK(absent.mode == symsim::Mode::Update);
  CHECK_EQ(absent.restore, runningId);
  row.absentStayedInUpdateMode = absent.mode == symsim::Mode::Update && absent.restore == runningId;

  // (e) Determinism.
  Rig again(cfg, "cmp-" + tag + "-again");
  FlowResult f2 = again.eng().startImage(id);
  CHECK(f2.ok);
  bool detOurs = sameEvents(eo, eventsOf(*again.unit), "engine");
  StartSide theirsAgain = theirStartImage(cfg, id, true);
  bool detTheirs = sameEvents(et, theirsAgain.ev, "original");
  CHECK(detOurs && detTheirs);
  row.deterministic = detOurs && detTheirs;
  startRows().push_back(row);
}

// From each of the four running modes to each of the four images, the one
// that is running included: 16 pairs.
TEST(compare_start_image_from_symphony_mode) { for (uint32_t id = 1; id <= 4; id++) compareStartImage(1, id); }
TEST(compare_start_image_from_standalone_mode) { for (uint32_t id = 1; id <= 4; id++) compareStartImage(2, id); }
TEST(compare_start_image_from_hd_mode) { for (uint32_t id = 1; id <= 4; id++) compareStartImage(3, id); }
TEST(compare_start_image_from_usb_audio_mode) { for (uint32_t id = 1; id <= 4; id++) compareStartImage(4, id); }

// The start-image comparison must be able to fail: the engine told to start
// another image than the original gives different final state and a
// different request.
TEST(compare_start_image_rules_reject_another_id) {
  const symsim::UnitConfig cfg = currentUnit(1);
  StartSide theirs = theirStartImage(cfg, 3, true);
  Rig rig(cfg, "cmp-start-other-id");
  FlowResult f = rig.eng().startImage(2);
  CHECK(f.ok);
  std::vector<Rq> a = updateModeOnly(traceOf(*rig.unit)), b;
  for (const Ev& e : theirs.ev)
    if (isUpd(e)) b.push_back(e.rq);
  CHECK(!(a == b));
  CHECK(rig.unit->bootFlash().restoreId() != theirs.restore);
  CHECK(rig.unit->identity().pid != theirs.pid);
}
}  // namespace
