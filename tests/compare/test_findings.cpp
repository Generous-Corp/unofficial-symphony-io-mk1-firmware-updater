// Stage 4: the engine defects that fault injection exposed, each as a test of
// its own, so that the fix is tied to a named case and not only to a total in
// the fault-injection table. DISCREPANCIES D-C3 to D-C6.
#include "common.hpp"
#include "negative.hpp"

using namespace symfw;
using namespace es;
using namespace cmp;

namespace {

typedef symsim::FaultRule::Action Act;
using symsim::Mode;

// The nth request of this kind sent to the update-mode device.
symsim::FaultRule nthUpdate(uint8_t type, uint8_t req, uint64_t nth, Act action = Act::Fail, bool executes = false) {
  return fault(Mode::Update, type, req, action, executes, nth);
}
// Startable mode images in the boot flash, by header id.
std::map<uint32_t, bool> startable(const symsim::Unit& u) {
  std::map<uint32_t, bool> m;
  for (const auto& e : u.bootFlash().images())
    if (e.imageCrcOk) m[e.version] = true;
  return m;
}
const char* const kXmosFiles[5] = {"SymphonyIOUpgrade.bin", "SymphonyIOStandaloneUpgrade.bin", "SymphonyIOHDUpgrade.bin",
                                   "SymphonyIOUSBAudioUpgrade.bin", "EthernetFunctionalTestUpgrade.bin"};
size_t currentXmosImages(const symsim::Unit& u) {
  size_t n = 0;
  for (const char* f : kXmosFiles) n += bootHolds(u, file(f)) ? 1 : 0;
  return n;
}
void personRestarts(symsim::Unit& u) {
  u.powerCycle();
  u.advanceMs(15000);
}
void tellUserRestarts(Rig& r) {
  symsim::Unit* u = r.unit.get();
  r.options.tellUser = [u](const std::string& m) {
    if (has(m, "Switch the unit off and on")) u->powerCycle();
  };
}

}  // namespace

// D-C3 (a). A unit in update mode whose images are all current; the write of
// the first image (HD) is interrupted.
TEST(finding_plain_update_does_not_rewrite_an_erased_mode_image) {
  Rig r(currentUnit(0), "finding-erased-image");
  tellUserRestarts(r);
  CHECK_EQ(currentXmosImages(*r.unit), 5);
  r.unit->addFault(nthUpdate(0x21, 0x01, 200));
  FlowResult f = r.eng().update(false);
  CHECK(!f.ok);
  CHECK(f.stop.where == Where::MidDownload);
  CHECK(has(f.stop.condition, "The mode image with header id 3 is erased or incomplete"));
  CHECK(!startable(*r.unit)[3]);
  // The sentence names what recovers it.
  CHECK(has(f.stop.next, "5 of the five XMOS images were not completed in this run"));
  CHECK(has(f.stop.next, "use Force Updates"));
  CHECK(threeSentences(f.stop));
  r.unit->clearFaults();
  personRestarts(*r.unit);
  CHECK(r.unit->mode() == Mode::App);

  // The original's rule, which the engine keeps: the running image reports
  // 1.6.48, so a plain Update writes nothing and the HD image stays erased.
  size_t before = r.unit->trace().size();
  FlowResult plain = r.eng().update(false);
  CHECK(plain.ok);
  CHECK(has(plain.summary, "All Firmware Up to Date."));
  size_t writes = 0;  // "enter update mode", or anything at all to the update-mode device
  for (size_t i = before; i < r.unit->trace().size(); i++) {
    const symsim::TraceEntry& t = r.unit->trace()[i];
    writes += (t.vid == 0xFFFF || (t.request.bmRequestType == 0x40 && t.request.bRequest == 0xF1)) ? 1 : 0;
  }
  CHECK_EQ(writes, 0);
  CHECK(!startable(*r.unit)[3]);
  CHECK(!bootHolds(*r.unit, file("SymphonyIOHDUpgrade.bin")));

  // What the sentence says: Force Updates.
  r.unit->advanceMs(15000);
  FlowResult forced = r.eng().update(true);
  printStop(forced);
  CHECK(forced.ok);
  CHECK(startable(*r.unit)[1] && startable(*r.unit)[2] && startable(*r.unit)[3] && startable(*r.unit)[4]);
  CHECK_EQ(currentXmosImages(*r.unit), 5);
  CHECK(r.unit->bootFlash().factoryIntact());
  CHECK(r.unit->mode() == Mode::App);
  NegativeRow n;
  n.test = "interrupted write of the HD image on a unit whose other images are current, then plain Update";
  n.engine = "plain Update: \"All Firmware Up to Date.\", HD image still erased (the original's rule); the stop sentence names Force "
             "Updates, which rewrites all five";
  n.original = "not run: the original would decide the same from the running image's version (GUI:1379-1391)";
  negativeRows().push_back(n);
}

// D-C3 (b). A 1.6.45 unit, plain Update interrupted in the second XMOS section.
TEST(finding_plain_update_after_a_partly_updated_xmos_set) {
  symsim::UnitConfig c = currentUnit(1);
  oldXmos(c, 0x45);
  Rig r(c, "finding-partly-updated");
  tellUserRestarts(r);
  CHECK_EQ(currentXmosImages(*r.unit), 0);
  // Fail a block well inside the second image: the first image is about 1870 blocks.
  r.unit->addFault(nthUpdate(0x21, 0x01, 2200));
  FlowResult f = r.eng().update(false);
  CHECK(!f.ok);
  CHECK(f.stop.where == Where::MidDownload);
  size_t done = 0;
  for (const SectionResult& s : f.sections) done += s.outcome == SectionResult::Outcome::Verified ? 1 : 0;
  CHECK_EQ(done, 1);
  CHECK(has(f.stop.next, "4 of the five XMOS images were not completed in this run"));
  CHECK(has(f.stop.next, "use Force Updates"));
  r.unit->clearFaults();
  personRestarts(*r.unit);
  CHECK(r.unit->mode() == Mode::App);
  CHECK_EQ(r.unit->identity().pid, 0x000F);  // the HD image written by the first section

  FlowResult plain = r.eng().update(false);
  CHECK(plain.ok);
  CHECK(has(plain.summary, "All Firmware Up to Date."));
  CHECK_EQ(currentXmosImages(*r.unit), 1);   // four images are still not the 1.6.48 files

  r.unit->advanceMs(15000);
  FlowResult forced = r.eng().update(true);
  printStop(forced);
  CHECK(forced.ok);
  CHECK_EQ(currentXmosImages(*r.unit), 5);
  CHECK_EQ(r.unit->identity().pid, 0x000F);  // the mode it was found in
  CHECK(auditClean(*r.unit));
}

// D-C4. The Ethernet test image's end sequence starts image id 1 (SPEC A.5).
// (A) The unit's Symphony image is present but does not start (one byte of it
// is wrong, so its CRC fails): the unit is found in update mode, and returns
// to update mode after the Ethernet section.
TEST(finding_ethernet_section_on_a_unit_whose_symphony_image_does_not_start) {
  symsim::UnitConfig c = currentUnit(1);
  size_t changed = 0;
  for (symsim::Bytes& img : c.xmosImages)
    if (img.size() >= 4096 && symsim::xmosHeaderWord(img.data(), 4) == 1) {
      img[img.size() / 2] ^= 0x01;  // in this test's memory; no file is changed
      changed++;
    }
  CHECK_EQ(changed, 1);
  Rig r(c, "finding-symphony-bad");
  tellUserRestarts(r);
  CHECK(r.unit->mode() == Mode::Update);  // selector 1, image 1 fails its CRC: the factory image starts
  CHECK(!startable(*r.unit)[1]);
  FlowResult f = r.eng().update(false);
  printStop(f);
  CHECK(f.ok);
  // The Ethernet section is recorded as unconfirmable and says why; the Symphony image follows and starts.
  bool sawEthernet = false, symphonyAfter = false;
  for (size_t i = 0; i < f.sections.size(); i++) {
    const SectionResult& s = f.sections[i];
    if (s.file == "EthernetFunctionalTestUpgrade.bin") {
      sawEthernet = true;
      CHECK(s.outcome == SectionResult::Outcome::SentUnconfirmable);
      CHECK(has(s.note, "returned to update mode"));
      symphonyAfter = i + 1 < f.sections.size() && f.sections[i + 1].file == "SymphonyIOUpgrade.bin" &&
                      f.sections[i + 1].outcome == SectionResult::Outcome::Verified;
    }
  }
  CHECK(sawEthernet && symphonyAfter);
  CHECK(!f.fullyVerified);
  CHECK(r.unit->mode() == Mode::App);
  CHECK_EQ(r.unit->identity().pid, 0x000D);
  CHECK_EQ(currentXmosImages(*r.unit), 5);
  CHECK(startable(*r.unit)[1]);
  CHECK(r.unit->bootFlash().factoryIntact());
  CHECK(auditClean(*r.unit));

  // Side by side: the original on the same unit writes the same five files and ends with the same flashes.
  symref::FlowSpec spec;
  spec.name = "symphony-image-does-not-start";
  spec.unit = c;
  symref::ShimConfig shim;
  shim.interfaceObjects = symref::InterfaceObjects::Present;
  symref::FlowRun theirs = symref::runFlow(spec, shim);
  std::vector<std::string> ours, orig;
  for (const SectionResult& s : f.sections)
    if (s.outcome != SectionResult::Outcome::Skipped) ours.push_back(s.file);
  for (const symref::Section& s : theirs.sections) orig.push_back(s.file);
  CHECK(theirs.outcome == symref::Outcome::Success);
  CHECK(ours == orig);
  CHECK_EQ(ours.size(), 5);
  symref::FlashSnapshot mine = symref::snapshot(*r.unit);
  CHECK(mine.boot == theirs.after.boot);
  CHECK(mine.fpga[0] == theirs.after.fpga[0] && mine.fpga[1] == theirs.after.fpga[1] && mine.fpga[2] == theirs.after.fpga[2]);
  // The comparison rules of common.hpp expect an app-mode phase between two
  // sections, which this run does not have after the Ethernet section. What
  // is compared here instead: every request that writes (image type, DETACH,
  // every block with its data, the end sequences), in order, is the same on
  // both sides.
  auto writing = [](const symsim::Unit& u) {
    std::vector<Rq> v;
    for (const symsim::TraceEntry& t : u.trace()) {
      const symsim::Request& q = t.request;
      if (t.vid != 0xFFFF) continue;
      bool w = (q.bmRequestType == 0x21 && (q.bRequest == 0 || q.bRequest == 1)) ||
               (q.bmRequestType == 0x40 && (q.bRequest == 0xF3 || q.bRequest == 0xF4 || q.bRequest == 0xF5));
      if (w) v.push_back(fromTrace(t));
    }
    return v;
  };
  std::vector<Rq> mineW = writing(*r.unit), theirW = writing(*theirs.unit);
  CHECK(mineW.size() > 9000);
  CHECK(sameRequests(mineW, theirW, "requests that write"));
  NegativeRow n;
  n.test = "unit found in update mode because its Symphony image does not start (the Ethernet test image's end sequence starts image id 1)";
  n.engine = "Ethernet section recorded as unconfirmable, Symphony image written next from update mode; unit ends in Symphony mode "
             "with all five images";
  n.original = std::string("same five files, ") + (mine.boot == theirs.after.boot ? "identical flashes" : "DIFFERENT flashes") + "; outcome " +
               symref::toString(theirs.outcome);
  negativeRows().push_back(n);

  // The exception is that one position only: the single-image flash of the
  // Ethernet test image on the same unit still stops with B.8 V1.
  Rig one(c, "finding-symphony-bad-flash");
  tellUserRestarts(one);
  FlowResult g = one.eng().flash(flashOf(Target::Xmos, 6));
  CHECK(!g.ok);
  CHECK(g.stop.where == Where::ReturnedInUpdateMode);
  CHECK(one.unit->mode() == Mode::Update);
}

// (B) The unit has no Symphony image at all. The bootloader then does not
// take the Ethernet section's restore id, the unit returns in the mode of the
// image written before it, and the engine stops there (B.8 V2). The original
// goes on. This difference remains; a Force run completes the unit.
TEST(finding_ethernet_section_on_a_unit_without_a_symphony_image) {
  symsim::UnitConfig c = currentUnit(0);
  std::vector<symsim::Bytes> kept;
  for (const symsim::Bytes& img : c.xmosImages)
    if (img.size() >= 20 && symsim::xmosHeaderWord(img.data(), 4) != 1) kept.push_back(img);
  CHECK_EQ(kept.size() + 1, c.xmosImages.size());
  c.xmosImages = kept;
  Rig r(c, "finding-no-symphony");
  tellUserRestarts(r);
  CHECK(r.unit->mode() == Mode::Update);
  FlowResult f = r.eng().update(false);
  CHECK(!f.ok);
  CHECK(f.stop.where == Where::VerifyMismatch);
  CHECK(has(f.stop.what, "product id 0010"));
  CHECK(has(f.stop.next, "use Force Updates"));
  CHECK(r.unit->mode() == Mode::App);
  CHECK(r.unit->bootFlash().factoryIntact());
  CHECK(!startable(*r.unit)[1]);
  r.unit->advanceMs(15000);
  FlowResult forced = r.eng().update(true);
  printStop(forced);
  CHECK(forced.ok);
  CHECK_EQ(currentXmosImages(*r.unit), 5);
  CHECK(startable(*r.unit)[1]);
  CHECK(auditClean(*r.unit));

  symref::FlowSpec spec;
  spec.name = "no-symphony-image";
  spec.unit = c;
  symref::ShimConfig shim;
  shim.interfaceObjects = symref::InterfaceObjects::Present;
  symref::FlowRun theirs = symref::runFlow(spec, shim);
  CHECK(theirs.outcome == symref::Outcome::Success);
  CHECK_EQ(theirs.sections.size(), 5);
  CHECK_EQ(currentXmosImages(*theirs.unit), 5);
  NegativeRow n;
  n.test = "unit found in update mode with no Symphony image at all";
  n.engine = "stops after the Ethernet section (the unit returned in the mode of the image written before it; verify-mismatch); "
             "the sentence names Force Updates, and that run completes the unit: two runs";
  n.original = std::string("goes on and writes the Symphony image in the same run; outcome ") + symref::toString(theirs.outcome);
  negativeRows().push_back(n);
}

// D-C5. The recovery SPEC E.5 names for an interrupted main FPGA write.
TEST(finding_main_fpga_recovery_is_verified_not_reported_as_a_mismatch) {
  symsim::UnitConfig c = currentUnit(1);
  c.mainFpga.image = oldMainImage(c, 0x72);
  Rig r(c, "finding-main-recovery");
  tellUserRestarts(r);
  r.unit->addFault(nthUpdate(0x21, 0x01, 3000));
  FlowResult f = r.eng().flash(flashOf(Target::MainFpga));
  CHECK(!f.ok && f.stop.where == Where::MidDownload);
  CHECK(has(f.stop.next, "run the main FPGA section again"));
  r.unit->clearFaults();
  personRestarts(*r.unit);
  // As SPEC E.5 says: no modules are reported through a main FPGA that does not load.
  FlowResult rd = r.eng().read();
  CHECK(rd.ok);
  CHECK_EQ(int(rd.before.boardType[0]), 0);
  CHECK_EQ(int(rd.before.boardType[1]), 0);
  r.unit->advanceMs(15000);
  FlowResult again = r.eng().flash(flashOf(Target::MainFpga));
  printStop(again);
  CHECK(again.ok);
  CHECK_EQ(int(again.after.mainFpga), 0x73);
  CHECK(again.after.boardType[0] != 0 && again.after.boardType[1] != 0);
  bool noted = false;
  for (const SectionResult& s : again.sections) noted = noted || has(s.note, "reported no board while the main FPGA did not read back");
  CHECK(noted);
  // A board type that changes across a main FPGA write on a unit whose main
  // FPGA did read back is still a mismatch.
  TRig t(c, "finding-main-board-type-changes");
  bool written = false;
  t.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& x) {
    if (isDnload(s)) written = true;
    if (written && isAppRead(s, 0xA1, 0) && x.io == Io::Ok && !x.data.empty()) x.data[0] = 4;
  };
  FlowResult g = t.eng().flash(flashOf(Target::MainFpga));
  CHECK(!g.ok && g.stop.where == Where::VerifyMismatch);
  CHECK(has(g.stop.what, "board type"));
}

// D-C6. The two sentences.
TEST(finding_a_failed_read_after_a_write_does_not_say_nothing_was_changed) {
  {  // a version read fails after the module image was written and the unit restarted
    Rig r(ownerUnit(), "finding-read-after-write");
    // B.2 has 12 reads before the write (the owner's unit); fail the first XMOS version read after it.
    r.unit->addFault(fault(Mode::App, 0xC0, 0xA0, Act::Fail, false, 7));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::AppRead);
    CHECK(countRequests(*r.unit, 0xFFFF, 0x21, 0x01) > 0);
    CHECK(!has(f.stop.condition, "Nothing was changed."));
    CHECK(has(f.stop.condition, "This run had already completed: optionfpga_ad16.bin was written to the secondary module flash"));
    CHECK(has(f.stop.condition, "Nothing else was changed."));
    CHECK(threeSentences(f.stop));
    // and it is true: the module holds the new image, nothing else differs
    symref::FlashSnapshot now = symref::snapshot(*r.unit);
    CHECK(now.fpga[2] != r.before.fpga[2]);
    CHECK(now.fpga[0] == r.before.fpga[0] && now.fpga[1] == r.before.fpga[1]);
  }
  {  // control: the same read failing before anything is written still says so
    Rig r(ownerUnit(), "finding-read-before-write");
    r.unit->addFault(fault(Mode::App, 0xC0, 0xA0, Act::Fail, false, 1));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::AppRead);
    CHECK(has(f.stop.condition, "Nothing was changed."));
    CHECK(nothingWritten(r));
  }
  {  // start image: accepted, the unit restarted into the other mode, then a read fails
    Rig r(ownerUnit(), "finding-read-after-start-image");
    r.unit->addFault(fault(Mode::App, 0xC0, 0xA0, Act::Fail, false, 7));
    FlowResult f = r.eng().startImage(3);
    CHECK(!f.ok && f.stop.where == Where::AppRead);
    CHECK(has(f.stop.condition, "the unit was told to start image 3"));
    CHECK_EQ(r.unit->identity().pid, 0x000F);
    CHECK(nothingWritten(r));
  }
  {  // B.2 row 12: the running image id not read before, read after: no mismatch
    for (int flow = 0; flow < 2; flow++)
      for (int which = 1; which <= 2; which++) {
        Rig r(ownerUnit(), "finding-a6");
        r.unit->addFault(fault(Mode::App, 0xC0, 0xA6, Act::Fail, false, uint64_t(which)));
        FlowResult f = flow == 0 ? r.eng().enterLeave() : r.eng().armLeave();
        printStop(f);
        CHECK(f.ok);
        CHECK(nothingWritten(r));
        CHECK_EQ(r.unit->identity().pid, 0x000D);
      }
  }
}
