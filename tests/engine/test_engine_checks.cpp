// Stage 3: the checks the engine makes on what a unit ANSWERS, as opposed to
// whether a request completed.
//
// The simulator's fault rules can fail a request; they cannot make the unit
// complete it and answer something else. These tests put a Tamper transport
// (support.hpp) between the engine and the simulator's transport: the
// simulated unit does what stage 1 models, and the reply, the handle's
// identity or the registry listing is changed on its way to the engine.
//
// Every expectation here is written from the SPEC rows named in the test:
//   B.5 S0, Sn, SZ ("State other than 5 ... stop"; SZ expects state 2),
//   B.5 Dn (a block is 64 bytes), B.8 V2 (the written target's version, the
//   other targets unchanged), R1 (the handle's ids), B.4 rows 7 and 8, E.1
//   (image checks before anything is sent), E.6 (the three sentences).
// "What was written" is taken from the simulator's record.
#include <functional>

#include "descriptor_cache.hpp"
#include "support.hpp"

using namespace symfw;
using namespace es;
using symsim::Mode;

namespace {

std::vector<Rq> readsEnter() {
  std::vector<Rq> v = specReads(0x000D, true, true, true);
  append(v, uniqueIdReads(0x000D));
  v.push_back(specEnter(0x000D));
  return v;
}
size_t dnloads(const symsim::Unit& u) { return countRequests(u, 0xFFFF, 0x21, 0x01); }
bool fpgaUntouched(const Rig& r, symsim::FlashId id) {
  const symsim::At45& f = r.unit->fpgaFlash(id);
  int i = id == symsim::FlashId::MainFpga ? 0 : id == symsim::FlashId::Slot1Fpga ? 1 : 2;
  return f.blockErases == 0 && f.pagePrograms == 0 && symref::snapshot(*r.unit).fpga[i] == r.before.fpga[i];
}
bool isRestart(const Setup& s) { return s.bmRequestType == 0x40 && s.bRequest == 0xF0; }
void show(const char* name, const FlowResult& f) {
  std::printf("    %s: (%s) %s\n", name, toString(f.stop.where), f.stop.text().c_str());
}
// A unit like the owner's whose mode images report 1.6.<build> (as in test_engine_flows.cpp).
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
// A folder of symbolic links to Apogee's files (no copies) in which one name
// points at a different file.
std::string linksWith(const std::string& name, const std::string& wrongName, const std::string& pointsTo) {
  std::string dir = std::string(kTmp) + "/" + name + "-links";
  ::mkdir(dir.c_str(), 0755);
  std::vector<std::string> names;
  for (const ImageSpec& s : imageTable()) names.push_back(s.file);
  names.push_back("UpdateVersionsList.plist");
  for (const std::string& n : names) {
    std::string link = dir + "/" + n;
    ::unlink(link.c_str());
    if (::symlink((imageDir() + "/" + (n == wrongName ? pointsTo : n)).c_str(), link.c_str()) != 0) return "";
  }
  return dir;
}

}  // namespace

// ------------------------------------------------- the rig itself is neutral

TEST(tamper_rig_without_hooks_changes_nothing) {
  // Control for every test below: through a Tamper with no hook set the
  // flow completes and verifies, so a stop in the other tests is caused by
  // the one thing each of them changes.
  TRig r(ownerUnit(), "tamper-control");
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  printStop(f);
  CHECK(f.ok && f.fullyVerified);
  CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
  Written w = written(r);
  CHECK(w.slot2Touched && !w.slot1Touched && !w.mainTouched && !w.xmosBootTouched);
  CHECK(auditClean(*r.unit));
}

// ------------------------------------------------------- B.5 S0, Sn and SZ

TEST(getstatus_answering_ok_with_a_wrong_reply_stops_at_s0_sn_and_sz) {
  // SPEC B.5: S0 and Sn expect 00 00 00 00 05 00, SZ expects 00 00 00 00 02 00;
  // "State other than 5 ... stop". The request itself completes here.
  Bytes image = file("optionfpga_ad16.bin");
  const size_t all = specDownload(image).size();  // 2 x (5337 full + remainder + zero-length)
  CHECK_EQ(all, 2 * 5339);
  struct Case {
    const char* name;
    unsigned nth;  // which GETSTATUS of the run, from 1
    std::function<void(Transfer&)> change;
    Where where;
    size_t dlRequests;  // download requests on the bus when it stops
    const char* text;
    const char* reply;  // as the message must quote it; nullptr = not checked
  };
  auto state = [](uint8_t st) { return [st](Transfer& t) { t.data[4] = st; }; };
  std::vector<Case> cases = {
      {"s0-error-state", 1, state(0x0A), Where::Block0, 2, "after block 0", "00 00 00 00 0A 00"},
      {"s0-idle-state", 1, state(0x02), Where::Block0, 2, "after block 0", "00 00 00 00 02 00"},
      {"s0-dnbusy-state", 1, state(0x04), Where::Block0, 2, "after block 0", "00 00 00 00 04 00"},
      {"s0-status-not-ok", 1, [](Transfer& t) { t.data[0] = 0x0E; }, Where::Block0, 2, "after block 0", "0E 00 00 00 05 00"},
      {"s0-five-bytes", 1, [](Transfer& t) { t.data.resize(5); t.transferred = 5; }, Where::Block0, 2, "after block 0", nullptr},
      {"s100-error-state", 101, state(0x0A), Where::MidDownload, 202, "after block 100", "00 00 00 00 0A 00"},
      {"s100-idle-state", 101, state(0x02), Where::MidDownload, 202, "after block 100", "00 00 00 00 02 00"},
      {"s100-string-index", 101, [](Transfer& t) { t.data[5] = 1; }, Where::MidDownload, 202, "after block 100", "00 00 00 00 05 01"},
      {"s-remainder-error-state", 5338, state(0x0A), Where::MidDownload, all - 2, "after the remainder block", "00 00 00 00 0A 00"},
      {"sz-still-dnload-idle", 5339, state(0x05), Where::EndOfData, all, "after the zero-length block", "00 00 00 00 05 00"},
      {"sz-manifest-state", 5339, state(0x06), Where::EndOfData, all, "after the zero-length block", "00 00 00 00 06 00"},
      {"sz-error-state", 5339, state(0x0A), Where::EndOfData, all, "after the zero-length block", "00 00 00 00 0A 00"},
  };
  for (Case& c : cases) {
    TRig r(ownerUnit(), std::string("gs-") + c.name);
    unsigned seen = 0;
    bool changed = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (!isGetStatus(s) || ++seen != c.nth) return;
      // The simulated bootloader answered the SPEC's reply; only then is it changed.
      if (t.io == Io::Ok && t.data.size() == 6) {
        c.change(t);
        changed = true;
      }
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(changed);
    CHECK(!f.ok);
    if (f.stop.where != c.where || !has(f.stop.what, c.text)) show(c.name, f);
    CHECK(f.stop.where == c.where);
    CHECK(has(f.stop.what, c.text));
    if (c.reply) CHECK(has(f.stop.what, c.reply));
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "secondary module"));
    CHECK(has(f.stop.next, "board type 4") && has(f.stop.next, "optionfpga_ad16.bin"));
    // The bus: the SPEC's requests up to that GETSTATUS and nothing after it.
    // No further block, no zero-length block, no end sequence, no leave.
    std::vector<Rq> want = readsEnter();
    append(want, specArm(3));
    std::vector<Rq> dl = specDownload(image);
    want.insert(want.end(), dl.begin(), dl.begin() + long(c.dlRequests));
    CHECK(sameRequests(traceOf(*r.unit), want, c.name));
    CHECK(auditClean(*r.unit));
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
    CHECK(!written(r).xmosBootTouched);
    CHECK(f.sections.empty() && !f.fullyVerified);
  }
}

TEST(getstatus_wrong_state_on_an_xmos_image_stops_before_the_end_sequence) {
  // The same rows for the XMOS flash: with SZ not answering state 2 the
  // restore id must not be set and the unit must not be told to restart.
  Bytes image = file("SymphonyIOHDUpgrade.bin");
  const size_t all = specDownload(image).size();
  CHECK_EQ(all, 2 * 1953);
  for (int which = 0; which < 2; which++) {
    TRig r(ownerUnit(), which ? "gs-xmos-sz" : "gs-xmos-s0");
    unsigned seen = 0, nth = which ? 1953 : 1;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isGetStatus(s) && ++seen == nth && t.data.size() == 6) t.data[4] = 0x0A;
    };
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok && f.stop.where == (which ? Where::EndOfData : Where::Block0));
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "header id 3"));
    std::vector<Rq> want = readsEnter();
    append(want, specArm(0));
    std::vector<Rq> dl = specDownload(image);
    want.insert(want.end(), dl.begin(), dl.begin() + long(which ? all : 2));
    CHECK(sameRequests(traceOf(*r.unit), want, "xmos getstatus"));
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF3), 0);
    CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF0), 0);
    CHECK(r.unit->bootFlash().factoryIntact());
    CHECK(auditClean(*r.unit));
  }
}

// ----------------------------------------------------------------- B.5 Dn

TEST(dnload_block_with_a_short_data_stage_stops) {
  // SPEC B.5: D0 and Dn carry 64 bytes, DN carries size % 64. A request that
  // completes having moved fewer bytes is not a written block.
  Bytes image = file("optionfpga_ad16.bin");
  const size_t all = specDownload(image).size();
  struct Case {
    const char* name;
    uint16_t block;
    uint32_t moved;
    Where where;
    size_t dlRequests;
    const char* text;
  } cases[] = {
      {"block-0-moved-0", 0, 0, Where::Block0, 1, "Block 0"},
      {"block-0-moved-63", 0, 63, Where::Block0, 1, "Block 0"},
      {"block-100-moved-32", 100, 32, Where::MidDownload, 201, "Block 100 of 5338"},
      {"block-5336-moved-63", 5336, 63, Where::MidDownload, 2 * 5336 + 1, "Block 5336 of 5338"},
      {"remainder-moved-10-of-50", 5337, 10, Where::MidDownload, all - 3, "remainder block 5337 (50 bytes)"},
  };
  for (auto& c : cases) {
    TRig r(ownerUnit(), std::string("short-") + c.name);
    bool changed = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isDnload(s) && s.wValue == c.block && s.wLength != 0 && t.io == Io::Ok) {
        t.transferred = c.moved;
        changed = true;
      }
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(changed);
    CHECK(!f.ok);
    if (f.stop.where != c.where || !has(f.stop.what, c.text)) show(c.name, f);
    CHECK(f.stop.where == c.where);
    CHECK(has(f.stop.what, c.text));
    CHECK(threeSentences(f.stop));
    std::vector<Rq> want = readsEnter();
    append(want, specArm(3));
    std::vector<Rq> dl = specDownload(image);
    want.insert(want.end(), dl.begin(), dl.begin() + long(c.dlRequests));
    // Not resent, no GETSTATUS, no zero-length block, no end sequence.
    CHECK(sameRequests(traceOf(*r.unit), want, c.name));
    CHECK(auditClean(*r.unit));
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
  }
}

// ------------------------------------------------------------- B.8 V2, FPGA

TEST(verify_after_an_fpga_write_compares_the_written_target_and_every_other_value) {
  // SPEC B.8 V2: "FPGA image: byte 0 of that target's version = the list
  // value used; the other targets unchanged from B.3 row 2." The owner's
  // unit: XMOS 1.6.48, main 73, slot 1 type 2 at 33, slot 2 type 4 at 06.
  // List values (SPEC A.3): main 73, optionfpga_p3 33, ad16FPGA F.
  struct Case {
    const char* name;
    Target target;
    uint8_t req;
    uint16_t index;
    int byte;
    uint8_t value;
    const char* got;   // what the message must say the unit reports
    const char* want;  // and what it must say was written or read before
  } cases[] = {
      {"main-reads-72", Target::MainFpga, 0xA0, 1, 0, 0x72, "main FPGA version 72", "73 was written"},
      {"main-reads-74", Target::MainFpga, 0xA0, 1, 0, 0x74, "main FPGA version 74", "73 was written"},
      {"main-xmos-changed", Target::MainFpga, 0xA0, 0, 2, 0x47, "XMOS version 01.06.47", "01.06.48 was read before"},
      {"main-slot1-type-changed", Target::MainFpga, 0xA1, 0, 0, 3, "slot 1 board type 3", "2 was read before"},
      {"main-slot2-type-changed", Target::MainFpga, 0xA1, 1, 0, 5, "slot 2 board type 5", "4 was read before"},
      {"main-slot1-version-changed", Target::MainFpga, 0xA0, 2, 0, 0x32, "slot 1 FPGA version 32", "33 was read before"},
      {"main-slot2-version-changed", Target::MainFpga, 0xA0, 3, 0, 0x07, "slot 2 FPGA version 07", "06 was read before"},
      {"slot2-still-reads-06", Target::Slot2, 0xA0, 3, 0, 0x06, "module FPGA version 06 for slot 2", "0F was written"},
      {"slot2-main-changed", Target::Slot2, 0xA0, 1, 0, 0x72, "main FPGA version 72", "73 was read before"},
      {"slot2-xmos-changed", Target::Slot2, 0xA0, 0, 1, 0x05, "XMOS version 01.05.48", "01.06.48 was read before"},
      {"slot2-slot1-version-changed", Target::Slot2, 0xA0, 2, 0, 0x31, "slot 1 FPGA version 31", "33 was read before"},
      {"slot2-slot1-type-changed", Target::Slot2, 0xA1, 0, 0, 3, "slot 1 board type 3", "2 was read before"},
      {"slot2-own-type-changed", Target::Slot2, 0xA1, 1, 0, 5, "slot 2 board type 5", "4 was read before"},
      {"slot1-reads-32", Target::Slot1, 0xA0, 2, 0, 0x32, "module FPGA version 32 for slot 1", "33 was written"},
      {"slot1-slot2-version-changed", Target::Slot1, 0xA0, 3, 0, 0x07, "slot 2 FPGA version 07", "06 was read before"},
      {"slot1-main-changed", Target::Slot1, 0xA0, 1, 0, 0x00, "main FPGA version 00", "73 was read before"},
  };
  for (auto& c : cases) {
    TRig r(ownerUnit(), std::string("v2-") + c.name);
    bool restarted = false, changed = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isRestart(s)) restarted = true;
      // Only the read made after the write and the restart is changed.
      if (restarted && isAppRead(s, c.req, c.index) && t.io == Io::Ok && int(t.data.size()) > c.byte) {
        t.data[size_t(c.byte)] = c.value;
        changed = true;
      }
    };
    FlowResult f = r.eng().flash(flashOf(c.target));
    CHECK(changed);
    CHECK(!f.ok);
    if (f.stop.where != Where::VerifyMismatch || !has(f.stop.what, c.got) || !has(f.stop.what, c.want)) show(c.name, f);
    CHECK(f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, "The unit runs but reports"));
    CHECK(has(f.stop.what, c.got));
    CHECK(has(f.stop.what, c.want));
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "Symphony mode"));
    // Never reported as verified.
    CHECK(f.sections.empty() && !f.fullyVerified && !has(f.summary, "Verified"));
    // The write itself took place on the named flash only (simulator's record),
    // and nothing was sent after the reads that found the difference.
    Written w = written(r);
    CHECK_EQ(w.mainTouched, c.target == Target::MainFpga);
    CHECK_EQ(w.slot1Touched, c.target == Target::Slot1);
    CHECK_EQ(w.slot2Touched, c.target == Target::Slot2);
    CHECK(!w.xmosBootTouched);
    const std::vector<Rq> final = traceOf(*r.unit);
    CHECK(final.size() >= 3);
    CHECK(final[final.size() - 3] == rq(0x0C60, 0x000D, 0xC0, 0xA6, 0, 0, 1));
    CHECK(final[final.size() - 2] == uniqueIdReads(0x000D)[0]);
    CHECK(final[final.size() - 1] == uniqueIdReads(0x000D)[1]);
    CHECK(auditClean(*r.unit));
  }
}

TEST(verify_notes_a_slot_that_reported_no_version_before_and_reports_one_after) {
  // The one exception the engine makes to "unchanged" (reports/stage-engine.md,
  // additions): a slot that reported 00 before the write and a version after
  // it is noted in the result, and the section is still verified. The
  // reverse (a version before, 00 after) is a mismatch.
  {
    TRig r(ownerUnit(), "v2-other-slot-appears");
    bool restarted = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isRestart(s)) restarted = true;
      if (!restarted && isAppRead(s, 0xA0, 2) && t.io == Io::Ok) t.data[0] = 0x00;  // slot 1 before
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    printStop(f);
    CHECK(f.ok);
    CHECK(f.sections.size() == 1 && f.sections[0].outcome == SectionResult::Outcome::Verified);
    CHECK(f.sections.size() == 1 && has(f.sections[0].note, "slot 1 reported no FPGA version before the write (00) and reports 33 now"));
    CHECK(has(f.summary, "slot 1 reported no FPGA version before"));
  }
  {
    TRig r(ownerUnit(), "v2-other-slot-vanishes");
    bool restarted = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isRestart(s)) restarted = true;
      if (restarted && isAppRead(s, 0xA0, 2) && t.io == Io::Ok) t.data[0] = 0x00;  // slot 1 after
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, "slot 1 FPGA version 00") && has(f.stop.what, "33 was read before"));
  }
}

// ------------------------------------------------------------- B.8 V2, XMOS

TEST(verify_after_an_xmos_image_checks_product_id_version_and_running_image_id) {
  // SPEC B.8 V2: "XMOS image: version 01 06 48 and running image id = the id
  // written"; V1: the product id of that image's mode. HD image, id 3: the
  // unit must come back as 0C60:000F reporting 1.6.48 and image id 3.
  struct Case {
    const char* name;
    uint32_t headerId;
    uint16_t pid;      // 0 = as the unit enumerates
    int a6;            // -1 unchanged, -2 the read stalls, else the id answered
    int build;         // -1 unchanged, else byte 2 of the version
    const char* got;
    const char* want;
  } cases[] = {
      {"hd-version-47", 3, 0, -1, 0x47, "version 01.06.47", "1.6.48 was written"},
      {"hd-image-id-1", 3, 0, 1, -1, "running image id 1", "id 3 was written"},
      {"hd-returns-as-standalone", 3, 0x000E, 2, -1, "product id 000E (Standalone mode)", "image id 3"},
      // The image-id read fails (B.2 row 12: log, continue with the PID as the mode): the PID alone must catch it.
      {"hd-returns-as-standalone-no-image-id", 3, 0x000E, -2, -1, "product id 000E (Standalone mode)", "image id 3"},
      // Ethernet test image: ended with id 1, so the Symphony image must start (D-E2).
      {"ethernet-returns-as-hd", 6, 0x000F, -2, -1, "product id 000F (Pro Tools HD mode)", "image id 1"},
      {"ethernet-image-id-3", 6, 0, 3, -1, "running image id 3", "id 1 was written"},
  };
  for (auto& c : cases) {
    TRig r(ownerUnit(), std::string("v2x-") + c.name);
    bool restarted = false;
    const uint16_t realPid = c.headerId == 3 ? 0x000F : 0x000D;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isRestart(s)) restarted = true;
      if (!restarted || t.io != Io::Ok) return;
      if (c.build >= 0 && isAppRead(s, 0xA0, 0) && t.data.size() == 3) t.data[2] = uint8_t(c.build);
      if (isAppRead(s, 0xA6, 0)) {
        if (c.a6 >= 0) t.data[0] = uint8_t(c.a6);
        if (c.a6 == -2) {
          t.io = Io::Stall;
          t.data.clear();
          t.transferred = 0;
        }
      }
    };
    if (c.pid) {
      r.tamper.onList = [&](std::vector<DeviceInfo>& v) {
        for (DeviceInfo& d : v)
          if (restarted && d.vid == 0x0C60) d.pid = c.pid;
      };
      r.tamper.onIdentity = [&](uint16_t& vid, uint16_t& pid) {
        if (restarted && vid == 0x0C60) pid = c.pid;
      };
    }
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, c.headerId));
    CHECK(restarted);
    CHECK(!f.ok);
    if (f.stop.where != Where::VerifyMismatch || !has(f.stop.what, c.got) || !has(f.stop.what, c.want)) show(c.name, f);
    CHECK(f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, c.got));
    CHECK(has(f.stop.what, c.want));
    CHECK(threeSentences(f.stop));
    CHECK(f.sections.empty() && !f.fullyVerified && !has(f.summary, "Verified") && !has(f.summary, "sent"));
    // The simulated unit really did start the image (the engine was told otherwise).
    CHECK(r.unit->identity().pid == realPid);
    CHECK(!written(r).mainTouched && !written(r).slot1Touched && !written(r).slot2Touched);
  }
}

// ------------------------------------------------ B.7 / stages 3 and 4 of F

TEST(enter_leave_and_arm_leave_compare_every_value_read_before) {
  // SPEC F stages 3 and 4 pass only when "the unit is back in Symphony mode
  // with stage 2's values". One value at a time differs after the restart.
  struct Field {
    const char* name;
    uint8_t req;
    uint16_t index;
    int byte;
    uint8_t value;
  } fields[] = {
      {"xmos-major", 0xA0, 0, 0, 0x02},     {"xmos-minor", 0xA0, 0, 1, 0x05},   {"xmos-build", 0xA0, 0, 2, 0x47},
      {"main-fpga", 0xA0, 1, 0, 0x72},      {"slot1-type", 0xA1, 0, 0, 3},      {"slot2-type", 0xA1, 1, 0, 5},
      {"slot1-status", 0xF2, 0, 0, 0xB5},   {"slot2-status", 0xF3, 0, 0, 0xB5}, {"slot1-revision", 0xA0, 5, 0, 0x07},
      {"slot2-revision", 0xA0, 6, 0, 0x02}, {"slot1-fpga", 0xA0, 2, 0, 0x31},   {"slot2-fpga", 0xA0, 3, 0, 0x0F},
      {"image-id", 0xA6, 0, 0, 2},
  };
  for (int arm = 0; arm < 2; arm++)
    for (auto& fd : fields) {
      TRig r(ownerUnit(), std::string(arm ? "al-" : "el-") + fd.name);
      bool restarted = false, changed = false;
      r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
        if (isRestart(s)) restarted = true;
        if (restarted && isAppRead(s, fd.req, fd.index) && t.io == Io::Ok && int(t.data.size()) > fd.byte) {
          t.data[size_t(fd.byte)] = fd.value;
          changed = true;
        }
      };
      FlowResult f = arm ? r.eng().armLeave() : r.eng().enterLeave();
      CHECK(changed);
      CHECK(!f.ok);
      if (f.stop.where != Where::VerifyMismatch) show(fd.name, f);
      CHECK(f.stop.where == Where::VerifyMismatch);
      CHECK(has(f.stop.what, "After leaving update mode the unit reports"));
      CHECK(has(f.stop.what, "nothing was written by this flow"));
      CHECK(threeSentences(f.stop));
      CHECK(nothingWritten(r));
      CHECK_EQ(dnloads(*r.unit), 0);
      CHECK(auditClean(*r.unit));
    }
  // The mode itself: the unit comes back as another product id.
  for (int arm = 0; arm < 2; arm++) {
    TRig r(ownerUnit(), arm ? "al-pid" : "el-pid");
    bool restarted = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer&) {
      if (isRestart(s)) restarted = true;
    };
    r.tamper.onList = [&](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (restarted && d.vid == 0x0C60) d.pid = 0x000E;
    };
    r.tamper.onIdentity = [&](uint16_t& vid, uint16_t& pid) {
      if (restarted && vid == 0x0C60) pid = 0x000E;
    };
    FlowResult f = arm ? r.eng().armLeave() : r.eng().enterLeave();
    CHECK(!f.ok && f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, "pid 000E") && has(f.stop.what, "pid 000D"));
    CHECK(has(f.stop.condition, "Standalone mode"));
    CHECK(nothingWritten(r));
  }
}

// ----------------------------------------------------------------------- R1

TEST(r1_a_handle_whose_ids_are_not_the_ones_the_row_names_gets_no_request) {
  // SPEC R1: "Before every vendor request the engine reads the device's
  // vendor and product ID from the open handle and refuses to send if they
  // are not the ones the table names."
  {  // The registry lists 0C60:000D; the handle that opens reports 0C60:000E. Nothing is sent.
    TRig r(ownerUnit(), "r1-read");
    r.tamper.onIdentity = [](uint16_t&, uint16_t& pid) { pid = 0x000E; };
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "the open device is 0C60:000E, the request is for 0C60:000D"));
    CHECK(threeSentences(f.stop));
    CHECK_EQ(r.unit->trace().size(), 0);
  }
  {  // The handle changes identity after the reads: enter update mode (40 F1) is not sent.
    // Identify and the eleven reads of B.2 on the owner's unit.
    const unsigned reads = unsigned(specReads(0x000D, true, true, true).size() + uniqueIdReads(0x000D).size());
    for (int flow = 0; flow < 3; flow++) {
      TRig q(ownerUnit(), std::string("r1-before-f1-") + std::to_string(flow));
      q.tamper.onIdentity = [&](uint16_t&, uint16_t& pid) {
        if (q.tamper.controls >= reads) pid = 0x000F;
      };
      FlowResult f = flow == 0 ? q.eng().flash(flashOf(Target::Slot2)) : flow == 1 ? q.eng().enterLeave() : q.eng().flash(flashOf(Target::Xmos, 3));
      CHECK(!f.ok && f.stop.where == Where::Refusal);
      CHECK(has(f.stop.what, "40 F1 00 00 00 00 00 00") && has(f.stop.what, "the open device is 0C60:000F"));
      std::vector<Rq> expected = specReads(0x000D, true, true, true);
      append(expected, uniqueIdReads(0x000D));
      CHECK(sameRequests(traceOf(*q.unit), expected, "r1 before F1"));
      CHECK_EQ(countRequests(*q.unit, 0x0C60, 0x40, 0xF1), 0);
      CHECK(q.unit->mode() == Mode::App);
      CHECK(nothingWritten(q));
    }
    CHECK(reads == 14);
  }
  {  // In update mode the handle reports an app-mode id: nothing of B.4 is sent.
    TRig r(ownerUnit(), "r1-update-handle");
    bool entered = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer&) {
      if (s.bmRequestType == 0x40 && s.bRequest == 0xF1) entered = true;
    };
    r.tamper.onIdentity = [&](uint16_t& vid, uint16_t& pid) {
      if (entered) {
        vid = 0x0C60;
        pid = 0x000D;
      }
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "the open device is 0C60:000D, the request is for FFFF:FFFE"));
    CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "r1 update handle"));
    CHECK(nothingWritten(r));
  }
  {  // During a download: after block 50 the handle reports other ids. No further block, no zero-length block.
    TRig r(ownerUnit(), "r1-mid-download");
    bool flipped = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer&) {
      if (isDnload(s) && s.wValue == 50) flipped = true;
    };
    r.tamper.onIdentity = [&](uint16_t&, uint16_t& pid) {
      if (flipped) pid = 0xFFFD;
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "the open device is FFFF:FFFD"));
    CHECK(threeSentences(f.stop));
    // E.6: the condition is derived from what had been sent, not from the word "refusal".
    CHECK(has(f.stop.condition, "secondary module's FPGA image is erased or incomplete"));
    CHECK(has(f.stop.next, "board type 4"));
    CHECK_EQ(dnloads(*r.unit), 51);
    const symsim::Request& last = r.unit->trace().back().request;
    CHECK(last.bmRequestType == 0x21 && last.bRequest == 1 && last.wValue == 50 && last.wLength == 64);
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot1Fpga));
  }
}

// -------------------------------------------- image id against product id

TEST(a_unit_whose_running_image_id_disagrees_with_its_product_id_is_not_written) {
  // The unit enumerates as 0C60:000D (Symphony, id 1) and answers 2 to C0 A6.
  const std::vector<Rq> reads = specReads(0x000D, true, true, true);
  for (int flow = 0; flow < 6; flow++) {
    TRig r(ownerUnit(), std::string("id-disagrees-") + std::to_string(flow));
    r.tamper.onReply = [](const Setup& s, const Bytes&, Transfer& t) {
      if (isAppRead(s, 0xA6, 0) && t.io == Io::Ok) t.data[0] = 2;
    };
    FlowResult f = flow == 0   ? r.eng().flash(flashOf(Target::Slot2))
                   : flow == 1 ? r.eng().flash(flashOf(Target::Slot1))
                   : flow == 2 ? r.eng().flash(flashOf(Target::MainFpga))
                   : flow == 3 ? r.eng().flash(flashOf(Target::Xmos, 3))
                   : flow == 4 ? r.eng().update(false)
                               : r.eng().update(true);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "enumerates as 000D but reports running image id 2"));
    CHECK(threeSentences(f.stop));
    CHECK(sameRequests(traceOf(*r.unit), reads, "id disagrees"));
    CHECK(r.unit->mode() == Mode::App);
    CHECK(nothingWritten(r));
  }
}

// --------------------------------------------------------- B.4 rows 7 and 8

TEST(b4_row_7_reenumerate_failing_stops_before_block_0) {
  for (Target target : {Target::MainFpga, Target::Slot1, Target::Slot2, Target::Xmos}) {
    TRig r(ownerUnit(), std::string("row7-") + toString(target));
    unsigned calls = 0;
    r.tamper.onReEnumerate = [&](Io& result) {
      calls++;
      result = Io::TransferError;
      return true;
    };
    FlowResult f = r.eng().flash(flashOf(target, target == Target::Xmos ? 3 : 0));
    CHECK_EQ(calls, 1);  // once (D7), not repeated
    CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
    CHECK(has(f.stop.what, "USBDeviceReEnumerate failed (B.4 row 7"));
    CHECK(threeSentences(f.stop));
    CHECK(has(f.stop.condition, "Nothing was written"));
    CHECK_EQ(dnloads(*r.unit), 0);
    CHECK(nothingWritten(r));
    // The bus: B.4 rows 2 to 6, then the row's recovery, B.7, and nothing else in update mode.
    std::vector<Rq> want = readsEnter();
    want.push_back(setConfig());
    want.push_back(getState());
    if (imageTypeOf(target)) want.push_back(upd(0x40, 0xF4, imageTypeOf(target), 0));
    want.push_back(upd(0x21, 0x00, 0, 0));
    want.push_back(upd(0x40, 0xF2, 0, 0));
    want.push_back(upd(0x40, 0xF0, 0, 0));
    CHECK(sameRequests(updateModeOnly(traceOf(*r.unit)), updateModeOnly(want), "row 7"));
    CHECK(auditClean(*r.unit));
  }
}

TEST(b4_row_8_condition_sentence_says_where_the_unit_is_now) {
  // SPEC E.6: the second sentence is the unit's condition derived from where
  // the flow stopped. After DETACH and re-enumeration the unit is gone from
  // update mode; the sentence must say what the registry shows, and must not
  // say "the unit is in update mode".
  enum { CycleInWait, CycleAfterReEnumerate, OffInWait };
  for (int scenario : {CycleInWait, CycleAfterReEnumerate, OffInWait})
    for (Target target : {Target::MainFpga, Target::Slot1, Target::Slot2}) {
      TRig r(ownerUnit(), std::string("row8-") + std::to_string(scenario) + "-" + toString(target));
      bool detached = false, done = false;
      r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer&) {
        if (s.bmRequestType == 0x21 && s.bRequest == 0) detached = true;
      };
      r.tamper.beforeSleep = [&](uint32_t ms) {
        if (done || !detached || ms != 7000) return;  // the wait of B.4 row 8
        if (scenario == CycleInWait) {
          done = true;
          r.unit->powerCycle(2000);
        } else if (scenario == OffInWait) {
          done = true;
          r.unit->powerOff();
        }
      };
      r.tamper.afterReEnumerate = [&]() {
        if (scenario == CycleAfterReEnumerate && !done) {
          done = true;
          r.unit->powerCycle(500);
        }
      };
      FlowResult f = r.eng().flash(flashOf(target));
      CHECK(done);
      CHECK(!f.ok);
      CHECK(threeSentences(f.stop));
      CHECK_EQ(dnloads(*r.unit), 0);
      CHECK(nothingWritten(r));
      CHECK(r.unit->bootFlash().factoryIntact());
      CHECK(has(f.stop.condition, "Nothing was written"));
      symsim::Identity id = r.unit->identity();
      const bool inUpdate = id.present && id.vid == 0xFFFF;
      if (!inUpdate) {
        if (has(f.stop.condition, "the unit is in update mode")) show("row 8", f);
        CHECK(!has(f.stop.condition, "the unit is in update mode"));
        CHECK(f.stop.where == Where::BeforeWrite);
        CHECK(has(f.stop.what, "no FFFF:FFFE device is at location 01130000 (B.4 row 8)"));
      }
      if (scenario == OffInWait) {
        CHECK(!id.present);
        CHECK(has(f.stop.condition, "the unit is not listed on the bus"));
        CHECK(has(f.stop.next, "Switch the unit off and on"));
      } else if (id.present && id.vid == 0x0C60) {
        // The simulated unit restarted into its Symphony image.
        CHECK(has(f.stop.condition, "the unit is no longer in update mode"));
        CHECK(has(f.stop.condition, "0C60:000D") && has(f.stop.condition, "Symphony mode"));
        CHECK(has(f.stop.next, "read its versions"));
        // Nothing was sent to the restarted unit.
        CHECK(r.unit->trace().back().vid == 0xFFFF);
      }
      // The scenarios must really reach row 8 with the unit out of update mode.
      CHECK(!inUpdate);
    }
}

// ------------------------------------------------------ B.8 V1, product id

TEST(unit_returning_with_a_product_id_outside_the_four_modes) {
  {  // A legacy id with its legacy name is found (B.1 row 1) and is not accepted as the result of a restart.
    TRig r(ownerUnit(), "return-legacy");
    bool restarted = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer&) {
      if (isRestart(s)) restarted = true;
    };
    r.tamper.onList = [&](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (restarted && d.vid == 0x0C60) {
          d.pid = 0x0006;
          d.productName = "Symphony I/O : Symphony";
        }
    };
    FlowResult f = r.eng().enterLeave();
    CHECK(!f.ok && f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, "product id 0006, which is not one of the four current modes"));
    CHECK(threeSentences(f.stop));
    // Nothing was sent to it.
    CHECK(traceOf(*r.unit).back() == upd(0x40, 0xF0, 0, 0));
    CHECK(nothingWritten(r));
  }
  {  // 0C60:0011 is never searched (B.1): such a device is not the unit, so the unit has not returned.
    TRig r(ownerUnit(), "return-0011");
    bool restarted = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer&) {
      if (isRestart(s)) restarted = true;
    };
    r.tamper.onList = [&](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (restarted && d.vid == 0x0C60) d.pid = 0x0011;
    };
    FlowResult f = r.eng().enterLeave();
    CHECK(!f.ok && f.stop.where == Where::NotReturned);
    CHECK(threeSentences(f.stop));
    CHECK_EQ(r.told.size(), 1);
    CHECK(traceOf(*r.unit).back() == upd(0x40, 0xF0, 0, 0));
    CHECK(r.unit->nowUs() - r.unit->trace().back().endUs >= 180000000);  // 90 s, then 90 s more
  }
}

// ------------------------------------------------------------- legacy units

TEST(legacy_product_id_unit_is_read_but_never_written) {
  auto legacy = [](TRig& r, const char* name) {
    r.tamper.onList = [name](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (d.vid == 0x0C60) {
          d.pid = 0x0006;
          d.productName = name;
        }
    };
    r.tamper.onIdentity = [](uint16_t& vid, uint16_t& pid) {
      if (vid == 0x0C60) pid = 0x0006;
    };
  };
  {  // Read: the B.2 requests, nothing else. (The simulator records its own ids, 0C60:000D.)
    TRig r(ownerUnit(), "legacy-read");
    legacy(r, "Symphony I/O : Symphony");
    FlowResult f = r.eng().read();
    printStop(f);
    CHECK(f.ok);
    CHECK(f.after.have && f.after.pid == 0x0006 && f.after.mainFpga == 0x73 && f.after.moduleFpga[1] == 0x06);
    std::vector<Rq> want = specReads(0x000D, true, true, true);
    want.push_back(rq(0x0C60, 0x000D, 0x40, 0x33, 0, 0, 1, Bytes{0x00}));
    CHECK(sameRequests(traceOf(*r.unit), want, "legacy read"));
    // The log names the ids the handle reported.
    ParsedLog parsed;
    std::string error;
    CHECK(parseLog(r.logPath, parsed, error));
    CHECK(!parsed.requests.empty() && parsed.requests[0].vid == 0x0C60 && parsed.requests[0].pid == 0x0006);
  }
  for (int flow = 0; flow < 4; flow++) {  // Writes are refused before anything is opened or sent.
    TRig r(ownerUnit(), std::string("legacy-write-") + std::to_string(flow));
    legacy(r, "Symphony I/O : Symphony");
    FlowResult f = flow == 0 ? r.eng().flash(flashOf(Target::Slot2)) : flow == 1 ? r.eng().flash(flashOf(Target::Xmos, 3))
                   : flow == 2 ? r.eng().update(false) : r.eng().update(true);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "legacy product id"));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
  {  // The legacy id without one of the four legacy names is not a Symphony I/O (B.1 row 1).
    TRig r(ownerUnit(), "legacy-other-name");
    legacy(r, "Some Other Apogee Product");
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Discovery);
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
}

// --------------------------------------------------------------------- E.1

TEST(flash_checks_its_images_before_anything_is_opened_or_sent) {
  // SPEC E.1 lists "any image fails section C's checks" under "Before
  // anything is sent". For flash that is: the XMOS file, the named file, or
  // (the rule picks the file from what the unit reports) every file of the
  // target's kind.
  struct Case {
    const char* name;
    Target target;
    uint32_t xmosId;
    const char* wrongFile;
    const char* pointsTo;
    bool updateMode;
  } cases[] = {
      {"slot2-ad16", Target::Slot2, 0, "optionfpga_ad16.bin", "optionfpga_da16.bin", false},
      // Not the file the rule would pick for this unit: still one of the files this command may send.
      {"slot2-safe-2x6", Target::Slot2, 0, "SafeFPGAoptionfpga_analog_2x6.bin", "optionfpga_da16.bin", false},
      {"slot1-p3", Target::Slot1, 0, "optionfpga_p3.bin", "optionfpga_p2.bin", false},
      {"main-normal", Target::MainFpga, 0, "symphonyiomainfpga.bin", "SafeFPGAsymphonyiomainfpga.bin", false},
      {"main-safe", Target::MainFpga, 0, "SafeFPGAsymphonyiomainfpga.bin", "symphonyiomainfpga.bin", false},
      {"xmos-hd", Target::Xmos, 3, "SymphonyIOHDUpgrade.bin", "SymphonyIOUpgrade.bin", false},
      {"xmos-hd-unit-in-update-mode", Target::Xmos, 3, "SymphonyIOHDUpgrade.bin", "SymphonyIOUpgrade.bin", true},
      {"slot2-unit-in-update-mode", Target::Slot2, 0, "optionfpga_ad16.bin", "optionfpga_da16.bin", true},
  };
  for (auto& c : cases) {
    std::string dir = linksWith(std::string("pre-") + c.name, c.wrongFile, c.pointsTo);
    CHECK(!dir.empty());
    Rig r(c.updateMode ? currentUnit(0) : ownerUnit(), std::string("pre-") + c.name, SimHost(), dir);
    FlowResult f = r.eng().flash(flashOf(c.target, c.xmosId));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    if (!has(f.stop.what, c.wrongFile)) show(c.name, f);
    CHECK(has(f.stop.what, c.wrongFile) && has(f.stop.what, "sha256"));
    CHECK(threeSentences(f.stop));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
    CHECK(nothingWritten(r));
  }
  {  // An explicitly named file that is wrong on disk; and a name that is not in the table.
    std::string dir = linksWith("pre-named", "optionfpga_ad16.bin", "optionfpga_da16.bin");
    Rig r(ownerUnit(), "pre-named", SimHost(), dir);
    FlashRequest q = flashOf(Target::Slot2);
    q.explicitImage = "optionfpga_ad16.bin";
    FlowResult f = r.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "optionfpga_ad16.bin"));
    CHECK_EQ(r.unit->trace().size(), 0);
    Rig n(ownerUnit(), "pre-not-in-table");
    q.explicitImage = "something_else.bin";
    f = n.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "not in the table of section C"));
    CHECK_EQ(n.unit->trace().size(), 0);
    CHECK_EQ(n.transport->opens, 0);
    Rig x(ownerUnit(), "pre-no-such-xmos-id");
    f = x.eng().flash(flashOf(Target::Xmos, 5));
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "no XMOS image with header id 5"));
    CHECK_EQ(x.unit->trace().size(), 0);
    CHECK_EQ(x.transport->opens, 0);
  }
  {  // A file this command cannot send does not stop it: a wrong module file and an XMOS write.
    std::string dir = linksWith("pre-unrelated", "optionfpga_ad16.bin", "optionfpga_da16.bin");
    Rig r(ownerUnit(), "pre-unrelated", SimHost(), dir);
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    printStop(f);
    CHECK(f.ok && f.fullyVerified);
    CHECK(bootHolds(*r.unit, file("SymphonyIOHDUpgrade.bin")));
  }
}

// ------------------------------------------------- main FPGA on an old XMOS

TEST(main_fpga_is_undecided_on_a_unit_that_cannot_report_page_size) {
  // GUI:1429-1433: when XMOSCanIdentifySPIFlashPageSize is false the main
  // FPGA row is "TBD" and eFPGANeedsUpdate_Unknown; no comparison is made.
  Reads r;
  r.have = true;
  r.pid = 0x000D;
  r.xmos[0] = 1;
  r.xmos[1] = 6;
  r.xmos[2] = 0x42;  // below 1.6.43: cannot report (A.3 item 3)
  r.boardType[0] = 2;
  r.boardType[1] = 4;
  r.revRead[0] = r.revRead[1] = true;
  r.hwRev[0] = 3;
  r.hwRev[1] = 1;
  r.moduleRead[0] = r.moduleRead[1] = true;
  r.moduleFpga[0] = 0x33;
  r.moduleFpga[1] = 0x06;
  for (uint8_t main : {uint8_t(0x73), uint8_t(0x74), uint8_t(0x10)}) {
    r.mainFpga = main;
    Decision d = decide(r);
    CHECK(!d.canReport);
    CHECK(d.main == Mark::Unknown);
    CHECK(has(d.mainReason, "after the XMOS images are written"));
    CHECK(!refuseMainWrite(r, d.mainImage).empty());
    CHECK(!refuseMainWrite(r, findFpgaImage("main_fpga", false)).empty());
    // Force marks it Yes at once (GUI:1848); the file is chosen when the section starts.
    applyForce(d);
    CHECK(d.main == Mark::Yes);
  }
  // The same values on a unit that can report: decided now.
  r.xmos[2] = 0x48;
  r.statusRead[0] = r.statusRead[1] = true;
  r.status[0] = r.status[1] = 0xB4;
  r.mainFpga = 0x73;
  CHECK(decide(r).main == Mark::No);
  r.mainFpga = 0x74;
  CHECK(decide(r).main == Mark::Yes);

  {  // plan on such a unit says so and does not announce a main FPGA write.
    Rig p(oldXmosUnit(0x40), "plan-old-xmos");
    FlowResult f = p.eng().plan(false);
    printStop(f);
    CHECK(f.ok);
    CHECK(f.decision.xmos == Mark::Yes && f.decision.main == Mark::Unknown);
    CHECK(f.sections.size() == 8 && f.sections[5].target == Target::MainFpga && f.sections[5].note.rfind("Unknown:", 0) == 0);
    CHECK(f.sections.size() == 8 && !has(f.sections[5].note, "Yes"));
    CHECK(f.summary == "Press Update to Proceed.");
    CHECK(nothingWritten(p));
    // The decision line of the log agrees.
    bool logged = false;
    ParsedLog parsed;
    std::string error;
    CHECK(parseLog(p.logPath, parsed, error));
    for (const std::string& line : parsed.lines)
      if (has(line, "plan: Updating Main FPGA...") && has(line, "Unknown: decided after the XMOS images are written")) logged = true;
    CHECK(logged);
  }
  {  // A single main FPGA write is refused there; the unit is only read.
    Rig m(oldXmosUnit(0x40), "flash-main-old-xmos");
    FlowResult f = m.eng().flash(flashOf(Target::MainFpga));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "decided only after the XMOS images have been written"));
    CHECK(sameRequests(traceOf(*m.unit), specReads(0x000D, true, true, true, false), "flash main, old xmos"));
    CHECK(nothingWritten(m));
  }
}

// ------------------------------------------- real transport: descriptor policy

TEST(descriptor_cache_reads_only_update_mode_devices_and_once_per_enumeration) {
  // engine/descriptor_cache.hpp is the policy the real transport's
  // listDevices() follows. The transport itself is not run; this tests the
  // policy object it uses.
  CHECK(DescriptorCache::wanted(0xFFFF, 0xFFFE));
  for (uint16_t pid : {uint16_t(0x000D), uint16_t(0x000E), uint16_t(0x000F), uint16_t(0x0010), uint16_t(0x0006), uint16_t(0x0011)})
    CHECK(!DescriptorCache::wanted(0x0C60, pid));
  CHECK(!DescriptorCache::wanted(0xFFFF, 0xFFFD) && !DescriptorCache::wanted(0x05AC, 0xFFFE));

  DescriptorCache c;
  unsigned interfacesCreated = 0;
  // One listing as the transport performs it.
  auto listing = [&](const std::vector<std::pair<uint16_t, uint64_t>>& devices) {  // (pid, registry entry id), vid by pid
    std::vector<Bytes> seen;
    c.beginListing();
    for (auto& d : devices) {
      uint16_t vid = d.first == 0xFFFE ? 0xFFFF : 0x0C60;
      bool mustRead = false;
      const Bytes* cached = c.lookup(vid, d.first, d.second, mustRead);
      if (mustRead) {
        interfacesCreated++;
        cached = &c.store(d.second, Bytes(kUpdateConfigDescriptor, kUpdateConfigDescriptor + 25));
      }
      seen.push_back(cached ? *cached : Bytes());
    }
    c.endListing();
    return seen;
  };
  // The unit in app mode, polled 100 times (25 s at 250 ms): no device interface is ever created.
  for (int i = 0; i < 100; i++) CHECK(listing({{0x000D, 1}})[0].empty());
  CHECK_EQ(interfacesCreated, 0);
  // It appears in update mode (new registry entry) and is polled 168 times (42 s): one read.
  for (int i = 0; i < 168; i++) CHECK_EQ(listing({{0xFFFE, 2}})[0].size(), 25);
  CHECK_EQ(interfacesCreated, 1);
  // Re-enumerated (B.4 row 7): a new registry entry, one more read; the old entry is dropped.
  for (int i = 0; i < 10; i++) CHECK_EQ(listing({{0xFFFE, 3}})[0].size(), 25);
  CHECK_EQ(interfacesCreated, 2);
  CHECK_EQ(c.size(), 1);
  // Back in app mode: nothing read, nothing kept.
  for (int i = 0; i < 360; i++) CHECK(listing({{0x000F, 4}})[0].empty());
  CHECK_EQ(interfacesCreated, 2);
  CHECK_EQ(c.size(), 0);
  // A successful empty descriptor is cached for the enumeration. A failed
  // read is retried on the next listing instead of becoming that cache value.
  DescriptorCache e;
  unsigned attempts = 0;
  for (int i = 0; i < 20; i++) {
    e.beginListing();
    bool mustRead = false;
    const Bytes* cached = e.lookup(0xFFFF, 0xFFFE, 9, mustRead);
    if (mustRead) {
      attempts++;
      cached = &e.store(9, Bytes());
    }
    CHECK(cached && cached->empty());
    e.endListing();
  }
  CHECK_EQ(attempts, 1);
  DescriptorCache failed;
  failed.beginListing();
  bool mustRead = false;
  CHECK(failed.lookup(0xFFFF, 0xFFFE, 11, mustRead) == nullptr && mustRead);
  failed.failed(11);
  failed.endListing();
  failed.beginListing();
  CHECK(failed.lookup(0xFFFF, 0xFFFE, 11, mustRead) == nullptr && mustRead);
  failed.endListing();
}

TEST(real_transport_source_uses_the_descriptor_cache_and_nothing_else_for_descriptors) {
  // The real transport cannot be run here. This reads its source and checks
  // the two facts the policy depends on: the only call that creates a device
  // interface during listing sits behind the cache's `mustRead`, and no
  // interface object, pipe or seizing open exists in the file.
  Bytes raw;
  CHECK(readFile("engine/real_transport.cpp", raw));
  std::string src(raw.begin(), raw.end());
  size_t list = src.find("std::vector<DeviceInfo> listDevices() override");
  size_t next = src.find("std::vector<HolderFinding> holders() override");
  CHECK(list != std::string::npos && next != std::string::npos && list < next);
  std::string body = src.substr(list, next - list);
  size_t guard = body.find("if (mustRead) {");
  size_t create = body.find("deviceInterface(s)");
  CHECK(guard != std::string::npos && create != std::string::npos && guard < create);
  CHECK(body.find("deviceInterface(s)", create + 1) == std::string::npos);  // the only one in listDevices
  CHECK(body.find("cache_.lookup(d.vid, d.pid, entry, mustRead)") != std::string::npos);
  CHECK(body.find("DeviceRequest") == std::string::npos);
  // Calls only (the file's comments name what is not used).
  CHECK(src.find("->USBDeviceOpenSeize(") == std::string::npos);
  CHECK(src.find("CreateInterfaceIterator") == std::string::npos);
  CHECK(src.find("->SetAlternateInterface(") == std::string::npos);
  CHECK(src.find("->ResetDevice(") == std::string::npos);
}

// ------------------------------------------------------- --sim-config keys

TEST(sim_config_keys_for_host_assumptions_timing_and_extra_devices) {
  // The keys of engine/sim_transport.hpp that the tool tests do not use.
  const char* text =
      "# a unit in HD mode behind a hub\n"
      "running = hd\n"
      "restore = 2\n"
      "slot1 = analogaes:3:optionfpga_p3.bin\n"
      "slot1.page512 = 1\n"
      "slot2 = none\n"
      "slot2.flash_present = 0\n"
      "main.block_erase_us = 1234\n"
      "slot1.block_erase_us = 77\n"
      "location = 02200000\n"
      "update_location = 02300000\n"
      "holder = launchd job com.usbApogeeDaemon\n"
      "holder = Maestro\n"
      "hub = yes\n"
      "speed = full\n"
      "extra_device = 0c60:0011:1648:02100000\n"
      "extra_device = 05ac:8104:0100:14000000\n"
      "assume.enter_status_completes = 0\n"
      "assume.first_enumeration_clears_dfu = 1\n"
      "timing.reenumerate_resets = 2\n"
      "timing.reenumerate_reset_delay_ms = 300\n";
  SimSetup s;
  std::string error;
  CHECK(parseSimConfig(text, imageDir(), s, error));
  if (!error.empty()) std::printf("    %s\n", error.c_str());
  CHECK(s.unit.bootSelector == 3 && s.unit.restoreId == 2);
  CHECK(s.unit.slot[0].type == symsim::BoardType::AnalogAES && s.unit.slot[0].hardwareRev == 3);
  CHECK(s.unit.slot[0].flash.image == file("optionfpga_p3.bin"));
  CHECK(s.unit.slot[0].flash.page512 && s.unit.slot[0].flash.blockEraseUs == 77);
  CHECK(s.unit.slot[1].type == symsim::BoardType::None && !s.unit.slot[1].flash.present);
  CHECK_EQ(s.unit.mainFpga.blockEraseUs, 1234);
  CHECK(s.unit.location == 0x02200000 && s.unit.updateModeLocation == 0x02300000);
  CHECK(s.host.holders.size() == 2 && s.host.holders[0].what == "launchd job com.usbApogeeDaemon" && s.host.holders[1].what == "Maestro");
  CHECK(s.host.throughHub == Tri::Yes && s.host.speed == Speed::Full);
  CHECK(s.host.extraDevices.size() == 2 && s.host.extraDevices[0].vid == 0x0C60 && s.host.extraDevices[0].pid == 0x0011 &&
        s.host.extraDevices[0].bcdDevice == 0x1648 && s.host.extraDevices[0].location == 0x02100000 &&
        s.host.extraDevices[1].vid == 0x05AC && s.host.extraDevices[1].location == 0x14000000);
  CHECK(!s.unit.assume.enterUpdateStatusCompletes && s.unit.assume.firstEnumerationResetClearsDfuActive);
  CHECK(s.unit.timing.hostReEnumerateResets == 2 && s.unit.timing.hostReEnumerateResetDelayMs == 300);
  // The opposite values, so a default cannot pass for a parsed one.
  SimSetup o;
  CHECK(parseSimConfig("hub = unknown\nspeed = unknown\nassume.enter_status_completes = 1\n"
                       "assume.first_enumeration_clears_dfu = 0\ntiming.reenumerate_resets = 1\n",
                       imageDir(), o, error));
  CHECK(o.host.throughHub == Tri::Unknown && o.host.speed == Speed::Unknown);
  CHECK(o.unit.assume.enterUpdateStatusCompletes && !o.unit.assume.firstEnumerationResetClearsDfuActive);
  CHECK_EQ(o.unit.timing.hostReEnumerateResets, 1);
  CHECK(o.unit.bootSelector == 1 && o.unit.restoreId == 1 && o.unit.location == 0x01130000);

  // The engine sees what the file describes: holders refuse first, then the hub.
  {
    symsim::Unit unit(s.unit);
    SimTransport transport(unit, s.host);
    Log log;
    log.open(std::string(kTmp) + "/sim-config-host.log");
    ImageStore images(imageDir());
    Engine e(transport, log, images, EngineOptions());
    FlowResult f = e.read();
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "com.usbApogeeDaemon") && has(f.stop.what, "Maestro"));
    CHECK_EQ(unit.trace().size(), 0);
    transport.host().holders.clear();
    f = e.read();
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "through a hub"));
    CHECK_EQ(unit.trace().size(), 0);
    transport.host().throughHub = Tri::No;
    f = e.read();
    CHECK(!f.ok && f.stop.where == Where::Refusal && has(f.stop.what, "not connected at high speed"));
    CHECK_EQ(unit.trace().size(), 0);
    CHECK_EQ(transport.opens, 0);
    // The unit is listed at the configured location, with the two extra devices beside it.
    FlowResult o2 = e.observe();
    CHECK(o2.ok && o2.devices.size() == 1 && o2.devices[0].location == 0x02200000 && o2.devices[0].pid == 0x000F);
    CHECK_EQ(transport.listDevices().size(), 3);
  }
  // Lines that are refused, with the line number.
  struct { const char* text; const char* says; } bad[] = {
      {"running = hd\nhub = maybe\n", "line 2: hub must be yes, no or unknown"},
      {"speed = super\n", "line 1: speed must be high, full or unknown"},
      {"extra_device = 0c60:0011:1648\n", "line 1: extra_device = vid:pid:bcd:location"},
      {"extra_device = 0c60:zz:1648:0\n", "line 1: hex numbers expected"},
      {"assume.enter_status_completes = yes\n", "line 1: 0 or 1"},
      {"timing.reenumerate_resets = two\n", "line 1: number expected"},
      {"location = here\n", "line 1: hex number expected"},
      {"\n\nno_such_key = 1\n", "line 3: unknown key no_such_key"},
      {"just words\n", "line 1: expected key = value"},
      {"fault = type=40 request=F4\n", "line 1: fault needs action="},
  };
  for (auto& b : bad) {
    SimSetup x;
    std::string e;
    CHECK(!parseSimConfig(b.text, imageDir(), x, e));
    if (!has(e, b.says)) std::printf("    got: %s\n", e.c_str());
    CHECK(has(e, b.says));
  }
}

// =============================================================================
// Paths a line-coverage run showed no test reached (reports/stage-engine.md).
// =============================================================================

namespace {
typedef symsim::FaultRule::Action Act;
// A unit whose restore id names an image that is not in its flash: after any
// restart from update mode it comes back in update mode (BL loader.c:10-24).
symsim::UnitConfig unitWithNoStartableRestoreImage() {
  symsim::UnitConfig c = ownerUnit();
  c.xmosImages = {file("SymphonyIOUpgrade.bin")};
  c.bootSelector = 1;
  c.restoreId = 3;
  return c;
}
}  // namespace

// ------------------------------------------------------------------- E.6

TEST(e6_sentences_for_an_interrupted_main_fpga_and_primary_module_write) {
  // SPEC E.4 and E.5, "State after a failure" and "Recovery", for the two
  // targets whose sentences no other test reads.
  {
    Rig r(ownerUnit(), "e6-main");
    symsim::FaultRule d = fault(Mode::Update, 0x21, 0x01, Act::Fail);
    d.wValue = 100;
    r.unit->addFault(d);
    FlowResult f = r.eng().flash(flashOf(Target::MainFpga));
    CHECK(!f.ok && f.stop.where == Where::MidDownload);
    CHECK(has(f.stop.what, "Block 100 of 9289"));
    CHECK(has(f.stop.condition, "Writing stopped at block 100 of 9289; the image on the unit is incomplete."));
    CHECK(has(f.stop.condition, "The main FPGA image is erased or incomplete"));
    CHECK(has(f.stop.condition, "passes no audio and reports no modules"));
    CHECK(has(f.stop.condition, "the XMOS images and the module flashes are untouched"));
    CHECK(has(f.stop.next, "run the main FPGA section again"));
    CHECK(has(f.stop.next, "do not run a module section until the main FPGA version reads back"));
    CHECK(fpgaUntouched(r, symsim::FlashId::Slot1Fpga) && fpgaUntouched(r, symsim::FlashId::Slot2Fpga));
    CHECK(!written(r).xmosBootTouched);
  }
  {
    Rig r(ownerUnit(), "e6-slot1");
    symsim::FaultRule d = fault(Mode::Update, 0x21, 0x01, Act::Timeout);
    d.wValue = 100;
    r.unit->addFault(d);
    FlowResult f = r.eng().flash(flashOf(Target::Slot1));
    CHECK(!f.ok && f.stop.where == Where::MidDownload);
    CHECK(has(f.stop.condition, "The primary module's FPGA image is erased or incomplete and the module does not work"));
    CHECK(has(f.stop.condition, "the secondary module is disabled as well"));
    CHECK(has(f.stop.condition, "the XMOS images and the main FPGA are untouched"));
    CHECK(has(f.stop.next, "board type 2") && has(f.stop.next, "hardware revision 03") && has(f.stop.next, "flash status B4") &&
          has(f.stop.next, "FPGA version 33") && has(f.stop.next, "optionfpga_p3.bin"));
    CHECK(fpgaUntouched(r, symsim::FlashId::MainFpga) && fpgaUntouched(r, symsim::FlashId::Slot2Fpga));
  }
}

// ----------------------------------------------------------- B.3 rows 3 to 5

TEST(enter_update_mode_acknowledged_but_the_unit_stays_in_app_mode) {
  // B.3 row 3 succeeded as far as the host can tell; the unit never left.
  // Not repeated (D5); judged by the registry at the end of row 4's wait.
  TRig r(ownerUnit(), "enter-acked-stays");
  r.unit->addFault(fault(Mode::App, 0x40, 0xF1, Act::Fail));  // the unit never sees it
  r.tamper.onReply = [](const Setup& s, const Bytes&, Transfer& t) {
    if (s.bmRequestType == 0x40 && s.bRequest == 0xF1) t.io = Io::Ok;  // and the host is told it went through
  };
  FlowResult f = r.eng().enterLeave();
  CHECK(!f.ok && f.stop.where == Where::EnterNotLeft);
  CHECK(has(f.stop.what, "was sent and the unit is still present in app mode"));
  CHECK(has(f.stop.condition, "did not enter update mode; nothing was changed"));
  CHECK(threeSentences(f.stop));
  CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "acked, stays"));
  CHECK(r.unit->nowUs() - r.unit->trace().back().endUs >= 42000000);  // 12 s + 30 s
  CHECK(r.unit->mode() == Mode::App);
}

TEST(update_mode_device_that_is_not_the_known_one_gets_no_request) {
  // B.3 row 5 / E.2 / DISCREPANCIES D-E4: a FFFF:FFFE device with another
  // release number or descriptor is not sent anything, B.7 included.
  for (int variant = 0; variant < 2; variant++) {
    TRig r(ownerUnit(), std::string("unknown-bootloader-") + std::to_string(variant));
    r.tamper.onList = [variant](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (d.vid == 0xFFFF) {
          if (variant == 0) d.bcdDevice = 0x0100;                             // the 0.1.0 bootloader of DFU_2.0
          else if (d.configDescriptor.size() > 14) d.configDescriptor[14] = 0xFF;  // interface class not FE
        }
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::UpdateDeviceUnknown);
    CHECK(has(f.stop.what, variant == 0 ? "its release number is 0100, not 0008" : "its configuration descriptor is not the known one"));
    CHECK(has(f.stop.condition, "nothing was sent to it and nothing was written"));
    CHECK(threeSentences(f.stop));
    CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "unknown bootloader"));
    CHECK_EQ(r.tamper.openAttempts, 1);  // the app-mode open only
    CHECK(nothingWritten(r));
  }
  {  // The same after the re-enumeration of B.4 row 7: no SET_CONFIGURATION, no GETSTATE, no block 0.
    TRig r(ownerUnit(), "unknown-after-reenumerate");
    bool reenumerated = false;
    r.tamper.afterReEnumerate = [&]() { reenumerated = true; };
    r.tamper.onList = [&](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (reenumerated && d.vid == 0xFFFF) d.bcdDevice = 0x0009;
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(reenumerated);
    CHECK(!f.ok && f.stop.where == Where::UpdateDeviceUnknown);
    CHECK(has(f.stop.what, "returned after re-enumeration was not accepted"));
    std::vector<Rq> want = {setConfig(), getState(), upd(0x40, 0xF4, 3, 0), upd(0x21, 0x00, 0, 0)};
    CHECK(sameRequests(updateModeOnly(traceOf(*r.unit)), want, "unknown after re-enumeration"));
    CHECK_EQ(dnloads(*r.unit), 0);
    CHECK(nothingWritten(r));
  }
  {  // After re-enumeration the update-mode device is listed at another location (B.4 row 8: "same location").
    TRig r(ownerUnit(), "moved-after-reenumerate");
    bool reenumerated = false;
    r.tamper.afterReEnumerate = [&]() { reenumerated = true; };
    r.tamper.onList = [&](std::vector<DeviceInfo>& v) {
      for (DeviceInfo& d : v)
        if (reenumerated && d.vid == 0xFFFF) d.location = 0x02000000;
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
    CHECK(has(f.stop.what, "no FFFF:FFFE device is at location 01130000 (B.4 row 8)"));
    // SPEC A.6 / D11 (final review, wrong target): a device at another location is another unit. It is
    // named, and it is not taken to be this run's unit.
    CHECK(has(f.stop.condition, "Nothing was written; the unit is not listed on the bus at its location 01130000") &&
          has(f.stop.condition, "listed at another location") && has(f.stop.condition, "02000000"));
    CHECK(threeSentences(f.stop));
    CHECK(traceOf(*r.unit).back() == upd(0x21, 0x00, 0, 0));  // DETACH was the last request
    CHECK(nothingWritten(r));
  }
}

// ---------------------------------------------------------------- B.4 row 1

TEST(b4_row_1_update_mode_device_that_cannot_be_opened) {
  for (Io result : {Io::HostError, Io::NoDevice}) {
    TRig r(ownerUnit(), std::string("row1-") + toString(result));
    unsigned updateOpens = 0;
    r.tamper.onOpen = [&](const DeviceInfo& d, Io& out) {
      if (d.vid != 0xFFFF) return false;
      updateOpens++;
      out = result;
      return true;
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
    CHECK(has(f.stop.what, "could not be opened (B.4 row 1)"));
    CHECK(has(f.stop.condition, "Nothing was written"));
    CHECK(threeSentences(f.stop));
    CHECK_EQ(updateOpens, 5);  // A:480-572 tries 5 times
    CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "row 1"));
    CHECK(nothingWritten(r));
  }
  {  // Held exclusively by another program: one attempt, never seized, reported.
    TRig r(ownerUnit(), "row1-exclusive");
    unsigned updateOpens = 0;
    r.tamper.onOpen = [&](const DeviceInfo& d, Io& out) {
      if (d.vid != 0xFFFF) return false;
      updateOpens++;
      out = Io::ExclusiveAccess;
      return true;
    };
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "Another program has the unit open exclusively"));
    CHECK(has(f.stop.next, "Quit the program"));
    CHECK_EQ(updateOpens, 1);
    CHECK(sameRequests(traceOf(*r.unit), readsEnter(), "row 1 exclusive"));
  }
}

// ---------------------------------------------------------------------- B.7

TEST(b7_leave_failures_and_recovery_that_ends_in_update_mode) {
  {  // 40 F2 fails: 40 F0 is not sent.
    Rig r(ownerUnit(), "leave-f2-fails");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF2, Act::Fail));
    FlowResult f = r.eng().enterLeave();
    CHECK(!f.ok && f.stop.where == Where::LeaveFailed);
    CHECK(has(f.stop.what, "40 F2 00 00 00 00 00 00"));
    CHECK(has(f.stop.condition, "Nothing was written; the unit may still be in update mode."));
    CHECK(has(f.stop.next, "Switch the unit off and on; nothing was written."));
    CHECK(std::string(toString(f.stop.where)) == "leave-failed");
    CHECK(traceOf(*r.unit).back() == upd(0x40, 0xF2, 0, 0));
    CHECK(nothingWritten(r));
  }
  {  // 40 F0 stalls and the unit did not act on it.
    Rig r(ownerUnit(), "leave-f0-stalls");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Stall));
    FlowResult f = r.eng().armLeave();
    CHECK(!f.ok && f.stop.where == Where::LeaveFailed);
    CHECK(has(f.stop.what, "40 F0 00 00 00 00 00 00"));
    CHECK(threeSentences(f.stop));
    CHECK(traceOf(*r.unit).back() == upd(0x40, 0xF0, 0, 0));
    CHECK(r.unit->mode() == Mode::Update);
    CHECK(nothingWritten(r));
  }
  {  // A B.4 failure, then B.7 as its recovery, and the unit comes back in update mode.
    Rig r(unitWithNoStartableRestoreImage(), "recover-into-update");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF4, Act::Fail));
    FlowResult f = r.eng().flash(flashOf(Target::Slot2));
    CHECK(!f.ok && f.stop.where == Where::BeforeWrite);
    CHECK(has(f.stop.what, "was not confirmed"));
    CHECK(has(f.stop.condition, "Nothing was written; the unit restarted and is in update mode again."));
    CHECK(threeSentences(f.stop));
    CHECK(r.unit->mode() == Mode::Update);
    CHECK(traceOf(*r.unit).back() == upd(0x40, 0xF0, 0, 0));  // nothing sent to the new bootloader session
    CHECK_EQ(dnloads(*r.unit), 0);
    CHECK(nothingWritten(r));
    CHECK(auditClean(*r.unit));
  }
  {  // A unit found in update mode is restarted first; it loses power and nobody switches it on.
    Rig r(currentUnit(0), "found-in-update-vanishes");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Vanish, true));
    FlowResult f = r.eng().flash(flashOf(Target::Xmos, 3));
    CHECK(!f.ok && f.stop.where == Where::NotReturned);
    CHECK(has(f.stop.what, "After leave update mode the unit did not appear on the bus"));
    CHECK_EQ(r.told.size(), 1);
    CHECK(r.told.size() == 1 && has(r.told[0], "Switch the unit off and on"));
    CHECK_EQ(dnloads(*r.unit), 0);
    CHECK(!written(r).xmosBootTouched);
  }
}

// ------------------------------------------------------------- start image

TEST(start_image_failures) {
  {  // The unit starts, but answers another running image id.
    TRig r(ownerUnit(), "start-image-other-id");
    bool restarted = false;
    r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
      if (isRestart(s)) restarted = true;
      if (restarted && isAppRead(s, 0xA6, 0) && t.io == Io::Ok) t.data[0] = 1;
    };
    FlowResult f = r.eng().startImage(3);
    CHECK(!f.ok && f.stop.where == Where::VerifyMismatch);
    CHECK(has(f.stop.what, "product id 000F and image id 1 where image 3 was to start"));
    CHECK(threeSentences(f.stop));
    CHECK(nothingWritten(r));
  }
  {  // 40 F0 stalls.
    Rig r(ownerUnit(), "start-image-f0-stalls");
    r.unit->addFault(fault(Mode::Update, 0x40, 0xF0, Act::Stall));
    FlowResult f = r.eng().startImage(3);
    CHECK(!f.ok && f.stop.where == Where::LeaveFailed);
    CHECK(has(f.stop.what, "Start image: request 40 F0 00 00 00 00 00 00"));
    CHECK(traceOf(*r.unit).back() == upd(0x40, 0xF0, 0, 0));
    CHECK(nothingWritten(r));
  }
}

// ------------------------------------------------------- smaller refusals

TEST(read_in_update_mode_plan_with_a_bad_image_and_unknown_hub_or_speed) {
  {  // B.2 is for app mode; in update mode C0 F3 would set the restore id (R1).
    Rig r(currentUnit(0), "read-in-update-mode");
    FlowResult f = r.eng().read();
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "The unit is in update mode: its versions cannot be read there"));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
  {  // plan writes nothing, so a failed image check is a finding, not a stop.
    std::string dir = linksWith("plan-bad-image", "optionfpga_ad16.bin", "optionfpga_da16.bin");
    Rig r(ownerUnit(), "plan-bad-image", SimHost(), dir);
    FlowResult f = r.eng().plan(false);
    CHECK(f.ok);
    bool found = false;
    for (const std::string& s : f.findings)
      if (has(s, "image check failed") && has(s, "optionfpga_ad16.bin")) found = true;
    CHECK(found);
    CHECK(nothingWritten(r));
  }
  {  // Hub and speed not determinable: noted, not refused (E.1 refuses a hub, not the lack of an answer).
    SimHost host;
    host.throughHub = Tri::Unknown;
    host.speed = Speed::Unknown;
    Rig r(ownerUnit(), "hub-unknown", host);
    FlowResult f = r.eng().read();
    CHECK(f.ok);
    ParsedLog parsed;
    std::string error;
    CHECK(parseLog(r.logPath, parsed, error));
    bool noted = false;
    for (const std::string& line : parsed.lines)
      if (has(line, "hub or speed could not be determined from the registry; not refused on that ground")) noted = true;
    CHECK(noted);
  }
}

TEST(recovery_flag_refuses_recorded_values_that_have_no_module_image) {
  // A reported empty slot is refused even when typed recovery values are
  // supplied. Only a complete earlier engine log can authorize that case.
  symsim::UnitConfig c = ownerUnit();
  c.slot[0].type = symsim::BoardType::None;
  Rig r(c, "recovery-bad-record");
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = true;
  q.haveRecorded = true;
  q.recordedType = 1;  // MicPre8: no module image (A.3 item 5)
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult f = r.eng().flash(q);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  if (!has(f.stop.what, "reports board type 0 (empty)")) printStop(f);
  CHECK(has(f.stop.what, "reports board type 0 (empty)"));
  CHECK(sameRequests(traceOf(*r.unit), specReads(0x000D, true, false, false), "recovery, bad record"));
  CHECK(nothingWritten(r));
  // On the owner's unit, which reports slot 2 as board type 4, the same
  // recorded type is refused because it contradicts the unit (final review).
  Rig o(ownerUnit(), "recovery-bad-record-contradicts");
  FlowResult g = o.eng().flash(q);
  CHECK(!g.ok && g.stop.where == Where::Refusal);
  CHECK(has(g.stop.what, "the unit reports slot 2 board type 4 now"));
  CHECK(sameRequests(traceOf(*o.unit), specReads(0x000D, true, true, true), "recovery, record contradicts the unit"));
  CHECK(nothingWritten(o));
}

TEST(decide_module_rows_are_unknown_until_revision_and_version_are_read) {
  // SPEC A.3 item 6: "Unknown" until it can be read.
  Reads r;
  r.have = true;
  r.xmos[0] = 1;
  r.xmos[1] = 6;
  r.xmos[2] = 0x48;
  r.mainFpga = 0x73;
  r.boardType[0] = 2;
  r.boardType[1] = 4;
  r.statusRead[0] = r.statusRead[1] = true;
  r.status[0] = r.status[1] = 0xB4;
  Decision d = decide(r);  // neither revision nor version read
  CHECK(d.module[0].mark == Mark::Unknown && d.module[0].reason == "hardware revision not read" && !d.module[0].image);
  CHECK(d.module[1].mark == Mark::Unknown);
  r.revRead[0] = r.revRead[1] = true;
  r.hwRev[0] = 3;
  r.hwRev[1] = 1;
  d = decide(r);  // revision read, version not
  CHECK(d.module[0].mark == Mark::Unknown && d.module[0].reason == "module FPGA version not read");
  CHECK(d.module[0].image && std::string(d.module[0].image->file) == "optionfpga_p3.bin");
  CHECK(d.module[1].mark == Mark::Unknown && d.module[1].image && std::string(d.module[1].image->file) == "optionfpga_ad16.bin");
  CHECK(!d.anyYes());
  // And such a slot is refused for writing (E.4: not all recorded).
  CHECK(has(refuseModuleWrite(r, 1, d.module[1].image), "were not all recorded"));
  r.moduleRead[0] = r.moduleRead[1] = true;
  r.moduleFpga[0] = 0x33;
  r.moduleFpga[1] = 0x06;
  d = decide(r);
  CHECK(d.module[0].mark == Mark::No && d.module[1].mark == Mark::Yes);
  CHECK(refuseModuleWrite(r, 1, d.module[1].image).empty());
}

// ------------------------------------------ B.8 V2: the written slot is gone

TEST(verify_after_a_module_write_when_the_slot_reports_no_board) {
  TRig r(ownerUnit(), "v2-slot-gone");
  bool restarted = false;
  r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
    if (isRestart(s)) restarted = true;
    if (restarted && isAppRead(s, 0xA1, 1) && t.io == Io::Ok) t.data[0] = 0;  // slot 2: no board
  };
  FlowResult f = r.eng().flash(flashOf(Target::Slot2));
  CHECK(!f.ok && f.stop.where == Where::VerifyMismatch);
  CHECK(has(f.stop.what, "no FPGA version for slot 2 (board type 0)") && has(f.stop.what, "0F was written"));
  CHECK(f.sections.empty() && !f.fullyVerified);
  // With no board reported the slot's status, revision and version are not asked for.
  std::vector<Rq> all = traceOf(*r.unit);
  const std::vector<Rq> wantAfter = specReads(0x000D, false, true, false);
  std::vector<Rq> wantAfterWithId = wantAfter;
  append(wantAfterWithId, uniqueIdReads(0x000D));
  CHECK(all.size() > wantAfterWithId.size());
  if (all.size() > wantAfterWithId.size())
    CHECK(sameRequests(std::vector<Rq>(all.end() - long(wantAfterWithId.size()), all.end()), wantAfterWithId, "reads after, slot 2 gone"));
}

// ------------------------------- update: the rule changes between sections

TEST(update_refuses_a_module_whose_image_choice_changed_since_the_start) {
  // Plain Update on a unit needing the main FPGA (74 where the list says 73)
  // and the secondary module (06 where the list says F). At the start both
  // slots report 528-byte pages: normal set, optionfpga_ad16.bin for slot 2.
  // After the main FPGA section slot 2 reports 512-byte pages, for which the
  // rule gives the Safe set. The module is not written with either file.
  symsim::UnitConfig c = ownerUnit();
  c.mainFpga.image = file("SafeFPGAsymphonyiomainfpga.bin");
  TRig r(c, "update-rule-changes");
  bool restarted = false;
  r.tamper.onReply = [&](const Setup& s, const Bytes&, Transfer& t) {
    if (isRestart(s)) restarted = true;
    if (restarted && isAppRead(s, 0xF3, 0) && t.io == Io::Ok) t.data[0] = 0xB5;
  };
  FlowResult f = r.eng().update(false);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  if (!has(f.stop.what, "is not the one the rule gives now")) show("rule changes", f);
  CHECK(has(f.stop.what, "The image chosen for the secondary module at the start (optionfpga_ad16.bin) is not the one the rule gives now "
                         "(SafeFPGAoptionfpga_ad16.bin)"));
  CHECK(threeSentences(f.stop));
  CHECK(f.decision.main == Mark::Yes && f.decision.module[1].mark == Mark::Yes && !f.decision.safe);
  // The main FPGA section ran and verified; no module flash was touched.
  Written w = written(r);
  CHECK(w.mainTouched && !w.slot1Touched && !w.slot2Touched && !w.xmosBootTouched);
  bool mainVerified = false;
  for (const SectionResult& s : f.sections)
    if (s.target == Target::MainFpga && s.outcome == SectionResult::Outcome::Verified) mainVerified = true;
  CHECK(mainVerified);
  CHECK_EQ(countRequests(*r.unit, 0xFFFF, 0x40, 0xF4), 1);  // image type 1 only
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 1);
  CHECK(!f.fullyVerified);
}

TEST(recovery_flag_is_refused_while_the_main_fpga_does_not_read_back) {
  // SPEC E.5: "the module sections must not run until the main FPGA version
  // reads back". The recovery flag does not lift that.
  symsim::UnitConfig c = ownerUnit();
  c.mainFpga.image.clear();
  Rig r(c, "recovery-main-blank");
  FlashRequest q = flashOf(Target::Slot2);
  q.recovery = true;
  q.haveRecorded = true;
  q.recordedType = 4;
  q.recordedRev = 1;
  q.recordedStatus = 0xB4;
  q.recordedVersion = 0x06;
  q.explicitImage = "optionfpga_ad16.bin";
  FlowResult f = r.eng().flash(q);
  CHECK(!f.ok && f.stop.where == Where::Refusal);
  if (!has(f.stop.what, "reports board type 0 (empty)")) show("recovery, blank main", f);
  CHECK(has(f.stop.what, "reports board type 0 (empty)"));
  CHECK_EQ(countRequests(*r.unit, 0x0C60, 0x40, 0xF1), 0);
  CHECK(nothingWritten(r));
}

TEST(xmos_flash_refuses_a_named_file_that_is_not_the_table_file_for_the_id) {
  for (const char* named : {"SymphonyIOUpgrade.bin", "optionfpga_ad16.bin", "symphonyiomainfpga.bin", "EthernetFunctionalTestUpgrade.bin"}) {
    Rig r(ownerUnit(), std::string("xmos-named-") + named);
    FlashRequest q = flashOf(Target::Xmos, 3);
    q.explicitImage = named;
    FlowResult f = r.eng().flash(q);
    CHECK(!f.ok && f.stop.where == Where::Refusal);
    CHECK(has(f.stop.what, "is not the table's file for that id (SymphonyIOHDUpgrade.bin)"));
    CHECK_EQ(r.unit->trace().size(), 0);
    CHECK_EQ(r.transport->opens, 0);
  }
}

TEST(guard_remaining_app_and_update_mode_refusals) {
  Guard g;
  auto S = [](uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t length) {
    Setup s;
    s.bmRequestType = type;
    s.bRequest = req;
    s.wValue = value;
    s.wIndex = index;
    s.wLength = length;
    return s;
  };
  auto app = [&](const Setup& s) { return g.check(0x0C60, 0x000D, 0x0C60, 0x000D, s, 0, 5000, 5000, 0); };
  auto upd = [&](const Setup& s) { return g.check(0xFFFF, 0xFFFE, 0xFFFF, 0xFFFE, s, 0, 5000, 5000, 0); };
  // SPEC B.2: 0xA0 is read with wIndex 0, 1, 2, 3, 5, 6 only; 0xA1 with wIndex 0 or 1; the status and image-id reads with wIndex 0.
  CHECK(!app(S(0xC0, 0xA0, 0, 4, 3)).empty() && !app(S(0xC0, 0xA0, 0, 7, 3)).empty() && !app(S(0xC0, 0xA0, 0, 0, 1)).empty());
  CHECK(!app(S(0xC0, 0xA1, 0, 2, 1)).empty() && !app(S(0xC0, 0xA1, 0, 0, 3)).empty());
  CHECK(!app(S(0xC0, 0xF2, 0, 1, 1)).empty() && !app(S(0xC0, 0xF3, 0, 0, 2)).empty() && !app(S(0xC0, 0xA6, 0, 1, 1)).empty());
  CHECK(app(S(0xC0, 0xA0, 0, 6, 3)).empty() && app(S(0xC0, 0xA1, 0, 1, 1)).empty());
  // SPEC B.6, B.7: 40 F0, 40 F2 and 40 F5 carry wValue 0; 40 F3 an id of 1 to 4.
  for (uint8_t req : {uint8_t(0xF0), uint8_t(0xF2), uint8_t(0xF5)}) {
    CHECK(upd(S(0x40, req, 0, 0, 0)).empty());
    CHECK(upd(S(0x40, req, 1, 0, 0)) == "update-mode vendor request with wValue not 0");
  }
  CHECK(upd(S(0x40, 0xF3, 0, 0, 0)) == "restore id outside 1 to 4" && upd(S(0x40, 0xF3, 5, 0, 0)) == "restore id outside 1 to 4");
  CHECK(upd(S(0x40, 0xF3, 4, 0, 0)).empty());
}
