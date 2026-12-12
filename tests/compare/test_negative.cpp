// Stage 4 (d): negative tests, side by side where Apogee's code can be put in
// the same situation.
//
// Each test puts the engine in front of something it must refuse or stop at
// and checks, from the simulator's record, that no flash changed and that no
// request able to erase or write was sent. Where the situation can be given
// to Apogee's code as well (a unit configuration, a file in its Resources
// folder, a failing request), the original is run against an identical unit
// and what it does is recorded and checked too: those are the SPEC deviations
// D9, D12 and D13 seen from both sides. Where it cannot (the original has no
// notion of a hub, a bus speed, a bootloader release or a file named by the
// caller), the test says so and only the engine is run.
#include <limits.h>

#include "common.hpp"
#include "negative.hpp"

using namespace symfw;
using namespace es;
using namespace cmp;

namespace {

typedef symsim::FaultRule::Action Act;
using symsim::Mode;

size_t dnloads(const symsim::Unit& u) { return countRequests(u, 0xFFFF, 0x21, 0x01); }
size_t detaches(const symsim::Unit& u) { return countRequests(u, 0xFFFF, 0x21, 0x00); }
size_t enters(const symsim::Unit& u) { return countRequests(u, 0x0C60, 0x40, 0xF1); }
size_t updateRequests(const symsim::Unit& u) {
  size_t n = 0;
  for (const symsim::TraceEntry& t : u.trace()) n += t.vid == 0xFFFF ? 1 : 0;
  return n;
}
bool fpgaIs(const symsim::Unit& u, int k, const symref::FlashSnapshot& s) { return symref::snapshot(u).fpga[k] == s.fpga[k]; }
bool bootPartIs(const symsim::Unit& u, const symref::FlashSnapshot& s) {
  return std::equal(u.bootFlash().mem.begin(), u.bootFlash().mem.begin() + symsim::BootFlash::kBootPartitionSize, s.boot.begin());
}
bool allFlashesAre(const symsim::Unit& u, const symref::FlashSnapshot& s) {
  return bootPartIs(u, s) && fpgaIs(u, 0, s) && fpgaIs(u, 1, s) && fpgaIs(u, 2, s);
}
// The FPGA flash holds this file from offset 0.
bool fpgaHolds(const symsim::Unit& u, symsim::FlashId id, const Bytes& image) {
  Bytes lin = u.fpgaFlash(id).linear(0, image.size());
  return lin == image;
}

void note(const std::string& test, const std::string& engine, const std::string& original) {
  NegativeRow r;
  r.test = test;
  r.engine = engine;
  r.original = original;
  negativeRows().push_back(r);
}

// A folder OUTSIDE the repository with symbolic links to Apogee's files, in
// which chosen names are replaced: by a link to another of Apogee's files, or
// by a changed copy. Everything it made is removed again by name.
struct Farm {
  std::string dir;
  std::vector<std::string> made;
  Farm() {
    char tmpl[] = "/tmp/symfw-negative-XXXXXX";
    const char* d = ::mkdtemp(tmpl);
    if (!d) return;
    dir = d;
    std::vector<std::string> names;
    for (const ImageSpec& s : imageTable()) names.push_back(s.file);
    names.push_back("UpdateVersionsList.plist");
    for (const std::string& n : names) link(n, n);
  }
  ~Farm() {
    for (const std::string& n : made) ::unlink((dir + "/" + n).c_str());
    if (!dir.empty()) ::rmdir(dir.c_str());
  }
  bool link(const std::string& name, const std::string& pointsTo) {
    char real[PATH_MAX];
    if (!::realpath((imageDir() + "/" + pointsTo).c_str(), real)) return false;
    std::string path = dir + "/" + name;
    ::unlink(path.c_str());
    if (::symlink(real, path.c_str()) != 0) return false;
    if (std::find(made.begin(), made.end(), name) == made.end()) made.push_back(name);
    return true;
  }
  bool put(const std::string& name, const Bytes& bytes) {
    std::string path = dir + "/" + name;
    ::unlink(path.c_str());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    if (std::find(made.begin(), made.end(), name) == made.end()) made.push_back(name);
    return bool(out);
  }
};

// Apogee's code with its Resources folder pointed somewhere else for one run.
symref::FlowRun runTheirsFrom(const std::string& dir, const symsim::UnitConfig& unit, bool force,
                              std::vector<symsim::FaultRule> faults = {}) {
  const char* old = std::getenv("SYMFW_IMAGE_DIR");
  std::string keep = old ? old : "";
  if (!dir.empty()) ::setenv("SYMFW_IMAGE_DIR", dir.c_str(), 1);
  symref::FlowSpec spec;
  spec.name = "negative";
  spec.unit = unit;
  spec.script.force = force;
  spec.faults = std::move(faults);
  symref::ShimConfig shim;
  shim.interfaceObjects = symref::InterfaceObjects::Present;
  symref::FlowRun run = symref::runFlow(spec, shim);
  if (!dir.empty()) {
    if (old) ::setenv("SYMFW_IMAGE_DIR", keep.c_str(), 1);
    else ::unsetenv("SYMFW_IMAGE_DIR");
  }
  return run;
}

std::string filesOf(const symref::FlowRun& run) {
  std::string s;
  for (const symref::Section& x : run.sections) s += (s.empty() ? "" : ", ") + x.file;
  return s.empty() ? "none" : s;
}
std::string filesOf(const FlowResult& f) {
  std::string s;
  for (const SectionResult& x : f.sections)
    if (x.outcome != SectionResult::Outcome::Skipped) s += (s.empty() ? "" : ", ") + x.file;
  return s.empty() ? "none" : s;
}

// A refusal that must leave the unit exactly as it was and never reach update mode.
void refusedUntouched(Rig& r, const FlowResult& f, const char* mustSay) {
  CHECK(!f.ok);
  CHECK(f.stop.where == Where::Refusal);
  if (!has(f.stop.what, mustSay)) std::printf("    got: %s\n", f.stop.text().c_str());
  CHECK(has(f.stop.what, mustSay));
  CHECK(threeSentences(f.stop));
  CHECK_EQ(enters(*r.unit), 0);
  CHECK_EQ(updateRequests(*r.unit), 0);
  CHECK(symref::snapshot(*r.unit).boot == r.before.boot);
  CHECK(allFlashesAre(*r.unit, r.before));
  CHECK(r.unit->mode() == Mode::App);
  CHECK(auditClean(*r.unit));
}

}  // namespace

// ------------------------------------------------------ wrong image for board

TEST(negative_wrong_image_for_the_board) {
  // (1) The caller names another board's image for the slot: every module
  // image that is not the rule's choice for the secondary slot's AD16.
  size_t refusedNames = 0;
  for (const ImageSpec& s : imageTable()) {
    if (std::string(s.file) == "optionfpga_ad16.bin") continue;
    for (Target t : {Target::Slot1, Target::Slot2}) {
      // Slot 1 of the owner's unit is an 8x8 AnalogAES board of hardware revision 3,
    // for which the rule gives optionfpga_p3.bin (SPEC A.3 item 5); slot 2 is an AD16.
      if (t == Target::Slot1 && std::string(s.file) == "optionfpga_p3.bin") continue;
      Rig r(ownerUnit(), "neg-wrong-board");
      FlashRequest q = flashOf(t);
      q.explicitImage = s.file;
      FlowResult f = r.eng().flash(q);
      if (f.ok) std::printf("    %s was accepted for %s\n", s.file, toString(t));
      refusedUntouched(r, f, s.file);
      refusedNames++;
    }
  }
  CHECK(refusedNames >= 34);
  {  // control: the rule's own choice, named, is written
    Rig r(ownerUnit(), "neg-right-board");
    FlashRequest q = flashOf(Target::Slot2);
    q.explicitImage = "optionfpga_ad16.bin";
    FlowResult f = r.eng().flash(q);
    CHECK(f.ok);
    CHECK(fpgaHolds(*r.unit, symsim::FlashId::Slot2Fpga, file("optionfpga_ad16.bin")));
  }

  // (2) The file under the right name is another board's image (D13). Side by side.
  Farm farm;
  CHECK(!farm.dir.empty());
  CHECK(farm.link("optionfpga_ad16.bin", "optionfpga_da16.bin"));
  Rig r(ownerUnit(), "neg-wrong-file", SimHost(), farm.dir);
  FlowResult f = r.eng().update(false);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  CHECK(has(f.stop.what, "optionfpga_ad16.bin") && has(f.stop.what, "sha256"));
  CHECK_EQ(r.unit->trace().size(), 0);
  CHECK_EQ(r.transport->opens, 0);
  CHECK(allFlashesAre(*r.unit, r.before));

  symref::FlowRun theirs = runTheirsFrom(farm.dir, ownerUnit(), false);
  // The original sends whatever the file holds: the DA16 image is in the AD16 module's flash.
  CHECK(fpgaHolds(*theirs.unit, symsim::FlashId::Slot2Fpga, file("optionfpga_da16.bin")));
  CHECK(!fpgaHolds(*theirs.unit, symsim::FlashId::Slot2Fpga, file("optionfpga_ad16.bin")));
  CHECK(theirs.after.fpga[2] != theirs.before.fpga[2]);
  note("wrong image for the board (file under the AD16 name holds the DA16 image)",
       "refused before anything is opened: " + f.stop.what,
       std::string("D13: wrote it to the AD16 module's flash; outcome ") + symref::toString(theirs.outcome));
}

// ------------------------------------------------------------- wrong family

TEST(negative_wrong_family) {
  // A unit whose secondary module reports 512-byte pages takes the Safe set (SPEC A.3 item 4).
  symsim::UnitConfig safeUnit = ownerUnit();
  safeUnit.slot[1].flash.page512 = true;
  {
    for (const char* name : {"optionfpga_ad16.bin", "symphonyiomainfpga.bin"}) {
      Rig r(safeUnit, "neg-family-normal-on-safe");
      FlashRequest q = flashOf(std::string(name) == "symphonyiomainfpga.bin" ? Target::MainFpga : Target::Slot2);
      q.explicitImage = name;
      refusedUntouched(r, r.eng().flash(q), name);
    }
    Rig r(safeUnit, "neg-family-normal-on-safe-slot1");
    FlashRequest q = flashOf(Target::Slot1);
    q.explicitImage = "optionfpga_p2.bin";
    refusedUntouched(r, r.eng().flash(q), "optionfpga_p2.bin");
  }
  {  // and the reverse: a Safe image named for a unit with 528-byte pages everywhere
    for (const char* name : {"SafeFPGAoptionfpga_ad16.bin", "SafeFPGAsymphonyiomainfpga.bin"}) {
      Rig r(ownerUnit(), "neg-family-safe-on-normal");
      FlashRequest q = flashOf(std::string(name) == "SafeFPGAsymphonyiomainfpga.bin" ? Target::MainFpga : Target::Slot2);
      q.explicitImage = name;
      refusedUntouched(r, r.eng().flash(q), name);
    }
  }
  // Side by side, on a unit whose 512-byte-page module already holds its Safe
  // image and whose other module is behind: both sides choose the same file,
  // and it is a Safe one. (The whole Safe matrix is in the comparison table.)
  symsim::UnitConfig c = moduleUnit(boards()[2], 0, true);
  Rig r(c, "neg-family-update");
  FlowResult f = r.eng().update(false);
  printStop(f);
  CHECK(f.ok);
  symref::FlowRun theirs = runTheirsFrom("", c, false);
  CHECK(theirs.outcome == symref::Outcome::Success);
  std::vector<std::string> ours, orig;
  for (const SectionResult& x : f.sections)
    if (x.outcome != SectionResult::Outcome::Skipped) ours.push_back(x.file);
  for (const symref::Section& x : theirs.sections) orig.push_back(x.file);
  CHECK(ours == orig);
  CHECK_EQ(ours.size(), 1);
  for (const std::string& n : ours) CHECK(n.compare(0, 8, "SafeFPGA") == 0);
  Diff d = compareTraces(eventsOf(*r.unit), eventsOf(*theirs.unit), false);
  for (const std::string& u : d.unmatched) std::printf("    unmatched: %s\n", u.c_str());
  CHECK(d.clean());
  symref::FlashSnapshot mine = symref::snapshot(*r.unit);
  CHECK(mine.fpga[0] == theirs.after.fpga[0] && mine.fpga[1] == theirs.after.fpga[1] && mine.fpga[2] == theirs.after.fpga[2]);
  CHECK(mine.boot == theirs.after.boot);
  note("wrong family (a normal image named on a unit with a 512-byte-page module, and the reverse: 5 requests)",
       "refused, nothing sent to update mode; plain Update of a Safe-family unit writes " + filesOf(f), "same file: " + filesOf(theirs));
}

// ------------------------------------------------------ corrupted image byte

TEST(negative_corrupted_image_byte) {
  // One byte changed in each of the 19 files, at the first, a middle and the last offset.
  size_t checked = 0;
  for (const ImageSpec& s : imageTable()) {
    Bytes good = file(s.file);
    CHECK(!good.empty());
    const size_t offsets[3] = {0, good.size() / 2, good.size() - 1};
    for (size_t off : offsets) {
      Farm farm;
      Bytes bad = good;
      bad[off] ^= 0x01;
      CHECK(farm.put(s.file, bad));
      ImageStore store(farm.dir);
      const Bytes* bytes = nullptr;
      std::string error;
      bool loaded = store.load(s, bytes, error);
      CHECK(!loaded);
      CHECK(has(error, s.file));
      std::vector<std::string> failures;
      CHECK(!store.verifyAll(failures));
      CHECK_EQ(failures.size(), 1);
      // Update refuses before it opens or sends anything, whichever file it is.
      Rig r(symref::makeFlow("everything").unit, "neg-corrupt", SimHost(), farm.dir);
      FlowResult f = r.eng().update(false);
      CHECK(!f.ok && f.stop.where == Where::Refusal);
      CHECK(has(f.stop.what, s.file));
      CHECK_EQ(r.unit->trace().size(), 0);
      CHECK_EQ(r.transport->opens, 0);
      CHECK(allFlashesAre(*r.unit, r.before));
      checked++;
    }
  }
  CHECK_EQ(checked, 57);
  {  // control: the unchanged folder passes
    Farm farm;
    ImageStore store(farm.dir);
    std::vector<std::string> failures;
    CHECK(store.verifyAll(failures));
  }
  // Side by side on the owner's unit: one bit of the AD16 image changed in the middle.
  Farm farm;
  Bytes bad = file("optionfpga_ad16.bin");
  size_t off = bad.size() / 2;
  bad[off] ^= 0x01;
  CHECK(farm.put("optionfpga_ad16.bin", bad));
  Rig r(ownerUnit(), "neg-corrupt-flash", SimHost(), farm.dir);
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  CHECK(has(f.stop.what, "optionfpga_ad16.bin"));
  CHECK_EQ(r.unit->trace().size(), 0);
  CHECK(allFlashesAre(*r.unit, r.before));
  symref::FlowRun theirs = runTheirsFrom(farm.dir, ownerUnit(), false);
  CHECK(fpgaHolds(*theirs.unit, symsim::FlashId::Slot2Fpga, bad));
  CHECK(!fpgaHolds(*theirs.unit, symsim::FlashId::Slot2Fpga, file("optionfpga_ad16.bin")));
  note("corrupted image byte (57 cases: each of the 19 files, one bit at the first, middle and last byte)",
       "every case refused before anything is opened", std::string("D13: wrote the changed AD16 file to the module's flash; outcome ") +
                                                           symref::toString(theirs.outcome));
}

// ------------------------------------------------------------------ empty slot

TEST(negative_empty_slot) {
  symsim::UnitConfig c = moduleUnit(boards()[1], 0, false);
  c.slot[1] = symsim::SlotConfig();
  for (bool recovery : {false, true}) {
    Rig r(c, "neg-empty-slot");
    FlashRequest q = flashOf(Target::Slot2);
    if (recovery) q.explicitImage = "optionfpga_ad16.bin";
    refusedUntouched(r, r.eng().flash(q), "board type");
  }
  // Side by side: plain Update writes the installed slot and never selects the empty one.
  // (Force is offered by the original only when nothing is needed, GUI:1620, 1636; the
  // comparison table has Force on up-to-date units.)
  for (bool force : {false}) {
    Rig r(c, "neg-empty-slot-update");
    FlowResult f = r.eng().update(force);
    printStop(f);
    CHECK(f.ok);
    symref::FlowRun theirs = runTheirsFrom("", c, force);
    CHECK(theirs.outcome == symref::Outcome::Success);
    for (const symsim::Unit* u : {r.unit.get(), theirs.unit.get()}) {
      size_t selects3 = 0;
      for (const symsim::TraceEntry& t : u->trace())
        if (t.vid == 0xFFFF && t.request.bmRequestType == 0x40 && t.request.bRequest == 0xF4 && t.request.wValue == 3) selects3++;
      CHECK_EQ(selects3, 0);
      CHECK_EQ(u->fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);
      CHECK_EQ(u->fpgaFlash(symsim::FlashId::Slot2Fpga).pagePrograms, 0);
    }
    Diff d = compareTraces(eventsOf(*r.unit), eventsOf(*theirs.unit), false);
    for (const std::string& u : d.unmatched) std::printf("    unmatched: %s\n", u.c_str());
    CHECK(d.clean());
    symref::FlashSnapshot mine = symref::snapshot(*r.unit);
    CHECK(mine.boot == theirs.after.boot && mine.fpga[0] == theirs.after.fpga[0] && mine.fpga[1] == theirs.after.fpga[1] &&
          mine.fpga[2] == theirs.after.fpga[2]);
    if (!force)
      note("empty slot", "flash of the empty slot refused; plain Update writes " + filesOf(f), "same: " + filesOf(theirs));
  }
}

// ------------------------------------------------------------ 512-page module

TEST(negative_512_byte_page_module) {
  // The module itself reports 512-byte pages and holds an old image. What a
  // write does on a real 512-byte-page module is not known (SPEC G unknown 6);
  // the simulator's model (assumption A-AT45) is that the bootloader's layout
  // lands misplaced and the module does not load afterwards.
  for (int slot = 0; slot < 2; slot++) {
    const Board& b = boards()[slot == 0 ? 0 : 2];
    symsim::UnitConfig c = moduleUnit(b, slot, false);
    c.slot[slot].flash.page512 = true;
    const symsim::FlashId moduleFlash = slot == 0 ? symsim::FlashId::Slot1Fpga : symsim::FlashId::Slot2Fpga;
    const int k = slot + 1, otherK = 2 - slot;
    // Naming the normal image for it is refused.
    {
      Rig r(c, "neg-512-normal");
      FlashRequest q = flashOf(slot == 0 ? Target::Slot1 : Target::Slot2);
      q.explicitImage = b.normalFile;
      refusedUntouched(r, r.eng().flash(q), b.normalFile);
    }
    // Side by side, plain Update.
    Rig r(c, "neg-512-update");
    FlowResult f = r.eng().update(false);
    symref::FlowRun theirs = runTheirsFrom("", c, false);
    std::printf("    slot %d: engine wrote %s, %s; original wrote %s, outcome %s\n", slot + 1, filesOf(f).c_str(),
                f.ok ? "completed" : toString(f.stop.where), filesOf(theirs).c_str(), symref::toString(theirs.outcome));
    // Neither side reports success.
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, std::string("slot ") + std::to_string(slot + 1)));
    CHECK(threeSentences(f.stop));
    CHECK(theirs.outcome == symref::Outcome::Failed);
    // Both chose from the Safe family only, and the engine's sections are the original's first ones.
    std::vector<std::string> orig;
    for (const symref::Section& x : theirs.sections) orig.push_back(x.file);
    for (const std::string& n : orig) CHECK(n.compare(0, 8, "SafeFPGA") == 0);
    std::vector<Rq> mineUpd = updateModeOnly(traceOf(*r.unit)), theirUpd = updateModeOnly(traceOf(*theirs.unit));
    std::vector<std::string> mineFiles, theirFiles;
    auto selects = [](const std::vector<Rq>& v) {
      std::vector<int> t;
      for (const Rq& q : v)
        if (q.s[0] == 0x40 && q.s[1] == 0xF4) t.push_back(q.s[2]);
      return t;
    };
    std::vector<int> mineSel = selects(mineUpd), theirSel = selects(theirUpd);
    CHECK(!mineSel.empty() && mineSel.size() <= theirSel.size());
    CHECK(std::equal(mineSel.begin(), mineSel.end(), theirSel.begin()));
    CHECK_EQ(mineSel.back(), k + 1);  // the engine stopped at the module that did not come back
    // The flashes both sides wrote hold the same bytes; the normal image is in neither.
    symref::FlashSnapshot mine = symref::snapshot(*r.unit);
    CHECK(mine.fpga[0] == theirs.after.fpga[0]);
    CHECK(mine.fpga[k] == theirs.after.fpga[k]);
    CHECK(!fpgaHolds(*r.unit, moduleFlash, file(b.normalFile)));
    CHECK(!fpgaHolds(*theirs.unit, moduleFlash, file(b.normalFile)));
    // D12 / D14: the engine stops at the first section that does not verify; the original goes on.
    bool engineLeftOther = fpgaIs(*r.unit, otherK, r.before);
    bool originalWroteOther = theirs.after.fpga[otherK] != theirs.before.fpga[otherK];
    if (theirSel.size() > mineSel.size()) {
      CHECK(engineLeftOther);
      CHECK(originalWroteOther);
    }
    CHECK(auditClean(*r.unit));
    note(std::string("512-byte-page module in slot ") + std::to_string(slot + 1) + " holding an old image, plain Update",
         "normal image refused; Update wrote " + filesOf(f) + " and the module's own Safe image, the module did not report a version "
             "afterwards (simulator's model of such a chip), stopped there: verify-mismatch",
         "wrote " + filesOf(theirs) + " (went on after the module that did not come back, D12/D14); outcome " +
             symref::toString(theirs.outcome));
  }
}

// ----------------------------------------------------- implausible status byte

TEST(negative_implausible_status_byte) {
  // SPEC D9. The secondary module's FPGA is not loaded and the firmware has
  // no board object for it: the status request answers 0x00.
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].flash.image.clear();
  c.assume.boardObjectWhenModuleNotLoaded = false;
  {
    Rig probe(c, "neg-status-read");
    FlowResult rd = probe.eng().read();
    CHECK(rd.ok);
    CHECK(rd.before.statusRead[1]);
    CHECK_EQ(int(rd.before.status[1]), 0x00);
  }
  // The engine: no module image is chosen from that byte, by flash or by Update.
  {
    Rig r(c, "neg-status-flash");
    refusedUntouched(r, r.eng().flash(flashOf(Target::Slot2)), "status");
  }
  Rig r(c, "neg-status-update");
  FlowResult f = r.eng().update(false);
  std::printf("    engine: ok=%d wrote: %s%s%s\n", f.ok ? 1 : 0, filesOf(f).c_str(), f.ok ? "" : " | ", f.ok ? "" : f.stop.text().c_str());
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).pagePrograms, 0);
  CHECK(fpgaIs(*r.unit, 2, r.before));
  {
    size_t selects3 = 0;
    for (const symsim::TraceEntry& t : r.unit->trace())
      if (t.vid == 0xFFFF && t.request.bmRequestType == 0x40 && t.request.bRequest == 0xF4 && t.request.wValue == 3) selects3++;
    CHECK_EQ(selects3, 0);
  }
  CHECK(auditClean(*r.unit));
  // What the engine did do, by SPEC A.3 item 4 with D9: with no board object
  // both slots answer 0x00, "unknown" with a board installed selects the Safe
  // family, so the main FPGA (73, normal) is rewritten with the Safe image
  // (74); the module sections are then refused on the status byte.
  CHECK(!f.ok);
  CHECK(f.stop.where == Where::Refusal);
  CHECK(has(f.stop.what, "not a plausible status"));
  CHECK(has(f.stop.condition, "This run had already completed: SafeFPGAsymphonyiomainfpga.bin was written to the main FPGA flash"));
  CHECK(fpgaHolds(*r.unit, symsim::FlashId::MainFpga, file("SafeFPGAsymphonyiomainfpga.bin")));
  CHECK(fpgaIs(*r.unit, 1, r.before));
  CHECK(bootPartIs(*r.unit, r.before));
  CHECK(r.unit->mode() == Mode::App);
  // The original, same unit: 0x00 has bit 0 clear, which it reads as "528-byte pages".
  symref::FlowRun theirs = runTheirsFrom("", c, false);
  std::printf("    original: outcome %s, wrote: %s\n", symref::toString(theirs.outcome), filesOf(theirs).c_str());
  bool theirsWroteSlot2 = theirs.after.fpga[2] != theirs.before.fpga[2];
  note("implausible status byte (0x00 from a slot with no board object)",
       "status 0x00 is \"unknown\", which selects the Safe family (SPEC A.3 item 4): wrote " + filesOf(f) +
           " to the main FPGA, then refused the module sections on the status byte; module flashes untouched",
       std::string("D9: read 0x00 as 528-byte pages; ") + (theirsWroteSlot2 ? "wrote " : "did not write the module; sections: ") +
           filesOf(theirs) + "; outcome " + symref::toString(theirs.outcome));
  // The original chose from the normal family on the strength of that byte, wrote both modules and reported success.
  for (const symref::Section& s : theirs.sections) CHECK(s.file.compare(0, 8, "SafeFPGA") != 0);
  CHECK(theirs.outcome == symref::Outcome::Success);
  CHECK(theirsWroteSlot2);
  CHECK(fpgaHolds(*theirs.unit, symsim::FlashId::Slot2Fpga, file("optionfpga_ad16.bin")));
  CHECK(theirs.after.fpga[0] == theirs.before.fpga[0]);
  negativeFacts()["status00.theirsWroteSlot2"] = theirsWroteSlot2 ? "yes" : "no";
}

// ------------------------------------------------------- hub, bus speed

TEST(negative_hub_and_speed_refusal) {
  struct Case {
    const char* name;
    Tri hub;
    Speed speed;
    const char* says;
  };
  const Case cases[] = {{"hub", Tri::Yes, Speed::High, "hub"},
                        {"full-speed", Tri::No, Speed::Full, "high speed"},
                        {"low-speed", Tri::No, Speed::Low, "high speed"},
                        {"hub-and-low-speed", Tri::Yes, Speed::Low, ""}};
  size_t n = 0;
  for (const Case& k : cases)
    for (int unitKind = 0; unitKind < 2; unitKind++)
      for (int flow = 0; flow < 9; flow++) {
        SimHost h;
        h.throughHub = k.hub;
        h.speed = k.speed;
        Rig r(unitKind == 0 ? symref::makeFlow("everything").unit : currentUnit(0), std::string("neg-") + k.name, h);
        Engine& e = r.eng();
        FlowResult f = flow == 0 ? e.read() : flow == 1 ? e.plan(false) : flow == 2 ? e.enterLeave() : flow == 3 ? e.armLeave()
                     : flow == 4 ? e.flash(flashOf(Target::Xmos, 1)) : flow == 5 ? e.flash(flashOf(Target::MainFpga))
                     : flow == 6 ? e.update(false) : flow == 7 ? e.update(true) : e.leave();
        CHECK(!f.ok);
        CHECK(f.stop.where == Where::Refusal);
        CHECK(has(f.stop.what, k.says));
        CHECK(threeSentences(f.stop));
        CHECK_EQ(r.unit->trace().size(), 0);
        CHECK_EQ(r.transport->opens, 0);
        CHECK(symref::snapshot(*r.unit).boot == r.before.boot);
        CHECK(allFlashesAre(*r.unit, r.before));
        n++;
      }
  CHECK_EQ(n, 72);
  {  // control: the same unit directly on a high-speed port is read
    Rig r(symref::makeFlow("everything").unit, "neg-hub-control");
    CHECK(r.eng().read().ok);
  }
  note("hub or bus speed below high speed (72 cases: 4 host conditions, 2 units, 9 flows)",
       "every flow refused, nothing opened, nothing sent", "not run: the original never asks the host for either (SPEC E.1 is an engine check)");
}

// ------------------------------------------------- unknown bootloader version

TEST(negative_unknown_bootloader_version) {
  struct Variant {
    const char* name;
    std::function<void(DeviceInfo&)> change;
  };
  const Variant variants[] = {
      {"bcdDevice 0x0009", [](DeviceInfo& d) { d.bcdDevice = 0x0009; }},
      {"bcdDevice 0x0007", [](DeviceInfo& d) { d.bcdDevice = 0x0007; }},
      {"interface class not 0xFE", [](DeviceInfo& d) { if (d.configDescriptor.size() > 14) d.configDescriptor[14] = 0xFF; }},
      {"interface subclass not 0x01", [](DeviceInfo& d) { if (d.configDescriptor.size() > 15) d.configDescriptor[15] = 0x02; }},
      {"no configuration descriptor", [](DeviceInfo& d) { d.configDescriptor.clear(); }},
  };
  size_t n = 0;
  for (const Variant& v : variants) {
    // (1) The unit is found in update mode.
    for (int flow = 0; flow < 6; flow++) {
      TRig r(currentUnit(0), "neg-bootloader-found");
      r.tamper.onList = [&](std::vector<DeviceInfo>& list) {
        for (DeviceInfo& d : list)
          if (d.vid == 0xFFFF) v.change(d);
      };
      Engine& e = r.eng();
      FlowResult f = flow == 0 ? e.update(false) : flow == 1 ? e.update(true) : flow == 2 ? e.flash(flashOf(Target::Xmos, 1))
                   : flow == 3 ? e.leave() : flow == 4 ? e.enterLeave() : e.armLeave();
      CHECK(!f.ok);
      if (f.stop.where != Where::UpdateDeviceUnknown) std::printf("    %s flow %d: %s\n", v.name, flow, f.stop.text().c_str());
      CHECK(f.stop.where == Where::UpdateDeviceUnknown);
      CHECK(has(f.stop.condition, "nothing was sent to it"));
      CHECK(threeSentences(f.stop));
      CHECK_EQ(r.unit->trace().size(), 0);
      CHECK(symref::snapshot(*r.unit).boot == r.before.boot);
      CHECK(allFlashesAre(*r.unit, r.before));
      CHECK(r.unit->mode() == Mode::Update);
      n++;
    }
    // (2) The unit is in app mode and its bootloader turns out to be the unknown one
    // only after "enter update mode".
    for (int flow = 0; flow < 3; flow++) {
      TRig r(ownerUnit(), "neg-bootloader-entered");
      r.tamper.onList = [&](std::vector<DeviceInfo>& list) {
        for (DeviceInfo& d : list)
          if (d.vid == 0xFFFF) v.change(d);
      };
      Engine& e = r.eng();
      FlowResult f = flow == 0 ? e.update(false) : flow == 1 ? e.flash(flashOf(Target::Slot2)) : e.flash(flashOf(Target::Xmos, 3));
      CHECK(!f.ok);
      if (f.stop.where != Where::UpdateDeviceUnknown) std::printf("    %s entered, flow %d: %s\n", v.name, flow, f.stop.text().c_str());
      CHECK(f.stop.where == Where::UpdateDeviceUnknown);
      CHECK(threeSentences(f.stop));
      CHECK_EQ(enters(*r.unit), 1);
      CHECK_EQ(updateRequests(*r.unit), 0);  // nothing at all to the device it does not know
      CHECK(allFlashesAre(*r.unit, r.before));
      CHECK(r.unit->bootFlash().factoryIntact());
      // The sentence about the unit is true: it is in update mode.
      CHECK(r.unit->mode() == Mode::Update);
      CHECK(has(f.stop.condition, "update mode"));
      CHECK(auditClean(*r.unit));
      n++;
    }
  }
  CHECK_EQ(n, 45);
  {  // control: the untampered listing is accepted
    TRig r(currentUnit(0), "neg-bootloader-control");
    FlowResult f = r.eng().leave();
    CHECK(f.ok);
  }
  note("unknown bootloader (45 cases: bcdDevice 0x0009 and 0x0007, wrong interface class, wrong subclass, no descriptor)",
       "stops with nothing sent to the update-mode device",
       "not run here: the original has no release check; its class check is D4, exercised by the interface-absent runs");
}

// --------------------------------------------------- image type not confirmed

TEST(negative_image_type_not_confirmed) {
  struct UnitCase {
    const char* name;
    symsim::UnitConfig unit;
    int fpga;  // index of the flash the section is meant for
    uint16_t type;
  };
  symsim::UnitConfig mainOld = currentUnit(1);
  mainOld.mainFpga.image = oldMainImage(mainOld, 0x72);
  const UnitCase units[] = {{"main FPGA", mainOld, 0, 1},
                            {"primary module", moduleUnit(boards()[1], 0, false), 1, 2},
                            {"secondary module", ownerUnit(), 2, 3}};
  struct KindCase {
    const char* name;
    Act action;
    bool executes;
  };
  const KindCase kinds[] = {{"error", Act::Fail, false},         {"timeout", Act::Timeout, false},
                            {"stall", Act::Stall, false},        {"vanish", Act::Vanish, false},
                            {"error-executed", Act::Fail, true}, {"timeout-executed", Act::Timeout, true}};
  size_t n = 0, theirsDetached = 0, theirsRuns = 0;
  for (const UnitCase& u : units) {
    for (const KindCase& k : kinds) {
      Rig r(u.unit, std::string("neg-f4-") + k.name);
      r.unit->addFault(fault(Mode::Update, 0x40, 0xF4, k.action, k.executes));
      FlowResult f = r.eng().update(false);
      CHECK(!f.ok);
      CHECK(f.stop.where == Where::BeforeWrite);
      CHECK(has(f.stop.what, "was not confirmed"));
      CHECK(has(f.stop.condition, "Nothing was written"));
      CHECK(threeSentences(f.stop));
      CHECK_EQ(dnloads(*r.unit), 0);
      CHECK_EQ(detaches(*r.unit), 0);
      CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 1);
      CHECK_EQ(r.transport->reEnumerations, 0);
      CHECK(allFlashesAre(*r.unit, r.before));
      CHECK(r.unit->bootFlash().factoryIntact());
      CHECK(auditClean(*r.unit));
      n++;
    }
    // The original, the same request failing without reaching the unit.
    // DFU_functions.cpp:345-354: a failed SetFlashType only sets the return
    // code; EnterDFU(0) follows unconditionally, so DETACH (A:1337-1344) and
    // the three port calls after it (A:1347, A:1354) are still made. The
    // return code then skips the second half, the download (DFUF:366). SPEC
    // B.4 row 5 says the same ("The original still sends DETACH and only
    // skips the download"); this is one of the results SPEC D12 lists.
    symref::FlowRun theirs = runTheirsFrom("", u.unit, false, {fault(Mode::Update, 0x40, 0xF4, Act::Fail, false)});
    theirsRuns++;
    size_t theirDnloads = dnloads(*theirs.unit), theirDetaches = detaches(*theirs.unit);
    size_t theirTypes = countRequests(*theirs.unit, 0xFFFF, 0x40, 0xF4);
    long f4At = indexOf(*theirs.unit, 0xFFFF, 0x40, 0xF4), detachAt = indexOf(*theirs.unit, 0xFFFF, 0x21, 0x00);
    bool untouched = theirs.after.fpga[0] == theirs.before.fpga[0] && theirs.after.fpga[1] == theirs.before.fpga[1] &&
                     theirs.after.fpga[2] == theirs.before.fpga[2] &&
                     std::equal(theirs.after.boot.begin(), theirs.after.boot.begin() + symsim::BootFlash::kBootPartitionSize,
                                theirs.before.boot.begin());
    size_t portCalls = 0;
    for (const symref::Call& c : theirs.calls)
      if (c.api == "USBDeviceReEnumerate" || c.api == "ResetDevice") portCalls++;
    std::printf("    original, %s, image type request fails: %zu x 40 F4, %zu DETACH, %zu port calls, %zu DNLOAD, flashes %s, outcome %s, "
                "unit left in %s\n",
                u.name, theirTypes, theirDetaches, portCalls, theirDnloads, untouched ? "untouched" : "CHANGED",
                symref::toString(theirs.outcome), symsim::toString(theirs.unit->mode()));
    CHECK_EQ(theirTypes, 1);
    // The fault fired on that request and the unit never saw it.
    CHECK(f4At >= 0 && theirs.unit->trace()[size_t(f4At)].reply.result != symsim::Result::Ok);
    // DETACH is sent all the same, once, after the failed request.
    CHECK_EQ(theirDetaches, 1);
    CHECK(detachAt > f4At);
    if (detachAt > f4At && f4At >= 0) CHECK(theirs.unit->trace()[size_t(detachAt)].reply.result == symsim::Result::Ok);
    // USBDeviceReEnumerate, then ResetDevice and USBDeviceReEnumerate (A:1347, A:1354, A:1010-1015).
    CHECK_EQ(portCalls, 3);
    CHECK_EQ(theirDnloads, 0);
    CHECK(untouched);
    CHECK(theirs.outcome == symref::Outcome::Failed);
    if (theirDetaches == 1 && theirDnloads == 0 && untouched) theirsDetached++;
  }
  CHECK_EQ(n, 18);
  CHECK_EQ(theirsDetached, theirsRuns);
  note("image type not confirmed (18 engine cases: 3 FPGA targets, 6 ways for 40 F4 to fail)",
       "stops before DETACH: no DETACH, no port call, no block, no flash changed",
       "different (SPEC D12, B.4 row 5): " + std::to_string(theirsDetached) + " of " + std::to_string(theirsRuns) +
           " runs (request failing with an error) still sent DETACH and made the three port calls after it "
           "(DFU_functions.cpp:354 calls EnterDFU(0) whatever SetFlashType returned), then skipped the download and reported failure; "
           "no block was sent and no flash changed");
}
