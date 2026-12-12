// Stage 2 tests: Apogee's own host code (compiled unchanged from og_source)
// running against the simulated unit through ref/shim.
//
// Where an expectation comes from is said at each test:
//   SPEC     = fwaudit/SPEC.md tables (section letter and row)
//   A / S / DFUF / GUI = Apogee's ApoUSB.cpp / SymphonyIOUSB.cpp /
//                        DFU_functions.cpp / FirmwareUpdateGUIAppDelegate.mm, file:line
//   BL       = bootloader source, file:line
// No expected value below was copied from a run of this code.
#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "DFU_functions.h"
#include "flows.hpp"
#include "harness.hpp"
#include "shim/iokit_shim.hpp"

using namespace symref;
using namespace symsim;

namespace {

// ------------------------------------------------------------------ helpers

std::set<std::string>& allApis() {
  static std::set<std::string> s;
  return s;
}

// Runs of the standard flows are cached: several tests look at the same run.
FlowRun& cachedRun(const std::string& flow, InterfaceObjects mode) {
  static std::map<std::string, FlowRun> cache;
  std::string key = flow + (mode == InterfaceObjects::Present ? ".present" : ".absent");
  auto f = cache.find(key);
  if (f == cache.end()) {
    ShimConfig shim;
    shim.interfaceObjects = mode;
    f = cache.emplace(key, runFlow(makeFlow(flow), shim)).first;
    for (const Call& c : f->second.calls) allApis().insert(c.api);
  }
  return f->second;
}

std::string hexBytes(const Bytes& d) {
  static const char* dg = "0123456789ABCDEF";
  std::string s;
  for (uint8_t b : d) {
    s += dg[b >> 4];
    s += dg[b & 15];
  }
  return s;
}
// "VVVV:PPPP bm rq vl vh il ih ll lh|data"
std::string line(uint16_t vid, uint16_t pid, uint8_t bm, uint8_t rq, uint16_t wValue, uint16_t wIndex,
                 uint16_t wLength, const Bytes& out = {}) {
  char b[80];
  std::snprintf(b, sizeof b, "%04X:%04X %02X %02X %02X %02X %02X %02X %02X %02X|", vid, pid, bm, rq,
                wValue & 0xFF, wValue >> 8, wIndex & 0xFF, wIndex >> 8, wLength & 0xFF, wLength >> 8);
  return std::string(b) + hexBytes(out);
}
std::string lineOf(const Call& c) {
  const Request& r = c.request;
  return line(c.vid, c.pid, r.bmRequestType, r.bRequest, r.wValue, r.wIndex, r.wLength,
              (r.bmRequestType & 0x80) ? Bytes() : r.data);
}
std::vector<std::string> linesOf(const std::vector<Call>& calls, size_t first, size_t end) {
  std::vector<std::string> out;
  for (const Call* c : requestsOf(calls, first, end)) out.push_back(lineOf(*c));
  return out;
}
// Compares two request lists and reports the first difference.
void checkSameLines(const std::vector<std::string>& got, const std::vector<std::string>& want,
                    const char* file, int lineNo) {
  t::checks()++;
  size_t n = std::min(got.size(), want.size());
  for (size_t i = 0; i < n; i++) {
    if (got[i] != want[i]) {
      t::fail(file, lineNo,
              "request " + std::to_string(i + 1) + " differs: got [" + got[i].substr(0, 60) + "] want [" +
                  want[i].substr(0, 60) + "]");
      return;
    }
  }
  if (got.size() != want.size())
    t::fail(file, lineNo,
            "request count: got " + std::to_string(got.size()) + ", want " + std::to_string(want.size()));
}
#define CHECK_LINES(got, want) checkSameLines(got, want, __FILE__, __LINE__)

const uint16_t kAppVid = 0x0C60, kBlVid = 0xFFFF, kBlPid = 0xFFFE;

// SPEC B.5: block numbering exactly as A:1120-1167, with GETSTATUS after
// every block. N = size / 64; remainder block number N; zero-length block
// number N + 1 in every case.
void appendDownload(std::vector<std::string>& want, const Bytes& f) {
  size_t n = f.size() / 64, rem = f.size() % 64;
  for (size_t b = 0; b < n; b++) {
    want.push_back(line(kBlVid, kBlPid, 0x21, 0x01, uint16_t(b), 0, 64,
                        Bytes(f.begin() + long(b * 64), f.begin() + long(b * 64 + 64))));
    want.push_back(line(kBlVid, kBlPid, 0xA1, 0x03, 0, 0, 6));
  }
  if (rem) {
    want.push_back(line(kBlVid, kBlPid, 0x21, 0x01, uint16_t(n), 0, uint16_t(rem),
                        Bytes(f.begin() + long(n * 64), f.end())));
    want.push_back(line(kBlVid, kBlPid, 0xA1, 0x03, 0, 0, 6));
  }
  want.push_back(line(kBlVid, kBlPid, 0x21, 0x01, uint16_t(n + 1), 0, 0));
  want.push_back(line(kBlVid, kBlPid, 0xA1, 0x03, 0, 0, 6));
}

// What an FPGA flash holds after the bootloader has taken `f` through DNLOAD
// blocks as SPEC B.5 numbers them. Independent re-statement of the source
// (DISCREPANCIES.md D-S2):
//   - every block is forwarded as 64 bytes; a short last block keeps the
//     bytes the buffer already held beyond its length (BL dfu.xc:143-148).
//     The buffer last held the previous full block, overwritten at the front
//     by the 6-byte GETSTATUS reply and then by the short block itself, so
//     for a remainder of 6 bytes or more the tail is the previous block's
//     (simulator assumption A-STALE, default);
//   - a block number divisible by 4 starts a group of four; the zero-length
//     block completes the open group with blocks of 0x00 (BL dfu.xc:80-87);
//   - the last 528-byte page is completed with 0xFF
//     (BL fpga_flash_interface.c:84-103).
Bytes expectedFpgaContent(const Bytes& f) {
  Bytes s;
  size_t n = f.size() / 64, rem = f.size() % 64;
  unsigned leftInGroup = 0;
  for (size_t b = 0; b < n; b++) {
    if (b % 4 == 0) leftInGroup = 4;
    s.insert(s.end(), f.begin() + long(b * 64), f.begin() + long(b * 64 + 64));
    leftInGroup--;
  }
  if (rem) {
    if (n % 4 == 0) leftInGroup = 4;
    Bytes blk(f.begin() + long((n - 1) * 64), f.begin() + long(n * 64));
    std::memcpy(blk.data(), &f[n * 64], rem);
    s.insert(s.end(), blk.begin(), blk.end());
    leftInGroup--;
  }
  s.insert(s.end(), size_t(leftInGroup) * 64, 0x00);
  while (s.size() % 528) s.push_back(0xFF);
  return s;
}

struct Want {
  const char* name;  // section name as the status line has it
  const char* file;
  bool fpga;
  int idOrType;
};

void checkSections(const FlowRun& r, const std::vector<Want>& want) {
  CHECK_EQ(r.sections.size(), want.size());
  for (size_t i = 0; i < want.size() && i < r.sections.size(); i++) {
    const Section& s = r.sections[i];
    CHECK(s.name == want[i].name);
    CHECK(s.file == want[i].file);
    CHECK_EQ(s.fpga, want[i].fpga);
    CHECK_EQ(s.idOrType, want[i].idOrType);
    CHECK_EQ(s.returnCode, 0);
    CHECK(s.passed);
    CHECK_EQ(s.location, 0x01130000);
  }
}

// The flash of the unit holds exactly what the sections in `want` wrote and
// nothing else changed.
void checkFlash(const FlowRun& r, const std::vector<Want>& want) {
  const Unit& u = *r.unit;
  const FlashId ids[3] = {FlashId::MainFpga, FlashId::Slot1Fpga, FlashId::Slot2Fpga};
  int writes[3] = {0, 0, 0};
  const char* lastFile[3] = {nullptr, nullptr, nullptr};
  bool anyXmos = false;
  for (const Want& w : want) {
    if (w.fpga) {
      writes[w.idOrType - 1]++;
      lastFile[w.idOrType - 1] = w.file;
    } else {
      anyXmos = true;
    }
  }
  for (int i = 0; i < 3; i++) {
    if (!writes[i]) {
      CHECK(r.after.fpga[i] == r.before.fpga[i]);
      CHECK_EQ(u.fpgaFlash(ids[i]).pagePrograms, 0);
      CHECK_EQ(u.fpgaFlash(ids[i]).blockErases, 0);
      continue;
    }
    Bytes f = shippedFile(lastFile[i]);
    CHECK(!f.empty());
    Bytes wantBytes = expectedFpgaContent(f);
    CHECK(r.after.fpga[i].size() > wantBytes.size());
    CHECK(Bytes(r.after.fpga[i].begin(), r.after.fpga[i].begin() + long(wantBytes.size())) == wantBytes);
    // Beyond the image nothing is touched: the erase of block 0 covers 128
    // blocks of 8 pages (BL fpga_flash_interface.c:46-57) and the old image
    // of the same kind was not longer than the new one.
    CHECK(Bytes(r.after.fpga[i].begin() + long(wantBytes.size()), r.after.fpga[i].end()) ==
          Bytes(r.before.fpga[i].begin() + long(wantBytes.size()), r.before.fpga[i].end()));
    CHECK_EQ(u.fpgaFlash(ids[i]).pagePrograms, writes[i] * (wantBytes.size() / 528));
    CHECK_EQ(u.fpgaFlash(ids[i]).blockErases, writes[i] * 128);
  }
  const BootFlash& bf = u.bootFlash();
  CHECK(bf.factoryIntact());
  CHECK(Bytes(r.after.boot.begin(), r.after.boot.begin() + long(bf.factorySize)) ==
        Bytes(r.before.boot.begin(), r.before.boot.begin() + long(bf.factorySize)));
  if (!anyXmos) {
    // Only the boot selector word in the data partition may differ.
    CHECK(Bytes(r.after.boot.begin(), r.after.boot.begin() + BootFlash::kBootPartitionSize) ==
          Bytes(r.before.boot.begin(), r.before.boot.begin() + BootFlash::kBootPartitionSize));
    return;
  }
  // SPEC C: the five XMOS files and the id in header word 4 of each.
  const struct {
    const char* file;
    uint32_t headerId;
  } xmos[] = {{"SymphonyIOUpgrade.bin", 1},
              {"SymphonyIOStandaloneUpgrade.bin", 2},
              {"SymphonyIOHDUpgrade.bin", 3},
              {"SymphonyIOUSBAudioUpgrade.bin", 4},
              {"EthernetFunctionalTestUpgrade.bin", 6}};
  std::vector<BootFlash::ImageEntry> images = bf.images();
  for (const auto& x : xmos) {
    bool written = false;
    for (const Want& w : want) written = written || (!w.fpga && std::string(w.file) == x.file);
    CHECK(written);  // every flow that writes XMOS images writes all five (SPEC A.3 item 1)
    Bytes f = shippedFile(x.file);
    CHECK(!f.empty());
    int found = 0;
    for (const BootFlash::ImageEntry& e : images) {
      if (e.version != x.headerId) continue;
      found++;
      CHECK(e.imageCrcOk);
      CHECK(e.start + f.size() <= BootFlash::kBootPartitionSize);
      CHECK(Bytes(bf.mem.begin() + long(e.start), bf.mem.begin() + long(e.start + f.size())) == f);
    }
    CHECK_EQ(found, 1);
  }
}

void checkRunsAs(const FlowRun& r, uint32_t imageId, uint16_t pid, uint8_t mainFpga, uint8_t module1,
                 uint8_t module2) {
  const Unit& u = *r.unit;
  CHECK(u.mode() == Mode::App);
  Identity id = u.identity();
  CHECK_EQ(id.vid, kAppVid);
  CHECK_EQ(id.pid, pid);
  AppState a = u.app();
  CHECK_EQ(a.imageId, imageId);
  CHECK_EQ(a.version[0], 1);
  CHECK_EQ(a.version[1], 6);
  CHECK_EQ(a.version[2], 0x48);
  CHECK(a.mainFpgaLoaded);
  CHECK_EQ(a.mainFpgaVersion, mainFpga);
  CHECK_EQ(a.moduleVersion[0], module1);
  CHECK_EQ(a.moduleVersion[1], module2);
  CHECK_EQ(u.bootFlash().bootSelector(), imageId);
  CHECK_EQ(u.bootFlash().restoreId(), imageId);
}

// SPEC A.5: XMOS order by running mode, then main FPGA, primary, secondary.
const Want kHD = {"HD", "SymphonyIOHDUpgrade.bin", false, 3};
const Want kStandalone = {"Standalone", "SymphonyIOStandaloneUpgrade.bin", false, 2};
const Want kUsbAudio = {"USB Audio", "SymphonyIOUSBAudioUpgrade.bin", false, 4};
const Want kEthernet = {"Ethernet", "EthernetFunctionalTestUpgrade.bin", false, 1};
const Want kSymphony = {"Symphony", "SymphonyIOUpgrade.bin", false, 1};
const Want kMain = {"Main FPGA", "symphonyiomainfpga.bin", true, 1};

void checkPresentFlow(const std::string& flow, const std::vector<Want>& want, uint32_t imageId,
                      uint16_t pid, uint8_t module1, uint8_t module2) {
  FlowRun& r = cachedRun(flow, InterfaceObjects::Present);
  CHECK(r.outcome == Outcome::Success);
  CHECK_EQ(r.mainThreadCallsDuringWorker, 0);
  CHECK_EQ(r.progressPercent, 100);
  CHECK(!r.status.empty() && r.status.back().text == "Update Complete!!");
  checkSections(r, want);
  checkFlash(r, want);
  checkRunsAs(r, imageId, pid, 0x73, module1, module2);
}

}  // namespace

// ============================================================ the shim itself

// Apogee's sleep() calls move the simulated clock and do not wait.
TEST(shim_sleep_is_virtual) {
  UnitConfig c = makeFlow("update-secondary").unit;
  Unit u(c);
  attach(u, ShimConfig());
  clearCalls();
  uint64_t t0 = u.nowUs();
  auto w0 = std::chrono::steady_clock::now();
  ::sleep(100);
  ::usleep(250000);
  double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
  CHECK_EQ(u.nowUs() - t0, 100250000);
  CHECK_EQ(sleptUs(), 100250000);
  CHECK(wall < 5.0);
  detach();
}

// S:28-155: discovery asks for these vendor/product pairs in this order.
// (SPEC B.1 row 1 gives the order of SymphonyIOUSB::init, S:157-206, instead:
// DISCREPANCIES.md D-R3.)
TEST(apogee_discovery_queries_in_source_order) {
  Unit u(makeFlow("update-secondary").unit);
  attach(u, ShimConfig());
  clearCalls();
  UInt32 ids[20] = {0}, n = 0;
  CHECK(SymphonyIOUSB::detectDeviceLocationIDs(ids, &n));
  CHECK_EQ(n, 1);
  CHECK_EQ(ids[0], 0x01130000);  // hardware 2026-12-11, UnitConfig::location
  const char* want[] = {"idVendor 0C60 idProduct 000D", "idVendor 0C60 idProduct 0006",
                        "idVendor 0C60 idProduct 0006", "idVendor 0C60 idProduct 000E",
                        "idVendor 0C60 idProduct 0008", "idVendor 0C60 idProduct 000F",
                        "idVendor 0C60 idProduct 0009", "idVendor 0C60 idProduct 0010",
                        "idVendor FFFF idProduct FFFE"};
  size_t k = 0;
  for (const Call& c : calls()) {
    if (c.api != "IOServiceAddMatchingNotification") continue;
    CHECK(k < 9 && c.detail.find(want[k < 9 ? k : 8]) != std::string::npos);
    CHECK(c.detail.find("IOServiceFirstMatch class IOUSBDevice") != std::string::npos);
    k++;
  }
  CHECK_EQ(k, 9);
  for (const Call& c : calls()) CHECK(!c.isRequest);  // SPEC B.1: discovery sends no request
  for (const Call& c : calls()) allApis().insert(c.api);
  detach();
}

// A:824-897 against the two shim modes. In both, SupportsDFU's only request
// is SET_CONFIGURATION(1) (SPEC D4, B.4 row 2).
TEST(apogee_supportsdfu_true_with_interface_object_false_without) {
  for (int absent = 0; absent < 2; absent++) {
    Unit u(makeFlow("update-mode-start").unit);
    CHECK(u.mode() == Mode::Update);
    ShimConfig shim;
    shim.interfaceObjects = absent ? InterfaceObjects::Absent : InterfaceObjects::Present;
    attach(u, shim);
    clearCalls();
    {
      ApoUSB dev(0x01130000);
      CHECK(dev.init(0xffff, 0xfffe));
      CHECK(dev.DeviceDetected());
      CHECK_EQ(dev.SupportsDFU(), !absent);
    }
    std::vector<std::string> got = linesOf(calls(), 0, size_t(-1));
    std::vector<std::string> want = {line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0)};
    CHECK_LINES(got, want);
    CHECK_EQ(u.bootloader().config, 1);
    CHECK_EQ(u.bootloader().dfuState, kAppIdle);
    Live l = live();
    CHECK_EQ(l.deviceInterfaces, 0);
    CHECK_EQ(l.interfaceInterfaces, 0);
    CHECK_EQ(l.plugins, 0);
    for (const Call& c : calls()) allApis().insert(c.api);
    detach();
  }
}

// A handle whose device has left the bus sends nothing: after "enter update
// mode" (S:209-250) further requests through the same object do not reach
// the bootloader that appears at the same location.
TEST(shim_stale_handle_sends_nothing) {
  Unit u(makeFlow("update-secondary").unit);
  attach(u, ShimConfig());
  clearCalls();
  SymphonyIOUSB dev((UInt32)0x01130000);
  CHECK(dev.init(0));
  CHECK(dev.EraseFirmware());
  size_t traceBefore = u.trace().size();
  ::sleep(12);
  CHECK(u.mode() == Mode::Update);
  UInt8 byte = 0;
  dev.USBRequest(0xF3, 0, 0, &byte, 1);  // would set the restore id to 0 in update mode (SPEC B.2)
  dev.USBRequest(0xF1, 1, 0, nullptr, 0);  // would erase in update mode (SPEC R1); 100 tries
  CHECK_EQ(u.trace().size(), traceBefore);
  CHECK_EQ(u.bootFlash().restoreId(), 1);
  size_t stale = 0;
  for (const Call& c : calls())
    if (c.detail.find("stale handle, nothing sent") != std::string::npos) stale++;
  CHECK_EQ(stale, 101);  // X:53: one try for a read, 100 for a write
  detach();
}

// ================================================= "present": flows complete

// SPEC F: the owner's unit. The one write a plain Update does is slot 2.
TEST(present_update_secondary_writes_only_the_secondary_module) {
  checkPresentFlow("update-secondary", {{"SecondaryIO FPGA", "optionfpga_ad16.bin", true, 3}}, 1, 0x000D,
                   0x33, 0x0F);
  // the version it replaced was 6
  FlowRun& r = cachedRun("update-secondary", InterfaceObjects::Present);
  CHECK(r.after.fpga[2] != r.before.fpga[2]);
}

// SPEC A.4 (Force never rewrites a module that is at the list version) and
// A.5 (XMOS order for each running mode; Ethernet's end sequence uses id 1).
TEST(present_force_in_symphony_mode) {
  checkPresentFlow("force-symphony", {kHD, kStandalone, kUsbAudio, kEthernet, kSymphony, kMain}, 1, 0x000D,
                   0x33, 0x0F);
}
TEST(present_force_in_standalone_mode) {
  checkPresentFlow("force-standalone", {kSymphony, kHD, kUsbAudio, kEthernet, kStandalone, kMain}, 2,
                   0x000E, 0x33, 0x0F);
}
TEST(present_force_in_hd_mode) {
  checkPresentFlow("force-hd", {kSymphony, kStandalone, kUsbAudio, kEthernet, kHD, kMain}, 3, 0x000F, 0x33,
                   0x0F);
}
TEST(present_force_in_usb_audio_mode) {
  checkPresentFlow("force-usbaudio", {kSymphony, kHD, kStandalone, kEthernet, kUsbAudio, kMain}, 4, 0x0010,
                   0x33, 0x0F);
}

// SPEC A.3 items 1, 2, 5, 6 and the version table: optical board at hardware
// revision 7 takes optionfpga_p2 (33), a 2x6 takes optionfpga_analog_2x6 (6).
TEST(present_unit_needing_everything) {
  checkPresentFlow("everything",
                   {kHD, kStandalone, kUsbAudio, kEthernet, kSymphony, kMain,
                    {"PrimaryIO FPGA", "optionfpga_p2.bin", true, 2},
                    {"SecondaryIO FPGA", "optionfpga_analog_2x6.bin", true, 3}},
                   1, 0x000D, 0x33, 0x06);
  FlowRun& r = cachedRun("everything", InterfaceObjects::Present);
  for (int i = 0; i < 3; i++) CHECK(r.after.fpga[i] != r.before.fpga[i]);
}

// SPEC A.3 item 1 (update mode: all five are "Yes"), A.5 (update mode uses
// the Symphony order). The FPGA rows are read once the unit runs again and
// need nothing.
TEST(present_update_mode_start) {
  FlowRun& r = cachedRun("update-mode-start", InterfaceObjects::Present);
  CHECK(r.before.boot.size() == BootFlash::kDeviceSize);
  checkPresentFlow("update-mode-start", {kHD, kStandalone, kUsbAudio, kEthernet, kSymphony}, 1, 0x000D, 0x33,
                   0x0F);
  // The first section sends no "enter update mode": the unit was already
  // there (SPEC B.9) and its first request goes to the bootloader. The four
  // sections after it each start from a running image and send one.
  CHECK_EQ(r.sections.size(), 5);
  if (r.sections.size() != 5) return;
  std::vector<const Call*> first = requestsOf(r.calls, r.sections[0].firstCall, r.sections[0].endCall);
  CHECK(!first.empty() && first[0]->vid == kBlVid && first[0]->request.bRequest == 0x09);
  size_t f1First = 0, f1 = 0;
  for (const Call* c : first)
    if (c->request.bRequest == 0xF1) f1First++;
  for (const Call* c : requestsOf(r.calls))
    if (c->request.bRequest == 0xF1) f1++;
  CHECK_EQ(f1First, 0);
  CHECK_EQ(f1, 4);
  CHECK_EQ(requestsOf(r.calls, 0, r.sections[0].firstCall).size(), 0);  // nothing is read in update mode
}

// DFUF:416-476 and A:1257-1331. The shipped updater window never calls
// SymphonyIOSetImage (its callers are the factory tools APFunctionalTest.mm:59,
// 80 and APMacAddress.mm:79), so it is driven directly here: "enter update
// mode", 12 s, SET_CONFIGURATION, then set restore id, restore, restart
// (SPEC B.6 E1, E3, E4; no 0xF5). Without an interface object it sends
// nothing after SET_CONFIGURATION, returns 0, and the unit stays in update mode.
TEST(apogee_set_image_switches_mode_when_interface_object_present) {
  for (int absent = 0; absent < 2; absent++) {
    Unit u(makeFlow("update-secondary").unit);
    FlashSnapshot before = snapshot(u);
    ShimConfig shim;
    shim.interfaceObjects = absent ? InterfaceObjects::Absent : InterfaceObjects::Present;
    attach(u, shim);
    clearCalls();
    DFUClass dfu;
    CHECK_EQ(dfu.SymphonyIOSetImage(3, false, 0x01130000), 0);
    std::vector<std::string> want = {line(kAppVid, 0x000D, 0x40, 0xF1, 0, 0, 0),
                                     line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0)};
    if (!absent) {
      want.push_back(line(kBlVid, kBlPid, 0x40, 0xF3, 3, 0, 0));
      want.push_back(line(kBlVid, kBlPid, 0x40, 0xF2, 0, 0, 0));
      want.push_back(line(kBlVid, kBlPid, 0x40, 0xF0, 0, 0, 0));
    }
    CHECK_LINES(linesOf(calls(), 0, size_t(-1)), want);
    for (const Call& c : calls()) allApis().insert(c.api);
    detach();
    u.advanceMs(15000);
    FlashSnapshot after = snapshot(u);
    for (int i = 0; i < 3; i++) CHECK(after.fpga[i] == before.fpga[i]);
    CHECK(Bytes(after.boot.begin(), after.boot.begin() + BootFlash::kBootPartitionSize) ==
          Bytes(before.boot.begin(), before.boot.begin() + BootFlash::kBootPartitionSize));
    if (absent) {
      CHECK(u.mode() == Mode::Update);
      CHECK_EQ(u.bootFlash().restoreId(), 1);
    } else {
      CHECK(u.mode() == Mode::App);
      CHECK_EQ(u.identity().pid, 0x000F);  // HD
      CHECK_EQ(u.app().imageId, 3);
      CHECK_EQ(u.bootFlash().restoreId(), 3);
      CHECK_EQ(u.bootFlash().bootSelector(), 3);
    }
  }
}

// ====================================== requests, against the SPEC B tables

// What the selection of a unit sends (SPEC B.2), in source order and with
// the lengths the source uses: wLength 3 for every 0xA0 read (GUI:1089,
// 1178, 1360, 1421) and hardware revision then FPGA version per slot
// (GUI:1071-1179). SPEC B.2 rows 3 and 8-11 say wLength 1 and a different
// order: DISCREPANCIES.md D-R1, D-R2. Before it, the launch request of
// SPEC D2 (GUI:1793-1798) and the identify request (SPEC B.2 row 1).
TEST(requests_selection_reads_follow_source) {
  FlowRun& r = cachedRun("update-secondary", InterfaceObjects::Present);
  CHECK(!r.sections.empty());
  if (r.sections.empty()) return;
  std::vector<std::string> got = linesOf(r.calls, 0, r.sections[0].firstCall);
  const uint16_t pid = 0x000D;
  std::vector<std::string> pass = {
      line(kAppVid, pid, 0xC0, 0xA0, 0, 0, 3), line(kAppVid, pid, 0xC0, 0xA0, 0, 1, 3),
      line(kAppVid, pid, 0xC0, 0xA1, 0, 0, 1), line(kAppVid, pid, 0xC0, 0xA1, 0, 1, 1),
      line(kAppVid, pid, 0xC0, 0xF2, 0, 0, 1), line(kAppVid, pid, 0xC0, 0xF3, 0, 0, 1),
      line(kAppVid, pid, 0xC0, 0xA0, 0, 5, 3), line(kAppVid, pid, 0xC0, 0xA0, 0, 2, 3),
      line(kAppVid, pid, 0xC0, 0xA0, 0, 6, 3), line(kAppVid, pid, 0xC0, 0xA0, 0, 3, 3)};
  std::vector<std::string> want = {line(kAppVid, pid, 0x40, 0xCD, 0, 0x1234, 1, {0xAB}),
                                   line(kAppVid, pid, 0x40, 0x33, 0, 0, 1, {0x01})};
  // GUI:1536-1557: both checks run twice at selection.
  want.insert(want.end(), pass.begin(), pass.end());
  want.insert(want.end(), pass.begin(), pass.end());
  CHECK_LINES(got, want);
  // What the unit answered (SPEC F stage 2 pass values for this unit).
  std::vector<const Call*> rq = requestsOf(r.calls, 0, r.sections[0].firstCall);
  CHECK(rq.size() == 22);
  if (rq.size() == 22) {
    CHECK(rq[2]->reply.data == Bytes({0x01, 0x06, 0x48}));
    CHECK_EQ(rq[3]->reply.data[0], 0x73);
    CHECK_EQ(rq[4]->reply.data[0], 2);
    CHECK_EQ(rq[5]->reply.data[0], 4);
    CHECK_EQ(rq[9]->reply.data[0], 0x33);
    CHECK_EQ(rq[11]->reply.data[0], 0x06);
  }
}

// An FPGA section, request for request: SPEC B.3 row 3, B.4 rows 2, 5, 6, 9,
// B.5 (all rows), B.6 FPGA (E3, E4). Rows 4 and 11 of B.4 (GETSTATE) are
// additions of the new engine (SPEC D6) and are not in the original.
TEST(requests_fpga_section_matches_spec_b3_to_b6) {
  FlowRun& r = cachedRun("update-secondary", InterfaceObjects::Present);
  CHECK_EQ(r.sections.size(), 1);
  if (r.sections.size() != 1) return;
  const Section& s = r.sections[0];
  Bytes f = shippedFile("optionfpga_ad16.bin");
  CHECK_EQ(f.size(), 341618);  // SPEC C
  std::vector<std::string> want;
  want.push_back(line(kAppVid, 0x000D, 0x40, 0xF1, 0, 0, 0));  // B.3 row 3
  want.push_back(line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0));   // B.4 row 2
  want.push_back(line(kBlVid, kBlPid, 0x40, 0xF4, 3, 0, 0));   // B.4 row 5, t = 3
  want.push_back(line(kBlVid, kBlPid, 0x21, 0x00, 0, 0, 0));   // B.4 row 6
  want.push_back(line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0));   // B.4 row 9
  want.push_back(line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0));
  appendDownload(want, f);                                     // B.5
  want.push_back(line(kBlVid, kBlPid, 0x40, 0xF2, 0, 0, 0));   // B.6 E3
  want.push_back(line(kBlVid, kBlPid, 0x40, 0xF0, 0, 0, 0));   // B.6 E4
  CHECK_LINES(linesOf(r.calls, s.firstCall, s.endCall), want);

  // Replies SPEC B.5 expects: state 5 after every data block, state 2 after
  // the zero-length block; every request succeeded; DNLOAD timeouts 10000 ms
  // (A:911-912).
  std::vector<const Call*> rq = requestsOf(r.calls, s.firstCall, s.endCall);
  size_t statuses = 0, badStatus = 0, failed = 0, badTimeout = 0;
  const Call* lastStatus = nullptr;
  for (const Call* c : rq) {
    if (c->result != 0) failed++;
    if (c->request.bmRequestType == 0x21 && c->request.bRequest == 1 && c->request.timeoutMs != 10000)
      badTimeout++;
    if (c->request.bmRequestType == 0xA1 && c->request.bRequest == 3) {
      statuses++;
      if (lastStatus && lastStatus->reply.data != Bytes({0, 0, 0, 0, 5, 0})) badStatus++;
      lastStatus = c;
    }
  }
  CHECK_EQ(failed, 0);
  CHECK_EQ(badTimeout, 0);
  CHECK_EQ(statuses, 5337 + 1 + 1);  // SPEC B.5 table: 5337 full blocks, block #5337, zero-length block
  CHECK_EQ(badStatus, 0);
  CHECK(lastStatus && lastStatus->reply.data == Bytes({0, 0, 0, 0, 2, 0}));
}

// An XMOS section: SPEC B.3 row 3, B.4 rows 2, 6, 9 (no image-type request,
// B.4 row 5), B.5, B.6 E1-E4 with the id of SPEC A.5.
TEST(requests_xmos_section_matches_spec_b3_to_b6) {
  FlowRun& r = cachedRun("force-symphony", InterfaceObjects::Present);
  CHECK(r.sections.size() >= 4);
  if (r.sections.size() < 4) return;
  const struct {
    size_t index;
    const char* file;
    uint16_t appPid;  // the mode the unit is in when the section starts
    uint16_t id;
  } cases[] = {
      {0, "SymphonyIOHDUpgrade.bin", 0x000D, 3},            // from Symphony mode
      {1, "SymphonyIOStandaloneUpgrade.bin", 0x000F, 2},    // the unit now runs the HD image
      {3, "EthernetFunctionalTestUpgrade.bin", 0x0010, 1},  // after USB Audio; id 1, not the file's 6
  };
  for (const auto& k : cases) {
    const Section& s = r.sections[k.index];
    Bytes f = shippedFile(k.file);
    CHECK(!f.empty());
    std::vector<std::string> want;
    want.push_back(line(kAppVid, k.appPid, 0x40, 0xF1, 0, 0, 0));
    want.push_back(line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0));
    want.push_back(line(kBlVid, kBlPid, 0x21, 0x00, 0, 0, 0));
    want.push_back(line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0));
    want.push_back(line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0));
    appendDownload(want, f);
    want.push_back(line(kBlVid, kBlPid, 0x40, 0xF3, k.id, 0, 0));  // E1
    want.push_back(line(kBlVid, kBlPid, 0x40, 0xF5, 0, 0, 0));     // E2
    want.push_back(line(kBlVid, kBlPid, 0x40, 0xF2, 0, 0, 0));     // E3
    want.push_back(line(kBlVid, kBlPid, 0x40, 0xF0, 0, 0, 0));     // E4
    CHECK_LINES(linesOf(r.calls, s.firstCall, s.endCall), want);
    size_t failed = 0;
    for (const Call* c : requestsOf(r.calls, s.firstCall, s.endCall))
      if (c->result != 0) failed++;
    CHECK_EQ(failed, 0);
  }
}

// SPEC B.5 "Per-file numbers", for every file the flows write: number of
// 64-byte blocks, the remainder block, wValue of the zero-length block.
TEST(requests_block_numbers_match_spec_b5_table) {
  const struct {
    const char* file;
    size_t size, fullBlocks;
    int remainderBlock;  // -1 = none
    unsigned remainderLength, zeroBlock;
  } table[] = {{"SymphonyIOUpgrade.bin", 119296, 1864, -1, 0, 1865},
               {"SymphonyIOHDUpgrade.bin", 124928, 1952, -1, 0, 1953},
               {"SymphonyIOStandaloneUpgrade.bin", 130560, 2040, -1, 0, 2041},
               {"SymphonyIOUSBAudioUpgrade.bin", 129792, 2028, -1, 0, 2029},
               {"EthernetFunctionalTestUpgrade.bin", 127744, 1996, -1, 0, 1997},
               {"symphonyiomainfpga.bin", 594450, 9288, 9288, 18, 9289},
               {"optionfpga_p2.bin", 341618, 5337, 5337, 50, 5338},
               {"optionfpga_analog_2x6.bin", 341618, 5337, 5337, 50, 5338},
               {"optionfpga_ad16.bin", 341618, 5337, 5337, 50, 5338}};
  std::vector<const FlowRun*> runs = {&cachedRun("everything", InterfaceObjects::Present),
                                      &cachedRun("update-secondary", InterfaceObjects::Present)};
  size_t covered = 0;
  for (const auto& row : table) {
    for (const FlowRun* r : runs) {
      for (const Section& s : r->sections) {
        if (s.file != row.file) continue;
        covered++;
        size_t full = 0, zero = 0, other = 0;
        int remBlock = -1;
        unsigned remLen = 0, zeroBlock = 0, lastFull = 0;
        for (const Call* c : requestsOf(r->calls, s.firstCall, s.endCall)) {
          const Request& q = c->request;
          if (q.bmRequestType != 0x21 || q.bRequest != 1) continue;
          if (q.wLength == 64) {
            if (q.wValue != full) other++;  // numbered 0, 1, 2, ... in order
            lastFull = q.wValue;
            full++;
          } else if (q.wLength == 0) {
            zero++;
            zeroBlock = q.wValue;
          } else {
            if (remBlock != -1) other++;
            remBlock = q.wValue;
            remLen = q.wLength;
          }
        }
        CHECK_EQ(full, row.fullBlocks);
        CHECK_EQ(lastFull, row.fullBlocks - 1);
        CHECK_EQ(remBlock, row.remainderBlock);
        CHECK_EQ(remLen, row.remainderLength);
        CHECK_EQ(zero, 1);
        CHECK_EQ(zeroBlock, row.zeroBlock);
        CHECK_EQ(other, 0);
      }
    }
  }
  CHECK_EQ(covered, 9);
}

// The waits and host port calls of one XMOS section, in order, against the
// source: 12 s after "enter update mode" (DFUF:164, SPEC B.3 row 4); after
// DETACH USBDeviceReEnumerate, ResetDevice, USBDeviceReEnumerate (A:1345-1354,
// 1010-1015, SPEC D7); 7 s (DFUF:201, B.4 row 8); 13 s after 0xF5 (A:1004,
// B.6 E2); 4 s after 0xF0 then ResetDevice and USBDeviceReEnumerate
// (A:1238-1241, B.6 E5); 5 s in the delegate's worker (GUI:361). The 200 ms
// waits of SPEC B.4 row 5 and B.6 are the new engine's; the original has none.
TEST(waits_and_port_calls_of_an_xmos_section_follow_source) {
  FlowRun& r = cachedRun("force-symphony", InterfaceObjects::Present);
  CHECK(!r.sections.empty());
  if (r.sections.empty()) return;
  const Section& s = r.sections[0];
  std::vector<std::string> got;
  for (size_t i = s.firstCall; i < s.endCall; i++) {
    const Call& c = r.calls[i];
    if (c.api == "sleep") got.push_back("sleep " + c.detail);
    else if (c.api == "usleep") { if (c.detail != "0 us") got.push_back("usleep " + c.detail); }
    else if (c.api == "ResetDevice" || c.api == "USBDeviceReEnumerate") got.push_back(c.api);
    else if (c.isRequest && c.request.bmRequestType == 0x40) {
      char b[16];
      std::snprintf(b, sizeof b, "vendor %02X", c.request.bRequest);
      got.push_back(b);
    } else if (c.isRequest && c.request.bmRequestType == 0x21 && c.request.bRequest == 0)
      got.push_back("DETACH");
    else if (c.isRequest && c.request.bmRequestType == 0x21 && c.request.wValue == 0 && c.request.wLength)
      got.push_back("block 0");
  }
  std::vector<std::string> want = {"vendor F1", "sleep 12 s", "DETACH", "USBDeviceReEnumerate", "ResetDevice",
                                   "USBDeviceReEnumerate", "sleep 7 s", "block 0", "vendor F3", "vendor F5",
                                   "sleep 13 s", "vendor F2", "vendor F0", "sleep 4 s", "ResetDevice",
                                   "USBDeviceReEnumerate", "sleep 5 s"};
  CHECK_LINES(got, want);
  // An FPGA section: SetFlashType before DETACH, no sleeps in the end
  // sequence, no 5 s in the worker (A:1246-1255, GUI:403-425).
  FlowRun& u = cachedRun("update-secondary", InterfaceObjects::Present);
  CHECK(!u.sections.empty());
  if (u.sections.empty()) return;
  got.clear();
  for (size_t i = u.sections[0].firstCall; i < u.sections[0].endCall; i++) {
    const Call& c = u.calls[i];
    if (c.api == "sleep") got.push_back("sleep " + c.detail);
    else if (c.api == "ResetDevice" || c.api == "USBDeviceReEnumerate") got.push_back(c.api);
    else if (c.isRequest && c.request.bmRequestType == 0x40) {
      char b[16];
      std::snprintf(b, sizeof b, "vendor %02X", c.request.bRequest);
      got.push_back(b);
    } else if (c.isRequest && c.request.bmRequestType == 0x21 && c.request.bRequest == 0)
      got.push_back("DETACH");
  }
  want = {"vendor F1", "sleep 12 s", "vendor F4", "DETACH", "USBDeviceReEnumerate", "ResetDevice",
          "USBDeviceReEnumerate", "sleep 7 s", "vendor F2", "vendor F0", "ResetDevice", "USBDeviceReEnumerate"};
  CHECK_LINES(got, want);
}

// Between sections the delegate waits SYMIO_BOOT_DELAY_SECONDS ticks of its
// one-second loop (GUI:492, 525, ...; FirmwareUpdater_Defines.h): the next
// "enter update mode" is at least 12 s after the previous section's worker
// ended, and at least 12 s after the unit was restarted (SPEC R2).
TEST(waits_between_sections_are_at_least_twelve_seconds) {
  FlowRun& r = cachedRun("everything", InterfaceObjects::Present);
  CHECK_EQ(r.sections.size(), 8);
  for (size_t i = 1; i < r.sections.size(); i++) {
    CHECK(r.sections[i].startUs >= r.sections[i - 1].endUs + 12000000);
    CHECK(r.sections[i].startUs <= r.sections[i - 1].endUs + 15000000);
  }
}

// =========================================== "absent": the measured failure

// SPEC D4 / 06 section 4.3 / 01.verify E5 and O4, hardware 2026-12-11: with
// no interface object SupportsDFU returns FALSE, every write is skipped, the
// worker returns 0 and the delegate counts the section as passed. On the
// bus: "enter update mode", then SET_CONFIGURATION twice per section, and
// nothing that returns the unit to its application.
TEST(absent_update_secondary_reports_success_and_writes_nothing) {
  FlowRun& r = cachedRun("update-secondary", InterfaceObjects::Absent);
  CHECK(r.outcome == Outcome::Success);
  CHECK(!r.alerts.empty());
  bool successAlert = false, failAlert = false;
  for (const Alert& a : r.alerts) {
    if (a.informative == "Firmware updated succesfully") successAlert = true;
    if (a.message.find("Failed to Update") != std::string::npos) failAlert = true;
  }
  CHECK(successAlert);
  CHECK(!failAlert);
  CHECK_EQ(r.progressPercent, 100);
  checkSections(r, {{"SecondaryIO FPGA", "optionfpga_ad16.bin", true, 3}});
  CHECK_EQ(r.sections.size(), 1);
  if (r.sections.size() != 1) return;
  std::vector<std::string> want = {line(kAppVid, 0x000D, 0x40, 0xF1, 0, 0, 0),
                                   line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0),
                                   line(kBlVid, kBlPid, 0x00, 0x09, 1, 0, 0)};
  CHECK_LINES(linesOf(r.calls, r.sections[0].firstCall, r.sections[0].endCall), want);
  // nothing after the section either: the final check only opens the device (GUI:860-867)
  CHECK_EQ(requestsOf(r.calls, r.sections[0].endCall).size(), 0);
  for (int i = 0; i < 3; i++) CHECK(r.after.fpga[i] == r.before.fpga[i]);
  CHECK(Bytes(r.after.boot.begin(), r.after.boot.begin() + BootFlash::kBootPartitionSize) ==
        Bytes(r.before.boot.begin(), r.before.boot.begin() + BootFlash::kBootPartitionSize));
  const Unit& u = *r.unit;
  CHECK(u.mode() == Mode::Update);
  CHECK_EQ(u.identity().vid, 0xFFFF);
  CHECK_EQ(u.identity().pid, 0xFFFE);
  // "enter update mode" writes boot selector 0 and resets the chip
  // (APP SymphonyIOCore0.xc:385-398); the bootloader puts the selector back
  // to the restore id as it starts (BL SymphonyIOCore0.xc:159-207,
  // flash_interface.c:127-150) and then stays, because nothing sends 0xF0.
  CHECK_EQ(u.bootFlash().bootSelector(), 1);
  CHECK_EQ(u.bootFlash().restoreId(), 1);
  // So a power cycle brings the unit back, with the module it was to update
  // still at the old version (SPEC B.4 row 1 recovery). Shown on a second run.
  FlowRun again = runFlow(makeFlow("update-secondary"), [] {
    ShimConfig c;
    c.interfaceObjects = InterfaceObjects::Absent;
    return c;
  }());
  CHECK(again.unit->mode() == Mode::Update);
  again.unit->powerCycle();
  again.unit->advanceMs(15000);
  CHECK(again.unit->mode() == Mode::App);
  CHECK_EQ(again.unit->identity().pid, 0x000D);
  CHECK_EQ(again.unit->app().moduleVersion[1], 0x06);
  CHECK_EQ(u.bootloader().dfuState, kAppIdle);
  CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).pagePrograms, 0);
}

// The same for every flow: no flash byte of any image changes, no class
// request is sent, the unit is left in update mode, and no failure is shown.
// A unit needing everything is reported as completely updated (01.verify O4).
// Force, and a start in update mode, never finish: the FPGA rows stay
// "Unknown" and the loop re-reads a unit that is not there (SPEC D18).
TEST(absent_every_flow_writes_nothing_and_leaves_update_mode) {
  const struct {
    const char* flow;
    Outcome outcome;
    size_t sections;
  } want[] = {{"update-secondary", Outcome::Success, 1}, {"force-symphony", Outcome::Stuck, 6},
              {"force-standalone", Outcome::Stuck, 6},   {"force-hd", Outcome::Stuck, 6},
              {"force-usbaudio", Outcome::Stuck, 6},     {"everything", Outcome::Success, 8},
              {"update-mode-start", Outcome::Stuck, 5}};
  for (const auto& w : want) {
    FlowRun& r = cachedRun(w.flow, InterfaceObjects::Absent);
    CHECK(r.outcome == w.outcome);
    CHECK_EQ(r.sections.size(), w.sections);
    for (const Section& s : r.sections) {
      CHECK_EQ(s.returnCode, 0);
      CHECK(s.passed);
    }
    for (const Alert& a : r.alerts) CHECK(a.message.find("Failed to Update") == std::string::npos);
    for (int i = 0; i < 3; i++) CHECK(r.after.fpga[i] == r.before.fpga[i]);
    CHECK(Bytes(r.after.boot.begin(), r.after.boot.begin() + BootFlash::kBootPartitionSize) ==
          Bytes(r.before.boot.begin(), r.before.boot.begin() + BootFlash::kBootPartitionSize));
    CHECK(r.unit->mode() == Mode::Update);
    CHECK_EQ(r.unit->bootFlash().bootSelector(), makeFlow(w.flow).unit.restoreId);
    size_t classRequests = 0, vendorToBootloader = 0, setConfig = 0, enter = 0;
    for (const Call* c : requestsOf(r.calls)) {
      uint8_t type = c->request.bmRequestType & 0x60;
      if (type == 0x20) classRequests++;
      if (c->vid == kBlVid && type == 0x40) vendorToBootloader++;
      if (c->vid == kBlVid && c->request.bmRequestType == 0 && c->request.bRequest == 9) setConfig++;
      if (c->vid == kAppVid && c->request.bRequest == 0xF1) enter++;
    }
    CHECK_EQ(classRequests, 0);
    CHECK_EQ(vendorToBootloader, 0);
    CHECK_EQ(setConfig, 2 * w.sections);
    // one "enter update mode" in all: after it no application-mode unit answers (01.verify O4 step 3)
    CHECK_EQ(enter, std::string(w.flow) == "update-mode-start" ? 0 : 1);
    if (w.outcome == Outcome::Stuck) {
      CHECK(r.status.back().text != "Update Complete!!");
      CHECK(r.progressPercent < 100);
    }
  }
}

// ======================================================== shim assumptions

// Whether ResetDevice / USBDeviceReEnumerate on a dead handle still reach the
// port is not known for old macOS (SPEC D7). The result does not depend on it.
TEST(present_result_does_not_depend_on_stale_handle_behaviour) {
  for (const char* flow : {"update-secondary", "force-hd"}) {
    ShimConfig shim;
    shim.staleHandle = StaleHandle::ActsOnPort;
    FlowRun alt = runFlow(makeFlow(flow), shim);
    FlowRun& base = cachedRun(flow, InterfaceObjects::Present);
    CHECK(alt.outcome == Outcome::Success);
    CHECK(alt.after.boot == base.after.boot);
    for (int i = 0; i < 3; i++) CHECK(alt.after.fpga[i] == base.after.fpga[i]);
    CHECK(linesOf(alt.calls, 0, size_t(-1)) == linesOf(base.calls, 0, size_t(-1)));
    size_t acted = 0;
    for (const Call& c : alt.calls)
      if (c.detail.find("ActsOnPort") != std::string::npos) acted++;
    CHECK(acted > 0);
    CHECK(alt.unit->mode() == Mode::App);
  }
}

// S:229-244 with the simulator's other answer to SPEC B.3 row 3's race (the
// unit restarts before the status stage): the first 0xF1 fails although the
// unit obeyed it, the 99 repeats go to a device that is gone, EraseFirmware
// returns false and the original reports the section as failed with the unit
// left in update mode (SPEC D5).
TEST(present_enter_update_mode_race_fails_the_original) {
  FlowSpec spec = makeFlow("update-secondary");
  spec.unit.assume.enterUpdateStatusCompletes = false;
  FlowRun r = runFlow(spec, ShimConfig());
  CHECK(r.outcome == Outcome::Failed);
  CHECK(r.failedMessage == "Failed to Update: Secondary I/O FGPA");
  CHECK_EQ(r.sections.size(), 1);
  if (r.sections.size() != 1) return;
  CHECK_EQ(r.sections[0].returnCode, 1);
  size_t reached = 0, stale = 0;
  for (size_t i = r.sections[0].firstCall; i < r.sections[0].endCall; i++) {
    const Call& c = r.calls[i];
    if (c.isRequest && c.request.bRequest == 0xF1) reached++;
    if (!c.isRequest && c.detail.find("40 F1") == 0 && c.detail.find("stale handle") != std::string::npos)
      stale++;
  }
  CHECK_EQ(reached, 1);
  CHECK_EQ(stale, 99);
  for (int i = 0; i < 3; i++) CHECK(r.after.fpga[i] == r.before.fpga[i]);
  CHECK(r.unit->mode() == Mode::Update);
  for (const Call& c : r.calls) allApis().insert(c.api);
}

// ============================================================== the records

// Two runs of a flow produce the same requests; the trace files are written
// for every flow in both modes, one request per line.
TEST(traces_are_reproducible_and_written) {
  ::mkdir("build", 0755);
  ::mkdir("build/ref", 0755);
  ::mkdir("build/ref/traces", 0755);
  FlowRun again = runFlow(makeFlow("force-usbaudio"), ShimConfig());
  FlowRun& first = cachedRun("force-usbaudio", InterfaceObjects::Present);
  std::vector<std::string> a, b;
  for (const Call& c : again.calls) a.push_back(callLine(c));
  for (const Call& c : first.calls) b.push_back(callLine(c));
  CHECK(a == b);
  CHECK(a.size() > 40000);
  for (const std::string& flow : flowNames()) {
    for (InterfaceObjects mode : {InterfaceObjects::Present, InterfaceObjects::Absent}) {
      FlowRun& r = cachedRun(flow, mode);
      std::string stem = flow + (mode == InterfaceObjects::Present ? ".present" : ".absent");
      CHECK(writeTraces(r, "build/ref/traces", stem));
      std::ifstream f("build/ref/traces/" + stem + ".requests");
      size_t lines = 0;
      std::string l, firstLine;
      while (std::getline(f, l)) {
        if (!lines) firstLine = l;
        lines++;
      }
      CHECK_EQ(lines, requestsOf(r.calls).size());
      CHECK(lines > 0);
      std::vector<const Call*> rq = requestsOf(r.calls);
      CHECK(!rq.empty() && firstLine == requestLine(*rq[0]));
    }
  }
}

// Apogee's compiled functions really ran (recorded by the compiler's entry
// hook in their objects), and the lists for the report are written.
// Must stay the last test: it reports on everything the tests above ran.
TEST(records_apogee_functions_executed_and_iokit_calls) {
  std::vector<std::string> fns = apogeeFunctionsExecuted();
  std::set<std::string> have(fns.begin(), fns.end());
  const char* must[] = {
      "DFUClass::SymphonyIODFU(char const*, unsigned int, unsigned int)",
      "DFUClass::SymphonyIODFUFPGA(char const*, ApoUSB::eSymphonyIOFlashType, unsigned int)",
      "DFUClass::SymphonyIOSetImage(unsigned int, bool, unsigned int)",
      "ApoUSB::SelectFirmwareID(unsigned int)",
      "DFUClass::sendUSBCommand(unsigned char, bool, unsigned int, unsigned int, unsigned char*)",
      "SymphonyIOUSB::detectDeviceLocationIDs(unsigned int*, unsigned int*)",
      "SymphonyIOUSB::init(int)",
      "SymphonyIOUSB::EraseFirmware()",
      "XMOSUSB::USBRequest(unsigned char, unsigned char, unsigned int, void*, unsigned short)",
      "ApoUSB::init(int, int, int)",
      "ApoUSB::DeviceAdded(void*, unsigned int)",
      "ApoUSB::OpenDevice()",
      "ApoUSB::SupportsDFU()",
      "ApoUSB::ConfigureDevice(IOUSBDeviceStruct245**)",
      "ApoUSB::SetFlashType(ApoUSB::eSymphonyIOFlashType)",
      "ApoUSB::EnterDFU(int)",
      "ApoUSB::StartDFU(unsigned char*, unsigned int)",
      "ApoUSB::WriteDFUBlocks(unsigned char*, unsigned int)",
      "ApoUSB::WriteDFUBlock(unsigned int, unsigned char*, unsigned int)",
      "ApoUSB::ReadDFUStatus()",
      "ApoUSB::EndDFU(unsigned int)",
      "ApoUSB::EndDFU()",
      "ApoUSB::VendorSpecificSetRevertId(unsigned int)",
      "ApoUSB::VendorSpecificFinalizeBootPartition()",
      "ApoUSB::VendorSpecificRevertNormal()",
      "ApoUSB::VendorSpecificReset()",
      "ApoUSB::ResetDevice()",
      "ApoUSB::sendUSBRequest(IOUSBDevRequest*)"};
  for (const char* m : must) {
    bool found = have.count(m) != 0;
    if (!found) std::printf("    not recorded: %s\n", m);
    CHECK(found);
  }
  std::ofstream f1("build/ref/apogee-functions-executed.txt");
  for (const std::string& n : fns) f1 << n << "\n";
  CHECK(bool(f1));
  std::ofstream f2("build/ref/iokit-calls-shimmed.txt");
  for (const std::string& n : allApis()) f2 << n << "\n";
  CHECK(bool(f2));
  // Every entry point Apogee's flows use came through the shim at least once.
  const char* apis[] = {"IOMasterPort", "IOServiceMatching", "IONotificationPortCreate",
                        "IONotificationPortGetRunLoopSource", "IOServiceAddMatchingNotification",
                        "IOIteratorNext", "IOObjectRelease", "IORegistryEntryCreateCFProperty",
                        "IOCreatePlugInInterfaceForService", "IODestroyPlugInInterface",
                        "IONotificationPortDestroy", "mach_port_deallocate",
                        "IOCFPlugInInterface::QueryInterface", "USBDeviceOpen", "USBDeviceClose",
                        "IOUSBDeviceInterface::Release", "GetDeviceVendor", "GetDeviceProduct",
                        "GetDeviceReleaseNumber", "GetNumberOfConfigurations",
                        "GetConfigurationDescriptorPtr", "SetConfiguration", "CreateInterfaceIterator",
                        "GetInterfaceClass", "GetInterfaceSubClass", "IOUSBInterfaceInterface::Release",
                        "DeviceRequest", "DeviceRequestTO", "ResetDevice", "USBDeviceReEnumerate",
                        "sleep", "usleep"};
  for (const char* a : apis) {
    bool found = allApis().count(a) != 0;
    if (!found) std::printf("    never called: %s\n", a);
    CHECK(found);
  }
}

int main(int argc, char** argv) {
  // Apogee's code prints to stderr; keep it out of the test report.
  ::mkdir("build", 0755);
  ::mkdir("build/ref", 0755);
  if (!std::freopen("build/ref/apogee-stderr.log", "w", stderr)) return 2;
  if (resourceDir().empty()) {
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
