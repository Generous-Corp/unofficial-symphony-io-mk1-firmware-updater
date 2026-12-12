// Shared fixtures for the stage-3 tests.
//
// Where expected requests are needed they are built here from the SPEC
// tables (section B) and from Apogee's files read in place; where a second
// opinion is available it is Apogee's own host code run through ref/ against
// an identical simulated unit. Nothing here is copied from the engine's
// output.
#pragma once
#include <sys/stat.h>
#include <unistd.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "engine.hpp"
#include "flows.hpp"
#include "harness.hpp"
#include "sim_transport.hpp"

namespace es {

using symfw::Bytes;

const char* const kTmp = "build/engine/tmp";

// The folder with the 19 images AND UpdateVersionsList.plist. The source
// tree keeps the plist one folder up from the images; in that case a folder
// of symbolic links (no copies) is made under build/.
inline std::string imageDir() {
  static std::string dir;
  if (!dir.empty()) return dir;
  std::string res = symref::resourceDir();
  if (res.empty()) return "";
  struct stat st;
  if (::stat((res + "/UpdateVersionsList.plist").c_str(), &st) == 0) return dir = res;
  std::string farm = std::string(kTmp) + "/image-links";
  ::mkdir(farm.c_str(), 0755);
  for (const symfw::ImageSpec& s : symfw::imageTable()) {
    std::string link = farm + "/" + s.file;
    ::unlink(link.c_str());
    if (::symlink((res + "/" + s.file).c_str(), link.c_str()) != 0) return "";
  }
  std::string link = farm + "/UpdateVersionsList.plist";
  ::unlink(link.c_str());
  if (::symlink(symref::versionsListPath().c_str(), link.c_str()) != 0) return "";
  return dir = farm;
}

inline Bytes file(const std::string& name) {
  Bytes b;
  symfw::readFile(imageDir() + "/" + name, b);
  return b;
}

// ------------------------------------------------------------------- units
// The owner's unit of SPEC F: Symphony mode, 1.6.48, main 73, slot 1 8x8
// (AnalogAES rev 3) at 33, slot 2 AD16 at version 6.
inline symsim::UnitConfig ownerUnit() { return symref::makeFlow("update-secondary").unit; }
// Everything current, running the image with this id (0 = update mode).
inline symsim::UnitConfig currentUnit(uint32_t runningId) {
  const char* names[5] = {"update-mode-start", "force-symphony", "force-standalone", "force-hd", "force-usbaudio"};
  return symref::makeFlow(names[runningId]).unit;
}

// ---------------------------------------------------------------------- rig
struct Rig {
  std::unique_ptr<symsim::Unit> unit;
  std::unique_ptr<symfw::SimTransport> transport;
  symfw::Log log;
  symfw::ImageStore images;
  std::string logPath;
  std::vector<std::string> told;
  std::vector<std::pair<int, std::string>> status;
  symfw::EngineOptions options;
  std::unique_ptr<symfw::Engine> engine;
  symref::FlashSnapshot before;

  Rig(const symsim::UnitConfig& cfg, const std::string& name, symfw::SimHost host = symfw::SimHost(),
      const std::string& imagesDir = imageDir())
      : images(imagesDir) {
    ::mkdir("build", 0755);
    ::mkdir("build/engine", 0755);
    ::mkdir(kTmp, 0755);
    unit.reset(new symsim::Unit(cfg));
    transport.reset(new symfw::SimTransport(*unit, host));
    logPath = std::string(kTmp) + "/" + name + ".log";
    log.open(logPath);
    log.header("tool", symfw::kToolVersion);
    log.header("arguments", "(engine test " + name + ")");
    options.tellUser = [this](const std::string& m) { told.push_back(m); };
    options.status = [this](int p, const std::string& s) { status.push_back({p, s}); };
    before = symref::snapshot(*unit);
  }
  symfw::Engine& eng() {
    if (!engine) engine.reset(new symfw::Engine(*transport, log, images, options));
    return *engine;
  }
};

// --------------------------------------------------------------- requests
struct Rq {
  uint16_t vid = 0, pid = 0;
  uint8_t s[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  Bytes out;
  bool operator==(const Rq& o) const {
    return vid == o.vid && pid == o.pid && std::memcmp(s, o.s, 8) == 0 && out == o.out;
  }
};
inline std::string text(const Rq& r) {
  char b[64];
  std::snprintf(b, sizeof b, "%04X:%04X  ", r.vid, r.pid);
  return std::string(b) + symfw::hexBytes(r.s, 8) + " | " + symfw::hexBytes(r.out.data(), std::min<size_t>(r.out.size(), 8)) +
         (r.out.size() > 8 ? " ..." : "");
}
inline Rq rq(uint16_t vid, uint16_t pid, uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t length,
             Bytes out = {}) {
  Rq r;
  r.vid = vid;
  r.pid = pid;
  r.s[0] = type;
  r.s[1] = req;
  r.s[2] = uint8_t(value & 0xFF);
  r.s[3] = uint8_t(value >> 8);
  r.s[4] = uint8_t(index & 0xFF);
  r.s[5] = uint8_t(index >> 8);
  r.s[6] = uint8_t(length & 0xFF);
  r.s[7] = uint8_t(length >> 8);
  r.out = std::move(out);
  return r;
}
inline Rq fromTrace(const symsim::TraceEntry& t) {
  const symsim::Request& q = t.request;
  return rq(t.vid, t.pid, q.bmRequestType, q.bRequest, q.wValue, q.wIndex, q.wLength,
            (q.bmRequestType & 0x80) ? Bytes() : q.data);
}
inline std::vector<Rq> traceOf(const symsim::Unit& unit, size_t first = 0) {
  std::vector<Rq> out;
  for (size_t i = first; i < unit.trace().size(); i++) out.push_back(fromTrace(unit.trace()[i]));
  return out;
}
inline std::vector<Rq> updateModeOnly(const std::vector<Rq>& all) {
  std::vector<Rq> out;
  for (const Rq& r : all)
    if (r.vid == 0xFFFF) out.push_back(r);
  return out;
}
// Reports the first difference; returns true when equal.
inline bool sameRequests(const std::vector<Rq>& got, const std::vector<Rq>& want, const char* what) {
  size_t n = std::min(got.size(), want.size());
  for (size_t i = 0; i < n; i++)
    if (!(got[i] == want[i])) {
      std::printf("    %s: request %zu differs\n      got  %s\n      want %s\n", what, i, text(got[i]).c_str(),
                  text(want[i]).c_str());
      return false;
    }
  if (got.size() != want.size()) {
    std::printf("    %s: %zu requests, expected %zu\n", what, got.size(), want.size());
    if (got.size() > n) std::printf("      first extra: %s\n", text(got[n]).c_str());
    if (want.size() > n) std::printf("      first missing: %s\n", text(want[n]).c_str());
    return false;
  }
  return true;
}

// ---- expectations written from the SPEC tables ----

// SPEC B.2 with DISCREPANCIES D-R1 (0xA0 reads use wLength 3) and D-R2
// (per installed slot: hardware revision, then FPGA version).
inline std::vector<Rq> specReads(uint16_t pid, bool identify, bool slot1, bool slot2, bool canReport = true) {
  std::vector<Rq> v;
  if (identify) v.push_back(rq(0x0C60, pid, 0x40, 0x33, 0, 0, 1, Bytes{0x01}));  // row 1
  v.push_back(rq(0x0C60, pid, 0xC0, 0xA0, 0, 0, 3));                              // row 2
  v.push_back(rq(0x0C60, pid, 0xC0, 0xA0, 0, 1, 3));                              // row 3
  v.push_back(rq(0x0C60, pid, 0xC0, 0xA1, 0, 0, 1));                              // row 4
  v.push_back(rq(0x0C60, pid, 0xC0, 0xA1, 0, 1, 1));                              // row 5
  if (slot1 && canReport) v.push_back(rq(0x0C60, pid, 0xC0, 0xF2, 0, 0, 1));      // row 6
  if (slot2 && canReport) v.push_back(rq(0x0C60, pid, 0xC0, 0xF3, 0, 0, 1));      // row 7
  if (slot1) {
    v.push_back(rq(0x0C60, pid, 0xC0, 0xA0, 0, 5, 3));                            // row 8
    v.push_back(rq(0x0C60, pid, 0xC0, 0xA0, 0, 2, 3));                            // row 10
  }
  if (slot2) {
    v.push_back(rq(0x0C60, pid, 0xC0, 0xA0, 0, 6, 3));                            // row 9
    v.push_back(rq(0x0C60, pid, 0xC0, 0xA0, 0, 3, 3));                            // row 11
  }
  v.push_back(rq(0x0C60, pid, 0xC0, 0xA6, 0, 0, 1));                              // row 12
  return v;
}
inline Rq specEnter(uint16_t pid) { return rq(0x0C60, pid, 0x40, 0xF1, 0, 0, 0); }  // B.3 row 3
inline std::vector<Rq> uniqueIdReads(uint16_t pid) {
  return {rq(0x0C60, pid, 0xC0, 0xD0, 0, 4, 4), rq(0x0C60, pid, 0xC0, 0xD0, 0, 5, 4)};
}
inline Rq upd(uint8_t type, uint8_t req, uint16_t value, uint16_t length, Bytes out = {}) {
  return rq(0xFFFF, 0xFFFE, type, req, value, 0, length, std::move(out));
}
inline Rq setConfig() { return upd(0x00, 0x09, 1, 0); }
inline Rq getState() { return upd(0xA1, 0x05, 0, 1); }
inline Rq getStatus() { return upd(0xA1, 0x03, 0, 6); }

// SPEC B.4 rows 2 to 11. imageType 0 = XMOS (row 5 not sent).
inline std::vector<Rq> specArm(uint8_t imageType) {
  std::vector<Rq> v;
  v.push_back(setConfig());                                  // row 2
  v.push_back(getState());                                   // row 4
  if (imageType) v.push_back(upd(0x40, 0xF4, imageType, 0)); // row 5
  v.push_back(upd(0x21, 0x00, 0, 0));                        // row 6 DETACH
  v.push_back(setConfig());                                  // row 9
  v.push_back(setConfig());
  v.push_back(getState());                                   // row 11
  return v;
}
// SPEC B.5, block numbering as A:1120-1167.
inline std::vector<Rq> specDownload(const Bytes& image) {
  std::vector<Rq> v;
  uint32_t size = uint32_t(image.size()), N = size / 64, r = size % 64;
  for (uint32_t n = 0; n < N; n++) {
    v.push_back(upd(0x21, 0x01, uint16_t(n), 64, Bytes(image.begin() + n * 64, image.begin() + n * 64 + 64)));
    v.push_back(getStatus());
  }
  if (r) {
    v.push_back(upd(0x21, 0x01, uint16_t(N), uint16_t(r), Bytes(image.begin() + N * 64, image.end())));
    v.push_back(getStatus());
  }
  v.push_back(upd(0x21, 0x01, uint16_t(N + 1), 0));
  v.push_back(getStatus());
  return v;
}
// SPEC B.6. endId 0 = FPGA image (E3, E4 only).
inline std::vector<Rq> specEnd(uint32_t endId) {
  std::vector<Rq> v;
  if (endId) {
    v.push_back(upd(0x40, 0xF3, uint16_t(endId), 0));
    v.push_back(upd(0x40, 0xF5, 0, 0));
  }
  v.push_back(upd(0x40, 0xF2, 0, 0));
  v.push_back(upd(0x40, 0xF0, 0, 0));
  return v;
}
inline void append(std::vector<Rq>& a, const std::vector<Rq>& b) { a.insert(a.end(), b.begin(), b.end()); }

// --------------------------------------------------------------- the audit
// Independent of the engine's guard: walks the simulator's own record and
// reports every breach of SPEC R1, R2, R3, E.2.
inline std::vector<std::string> audit(const symsim::Unit& unit) {
  std::vector<std::string> bad;
  auto add = [&](const symsim::TraceEntry& t, const std::string& why) {
    bad.push_back("#" + std::to_string(t.seq) + " " + text(fromTrace(t)) + ": " + why);
  };
  // Times at which the unit appeared after a restart (not after a host re-enumeration).
  std::vector<uint64_t> appeared;
  for (const symsim::Event& e : unit.events())
    if (e.kind == symsim::Event::Kind::Enumerate && e.note.find("re-enumeration") == std::string::npos)
      appeared.push_back(e.timeUs);
  int detach = 0, type = 0;
  long lastBlock = -1;
  uint64_t session = 0;  // index into `appeared` of the current run of the unit
  for (const symsim::TraceEntry& t : unit.trace()) {
    const symsim::Request& q = t.request;
    uint64_t cur = 0;
    for (size_t i = 0; i < appeared.size(); i++)
      if (appeared[i] <= t.startUs) cur = i + 1;
    if (cur != session) {
      session = cur;
      detach = type = 0;
      lastBlock = -1;
    }
    if (q.timeoutMs < 5000) add(t, "timeout below 5000 ms (R2)");
    for (uint64_t a : appeared)
      if (t.startUs >= a && t.startUs < a + 12000000) add(t, "sent within 12 s of the unit appearing (R2)");
    if (t.vid == 0xFFFF) {
      if (q.wIndex != 0) add(t, "wIndex not 0");
      if (q.bmRequestType == 0x40 && q.bRequest == 0xF1) add(t, "0xF1 sent to FFFF:FFFE (R1)");
      if ((q.bmRequestType & 0xE0) == 0xC0) add(t, "IN vendor request to FFFF:FFFE (E.2)");
      if ((q.bmRequestType & 0x60) == 0x00 && q.bRequest == 0x0B) add(t, "SET_INTERFACE (R6)");
      if ((q.bmRequestType & 0x60) == 0x00 && !(q.bmRequestType == 0x00 && q.bRequest == 9 && q.wValue == 1))
        add(t, "standard request other than SET_CONFIGURATION(1)");
      if ((q.bmRequestType & 0x60) == 0x20) {
        if (q.bRequest == 2) add(t, "UPLOAD (E.2)");
        if (q.bRequest == 4) add(t, "CLRSTATUS (E.2)");
        if (q.bRequest == 6) add(t, "ABORT (E.2)");
        if (q.bRequest == 0 && ++detach > 1) add(t, "second DETACH in one bootloader session (E.2)");
        if (q.bRequest == 1) {
          if (long(q.wValue) <= lastBlock) add(t, "DNLOAD block number repeated or going back (R3)");
          lastBlock = q.wValue;
        }
      }
      if (q.bmRequestType == 0x40 && q.bRequest == 0xF4 && ++type > 1) add(t, "second image-type request in one session (E.2)");
      if (q.bmRequestType == 0x40 && q.bRequest != 0xF0 && q.bRequest != 0xF2 && q.bRequest != 0xF3 && q.bRequest != 0xF4 &&
          q.bRequest != 0xF5)
        add(t, "vendor request not in SPEC B.4/B.6/B.7");
    } else if (t.vid == 0x0C60) {
      if (q.bmRequestType == 0x40 && q.bRequest != 0x33 && q.bRequest != 0xF1) add(t, "app-mode write not in SPEC B.2/B.3");
      if (q.bmRequestType == 0xC0 && q.bRequest != 0xA0 && q.bRequest != 0xA1 && q.bRequest != 0xF2 && q.bRequest != 0xF3 &&
          q.bRequest != 0xA6 && q.bRequest != 0xD0)
        add(t, "app-mode read not in SPEC B.2");
      if (q.bmRequestType != 0x40 && q.bmRequestType != 0xC0) add(t, "request type never sent in app mode");
    }
  }
  return bad;
}
inline bool auditClean(const symsim::Unit& unit) {
  std::vector<std::string> bad = audit(unit);
  for (size_t i = 0; i < bad.size() && i < 5; i++) std::printf("    audit: %s\n", bad[i].c_str());
  return bad.empty();
}

// ------------------------------------------------------- "what was written"
// From the simulator's record: erases and programs per flash since the unit
// was built, and whether each flash still holds what it held at the start.
struct Written {
  bool mainTouched, slot1Touched, slot2Touched, xmosBootTouched;
};
inline Written written(const Rig& r) {
  symref::FlashSnapshot now = symref::snapshot(*r.unit);
  Written w;
  const symsim::FlashId ids[3] = {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga};
  bool touched[3];
  for (int i = 0; i < 3; i++) {
    const symsim::At45& f = r.unit->fpgaFlash(ids[i]);
    touched[i] = f.blockErases != 0 || f.pagePrograms != 0 || now.fpga[i] != r.before.fpga[i];
  }
  w.mainTouched = touched[0];
  w.slot1Touched = touched[1];
  w.slot2Touched = touched[2];
  // The boot partition (factory image and the mode images). The data
  // partition holds the boot selector, which entering update mode rewrites.
  w.xmosBootTouched = !std::equal(now.boot.begin(), now.boot.begin() + symsim::BootFlash::kBootPartitionSize, r.before.boot.begin());
  return w;
}
inline bool nothingWritten(const Rig& r) {
  Written w = written(r);
  return !w.mainTouched && !w.slot1Touched && !w.slot2Touched && !w.xmosBootTouched;
}
inline size_t countRequests(const symsim::Unit& u, uint16_t vid, uint8_t type, uint8_t req) {
  size_t n = 0;
  for (const symsim::TraceEntry& t : u.trace())
    if (t.vid == vid && t.request.bmRequestType == type && t.request.bRequest == req) n++;
  return n;
}
inline bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }
// SPEC E.6: three sentences, each present.
inline bool threeSentences(const symfw::Stop& s) {
  auto ok = [](const std::string& x) { return x.size() > 10 && x.back() == '.'; };
  return ok(s.what) && ok(s.condition) && ok(s.next);
}

}  // namespace es

// ------------------------------------------------------------ more helpers
namespace es {

// Index of the first request at or after `from` with these ids, -1 if none.
inline long indexOf(const symsim::Unit& u, uint16_t vid, uint8_t type, uint8_t req, size_t from = 0) {
  for (size_t i = from; i < u.trace().size(); i++) {
    const symsim::TraceEntry& t = u.trace()[i];
    if (t.vid == vid && t.request.bmRequestType == type && t.request.bRequest == req) return long(i);
  }
  return -1;
}
// Milliseconds between the end of request i and the start of request i + 1
// on the simulated bus; -1 when there is no request i + 1.
inline long long gapAfterMs(const symsim::Unit& u, long i) {
  if (i < 0 || size_t(i) + 1 >= u.trace().size()) return -1;
  return (long long)((u.trace()[size_t(i) + 1].startUs - u.trace()[size_t(i)].endUs) / 1000);
}
inline symfw::FlashRequest flashOf(symfw::Target t, uint32_t xmosHeaderId = 0) {
  symfw::FlashRequest q;
  q.target = t;
  q.xmosHeaderId = xmosHeaderId;
  return q;
}
inline void printStop(const symfw::FlowResult& f) {
  if (!f.ok) std::printf("    stopped (%s): %s\n", symfw::toString(f.stop.where), f.stop.text().c_str());
}
// A simulator fault on one request pattern.
inline symsim::FaultRule fault(symsim::Mode mode, uint8_t type, uint8_t req, symsim::FaultRule::Action action,
                               bool deviceExecutes = false, uint64_t nth = 1) {
  symsim::FaultRule f;
  f.mode = mode;
  f.bmRequestType = type;
  f.bRequest = req;
  f.action = action;
  f.deviceExecutes = deviceExecutes;
  f.nth = nth;
  f.count = 1;
  return f;
}
// True when the XMOS boot flash holds this file as the image with this header id.
inline bool bootHolds(const symsim::Unit& u, const Bytes& image) {
  for (const auto& e : u.bootFlash().images())
    if (e.start + image.size() <= u.bootFlash().mem.size() &&
        std::memcmp(&u.bootFlash().mem[e.start], image.data(), image.size()) == 0)
      return true;
  return false;
}

// A registry-only transport for discovery tests: it lists what it is given
// and counts every attempt to open or send.
class FakeTransport : public symfw::Transport {
 public:
  std::vector<symfw::DeviceInfo> devices;
  std::vector<symfw::HolderFinding> held;
  symfw::Io openResult = symfw::Io::Ok;
  uint64_t now = 1000000;
  unsigned opens = 0, requests = 0, configs = 0, reEnumerations = 0;
  bool isOpenNow = false;
  symfw::DeviceInfo opened;

  const char* name() const override { return "fake"; }
  uint64_t nowUs() override { return now; }
  void sleepMs(uint32_t ms) override { now += uint64_t(ms) * 1000; }
  std::vector<symfw::DeviceInfo> listDevices() override { return devices; }
  std::vector<symfw::HolderFinding> holders() override { return held; }
  symfw::Io open(const symfw::DeviceInfo& d) override {
    opens++;
    if (openResult == symfw::Io::Ok) {
      isOpenNow = true;
      opened = d;
    }
    return openResult;
  }
  void close() override { isOpenNow = false; }
  bool isOpen() override { return isOpenNow; }
  symfw::Io handleIdentity(uint16_t& vid, uint16_t& pid) override {
    if (!isOpenNow) return symfw::Io::NotOpen;
    vid = opened.vid;
    pid = opened.pid;
    return symfw::Io::Ok;
  }
  symfw::Transfer control(const symfw::Setup&, const Bytes&, uint32_t, uint32_t) override {
    requests++;
    symfw::Transfer t;
    t.io = symfw::Io::TransferError;
    return t;
  }
  symfw::Transfer setConfiguration(uint8_t) override {
    configs++;
    symfw::Transfer t;
    t.io = symfw::Io::TransferError;
    return t;
  }
  symfw::Io reEnumerate() override {
    reEnumerations++;
    return symfw::Io::TransferError;
  }
};
inline symfw::DeviceInfo fakeDevice(uint16_t vid, uint16_t pid, uint16_t bcd, uint32_t location, uint64_t session = 1) {
  symfw::DeviceInfo d;
  d.vid = vid;
  d.pid = pid;
  d.bcdDevice = bcd;
  d.location = location;
  d.sessionId = session;
  d.productName = "Symphony I/O";
  d.speed = symfw::Speed::High;
  d.throughHub = symfw::Tri::No;
  if (vid == 0xFFFF)
    d.configDescriptor.assign(symfw::kUpdateConfigDescriptor, symfw::kUpdateConfigDescriptor + 25);
  return d;
}
struct FakeRig {
  FakeTransport transport;
  symfw::Log log;
  symfw::ImageStore images;
  symfw::EngineOptions options;
  std::unique_ptr<symfw::Engine> engine;
  explicit FakeRig(const std::string& name) : images(imageDir()) {
    ::mkdir(kTmp, 0755);
    log.open(std::string(kTmp) + "/" + name + ".log");
  }
  symfw::Engine& eng() {
    if (!engine) engine.reset(new symfw::Engine(transport, log, images, options));
    return *engine;
  }
  bool nothingTouched() const {
    return transport.opens == 0 && transport.requests == 0 && transport.configs == 0 && transport.reEnumerations == 0;
  }
};

}  // namespace es

// --------------------------------------------------------------- tampering
// A transport between the engine and the simulator's transport. The
// simulated unit behaves exactly as stage 1 models it; a test hook then
// changes what the engine is told (a reply's bytes or length, the identity
// the open handle reports, what the registry lists) or does something to the
// unit at a chosen moment. This is how a unit that completes a request
// successfully but answers something other than the SPEC's expected value is
// put in front of the engine: the simulator's fault rules can only fail a
// request, not answer it differently.
namespace es {

class Tamper : public symfw::Transport {
 public:
  explicit Tamper(symfw::Transport& inner) : in(inner) {}
  symfw::Transport& in;
  // After the unit answered: may change the reply the engine sees.
  std::function<void(const symfw::Setup&, const Bytes& out, symfw::Transfer&)> onReply;
  // May change the registry listing the engine sees.
  std::function<void(std::vector<symfw::DeviceInfo>&)> onList;
  // May change the ids the open handle reports (only called when it is live).
  std::function<void(uint16_t& vid, uint16_t& pid)> onIdentity;
  // Called before every wait with its length.
  std::function<void(uint32_t ms)> beforeSleep;
  // When set and returning true, USBDeviceReEnumerate is not passed on and
  // `result` is returned; when it returns false the call goes through and
  // afterReEnumerate (if set) runs.
  std::function<bool(symfw::Io& result)> onReEnumerate;
  std::function<void()> afterReEnumerate;
  // When set and returning true, the open is not passed on and `result` is returned.
  std::function<bool(const symfw::DeviceInfo&, symfw::Io& result)> onOpen;
  unsigned controls = 0;  // control requests passed to the unit, in order
  unsigned openAttempts = 0;

  const char* name() const override { return "tamper"; }
  uint64_t nowUs() override { return in.nowUs(); }
  void sleepMs(uint32_t ms) override {
    if (beforeSleep) beforeSleep(ms);
    in.sleepMs(ms);
  }
  std::vector<symfw::DeviceInfo> listDevices() override {
    std::vector<symfw::DeviceInfo> v = in.listDevices();
    if (onList) onList(v);
    return v;
  }
  std::vector<symfw::HolderFinding> holders() override { return in.holders(); }
  symfw::Io open(const symfw::DeviceInfo& d) override {
    openAttempts++;
    symfw::Io forced = symfw::Io::Ok;
    if (onOpen && onOpen(d, forced)) return forced;
    // The registry entry may have been altered by onList; the inner
    // transport is asked for the entry it listed itself.
    for (const symfw::DeviceInfo& real : in.listDevices())
      if (real.sessionId == d.sessionId && real.location == d.location) return in.open(real);
    return in.open(d);
  }
  void close() override { in.close(); }
  bool isOpen() override { return in.isOpen(); }
  symfw::Io handleIdentity(uint16_t& vid, uint16_t& pid) override {
    symfw::Io io = in.handleIdentity(vid, pid);
    if (io == symfw::Io::Ok && onIdentity) onIdentity(vid, pid);
    return io;
  }
  symfw::Transfer control(const symfw::Setup& s, const Bytes& out, uint32_t a, uint32_t b) override {
    controls++;
    symfw::Transfer t = in.control(s, out, a, b);
    if (onReply) onReply(s, out, t);
    return t;
  }
  symfw::Transfer setConfiguration(uint8_t v) override { return in.setConfiguration(v); }
  symfw::Io reEnumerate() override {
    symfw::Io result = symfw::Io::Ok;
    if (onReEnumerate && onReEnumerate(result)) return result;
    result = in.reEnumerate();
    if (afterReEnumerate) afterReEnumerate();
    return result;
  }
};

// A Rig whose engine talks to the unit through a Tamper.
struct TRig : Rig {
  Tamper tamper;
  std::unique_ptr<symfw::Engine> tampered;
  TRig(const symsim::UnitConfig& cfg, const std::string& name, const std::string& imagesDir = imageDir())
      : Rig(cfg, name, symfw::SimHost(), imagesDir), tamper(*transport) {}
  symfw::Engine& eng() {
    if (!tampered) tampered.reset(new symfw::Engine(tamper, log, images, options));
    return *tampered;
  }
};

inline bool isDnload(const symfw::Setup& s) { return s.bmRequestType == 0x21 && s.bRequest == 1; }
inline bool isGetStatus(const symfw::Setup& s) { return s.bmRequestType == 0xA1 && s.bRequest == 3; }
inline bool isAppRead(const symfw::Setup& s, uint8_t req, uint16_t index) {
  return s.bmRequestType == 0xC0 && s.bRequest == req && s.wIndex == index;
}

}  // namespace es
