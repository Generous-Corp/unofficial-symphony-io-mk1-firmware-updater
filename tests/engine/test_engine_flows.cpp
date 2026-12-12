// Stage 3 flow tests on the simulated unit: clean runs.
//
// Expected requests are built from the SPEC tables in support.hpp
// (specReads, specEnter, specArm, specDownload, specEnd) and from Apogee's
// files read in place. The differential tests compare with Apogee's own host
// code run through ref/ against an identical simulated unit.
#include "support.hpp"

using namespace symfw;
using namespace es;

namespace {

Rq identifyOff(uint16_t pid) { return rq(0x0C60, pid, 0x40, 0x33, 0, 0, 1, Bytes{0x00}); }

// SPEC R2 / B.5: DNLOAD and GETSTATUS carry 10000 ms, every other request 5000 ms.
bool timeoutsAsSpec(const symsim::Unit& u) {
  for (const symsim::TraceEntry& t : u.trace()) {
    const symsim::Request& q = t.request;
    bool dfuData = t.vid == 0xFFFF && ((q.bmRequestType == 0x21 && q.bRequest == 1) || (q.bmRequestType == 0xA1 && q.bRequest == 3));
    if (q.timeoutMs != (dfuData ? 10000u : 5000u)) {
      std::printf("    request #%llu has timeout %u ms\n", (unsigned long long)t.seq, q.timeoutMs);
      return false;
    }
  }
  return true;
}

// A unit like the owner's whose four mode images are synthetic ones of
// version 1.6.<build>: for the "cannot report page size" path.
symsim::UnitConfig oldXmosUnit(uint8_t build) {
  symsim::UnitConfig c = ownerUnit();
  c.xmosImages.clear();
  for (uint32_t id = 1; id <= 4; id++) {
    Bytes img = symsim::makeXmosImage(id, 118000 + id * 1280, 0x40000 + id);
    symsim::XmosImageInfo info;
    info.version[0] = 1;
    info.version[1] = 6;
    info.version[2] = build;
    info.name = "synthetic old mode image";
    c.registry.addXmos(img, info);
    c.xmosImages.push_back(img);
  }
  return c;
}

// One clean single-target flash, checked request for request against the SPEC tables.
FlowResult cleanFlash(Rig& r, const FlashRequest& q, const char* fileName, uint32_t endId, uint16_t pidBefore,
                      uint16_t pidAfter) {
  FlowResult f = r.eng().flash(q);
  CHECK(f.ok);
  printStop(f);
  Bytes image = file(fileName);
  CHECK(!image.empty());
  uint8_t type = q.target == Target::MainFpga ? 1 : q.target == Target::Slot1 ? 2 : q.target == Target::Slot2 ? 3 : 0;  // A:1390-1407
  std::vector<Rq> want = specReads(pidBefore, true, true, true);
  append(want, uniqueIdReads(pidBefore));
  want.push_back(specEnter(pidBefore));
  append(want, specArm(type));
  append(want, specDownload(image));
  append(want, specEnd(endId));
  append(want, specReads(pidAfter, false, true, true));
  append(want, uniqueIdReads(pidAfter));
  CHECK(sameRequests(traceOf(*r.unit), want, fileName));
  CHECK(auditClean(*r.unit));
  CHECK(timeoutsAsSpec(*r.unit));
  CHECK_EQ(r.transport->reEnumerations, 1);  // D7: once
  const symsim::Unit& u = *r.unit;
  if (type) CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF4)) >= 200);  // B.4 row 5
  CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x21, 0x00)) >= 7000);            // B.4 row 8
  if (endId) {
    CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF3)) >= 200);           // B.6 E1
    CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF5)) >= 13000);         // B.6 E2
  }
  CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF2)) >= 200);             // B.6 E3
  CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF0)) >= 12000);           // B.8 V1
  CHECK(gapAfterMs(u, indexOf(u, 0x0C60, 0x40, 0xF1)) >= 12000);           // B.3 row 4
  CHECK_EQ(f.sections.size(), 1);
  CHECK(threeSentences(f.stop) == false);  // no stop on a clean run
  return f;
}

}  // namespace

// ----------------------------------------------------------------- observe

TEST(flow_observe_sends_nothing_and_opens_nothing) {
  Rig r(ownerUnit(), "observe");
  FlowResult f = r.eng().observe();
  CHECK(f.ok);
  CHECK_EQ(r.unit->trace().size(), 0);
  CHECK_EQ(r.transport->opens, 0);
  CHECK_EQ(f.devices.size(), 1);
  CHECK(f.devices.size() == 1 && f.devices[0].vid == 0x0C60 && f.devices[0].pid == 0x000D && f.devices[0].location == 0x01130000);
  CHECK(nothingWritten(r));
  // A unit in update mode, and software that can hold it: reported, nothing refused, nothing sent.
  SimHost h;
  h.holders.push_back({"launchd job com.usbApogeeDaemon", "/Library/LaunchDaemons/com.usbApogeeDaemon.plist"});
  Rig u(currentUnit(0), "observe-update", h);
  f = u.eng().observe();
  CHECK(f.ok);
  CHECK_EQ(u.unit->trace().size(), 0);
  CHECK_EQ(u.transport->opens, 0);
  CHECK(f.devices.size() == 1 && f.devices[0].vid == 0xFFFF && f.devices[0].pid == 0xFFFE && f.devices[0].bcdDevice == 0x0008);
  CHECK_EQ(f.holders.size(), 1);
  CHECK(f.findings.size() == 1 && has(f.findings[0], "com.usbApogeeDaemon"));
}

// -------------------------------------------------------------------- read

TEST(flow_read_is_spec_b2) {
  Rig r(ownerUnit(), "read");
  uint64_t t0 = r.unit->nowUs();
  FlowResult f = r.eng().read();
  CHECK(f.ok);
  printStop(f);
  std::vector<Rq> want = specReads(0x000D, true, true, true);
  want.push_back(identifyOff(0x000D));
  CHECK(sameRequests(traceOf(*r.unit), want, "read"));
  // SPEC F: what the owner's unit reports.
  const Reads& a = f.after;
  CHECK(a.have && a.pid == 0x000D);
  CHECK(a.xmos[0] == 1 && a.xmos[1] == 6 && a.xmos[2] == 0x48);
  CHECK_EQ(a.mainFpga, 0x73);
  CHECK(a.boardType[0] == 2 && a.boardType[1] == 4);
  CHECK(a.statusRead[0] && a.statusRead[1] && a.status[0] == 0xB4 && a.status[1] == 0xB4);
  CHECK(a.hwRev[0] == 3 && a.hwRev[1] == 1);
  CHECK(a.moduleFpga[0] == 0x33 && a.moduleFpga[1] == 0x06);
  CHECK(a.imageIdRead && a.imageId == 1);
  // R2: the tool does not know when the unit appeared, so nothing is sent for 12 s.
  CHECK(r.unit->trace().size() > 0 && r.unit->trace()[0].startUs >= t0 + 12000000);
  CHECK(timeoutsAsSpec(*r.unit));
  CHECK(auditClean(*r.unit));
  CHECK(nothingWritten(r));
  CHECK_EQ(r.transport->opens, 1);
}

TEST(flow_read_asks_only_installed_slots_and_only_when_unit_can_report) {
  {  // slot 2 empty
    symsim::UnitConfig c = ownerUnit();
    c.slot[1] = symsim::SlotConfig();
    Rig r(c, "read-empty-slot2");
    FlowResult f = r.eng().read();
    CHECK(f.ok);
    std::vector<Rq> want = specReads(0x000D, true, true, false);
    want.push_back(identifyOff(0x000D));
    CHECK(sameRequests(traceOf(*r.unit), want, "empty slot 2"));
    CHECK(!f.after.moduleRead[1] && !f.after.statusRead[1] && f.after.boardType[1] == 0);
  }
  {  // MicPre8 (type 1) in slot 2: not an installed option board for the updater (GUI:1006-1025)
    symsim::UnitConfig c = ownerUnit();
    c.slot[1] = symsim::SlotConfig();
    c.slot[1].type = symsim::BoardType::MicPre8;
    Rig r(c, "read-micpre");
    FlowResult f = r.eng().read();
    CHECK(f.ok);
    std::vector<Rq> want = specReads(0x000D, true, true, false);
    want.push_back(identifyOff(0x000D));
    CHECK(sameRequests(traceOf(*r.unit), want, "MicPre8 in slot 2"));
    CHECK_EQ(f.after.boardType[1], 1);
    CHECK(!f.after.statusRead[1] && !f.after.revRead[1] && !f.after.moduleRead[1]);
    CHECK(f.decision.module[1].mark == Mark::NotApplicable && !f.decision.safe);
  }
  {  // XMOS 1.6.40: cannot report page size, so C0 F2 / C0 F3 are not sent (GUI:1028-1069)
    Rig r(oldXmosUnit(0x40), "read-old-xmos");
    FlowResult f = r.eng().read();
    CHECK(f.ok);
    printStop(f);
    std::vector<Rq> want = specReads(0x000D, true, true, true, false);
    want.push_back(identifyOff(0x000D));
    CHECK(sameRequests(traceOf(*r.unit), want, "old XMOS"));
    CHECK(f.after.xmos[2] == 0x40 && !f.after.statusRead[0] && !f.after.statusRead[1]);
    CHECK(f.decision.safe && !f.decision.canReport);
  }
  {  // each mode reads under its own product id
    const uint16_t pids[5] = {0, 0x000D, 0x000E, 0x000F, 0x0010};
    for (uint32_t id = 2; id <= 4; id++) {
      Rig r(currentUnit(id), "read-mode-" + std::to_string(id));
      FlowResult f = r.eng().read();
      CHECK(f.ok);
      std::vector<Rq> want = specReads(pids[id], true, true, true);
      want.push_back(identifyOff(pids[id]));
      CHECK(sameRequests(traceOf(*r.unit), want, "mode"));
      CHECK(f.after.imageIdRead && f.after.imageId == id);
    }
  }
}

// ------------------------------------------------------------- enter-leave

TEST(flow_enter_leave_is_b3_b4_rows_1_to_4_and_b7) {
  Rig r(ownerUnit(), "enter-leave");
  FlowResult f = r.eng().enterLeave();
  CHECK(f.ok);
  printStop(f);
  std::vector<Rq> want = specReads(0x000D, true, true, true);
  append(want, uniqueIdReads(0x000D));
  want.push_back(specEnter(0x000D));
  want.push_back(setConfig());            // B.4 row 2
  want.push_back(getState());             // B.4 row 4
  want.push_back(upd(0x40, 0xF2, 0, 0));  // B.7
  want.push_back(upd(0x40, 0xF0, 0, 0));
  append(want, specReads(0x000D, false, true, true));
  append(want, uniqueIdReads(0x000D));
  CHECK(sameRequests(traceOf(*r.unit), want, "enter-leave"));
  const symsim::Unit& u = *r.unit;
  CHECK(gapAfterMs(u, indexOf(u, 0x0C60, 0x40, 0xF1)) >= 12000);
  CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF2)) >= 200);
  CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x40, 0xF0)) >= 12000);
  // The bootloader answered 00 to GETSTATE.
  long g = indexOf(u, 0xFFFF, 0xA1, 0x05);
  CHECK(g >= 0 && u.trace()[size_t(g)].reply.data == Bytes{0x00});
  CHECK_EQ(r.transport->reEnumerations, 0);
  CHECK(timeoutsAsSpec(u));
  CHECK(auditClean(u));
  CHECK(nothingWritten(r));
  CHECK_EQ(r.unit->bootSettingSectorWrites(), 3);
  CHECK(r.unit->identity().pid == 0x000D && r.unit->mode() == symsim::Mode::App);
  CHECK(f.before.have && f.after.have && f.after.moduleFpga[1] == 0x06);
}

TEST(flow_arm_leave_is_b3_b4_complete_and_b7) {
  Rig r(ownerUnit(), "arm-leave");
  FlowResult f = r.eng().armLeave();
  CHECK(f.ok);
  printStop(f);
  std::vector<Rq> want = specReads(0x000D, true, true, true);
  append(want, uniqueIdReads(0x000D));
  want.push_back(specEnter(0x000D));
  append(want, specArm(0));  // XMOS: no image-type request
  want.push_back(upd(0x40, 0xF2, 0, 0));
  want.push_back(upd(0x40, 0xF0, 0, 0));
  append(want, specReads(0x000D, false, true, true));
  append(want, uniqueIdReads(0x000D));
  CHECK(sameRequests(traceOf(*r.unit), want, "arm-leave"));
  const symsim::Unit& u = *r.unit;
  CHECK_EQ(r.transport->reEnumerations, 1);
  CHECK(gapAfterMs(u, indexOf(u, 0xFFFF, 0x21, 0x00)) >= 7000);
  // GETSTATE answered 00 before DETACH and 02 before leaving.
  long g1 = indexOf(u, 0xFFFF, 0xA1, 0x05);
  long g2 = indexOf(u, 0xFFFF, 0xA1, 0x05, size_t(g1) + 1);
  CHECK(g1 >= 0 && g2 > g1);
  CHECK(u.trace()[size_t(g1)].reply.data == Bytes{0x00} && u.trace()[size_t(g2)].reply.data == Bytes{0x02});
  CHECK_EQ(countRequests(u, 0xFFFF, 0x21, 0x01), 0);
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF4), 0);
  CHECK(timeoutsAsSpec(u));
  CHECK(auditClean(u));
  CHECK(nothingWritten(r));
  CHECK_EQ(r.unit->bootSettingSectorWrites(), 3);
  CHECK(r.unit->identity().pid == 0x000D);
}

TEST(flow_enter_leave_from_other_modes_and_from_update_mode) {
  const uint16_t pids[5] = {0, 0x000D, 0x000E, 0x000F, 0x0010};
  for (uint32_t id = 2; id <= 4; id++) {
    Rig r(currentUnit(id), "enter-leave-mode-" + std::to_string(id));
    FlowResult f = r.eng().enterLeave();
    CHECK(f.ok);
    printStop(f);
    CHECK_EQ(r.unit->identity().pid, pids[id]);  // back in the mode it was in
    CHECK(auditClean(*r.unit));
    CHECK(nothingWritten(r));
  }
  // Found in update mode: B.3 is skipped; restore id 1 brings it back as Symphony.
  Rig r(currentUnit(0), "enter-leave-update");
  FlowResult f = r.eng().enterLeave();
  CHECK(f.ok);
  printStop(f);
  std::vector<Rq> want = {setConfig(), getState(), upd(0x40, 0xF2, 0, 0), upd(0x40, 0xF0, 0, 0)};
  append(want, specReads(0x000D, false, true, true));
  CHECK(sameRequests(traceOf(*r.unit), want, "enter-leave from update mode"));
  CHECK(auditClean(*r.unit));
  CHECK(nothingWritten(r));
}

TEST(flow_leave_and_start_image) {
  {
    Rig r(currentUnit(0), "leave");
    FlowResult f = r.eng().leave();
    CHECK(f.ok);
    printStop(f);
    std::vector<Rq> want = {setConfig(), upd(0x40, 0xF2, 0, 0), upd(0x40, 0xF0, 0, 0)};
    append(want, specReads(0x000D, false, true, true));
    CHECK(sameRequests(traceOf(*r.unit), want, "leave"));
    CHECK(auditClean(*r.unit));
    CHECK(nothingWritten(r));
  }
  {  // leave on a unit in app mode: refused, nothing sent
    Rig r(ownerUnit(), "leave-app");
    FlowResult f = r.eng().leave();
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK_EQ(r.unit->trace().size(), 0);
  }
  {  // SPEC B.9 "Start image (id)": 40 F3 id, 40 F2, 40 F0
    Rig r(ownerUnit(), "start-image-3");
    FlowResult f = r.eng().startImage(3);
    CHECK(f.ok);
    printStop(f);
    std::vector<Rq> want = specReads(0x000D, true, true, true);
    append(want, uniqueIdReads(0x000D));
    want.push_back(specEnter(0x000D));
    want.push_back(setConfig());
    want.push_back(upd(0x40, 0xF3, 3, 0));
    want.push_back(upd(0x40, 0xF2, 0, 0));
    want.push_back(upd(0x40, 0xF0, 0, 0));
    append(want, specReads(0x000F, false, true, true));
    CHECK(sameRequests(traceOf(*r.unit), want, "start-image"));
    CHECK_EQ(r.unit->identity().pid, 0x000F);
    CHECK(auditClean(*r.unit));
    Written w = written(r);
    CHECK(!w.mainTouched && !w.slot1Touched && !w.slot2Touched && !w.xmosBootTouched);
  }
  for (uint32_t bad : {0u, 5u, 6u}) {
    Rig r(ownerUnit(), "start-image-bad");
    FlowResult f = r.eng().startImage(bad);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
}

// -------------------------------------------------------------------- flash

TEST(flash_secondary_module_writes_only_the_secondary_flash) {
  Rig r(ownerUnit(), "flash-slot2");
  FlowResult f = cleanFlash(r, flashOf(Target::Slot2), "optionfpga_ad16.bin", 0, 0x000D, 0x000D);
  CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
  CHECK(f.fullyVerified);
  CHECK(f.before.moduleFpga[1] == 0x06 && f.after.moduleFpga[1] == 0x0F);
  // The simulator's record of what was written.
  Written w = written(r);
  CHECK(w.slot2Touched && !w.mainTouched && !w.slot1Touched && !w.xmosBootTouched);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::MainFpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::MainFpga).pagePrograms, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).pagePrograms, 0);
  CHECK(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).pagePrograms > 0);
  // The flash holds the file's bytes from offset 0.
  Bytes image = file("optionfpga_ad16.bin");
  symref::FlashSnapshot now = symref::snapshot(*r.unit);
  CHECK(now.fpga[2].size() >= image.size() && std::equal(image.begin(), image.end(), now.fpga[2].begin()));
  CHECK(r.unit->bootFlash().factoryIntact());
}

TEST(flash_primary_module_writes_only_the_primary_flash) {
  Rig r(ownerUnit(), "flash-slot1");
  FlowResult f = cleanFlash(r, flashOf(Target::Slot1), "optionfpga_p3.bin", 0, 0x000D, 0x000D);
  CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
  // The version before equals the version written: said, not hidden (SPEC B.8 V2).
  CHECK(f.sections.size() == 1 && has(f.sections[0].note, "proves only"));
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).blockErases, 128);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::MainFpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::MainFpga).pagePrograms, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).pagePrograms, 0);
  symref::FlashSnapshot now = symref::snapshot(*r.unit);
  CHECK(now.fpga[0] == r.before.fpga[0] && now.fpga[2] == r.before.fpga[2]);
  Bytes image = file("optionfpga_p3.bin");
  CHECK(std::equal(image.begin(), image.end(), now.fpga[1].begin()));
  CHECK(std::equal(now.boot.begin(), now.boot.begin() + symsim::BootFlash::kBootPartitionSize, r.before.boot.begin()));
}

TEST(flash_main_fpga_writes_only_the_main_flash) {
  Rig r(ownerUnit(), "flash-main");
  FlowResult f = cleanFlash(r, flashOf(Target::MainFpga), "symphonyiomainfpga.bin", 0, 0x000D, 0x000D);
  CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
  CHECK(r.unit->fpgaFlash(symsim::FlashId::MainFpga).blockErases > 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).pagePrograms, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).pagePrograms, 0);
  symref::FlashSnapshot now = symref::snapshot(*r.unit);
  CHECK(now.fpga[1] == r.before.fpga[1] && now.fpga[2] == r.before.fpga[2]);
  Bytes image = file("symphonyiomainfpga.bin");
  CHECK(std::equal(image.begin(), image.end(), now.fpga[0].begin()));
  CHECK(std::equal(now.boot.begin(), now.boot.begin() + symsim::BootFlash::kBootPartitionSize, r.before.boot.begin()));
}

TEST(flash_each_xmos_image_by_id) {
  // SPEC A.5: file and the id given to 40 F3; SPEC B.1: the product id of the mode that then starts.
  struct { uint32_t header; const char* file; uint32_t endId; uint16_t pidAfter; } cases[] = {
      {3, "SymphonyIOHDUpgrade.bin", 3, 0x000F},
      {2, "SymphonyIOStandaloneUpgrade.bin", 2, 0x000E},
      {4, "SymphonyIOUSBAudioUpgrade.bin", 4, 0x0010},
      {1, "SymphonyIOUpgrade.bin", 1, 0x000D}};
  for (auto& c : cases) {
    Rig r(ownerUnit(), std::string("flash-xmos-") + std::to_string(c.header));
    FlowResult f = cleanFlash(r, flashOf(Target::Xmos, c.header), c.file, c.endId, 0x000D, c.pidAfter);
    CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
    CHECK(f.after.imageIdRead && f.after.imageId == c.endId);
    CHECK_EQ(r.unit->identity().pid, c.pidAfter);
    // No FPGA flash is touched by an XMOS section, and no image-type request is sent.
    Written w = written(r);
    CHECK(!w.mainTouched && !w.slot1Touched && !w.slot2Touched);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 0);
    CHECK(bootHolds(*r.unit, file(c.file)));
    CHECK(r.unit->bootFlash().factoryIntact());
  }
}

TEST(flash_ethernet_test_image_is_sent_but_reported_unconfirmable) {
  // SPEC A.5: the Ethernet image is ended with id 1. SPEC B.8 V3: "sent, the unit cannot confirm it".
  Rig r(ownerUnit(), "flash-xmos-ethernet");
  FlowResult f = cleanFlash(r, flashOf(Target::Xmos, 6), "EthernetFunctionalTestUpgrade.bin", 1, 0x000D, 0x000D);
  CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::SentUnconfirmable);
  CHECK(!f.fullyVerified);
  CHECK(has(f.summary, "cannot confirm"));
  CHECK(bootHolds(*r.unit, file("EthernetFunctionalTestUpgrade.bin")));
  Written w = written(r);
  CHECK(!w.mainTouched && !w.slot1Touched && !w.slot2Touched);
}

TEST(flash_safe_family_for_a_512_byte_page_module) {
  // SPEC A.3 item 4: either installed slot with 512-byte pages puts the whole unit on the Safe set.
  symsim::UnitConfig c = ownerUnit();
  c.slot[1].flash.page512 = true;
  Rig r(c, "flash-slot2-512");
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(f.decision.safe);
  CHECK(f.decision.module[1].image && std::string(f.decision.module[1].image->file) == "SafeFPGAoptionfpga_ad16.bin");
  // What was sent is the Safe file, block for block.
  std::vector<Rq> got = updateModeOnly(traceOf(*r.unit));
  std::vector<Rq> want = specArm(3);
  append(want, specDownload(file("SafeFPGAoptionfpga_ad16.bin")));
  append(want, specEnd(0));
  CHECK(sameRequests(got, want, "Safe module image"));
  CHECK(auditClean(*r.unit));
  Written w = written(r);
  CHECK(w.slot2Touched && !w.mainTouched && !w.slot1Touched && !w.xmosBootTouched);
  // What such a write does on a real 512-byte-page module is not known (SPEC
  // G unknown 6). The simulator's model is that the bootloader's 528-byte
  // layout lands misplaced and the module does not load. The engine must then
  // say so, not report success.
  CHECK(!r.unit->app().moduleLoaded[1]);
  CHECK(!f.ok && f.stop.where == Where::VerifyMismatch);
  CHECK(has(f.stop.what, "slot 2") && has(f.stop.what, "0E"));
  CHECK(threeSentences(f.stop));
  // The normal file named explicitly for this unit is refused before anything is sent to update mode.
  Rig n(c, "flash-slot2-512-normal");
  FlashRequest q = flashOf(Target::Slot2);
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult g = n.eng().flash(q);
  CHECK(!g.ok && g.stop.where == Where::Refusal);
  CHECK(has(g.stop.what, "SafeFPGAoptionfpga_ad16.bin"));
  CHECK_EQ(countRequests(*n.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK(nothingWritten(n));
}

// ------------------------------------------------------------------- update

TEST(update_owner_unit_writes_only_the_secondary_module) {
  Rig r(ownerUnit(), "update-owner");
  FlowResult f = r.eng().update(false);
  CHECK(f.ok);
  printStop(f);
  std::vector<Rq> want = specReads(0x000D, true, true, true);
  append(want, uniqueIdReads(0x000D));
  want.push_back(specEnter(0x000D));
  append(want, specArm(3));
  append(want, specDownload(file("optionfpga_ad16.bin")));
  append(want, specEnd(0));
  append(want, specReads(0x000D, false, true, true));
  append(want, uniqueIdReads(0x000D));
  want.push_back(identifyOff(0x000D));
  CHECK(sameRequests(traceOf(*r.unit), want, "update, owner's unit"));
  CHECK(auditClean(*r.unit));
  CHECK(f.fullyVerified);
  // Eight sections reported: seven skipped with a reason, one verified.
  CHECK_EQ(f.sections.size(), 8);
  int verified = 0, skipped = 0;
  for (const SectionResult& s : f.sections) {
    if (s.outcome == SectionResult::Outcome::Verified) { verified++; CHECK(s.target == Target::Slot2 && s.file == "optionfpga_ad16.bin"); }
    if (s.outcome == SectionResult::Outcome::Skipped) { skipped++; CHECK(!s.note.empty()); }
  }
  CHECK(verified == 1 && skipped == 7);
  Written w = written(r);
  CHECK(w.slot2Touched && !w.mainTouched && !w.slot1Touched && !w.xmosBootTouched);
  // Progress as SPEC A.1: nine steps ending at 100.
  CHECK(r.status.size() == 9 && r.status.front().first == 0 && r.status.back().first == 100);
  CHECK(r.status.size() == 9 && r.status.back().second == "Update Complete!!");
}

TEST(update_up_to_date_unit_sends_only_the_reads) {
  for (uint32_t id = 1; id <= 4; id++) {
    Rig r(currentUnit(id), "update-current-" + std::to_string(id));
    FlowResult f = r.eng().update(false);
    CHECK(f.ok);
    CHECK(f.summary == "All Firmware Up to Date.");
    CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
    CHECK_EQ(updateModeOnly(traceOf(*r.unit)).size(), 0);
    CHECK(nothingWritten(r));
    CHECK(auditClean(*r.unit));
  }
}

// --------------------------------------- against Apogee's code (ref/, stage 2)

namespace {

// Runs Apogee's flow and ours on identical simulated units and compares what
// reached the bootloader and what the flashes hold afterwards.
void differential(const char* flow) {
  symref::FlowSpec spec = symref::makeFlow(flow);
  symref::FlowRun apogee = symref::runFlow(spec, symref::ShimConfig());
  CHECK(apogee.outcome == symref::Outcome::Success);

  Rig r(spec.unit, std::string("diff-") + flow);
  FlowResult f = r.eng().update(spec.script.force);
  CHECK(f.ok);
  printStop(f);

  std::vector<Rq> theirs = updateModeOnly(traceOf(*apogee.unit));
  std::vector<Rq> ours;
  size_t getStates = 0;
  for (const Rq& q : updateModeOnly(traceOf(*r.unit))) {
    // SPEC B.4 rows 4 and 11 (D6) add GETSTATE; the original sends none.
    if (q == getState()) {
      getStates++;
      continue;
    }
    ours.push_back(q);
  }
  size_t written = 0;
  for (const SectionResult& s : f.sections)
    if (s.outcome != SectionResult::Outcome::Skipped) written++;
  CHECK_EQ(getStates, 2 * written);
  if (std::string(flow) == "update-mode-start") {
    // A unit found in update mode is first restarted with B.7 (this engine's
    // addition; the original sends nothing there). Those three requests are
    // checked and removed.
    CHECK(ours.size() > 3 && ours[0] == setConfig() && ours[1] == upd(0x40, 0xF2, 0, 0) && ours[2] == upd(0x40, 0xF0, 0, 0));
    if (ours.size() > 3) ours.erase(ours.begin(), ours.begin() + 3);
  }
  CHECK(theirs.size() > 1000);
  CHECK(sameRequests(ours, theirs, flow));

  // Same sections, same files, same ids, same order as the original ran them.
  std::vector<const SectionResult*> mine;
  for (const SectionResult& s : f.sections)
    if (s.outcome != SectionResult::Outcome::Skipped) mine.push_back(&s);
  CHECK_EQ(mine.size(), apogee.sections.size());
  for (size_t i = 0; i < mine.size() && i < apogee.sections.size(); i++) {
    const symref::Section& a = apogee.sections[i];
    CHECK(mine[i]->file == a.file);
    int idOrType = mine[i]->target == Target::Xmos ? int(mine[i]->endId) : int(imageTypeOf(mine[i]->target));
    CHECK_EQ(idOrType, a.idOrType);
    CHECK_EQ(mine[i]->target != Target::Xmos, a.fpga);
  }

  // The flashes end up byte for byte as the original leaves them.
  symref::FlashSnapshot now = symref::snapshot(*r.unit);
  for (int i = 0; i < 3; i++) CHECK(now.fpga[i] == apogee.after.fpga[i]);
  CHECK(now.boot == apogee.after.boot);
  CHECK(r.unit->identity().pid == apogee.unit->identity().pid);
  CHECK(auditClean(*r.unit));
  CHECK(timeoutsAsSpec(*r.unit));
}

}  // namespace

TEST(differential_update_secondary_module) { differential("update-secondary"); }
TEST(differential_force_from_symphony) { differential("force-symphony"); }
TEST(differential_force_from_standalone) { differential("force-standalone"); }
TEST(differential_force_from_hd) { differential("force-hd"); }
TEST(differential_force_from_usb_audio) { differential("force-usbaudio"); }
TEST(differential_unit_needing_everything) { differential("everything"); }
TEST(differential_start_in_update_mode) { differential("update-mode-start"); }

TEST(update_force_sections_and_order_from_hd_mode) {
  // SPEC A.5 row "Pro Tools HD": Symphony, Standalone, USB Audio, Ethernet (id 1), HD last; then main FPGA (A.4).
  Rig r(currentUnit(3), "force-hd-order");
  FlowResult f = r.eng().update(true);
  CHECK(f.ok);
  printStop(f);
  struct { const char* file; uint32_t id; } want[6] = {{"SymphonyIOUpgrade.bin", 1}, {"SymphonyIOStandaloneUpgrade.bin", 2},
      {"SymphonyIOUSBAudioUpgrade.bin", 4}, {"EthernetFunctionalTestUpgrade.bin", 1}, {"SymphonyIOHDUpgrade.bin", 3},
      {"symphonyiomainfpga.bin", 0}};
  std::vector<const SectionResult*> ran;
  for (const SectionResult& s : f.sections)
    if (s.outcome != SectionResult::Outcome::Skipped) ran.push_back(&s);
  CHECK_EQ(ran.size(), 6);
  for (size_t i = 0; i < 6 && i < ran.size(); i++) {
    CHECK(ran[i]->file == want[i].file);
    CHECK_EQ(ran[i]->endId, want[i].id);
  }
  // The id sequence that reached the bootloader, from the simulator's record.
  std::vector<int> ids;
  for (const symsim::TraceEntry& t : r.unit->trace())
    if (t.vid == 0xFFFF && t.request.bmRequestType == 0x40 && t.request.bRequest == 0xF3) ids.push_back(t.request.wValue);
  CHECK(ids == (std::vector<int>{1, 2, 4, 1, 3}));
  CHECK_EQ(r.unit->identity().pid, 0x000F);  // back in HD
  // The Ethernet section makes the run "not fully verified" (SPEC B.8 V3).
  CHECK(!f.fullyVerified);
  CHECK(has(f.summary, "not fully verified"));
  // Modules were current: re-evaluated and left alone.
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);
  CHECK(r.unit->fpgaFlash(symsim::FlashId::MainFpga).blockErases > 0);
}

TEST(update_force_does_not_force_a_512_byte_page_module) {
  // SPEC A.4 / GUI:1192-1224, 1855: fDoNotForce. The 512-page slot holds its current Safe image.
  symsim::UnitConfig c = currentUnit(1);
  c.mainFpga.image = file("SafeFPGAsymphonyiomainfpga.bin");
  c.slot[0].flash.image = file("SafeFPGAoptionfpga_p3.bin");
  c.slot[1].flash.image = file("SafeFPGAoptionfpga_ad16.bin");
  c.slot[1].flash.page512 = true;
  Rig r(c, "force-512");
  FlowResult f = r.eng().update(true);
  CHECK(f.ok);
  printStop(f);
  CHECK(f.decision.safe);
  CHECK(f.decision.module[1].doNotForce && f.decision.module[1].mark == Mark::No);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).blockErases, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot2Fpga).pagePrograms, 0);
  CHECK_EQ(r.unit->fpgaFlash(symsim::FlashId::Slot1Fpga).blockErases, 0);  // current, re-evaluated, left alone
  // The main FPGA was forced, with the Safe file.
  bool mainSafe = false;
  for (const SectionResult& s : f.sections)
    if (s.target == Target::MainFpga && s.outcome == SectionResult::Outcome::Verified) mainSafe = s.file == "SafeFPGAsymphonyiomainfpga.bin";
  CHECK(mainSafe);
  CHECK(auditClean(*r.unit));
}

TEST(update_old_xmos_unit_writes_xmos_first_then_decides_modules) {
  // SPEC A.3 item 7: a unit that cannot report page size takes the XMOS
  // images first; the FPGA rows are decided from the read that follows.
  symsim::UnitConfig c = oldXmosUnit(0x40);
  Rig r(c, "update-old-xmos");
  FlowResult f = r.eng().update(false);
  CHECK(f.ok);
  printStop(f);
  CHECK(!f.decision.canReport);
  CHECK(f.decision.module[0].mark == Mark::Unknown && f.decision.module[1].mark == Mark::Unknown);
  // Order on the bus: every 40 F3 (XMOS end) before the only 40 F4 (module).
  const symsim::Unit& u = *r.unit;
  long firstF4 = indexOf(u, 0xFFFF, 0x40, 0xF4);
  long lastF3 = -1;
  for (long i = indexOf(u, 0xFFFF, 0x40, 0xF3); i >= 0; i = indexOf(u, 0xFFFF, 0x40, 0xF3, size_t(i) + 1)) lastF3 = i;
  CHECK(lastF3 >= 0 && firstF4 > lastF3);
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF3), 5);
  // After the XMOS update the unit reports 528-byte pages, so the normal AD16 image is chosen and written.
  CHECK_EQ(countRequests(u, 0xFFFF, 0x40, 0xF4), 1);
  CHECK(firstF4 >= 0 && u.trace()[size_t(firstF4)].request.wValue == 3);
  CHECK(f.after.xmos[2] == 0x48 && f.after.moduleFpga[1] == 0x0F && f.after.mainFpga == 0x73);
  Bytes image = file("optionfpga_ad16.bin");
  symref::FlashSnapshot now = symref::snapshot(u);
  CHECK(std::equal(image.begin(), image.end(), now.fpga[2].begin()));
  CHECK_EQ(u.fpgaFlash(symsim::FlashId::MainFpga).blockErases, 0);
  CHECK_EQ(u.fpgaFlash(symsim::FlashId::Slot1Fpga).blockErases, 0);
  CHECK(auditClean(u));
}
