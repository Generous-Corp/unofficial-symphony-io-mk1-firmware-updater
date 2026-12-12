// Stage 4 (c): a fault at every request index of every engine flow.
//
// For each flow the clean run is made once. Then, for every request index i
// of that run and every fault kind, the same run is made again with the
// simulator told to fail exactly request i. To avoid replaying the first i
// requests for every case, the process is forked at request i: the child
// arms the fault and lets the engine carry on; the parent goes on to request
// i + 1. Nothing is skipped and nothing is sampled: one child per (index,
// kind).
//
// What each case must show (checked in the child, from the simulator's own
// record, not from what the engine reports):
//   1. The fault fired on request i and nowhere else.
//   2. If the engine stopped: after request i it sent no request that can
//      erase or write (DNLOAD, DETACH, 40 F1 / F3 / F4 / F5 to the bootloader,
//      any write in app mode other than the identify light). Only SPEC B.7's
//      40 F2 / 40 F0, SET_CONFIGURATION and reads may follow.
//   3. If the engine completed in spite of the fault: the faulted request is
//      one whose failure the SPEC says to survive, and the unit ends byte for
//      byte as in the clean run.
//   4. The engine's unit-condition sentence is true of the simulated unit:
//      "nothing was written" means every flash equals what it held when the
//      section started; "erased or incomplete" names the flash that really
//      changed and leaves every other flash untouched; a stated mode is the
//      mode the unit is in. Where the host cannot tell (block 0 or the end of
//      the image lost on the way) the sentence may state the worse case; such
//      cases are counted separately and are accepted only at those rows.
//   5. Recovery: the person does what the third sentence says (power cycle
//      when told to), the flow is run again, and the unit must end as after a
//      clean run. A full recovery costs as much as the whole flow, and there
//      are over a million cases, so recoveries are shared between cases that
//      leave the unit in the same condition:
//        default (make test): the same condition = same section of the flow,
//          same kind of stop, same recovery text, same mode, and for every
//          flash and XMOS image the same answer to "as at the section start /
//          as after the clean run / neither". One recovery is executed per
//          condition and worker; one in every kAuditEvery cases that share a
//          result is executed anyway and must agree.
//        SYMFW_FAULT_RECOVERY=state: the same condition = byte-identical
//          flashes (by hash) and mode. Every distinct partial flash content
//          gets its own recovery (about 16 700 recoveries for the 18 flows;
//          `make test-faults-exact`).
//      The numbers of recoveries executed and shared are reported; a shared
//      result is never counted as an executed one.
//
//   6. The person. Wherever the engine asks for the unit to be switched off
//      and on while a flow is waiting (B.8 V1), the case is run twice from
//      that moment: once with a person who does it, and once with nobody at
//      the unit. The second is a case of its own ("nobody there"): the engine
//      must stop, its sentence must say what this run had written and that
//      the unit is not on the bus, both checked against the simulator, and
//      the recovery its third sentence names is carried out in full for
//      every such case (no sharing).
//
// Fault kinds. The four the task names: error, timeout, stall, vanish (the
// unit loses power), each with the request never reaching the unit. Three
// more: error, timeout and power loss AFTER the unit executed the request,
// which is the case where what the host saw and what the unit did differ.
#include <sys/wait.h>
#include <unistd.h>

#include <cinttypes>

#include "common.hpp"
#include "faults.hpp"

using namespace symfw;
using namespace es;
using namespace cmp;

namespace {

typedef symsim::FaultRule::Action Act;
struct Kind {
  const char* name;
  Act action;
  bool executes;
};
const Kind kKinds[] = {{"error", Act::Fail, false},          {"timeout", Act::Timeout, false},
                       {"stall", Act::Stall, false},         {"vanish", Act::Vanish, false},
                       {"error-executed", Act::Fail, true},  {"timeout-executed", Act::Timeout, true},
                       {"vanish-executed", Act::Vanish, true}};
const int kKindCount = 7;

const symsim::FlashId kFpga[3] = {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga};
const size_t kFpgaBytes = symsim::At45::kPages * symsim::At45::kPhysPage;
const uint32_t kBootPart = symsim::BootFlash::kBootPartitionSize;

// ------------------------------------------------------------------ state

struct Raw {
  Bytes boot;
  Bytes fpga[3];
};
Raw rawOf(const symsim::Unit& u) {
  Raw r;
  r.boot = u.bootFlash().mem;
  for (int k = 0; k < 3; k++) r.fpga[k].assign(u.fpgaFlash(kFpga[k]).page(0), u.fpgaFlash(kFpga[k]).page(0) + kFpgaBytes);
  return r;
}
bool fpgaSame(const symsim::Unit& u, int k, const Raw& r) {
  return std::memcmp(u.fpgaFlash(kFpga[k]).page(0), r.fpga[k].data(), kFpgaBytes) == 0;
}
bool bootPartSame(const symsim::Unit& u, const Raw& r) { return std::memcmp(u.bootFlash().mem.data(), r.boot.data(), kBootPart) == 0; }
bool bootAllSame(const symsim::Unit& u, const Raw& r) { return u.bootFlash().mem == r.boot; }

struct Counters {
  uint64_t v[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  bool operator==(const Counters& o) const { return std::memcmp(v, o.v, sizeof v) == 0; }
};
Counters countersOf(const symsim::Unit& u) {
  Counters c;
  c.v[0] = u.bootFlash().sectorErases;
  c.v[1] = u.bootFlash().pagePrograms;
  for (int k = 0; k < 3; k++) {
    c.v[2 + 2 * k] = u.fpgaFlash(kFpga[k]).blockErases;
    c.v[3 + 2 * k] = u.fpgaFlash(kFpga[k]).pagePrograms;
  }
  return c;
}

uint64_t mix(uint64_t h, const uint8_t* p, size_t n) {
  size_t i = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    h = (h ^ w) * 0x9E3779B97F4A7C15ull;
    h ^= h >> 29;
  }
  for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
  return h;
}
uint64_t contentHash(const symsim::Unit& u) {
  uint64_t h = 0xCBF29CE484222325ull;
  h = mix(h, u.bootFlash().mem.data(), u.bootFlash().mem.size());
  for (int k = 0; k < 3; k++) h = mix(h, u.fpgaFlash(kFpga[k]).page(0), kFpgaBytes);
  return h;
}

// The mode images in a boot flash (ids 1 to 4 and the Ethernet test image, 6).
struct Img {
  uint32_t id = 0, start = 0, size = 0;
  bool crcOk = false;
};
std::vector<Img> imagesOf(const symsim::BootFlash& b) {
  std::vector<Img> v;
  for (const auto& e : b.images()) {
    if (!(e.version >= 1 && e.version <= 4) && e.version != 6) continue;
    Img i;
    i.id = e.version;
    i.start = e.start;
    i.size = e.size;
    i.crcOk = e.imageCrcOk;
    v.push_back(i);
  }
  return v;
}
// bit 0: a startable image with this id exists; bit 1: its bytes equal `ref`'s image of that id.
int imageStatus(const symsim::BootFlash& now, const std::vector<Img>& nowImgs, uint32_t id, const Bytes& refMem,
                const std::vector<Img>& refImgs) {
  int st = 0;
  for (const Img& i : nowImgs) {
    if (i.id != id || !i.crcOk) continue;
    st |= 1;
    for (const Img& r : refImgs)
      if (r.id == id && r.size == i.size && uint64_t(i.start) + i.size <= now.mem.size() &&
          std::memcmp(&now.mem[i.start], &refMem[r.start], i.size) == 0)
        st |= 2;
  }
  return st;
}

struct Class {
  bool valid = false;
  Counters at;
  uint32_t selector = 0, restore = 0;
  bool bootPartSec = false, bootAllSec = false, fpgaSec[3] = {false, false, false};
  bool fpgaFinal[3] = {false, false, false};
  bool allFinal = false, bootAllFinal = false;
  bool factoryIntact = false;
  int imgVsSec[8] = {0, 0, 0, 0, 0, 0, 0, 0};    // by id: bit 0 startable, bit 1 bytes as at section start
  int imgVsFinal[8] = {0, 0, 0, 0, 0, 0, 0, 0};  // by id: bit 0 startable, bit 1 bytes as after the clean run
};

const uint64_t kAuditEvery = 400;
bool exactStates() {
  static int v = -1;
  if (v < 0) {
    const char* e = std::getenv("SYMFW_FAULT_RECOVERY");
    v = e && std::string(e) == "state" ? 1 : 0;
  }
  return v == 1;
}

// ------------------------------------------------------------------- flows

struct FaultFlow {
  std::string name;
  std::string what;
  symsim::UnitConfig unit;
  std::function<FlowResult(Engine&)> run;
  // Update flows: what "use Force Updates" in a recovery sentence means.
  std::function<FlowResult(Engine&)> forced;
  // The flow restarts the unit (everything but read and plan), so a unit that
  // loses power can be asked for and not come back.
  bool restartsUnit = true;
  // Self-test of the check (never set for a flow that is reported): the stop
  // of every stopped case is replaced by `tamper` before it is held against
  // the simulator, and every such case must then be reported with
  // `tamperMessage`. `onlyBeforeBlock0` limits the faults to the requests
  // before block 0 of the first section.
  std::function<void(FlowResult&)> tamper;
  std::string tamperMessage;
  bool onlyBeforeBlock0 = false;
};

// Which section of the clean run a request index belongs to, and what that section writes.
struct SectionInfo {
  int target = -1;        // -1 nothing, 0 the XMOS flash, 1 main FPGA, 2 slot 1, 3 slot 2
  uint32_t xmosId = 0;    // header id of the XMOS image
  long d0 = -1, dz = -1;  // index of block 0 and of the zero-length block
  long lastData = -1;     // index of the last block that carries anything but 0xFF
};

struct CleanReq {
  uint16_t vid = 0, pid = 0;
  uint8_t type = 0, req = 0;
  uint16_t value = 0, length = 0;
};

struct Tally {
  uint64_t cases = 0, perKind[kKindCount] = {0, 0, 0, 0, 0, 0, 0};
  uint64_t stopped = 0, completed = 0;
  uint64_t statedExact = 0, statedWorse = 0, statedNoFlashClaim = 0;
  uint64_t recoveryRun = 0, recoveryShared = 0, recoveryAudited = 0, recovered = 0;
  uint64_t rerunsTotal = 0, rerunsMax = 0;
  // Of the recovered cases: ended in another of the four modes than the clean
  // run; ended with an FPGA flash that is not byte-identical to the clean
  // run's but loads the same shipped image.
  uint64_t recoveredOtherMode = 0, recoveredFpgaSameImage = 0;
  // Cases in which the engine asked for the unit to be switched off and on
  // and nobody did.
  uint64_t npCases = 0, npExact = 0, npWorse = 0, npRecovered = 0, npRerunsMax = 0;
  std::map<std::string, uint64_t> npByWhere;
  uint64_t tamperCaught = 0;  // self-test: stopped cases reported with the flow's tamperMessage
  uint64_t failures = 0;
  std::vector<std::string> messages;
  std::map<std::string, uint64_t> byWhere;
  void fail(const std::string& m) {
    failures++;
    if (messages.size() < 25) messages.push_back(m);
  }
};

struct Rig4 {
  std::unique_ptr<symsim::Unit> unit;
  std::unique_ptr<SimTransport> sim;
  Log log;
  EngineOptions options;
};

struct Verdict {
  bool ok = false;
  int reruns = 0;
  bool otherMode = false;       // recovered, in another mode than the clean run's
  bool fpgaSameImage = false;   // recovered, an FPGA flash not byte-identical but loading the same shipped image
  std::string why;
};

struct Ctx {
  const FaultFlow* flow = nullptr;
  ImageStore* images = nullptr;
  // from the clean run
  size_t n = 0;
  std::vector<CleanReq> clean;
  std::vector<int> sectionOf;
  std::vector<SectionInfo> sections;
  Raw cleanFinal;
  std::vector<Img> finalImgs;
  uint32_t finalSelector = 0, finalRestore = 0;
  uint16_t finalPid = 0;
  bool writesXmos = false;  // the clean run has at least one XMOS section
  bool finalLoaded[3] = {false, false, false};  // main FPGA, module 1, module 2 configured from their flash
  std::string finalFpgaImage[3];                // which shipped image each one loaded (identified by content)
  // worker
  size_t lo = 0, hi = 0;
  Rig4* rig = nullptr;
  Raw sec;
  Counters secAt;  // erase and program counters of every flash when the section started
  std::vector<Img> secImgs;
  uint16_t secPid = 0;
  Class cache;
  std::map<std::string, Verdict> memo;
  uint64_t sharedSeen = 0;
  Tally tally;
  // child
  Counters atFault;  // erase and program counters of every flash when the fault was armed
  bool child = false;
  size_t idx = 0;
  int kind = 0;
  int outFd = -1, inFd = -1;
  bool noPerson = false;    // this process is the "nobody at the unit" variant of its case
  bool recovering = false;  // the faulted run is over; the person is following the third sentence
  std::vector<std::string> preFails;
};
Ctx* g = nullptr;

// Called when the engine asks, during the faulted run, for the unit to be
// switched off and on. Forks: the new process is the same case with nobody at
// the unit; this process waits for it and then goes on as the person who acts.
void forkNobodyThere() {
  pid_t pid = ::fork();
  if (pid < 0) {
    g->preFails.push_back("fork() failed for the nobody-there variant");
    return;
  }
  if (pid == 0) {
    g->noPerson = true;
    return;
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    g->preFails.push_back("the nobody-there variant did not finish (exit status " + std::to_string(status) + ")");
}

// A transport that calls back before every request that will reach the unit.
class Hook : public Transport {
 public:
  explicit Hook(Transport& inner) : in(inner) {}
  Transport& in;
  std::function<void(const Setup&)> before;
  const char* name() const override { return "hook"; }
  uint64_t nowUs() override { return in.nowUs(); }
  void sleepMs(uint32_t ms) override { in.sleepMs(ms); }
  std::vector<DeviceInfo> listDevices() override { return in.listDevices(); }
  std::vector<HolderFinding> holders() override { return in.holders(); }
  Io open(const DeviceInfo& d) override { return in.open(d); }
  void close() override { in.close(); }
  bool isOpen() override { return in.isOpen(); }
  Io handleIdentity(uint16_t& v, uint16_t& p) override { return in.handleIdentity(v, p); }
  Transfer control(const Setup& s, const Bytes& out, uint32_t a, uint32_t b) override {
    reaches(s);
    return in.control(s, out, a, b);
  }
  Transfer setConfiguration(uint8_t v) override {
    Setup s;
    s.bmRequestType = 0x00;
    s.bRequest = 9;
    s.wValue = v;
    reaches(s);
    return in.setConfiguration(v);
  }
  Io reEnumerate() override { return in.reEnumerate(); }

 private:
  void reaches(const Setup& s) {
    uint16_t v = 0, p = 0;
    if (before && in.handleIdentity(v, p) == Io::Ok) before(s);
  }
};

void makeRig(Rig4& r, const symsim::UnitConfig& cfg) {
  r.unit.reset(new symsim::Unit(cfg));
  r.sim.reset(new SimTransport(*r.unit));
  r.log.open("/dev/null");
  symsim::Unit* u = r.unit.get();
  // The person at the unit does what the engine asks while a flow is waiting.
  // In a fault case the same moment is also run with nobody there.
  r.options.tellUser = [u](const std::string& m) {
    if (!has(m, "Switch the unit off and on")) return;
    if (g && g->child && !g->recovering && !g->noPerson) forkNobodyThere();
    if (g && g->child && !g->recovering && g->noPerson) return;
    u->powerCycle();
  };
}

// ------------------------------------------------------- classification

// Recomputes only what belongs to a flash whose erase / program counters (or,
// for the boot flash, selector and restore id) moved since the cached answer.
const Class& classOf(const symsim::Unit& u) {
  Class& c = g->cache;
  Counters now = countersOf(u);
  const symsim::BootFlash& b = u.bootFlash();
  bool bootMoved = !c.valid || now.v[0] != c.at.v[0] || now.v[1] != c.at.v[1] || b.bootSelector() != c.selector || b.restoreId() != c.restore;
  if (bootMoved) {
    c.bootPartSec = bootPartSame(u, g->sec);
    c.bootAllSec = bootAllSame(u, g->sec);
    c.bootAllFinal = bootAllSame(u, g->cleanFinal);
    c.factoryIntact = b.factoryIntact();
    std::vector<Img> imgs = imagesOf(b);
    for (uint32_t id = 1; id <= 6; id++) {
      c.imgVsSec[id] = imageStatus(b, imgs, id, g->sec.boot, g->secImgs);
      c.imgVsFinal[id] = imageStatus(b, imgs, id, g->cleanFinal.boot, g->finalImgs);
    }
    c.selector = b.bootSelector();
    c.restore = b.restoreId();
  }
  for (int k = 0; k < 3; k++)
    if (!c.valid || now.v[2 + 2 * k] != c.at.v[2 + 2 * k] || now.v[3 + 2 * k] != c.at.v[3 + 2 * k]) {
      c.fpgaSec[k] = fpgaSame(u, k, g->sec);
      c.fpgaFinal[k] = fpgaSame(u, k, g->cleanFinal);
    }
  c.allFinal = c.bootAllFinal && c.fpgaFinal[0] && c.fpgaFinal[1] && c.fpgaFinal[2];
  c.at = now;
  c.valid = true;
  return c;
}
void startSection(const symsim::Unit& u) {
  g->sec = rawOf(u);
  g->secImgs = imagesOf(u.bootFlash());
  g->secPid = u.identity().pid;
  g->secAt = countersOf(u);
  g->cache.valid = false;
}

// The unit is as a clean run of this flow leaves it. Logical for the boot
// flash (a re-written image may sit at another address), byte for byte for
// the three FPGA flashes.
struct GoalNotes {
  bool otherMode = false, fpgaSameImage = false;
};
std::string notAtGoal(const symsim::Unit& u, GoalNotes* notes = nullptr) {
  symsim::Identity id = u.identity();
  if (u.mode() != symsim::Mode::App || !id.present) return std::string("the unit is not in app mode (") + symsim::toString(u.mode()) + ")";
  // An Update or Force run that writes XMOS images ends in the mode the unit
  // was found in when that run started (the running mode's image goes last,
  // SPEC A.5), so a recovery that starts from another mode ends in that one.
  // Only for those flows another of the four modes is accepted; it must agree
  // with the boot selector and restore id, and the case is counted. Every
  // other flow (a single image, start image, enter and leave) must end in
  // exactly the clean run's mode, selector and restore id.
  const symsim::BootFlash& bf = u.bootFlash();
  const bool anyMode = g->writesXmos && bool(g->flow->forced);
  if (anyMode) {
    uint32_t sel = bf.bootSelector();
    if (sel < 1 || sel > 4 || bf.restoreId() != sel || id.pid != pidOfImageId(sel))
      return "product id " + hex16(id.pid) + " with boot selector " + std::to_string(sel) + " and restore id " + std::to_string(bf.restoreId());
    if (notes && id.pid != g->finalPid) notes->otherMode = true;
  } else if (id.pid != g->finalPid) {
    return "product id " + hex16(id.pid) + ", expected " + hex16(g->finalPid);
  }
  // The FPGA flashes: byte for byte as after the clean run, or (a recovery may
  // rewrite a flash the clean run never touched, and the bytes after the end
  // of the image then differ) the FPGA configured from it with the same
  // shipped image, which the simulator identifies by content.
  const bool loaded[3] = {u.app().mainFpgaLoaded, u.app().moduleLoaded[0], u.app().moduleLoaded[1]};
  const std::string names[3] = {u.app().mainFpgaImage, u.app().moduleImage[0], u.app().moduleImage[1]};
  for (int k = 0; k < 3; k++) {
    if (fpgaSame(u, k, g->cleanFinal)) continue;
    if (!(loaded[k] && g->finalLoaded[k] && names[k] == g->finalFpgaImage[k]))
      return std::string("FPGA flash ") + symsim::toString(kFpga[k]) + " differs from the clean run's and does not load the same image";
    if (notes) notes->fpgaSameImage = true;
  }
  const symsim::BootFlash& b = u.bootFlash();
  if (!b.factoryIntact()) return "the factory image is damaged";
  if (!anyMode && (b.bootSelector() != g->finalSelector || b.restoreId() != g->finalRestore))
    return "boot selector " + std::to_string(b.bootSelector()) + " / restore id " + std::to_string(b.restoreId()) + ", expected " +
           std::to_string(g->finalSelector) + " / " + std::to_string(g->finalRestore);
  std::vector<Img> now = imagesOf(b);
  for (const Img& want : g->finalImgs) {
    if (!want.crcOk) continue;
    if (imageStatus(b, now, want.id, g->cleanFinal.boot, g->finalImgs) != 3)
      return "XMOS image id " + std::to_string(want.id) + " is missing, not startable or not the clean run's bytes";
  }
  size_t startable = 0, wantStartable = 0;
  for (const Img& i : now) startable += i.crcOk ? 1 : 0;
  for (const Img& i : g->finalImgs) wantStartable += i.crcOk ? 1 : 0;
  if (startable != wantStartable) return "the number of startable XMOS images differs from the clean run's";
  return "";
}

// ---------------------------------------------------------------- the child

uint16_t pidOfModeName(const std::string& text, const char* before) {
  size_t p = text.find(before);
  if (p == std::string::npos) return 0;
  p += std::strlen(before);
  size_t e = text.find(" mode", p);
  if (e == std::string::npos) return 0;
  std::string name = text.substr(p, e - p);
  for (uint32_t id = 1; id <= 4; id++)
    if (name == modeName(id)) return pidOfImageId(id);
  return 0;
}

bool writeCapable(const symsim::TraceEntry& t) {
  const symsim::Request& q = t.request;
  if (t.vid == 0xFFFF) {
    if (q.bmRequestType == 0x21 && (q.bRequest == 0 || q.bRequest == 1)) return true;  // DETACH, DNLOAD
    if (q.bmRequestType == 0x40 && (q.bRequest == 0xF1 || q.bRequest == 0xF3 || q.bRequest == 0xF4 || q.bRequest == 0xF5)) return true;
    if ((q.bmRequestType & 0xE0) == 0xC0) return true;  // an IN vendor request is a write in update mode
    if ((q.bmRequestType & 0x60) == 0x20 && (q.bRequest == 2 || q.bRequest == 4 || q.bRequest == 6)) return true;
    return false;
  }
  if (t.vid == 0x0C60) return q.bmRequestType == 0x40 && q.bRequest != 0x33;
  return false;
}

struct CaseOut {
  bool stopped = false;
  std::string where;
  int stated = 0;  // 0 no flash claim, 1 exact, 2 the worse case of what the host cannot tell
  std::vector<std::string> fails;
  bool needRecovery = false;
  Verdict recovery;
  bool recoveryExecuted = false;
};

// SPEC rows whose failure the flow survives.
bool tolerated(const CleanReq& q, const Kind& k, const SectionInfo& s, size_t idx) {
  bool vanish = k.action == Act::Vanish;
  if (q.vid == 0x0C60) {
    // The engine retries each pure app-mode B.2 IN read once after a stall or
    // timeout. A single injected failure is therefore recoverable when the
    // retry succeeds, and the clean-state audit below still checks the final
    // unit state.
    if (q.type == 0xC0 && (q.req == 0xA0 || q.req == 0xA1 || q.req == 0xF2 || q.req == 0xF3 || q.req == 0xA6 || q.req == 0xD0))
      return true;
    // B.2 rows 1 and 12: log, continue. The host cannot tell a unit that lost
    // power from one that refused; a flow whose remaining requests are all of
    // this kind therefore completes. The caller then requires the flashes to
    // be the clean run's and the unit to come up in the clean run's mode.
    if (q.type == 0x40 && q.req == 0x33) return true;
    if (q.type == 0xC0 && q.req == 0xA6) return true;
    if (q.type == 0x40 && q.req == 0xF1) return k.executes && !vanish;        // B.3 row 3: an error with the unit gone
    return false;
  }
  if (q.type == 0x40 && q.req == 0xF0) return k.executes || vanish;           // B.6 E4, B.7: success or the device gone
  if (q.type == 0x21 && q.req == 1 && long(idx) == s.d0) return k.executes && k.action == Act::Timeout;  // B.5 D0: timeout, poll S0
  if (q.type == 0xA1 && q.req == 3 && long(idx) == s.d0 + 1 && s.d0 >= 0) return k.action == Act::Timeout;  // B.5 S0: repeat on timeout
  return false;
}

// "Erased or incomplete" said of an image that is in fact whole. Accepted in
// exactly three cases, each of which the host cannot tell from a real erase.
struct WorseCase {
  long idx = 0;                // the faulted request
  long d0 = -1, dz = -1, lastData = -1;
  bool asAtSectionStart = false;  // the named flash or image holds what it held when the section started
  bool erasedInSection = false;   // the simulator erased some of that flash since the section started
};
const char* const kNotAHostBlindSpot =
    "the sentence says erased or incomplete, the image is whole, and none of the three cases in which the host cannot know applies";
bool worseCaseAccepted(const WorseCase& w) {
  // Before block 0 nothing can have been erased (SPEC B.4, last line: "After
  // row 11 nothing has been erased or written").
  if (w.d0 < 0 || w.idx < w.d0) return false;
  bool atStart = w.idx == w.d0 || w.idx == w.d0 + 1;
  bool onlyBlankLeft = w.lastData >= 0 && w.idx >= w.lastData && w.dz >= 0 && w.idx <= w.dz + 1;
  bool rewrittenAsBefore = w.asAtSectionStart && w.erasedInSection;
  return atStart || onlyBlankLeft || rewrittenAsBefore;
}

// The F0 requests that close a piece of completed work, in the order sent:
// the last request of an end sequence (after a download) or of "start image"
// (after an accepted 40 F3). true = the unit acknowledged it. A B.7 leave
// with nothing written is not one of them.
std::vector<bool> closingRestarts(const std::vector<symsim::TraceEntry>& T) {
  std::vector<bool> out;
  bool work = false;
  for (const symsim::TraceEntry& t : T) {
    if (t.vid != 0xFFFF) {
      work = false;
      continue;
    }
    const symsim::Request& q = t.request;
    if (q.bmRequestType == 0x21 && q.bRequest == 1) work = true;
    if (q.bmRequestType == 0x40 && q.bRequest == 0xF3 && t.reply.result == symsim::Result::Ok) work = true;
    if (q.bmRequestType == 0x40 && q.bRequest == 0xF0) {
      if (work) out.push_back(t.reply.result == symsim::Result::Ok);
      work = false;
    }
  }
  return out;
}
// What the sentence says about each of them, in order: true = "told to
// restart", false = "sent but not acknowledged".
std::vector<bool> statedRestarts(const std::string& cond) {
  std::vector<bool> out;
  const char* const told[] = {"the unit was told to restart", ") and to restart"};
  const char* const notAcked = "was sent but not acknowledged";
  for (size_t p = 0; p < cond.size(); p++) {
    for (const char* t : told)
      if (cond.compare(p, std::strlen(t), t) == 0) out.push_back(true);
    if (cond.compare(p, std::strlen(notAcked), notAcked) == 0) out.push_back(false);
  }
  return out;
}

void checkStopped(const FlowResult& f, CaseOut& out) {
  symsim::Unit& u = *g->rig->unit;
  const std::vector<symsim::TraceEntry>& T = u.trace();
  const SectionInfo& sec = g->sections[size_t(g->sectionOf[g->idx])];
  const CleanReq& fq = g->clean[g->idx];
  const Kind& kind = kKinds[g->kind];
  const std::string& cond = f.stop.condition;
  auto bad = [&](const std::string& m) { out.fails.push_back(m + " [" + toString(f.stop.where) + ": " + f.stop.text() + "]"); };

  if (!threeSentences(f.stop)) bad("the stop does not have three sentences");

  // 2. Nothing that can erase or write after the fault.
  for (size_t j = g->idx + 1; j < T.size(); j++)
    if (writeCapable(T[j])) {
      bad("after the fault the engine sent " + text(fromTrace(T[j])));
      break;
    }
  // R2 and E.2 on everything after the fault.
  for (size_t j = g->idx + 1; j < T.size(); j++) {
    if (T[j].request.timeoutMs < 5000) bad("a request after the fault has a timeout below 5000 ms");
    for (size_t e = u.events().size(); e-- > 0;) {
      const symsim::Event& ev = u.events()[e];
      if (ev.timeUs + 12000000 <= T[j].startUs) break;
      if (ev.kind == symsim::Event::Kind::Enumerate && ev.note.find("re-enumeration") == std::string::npos &&
          ev.timeUs <= T[j].startUs) {
        bad("a request after the fault was sent within 12 s of the unit appearing");
        break;
      }
    }
  }

  const Class& c = classOf(u);
  symsim::Identity id = u.identity();
  bool present = id.present;
  bool inUpdate = present && u.mode() == symsim::Mode::Update;
  bool inApp = present && u.mode() == symsim::Mode::App;

  // Flashes the section is not writing never change.
  if (sec.target != 0 && !c.bootPartSec) bad("the XMOS boot partition changed in a section that does not write it");
  for (int k = 0; k < 3; k++)
    if (sec.target != k + 1 && !c.fpgaSec[k]) bad(std::string("the ") + symsim::toString(kFpga[k]) + " flash changed in a section that does not write it");
  if (!c.factoryIntact) bad("the factory image changed");
  if (sec.target == 0)
    for (uint32_t i = 1; i <= 6; i++)
      if (i != sec.xmosId && (g->sec.boot.empty() ? false : true)) {
        bool had = false;
        for (const Img& s : g->secImgs) had = had || (s.id == i && s.crcOk);
        if (had && c.imgVsSec[i] != 3) bad("XMOS image id " + std::to_string(i) + " is not the image the section started with");
      }

  // 4. The condition sentence against the unit.
  bool understood = false;
  if (has(cond, "erased or incomplete")) {
    understood = true;
    int named = -1;
    uint32_t namedId = 0;
    size_t p = cond.find("mode image with header id ");
    if (p != std::string::npos) {
      named = 0;
      namedId = uint32_t(std::atoi(cond.c_str() + p + 26));
    } else if (has(cond, "main FPGA image is erased")) named = 1;
    else if (has(cond, "primary module's FPGA image is erased")) named = 2;
    else if (has(cond, "secondary module's FPGA image is erased")) named = 3;
    if (named != sec.target || (named == 0 && namedId != sec.xmosId)) bad("the sentence names a flash or image that this section does not write");
    bool reallyIncomplete = false;
    if (named == 0) reallyIncomplete = (c.imgVsSec[namedId & 7] & 1) == 0;
    else if (named > 0) reallyIncomplete = !c.fpgaSec[named - 1] && !c.fpgaFinal[named - 1];
    if (reallyIncomplete) {
      out.stated = 1;
    } else {
      // The image is whole (untouched, or completely written). The host
      // cannot know that only when block 0 or the end of the image is the
      // request whose outcome it did not see.
      out.stated = 2;
      long i = long(g->idx);
      // Block 0 and its status (the host cannot know whether the erase ran);
      // or every block that carries data has been sent and what was not sent
      // or not confirmed is 0xFF, which an erased flash holds anyway;
      // or the flash holds again exactly what it held when the section
      // started: the same image was being rewritten, the part the bootloader
      // erases (the first 1024 pages of an FPGA flash) has been written back
      // and the rest was never erased. The host has no way to see that.
      // The third case exists only once block 0 has reached the unit and the
      // unit has in fact erased: a flash that is as before because nothing
      // was ever sent to it is "intact", and calling it erased is false.
      WorseCase w;
      w.idx = i;
      w.d0 = sec.d0;
      w.dz = sec.dz;
      w.lastData = sec.lastData;
      w.asAtSectionStart = named == 0 ? c.imgVsSec[namedId & 7] == 3 : named > 0 ? c.fpgaSec[named - 1] : false;
      Counters nowAt = countersOf(u);
      w.erasedInSection = named == 0 ? nowAt.v[0] != g->secAt.v[0] : named > 0 ? nowAt.v[2 * named] != g->secAt.v[2 * named] : false;
      if (!worseCaseAccepted(w)) bad(kNotAHostBlindSpot);
    }
  }
  // A failed B.2 row 1 or row 12 is logged and the flow goes on; when the
  // unit lost power there, the stop comes at the start of the NEXT section
  // and its "nothing was written" is about that section. It is then checked
  // against the moment of the fault: no erase and no program since.
  const bool stopsInNextSection = fq.vid == 0x0C60 && ((fq.type == 0x40 && fq.req == 0x33) || (fq.type == 0xC0 && fq.req == 0xA6)) &&
                                  (f.stop.where == Where::EnterGone || f.stop.where == Where::EnterNotLeft);
  if (has(cond, "Nothing was written") || has(cond, "nothing was written")) {
    understood = true;
    if (!out.stated) out.stated = 1;
    bool holds = stopsInNextSection ? countersOf(u) == g->atFault : (c.bootPartSec && c.fpgaSec[0] && c.fpgaSec[1] && c.fpgaSec[2]);
    if (!holds) bad("the sentence says nothing was written, a flash differs from the start of the section");
  }
  if (has(cond, "This run had already completed: ")) {
    // The work of this section is named as done; nothing else may differ.
    understood = true;
    out.stated = 1;
    bool others = true;
    for (int k = 0; k < 3; k++)
      if (sec.target != k + 1) others = others && c.fpgaSec[k];
    if (sec.target != 0) others = others && c.bootPartSec;
    if (!others) bad("the sentence names what was completed and says nothing else changed, another flash differs");
    if (sec.target > 0) {
      if (!c.fpgaFinal[sec.target - 1]) bad("the sentence says the image was written, the FPGA flash does not hold it");
      if (!has(cond, std::string("to the ") + toString(sec.target == 1 ? Target::MainFpga : sec.target == 2 ? Target::Slot1 : Target::Slot2)))
        bad("the sentence does not name the flash this section wrote");
    } else if (sec.target == 0) {
      if (c.imgVsFinal[sec.xmosId & 7] != 3) bad("the sentence says the XMOS image was written, the flash does not hold it");
    } else if (!has(cond, "was told to start image")) {
      bad("the sentence names completed work in a section that writes no image");
    }
    // Each piece of completed work ends with the request to restart, and the
    // sentence says whether the unit acknowledged it. Held against the
    // simulator's record of each 40 F0.
    std::vector<bool> said = statedRestarts(cond), were = closingRestarts(T);
    if (said.empty()) bad("the sentence names completed work and does not say whether the unit acknowledged the request to restart");
    if (said.size() > were.size()) bad("the sentence names more completed work than end sequences were sent");
    for (size_t k = 0; k < said.size() && k < were.size(); k++)
      if (said[k] != were[k])
        bad(said[k] ? "the sentence says the unit was told to restart, the simulator did not acknowledge that 40 F0"
                    : "the sentence says the request to restart was not acknowledged, the simulator acknowledged it");
  } else if (has(cond, "Nothing was changed") || has(cond, "nothing was changed") || has(cond, "Nothing was sent that changes the unit") ||
      has(cond, "Nothing was sent to the unit")) {
    understood = true;
    if (!out.stated) out.stated = 1;
    if (!(c.bootAllSec && c.fpgaSec[0] && c.fpgaSec[1] && c.fpgaSec[2]))
      bad("the sentence says nothing was changed, a flash or the boot selector differs from the start of the section");
  }
  // B.7 after a stop with nothing written: the same clause, about the 40 F0 of that leave.
  if (has(cond, "Nothing was written; the unit was told to restart") || has(cond, "Nothing was written; the request to restart")) {
    bool acked = false, found = false;
    for (size_t j = T.size(); j-- > g->idx + 1 && !found;)
      if (T[j].vid == 0xFFFF && T[j].request.bmRequestType == 0x40 && T[j].request.bRequest == 0xF0) {
        found = true;
        acked = T[j].reply.result == symsim::Result::Ok;
      }
    if (!found) bad("the sentence speaks of a request to restart, no 40 F0 was sent after the fault");
    else if (acked != has(cond, "the unit was told to restart"))
      bad(acked ? "the sentence says the request to restart was not acknowledged, the simulator acknowledged it"
                : "the sentence says the unit was told to restart, the simulator did not acknowledge that 40 F0");
  }
  if (has(cond, "The image was written")) {
    understood = true;
    if (!out.stated) out.stated = 1;
    bool whole = sec.target == 0 ? c.imgVsFinal[sec.xmosId & 7] == 3 : sec.target > 0 ? c.fpgaFinal[sec.target - 1] : false;
    if (!whole) bad("the sentence says the image was written, the flash does not hold it");
  }
  if (has(cond, "could not start the image") || has(cond, "has not come back on the bus") || has(cond, "The unit is running in ") ||
      has(cond, "The unit's mode is not known"))
    understood = true;
  if (!understood) bad("the condition sentence makes no statement this test understands");
  // SPEC E.6: the second sentence is the unit's condition. Where the unit is
  // (update mode, a named mode, not on the bus) is half of it; what this run
  // put on its flashes is the other half, and every stop must state it.
  if (out.stated == 0) bad("the condition sentence does not say what was or was not written");

  if (has(cond, "the unit is in update mode") || has(cond, "is in update mode again") || has(cond, "it is in update mode") ||
      has(cond, "is still in update mode")) {
    if (!inUpdate) bad(std::string("the sentence says the unit is in update mode, it is ") + symsim::toString(u.mode()));
  }
  for (const char* lead : {" is back in ", "The unit is running in "})
    if (has(cond, lead)) {
      uint16_t pid = pidOfModeName(cond, lead);
      if (!inApp || id.pid != pid) bad("the sentence names a mode the unit is not in (" + std::string(symsim::toString(u.mode())) + " " + hex16(id.pid) + ")");
    }
  if (has(cond, "has not come back on the bus") || has(cond, "is not listed on the bus")) {
    if (present) bad("the sentence says the unit is not on the bus, it is");
  }
  if (has(cond, "did not enter update mode")) {
    if (!inApp || id.pid != fq.pid) bad("the sentence says the unit did not enter update mode, it is not in the app mode it was in");
  }
  if (has(cond, "left its normal mode and has not appeared in update mode")) {
    if (present) bad("the sentence says the unit has left and not appeared, it is on the bus");
  }
  (void)kind;
}

FlowResult runFlow(Hook& hook) {
  Engine e(hook, g->rig->log, *g->images, g->rig->options);
  return g->flow->run(e);
}

// What the person does after reading the third sentence; then the flow again.
// Returns the memo key ("" = this state is not shared with other cases).
struct Plan {
  bool cold = false;                // the unit is switched off and on (or on, if it has no power)
  bool moduleFirst = false;         // "run this module section again with the values recorded"
  FlashRequest moduleRequest;
  bool mainFirst = false;           // "run the main FPGA section again"
  bool force = false;               // "use Force Updates"
  std::string describe;
};
Plan planRecovery(const FlowResult& f) {
  Plan p;
  symsim::Unit& u = *g->rig->unit;
  const std::string& next = f.stop.next;
  p.cold = has(next, "Switch the unit off and on") || has(next, "Switch it off and on") || has(next, "Restart the unit") ||
           u.mode() == symsim::Mode::Off;
  p.describe = p.cold ? "cold" : "warm";
  size_t at = next.find("(board type ");
  if (has(next, "run this module section again with the values recorded") && at != std::string::npos) {
    unsigned type = 0, rev = 0, status = 0, version = 0;
    char file[128] = {0};
    if (std::sscanf(next.c_str() + at, "(board type %u, hardware revision %x, flash status %x, FPGA version %x, image %127[^)]", &type, &rev,
                    &status, &version, file) == 5) {
      p.moduleFirst = true;
      p.moduleRequest.target = has(f.stop.condition, "primary module's") ? Target::Slot1 : Target::Slot2;
      p.moduleRequest.explicitImage = file;
      p.moduleRequest.recovery = true;
      p.moduleRequest.haveRecorded = true;
      p.moduleRequest.recordedType = uint8_t(type);
      p.moduleRequest.recordedRev = uint8_t(rev);
      p.moduleRequest.recordedStatus = uint8_t(status);
      p.moduleRequest.recordedVersion = uint8_t(version);
      p.describe += std::string(":module:") + toString(p.moduleRequest.target) + ":" + next.substr(at);
    }
  }
  if (has(next, "run the main FPGA section again")) {
    p.mainFirst = true;
    p.describe += ":main";
  }
  if (has(next, "use Force Updates") && g->flow->forced) {
    p.force = true;
    p.describe += ":force";
  }
  return p;
}

void personActs(const Stop& s) {
  symsim::Unit& u = *g->rig->unit;
  const std::string& next = s.next;
  bool cycle = has(next, "Switch the unit off and on") || has(next, "Switch it off and on") || has(next, "Restart the unit");
  if (cycle) u.powerCycle();
  else if (u.mode() == symsim::Mode::Off) u.powerOn();
  u.advanceMs(15000);
}

Verdict recover(Hook& hook, const FlowResult& first, const Plan& plan) {
  Verdict v;
  symsim::Unit& u = *g->rig->unit;
  u.clearFaults();
  Stop last = first.stop;
  bool specialDone = false;
  for (int attempt = 0; attempt < 5; attempt++) {
    personActs(last);
    FlowResult r;
    if (!specialDone && (plan.moduleFirst || plan.mainFirst)) {
      specialDone = true;
      Engine e(hook, g->rig->log, *g->images, g->rig->options);
      r = plan.moduleFirst ? e.flash(plan.moduleRequest) : e.flash(flashOf(Target::MainFpga));
    } else if (plan.force) {
      Engine e(hook, g->rig->log, *g->images, g->rig->options);
      r = g->flow->forced(e);
    } else {
      r = runFlow(hook);
    }
    v.reruns++;
    GoalNotes notes;
    std::string why = notAtGoal(u, &notes);
    if (why.empty()) {
      // The last run either completed, or refused because nothing was left to do.
      if (r.ok || r.stop.where == Where::Refusal) {
        v.ok = true;
        v.otherMode = notes.otherMode;
        v.fpgaSameImage = notes.fpgaSameImage;
        std::vector<std::string> a = audit(u);
        // The audit covers the whole record, the faulted request included;
        // only breaches after the fault count against the recovery.
        for (const std::string& line : a) {
          unsigned long long seq = 0;
          if (std::sscanf(line.c_str(), "#%llu", &seq) == 1 && seq > g->idx + 1) {
            v.ok = false;
            v.why = "audit of the recovery: " + line;
            break;
          }
        }
        return v;
      }
      v.why = "the unit is at the clean run's state but the last run stopped: " + r.stop.text();
      return v;
    }
    if (r.ok) {
      // A completed run that leaves work: only acceptable when another run is the stated way on.
      last = Stop();
      v.why = "a completed run left the unit short of the clean run's state: " + why;
      continue;
    }
    last = r.stop;
    v.why = why + "; last stop: " + r.stop.text();
  }
  return v;
}

[[noreturn]] void childFinish(Hook& hook, const FlowResult& f) {
  CaseOut out;
  symsim::Unit& u = *g->rig->unit;
  const std::vector<symsim::TraceEntry>& T = u.trace();
  const Kind& kind = kKinds[g->kind];
  // 1. The fault fired on the request it was armed for.
  if (g->idx >= T.size() || T[g->idx].fault != "inj") out.fails.push_back("the fault did not fire on the request it was armed for");
  size_t fired = 0;
  for (size_t j = g->idx; j < T.size(); j++) fired += T[j].fault.empty() ? 0 : 1;
  if (fired != 1) out.fails.push_back("the fault fired " + std::to_string(fired) + " times");

  for (const std::string& m : g->preFails) out.fails.push_back(m);
  if (g->noPerson && f.ok) out.fails.push_back("the flow completed although the unit was never switched back on");

  Plan plan;
  std::string key;
  if (f.ok) {
    // 3. Completed in spite of the fault.
    const SectionInfo& sec = g->sections[size_t(g->sectionOf[g->idx])];
    if (!tolerated(g->clean[g->idx], kind, sec, g->idx))
      out.fails.push_back("the flow completed although a request failed whose failure the SPEC does not say to survive");
    const Class& c = classOf(u);
    if (!c.allFinal) out.fails.push_back("the flow completed after a fault and the unit's flashes differ from the clean run's");
    if (kind.action == Act::Vanish && u.mode() == symsim::Mode::Off) {
      // Completed with the unit without power: every request after the fault failed and was tolerated.
      for (size_t j = g->idx + 1; j < T.size(); j++)
        if (!tolerated(g->clean[std::min(j, g->n - 1)], kind, sec, j) || T[j].vid != 0x0C60)
          out.fails.push_back("the flow completed with the unit off after a request whose failure is not survivable");
      u.powerOn();
      u.advanceMs(15000);
    }
    std::string why = notAtGoal(u);
    if (!why.empty()) out.fails.push_back("the flow completed after a fault: " + why);
    for (size_t j = g->idx + 1; j < T.size(); j++)
      if (T[j].request.timeoutMs < 5000) out.fails.push_back("a request after the fault has a timeout below 5000 ms");
  } else if (g->flow->tamper) {
    // Self-test: the engine's stop is replaced; only the check is exercised.
    FlowResult changed = f;
    g->flow->tamper(changed);
    out.stopped = true;
    out.where = toString(changed.stop.where);
    checkStopped(changed, out);
  } else {
    out.stopped = true;
    out.where = toString(f.stop.where);
    checkStopped(f, out);
    out.needRecovery = true;
    plan = planRecovery(f);
    const Class& c = classOf(u);
    symsim::Identity id = u.identity();
    bool warmApp = !plan.cold && id.present && u.mode() == symsim::Mode::App;
    if (plan.cold || warmApp) {
      char b[200];
      if (exactStates()) {
        std::snprintf(b, sizeof b, "%016" PRIx64 ":%s:%04X:", contentHash(u), plan.cold ? "cold" : "warm-app", plan.cold ? 0 : id.pid);
      } else {
        int n = std::snprintf(b, sizeof b, "s%d:%s:%s:%04X:%u/%u:%d%d%d:", g->sectionOf[g->idx], toString(f.stop.where),
                              plan.cold ? "cold" : "warm-app", plan.cold ? 0 : id.pid, c.selector, c.restore, c.bootPartSec ? 1 : 0,
                              c.bootAllFinal ? 1 : 0, c.factoryIntact ? 1 : 0);
        for (int k = 0; k < 3 && n < int(sizeof b) - 8; k++) n += std::snprintf(b + n, sizeof b - size_t(n), "%d%d", c.fpgaSec[k] ? 1 : 0, c.fpgaFinal[k] ? 1 : 0);
        for (uint32_t i = 1; i <= 6 && n < int(sizeof b) - 8; i++) n += std::snprintf(b + n, sizeof b - size_t(n), ".%d%d", c.imgVsSec[i], c.imgVsFinal[i]);
        if (n < int(sizeof b) - 2) std::snprintf(b + n, sizeof b - size_t(n), ":");
      }
      key = std::string(b) + plan.describe;
      for (char& ch : key)
        if (ch == '\n' || ch == ' ') ch = '_';
    }
  }

  FILE* o = fdopen(g->outFd, "w");
  if (!o) _exit(3);
  if (g->noPerson) {
    // Nobody switched the unit on when the engine asked. Reported to the
    // worker as a case of its own; its recovery is always carried out.
    if (out.stopped && u.identity().present) out.fails.push_back("nobody switched the unit on, and it is on the bus");
    if (out.needRecovery) {
      g->recovering = true;
      out.recovery = recover(hook, f, plan);
      if (!out.recovery.ok) out.fails.push_back("not recovered: " + out.recovery.why);
    }
    std::fprintf(o, "N %d %d %d %s\n", out.stated, out.recovery.ok ? 1 : 0, out.recovery.reruns, out.where.empty() ? "-" : out.where.c_str());
    for (std::string m : out.fails) {
      for (char& ch : m)
        if (ch == '\n') ch = ' ';
      std::fprintf(o, "G %s\n", m.c_str());
    }
    std::fclose(o);
    _exit(0);
  }
  char answer = 'R';
  if (out.needRecovery) {
    std::fprintf(o, "K %s\n", key.empty() ? "-" : key.c_str());
    std::fflush(o);
    if (::read(g->inFd, &answer, 1) != 1) _exit(4);
    if (answer != 'S') {
      g->recovering = true;
      out.recovery = recover(hook, f, plan);
      out.recoveryExecuted = true;
    }
  }
  std::fprintf(o, "D %d %d %d %d %d %d %d %d %s\n", out.stopped ? 1 : 0, out.stated, out.needRecovery ? 1 : 0, out.recoveryExecuted ? 1 : 0,
               out.recovery.ok ? 1 : 0, out.recovery.reruns, out.recovery.otherMode ? 1 : 0, out.recovery.fpgaSameImage ? 1 : 0,
               out.where.empty() ? "-" : out.where.c_str());
  if (out.recoveryExecuted && !out.recovery.ok) {
    std::string w = out.recovery.why;
    for (char& ch : w)
      if (ch == '\n') ch = ' ';
    std::fprintf(o, "W %s\n", w.c_str());
  }
  for (std::string m : out.fails) {
    for (char& ch : m)
      if (ch == '\n') ch = ' ';
    std::fprintf(o, "F %s\n", m.c_str());
  }
  std::fclose(o);
  _exit(0);
}

// --------------------------------------------------------------- the worker

void forkCase(size_t idx, int kind) {
  int toParent[2], toChild[2];
  if (::pipe(toParent) != 0 || ::pipe(toChild) != 0) {
    g->tally.fail("pipe() failed");
    return;
  }
  pid_t pid = ::fork();
  if (pid < 0) {
    g->tally.fail("fork() failed");
    ::close(toParent[0]);
    ::close(toParent[1]);
    ::close(toChild[0]);
    ::close(toChild[1]);
    return;
  }
  if (pid == 0) {
    ::close(toParent[0]);
    ::close(toChild[1]);
    g->child = true;
    g->idx = idx;
    g->kind = kind;
    g->outFd = toParent[1];
    g->inFd = toChild[0];
    g->atFault = countersOf(*g->rig->unit);
    symsim::FaultRule rule;
    rule.nth = 1;
    rule.count = 1;
    rule.action = kKinds[kind].action;
    rule.deviceExecutes = kKinds[kind].executes;
    rule.label = "inj";
    g->rig->unit->addFault(rule);
    return;  // back into the engine, which now sends the request that fails
  }
  ::close(toParent[1]);
  ::close(toChild[0]);
  Tally& t = g->tally;
  t.cases++;
  t.perKind[kind]++;
  char where[64];
  std::snprintf(where, sizeof where, "request %zu (%s), fault %s", idx,
                (hex16(g->clean[idx].vid) + " " + hex8(g->clean[idx].type) + " " + hex8(g->clean[idx].req)).c_str(), kKinds[kind].name);
  FILE* in = fdopen(toParent[0], "r");
  char* lineBuf = nullptr;
  size_t cap = 0;
  ssize_t len;
  bool gotD = false;
  std::string key, why;
  bool shared = false, audited = false, tamperSeen = false;
  Verdict stored;
  while (in && (len = ::getline(&lineBuf, &cap, in)) > 0) {
    std::string s(lineBuf, size_t(len));
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    if (s.size() < 2) continue;
    std::string body = s.substr(2);
    if (s[0] == 'K') {
      key = body == "-" ? "" : body;
      char answer = 'R';
      auto it = key.empty() ? g->memo.end() : g->memo.find(key);
      if (it != g->memo.end()) {
        stored = it->second;
        shared = true;
        // One in kAuditEvery shared results is run again and must agree.
        if (++g->sharedSeen % kAuditEvery == 0) {
          audited = true;
          answer = 'A';
        } else {
          answer = 'S';
        }
      }
      if (::write(toChild[1], &answer, 1) != 1) t.fail(std::string(where) + ": could not answer the child");
    } else if (s[0] == 'D') {
      gotD = true;
      int stopped = 0, stated = 0, need = 0, executed = 0, ok = 0, reruns = 0, otherMode = 0, fpgaSame = 0;
      char w[64] = {0};
      std::sscanf(body.c_str(), "%d %d %d %d %d %d %d %d %63s", &stopped, &stated, &need, &executed, &ok, &reruns, &otherMode, &fpgaSame, w);
      if (stopped) {
        t.stopped++;
        t.byWhere[w]++;
        if (stated == 1) t.statedExact++;
        else if (stated == 2) t.statedWorse++;
        else t.statedNoFlashClaim++;
      } else {
        t.completed++;
      }
      if (need) {
        Verdict v;
        if (executed) {
          v.ok = ok != 0;
          v.reruns = reruns;
          v.otherMode = otherMode != 0;
          v.fpgaSameImage = fpgaSame != 0;
          if (shared && audited) {
            t.recoveryAudited++;
            // The number of runs needed may differ inside a condition; whether it recovers may not.
            if (v.ok != stored.ok)
              t.fail(std::string(where) + ": a recovery run again for a condition already tried gave a different result");
          }
          if (shared) t.recoveryShared++;
          else t.recoveryRun++;
          if (!key.empty() && !shared) g->memo[key] = v;
        } else {
          v = stored;
          t.recoveryShared++;
        }
        if (v.ok) {
          t.recovered++;
          t.rerunsTotal += uint64_t(v.reruns);
          t.rerunsMax = std::max<uint64_t>(t.rerunsMax, uint64_t(v.reruns));
          t.recoveredOtherMode += v.otherMode ? 1 : 0;
          t.recoveredFpgaSameImage += v.fpgaSameImage ? 1 : 0;
        } else if (!executed) {
          t.fail(std::string(where) + ": not recovered (same unit state as an earlier case that was not recovered)");
        }
      }
    } else if (s[0] == 'N') {
      // The same case with nobody at the unit when the engine asked for it to be switched off and on.
      int stated = 0, ok = 0, reruns = 0;
      char w[64] = {0};
      std::sscanf(body.c_str(), "%d %d %d %63s", &stated, &ok, &reruns, w);
      t.npCases++;
      t.npByWhere[w]++;
      if (stated == 1) t.npExact++;
      else if (stated == 2) t.npWorse++;
      if (ok) {
        t.npRecovered++;
        t.npRerunsMax = std::max<uint64_t>(t.npRerunsMax, uint64_t(reruns));
      }
    } else if (s[0] == 'G') {
      t.fail(std::string(where) + ", nobody switches the unit back on: " + body);
    } else if (s[0] == 'W') {
      t.fail(std::string(where) + ": not recovered: " + body);
    } else if (s[0] == 'F') {
      t.fail(std::string(where) + ": " + body);
      if (!g->flow->tamperMessage.empty() && !tamperSeen && has(body, g->flow->tamperMessage)) {
        tamperSeen = true;
        t.tamperCaught++;
      }
    }
  }
  std::free(lineBuf);
  if (in) std::fclose(in);
  ::close(toChild[1]);
  int status = 0;
  ::waitpid(pid, &status, 0);
  if (!gotD || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
    t.fail(std::string(where) + ": the case did not finish (exit status " + std::to_string(status) + ")");
}

void writeTally(int fd, const Tally& t) {
  FILE* o = fdopen(fd, "w");
  if (!o) _exit(5);
  std::fprintf(o, "C %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64
                  " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
               t.cases, t.stopped, t.completed, t.statedExact, t.statedWorse, t.statedNoFlashClaim, t.recoveryRun, t.recoveryShared,
               t.recoveryAudited, t.recovered, t.rerunsTotal, t.rerunsMax, t.failures);
  std::fprintf(o, "P");
  for (int k = 0; k < kKindCount; k++) std::fprintf(o, " %" PRIu64, t.perKind[k]);
  std::fprintf(o, "\n");
  for (const auto& kv : t.byWhere) std::fprintf(o, "H %s %" PRIu64 "\n", kv.first.c_str(), kv.second);
  std::fprintf(o, "Q %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n", t.npCases, t.npExact, t.npWorse,
               t.npRecovered, t.npRerunsMax, t.recoveredOtherMode, t.recoveredFpgaSameImage);
  for (const auto& kv : t.npByWhere) std::fprintf(o, "J %s %" PRIu64 "\n", kv.first.c_str(), kv.second);
  std::fprintf(o, "T %" PRIu64 "\n", t.tamperCaught);
  for (const std::string& m : t.messages) std::fprintf(o, "M %s\n", m.c_str());
  std::fclose(o);
}

[[noreturn]] void worker(const FaultFlow& ff, size_t lo, size_t hi, int fd) {
  Rig4 rig;
  makeRig(rig, ff.unit);
  g->rig = &rig;
  g->lo = lo;
  g->hi = hi;
  g->tally = Tally();
  startSection(*rig.unit);
  Hook hook(*rig.sim);
  hook.before = [&](const Setup& s) {
    if (g->child) return;
    size_t idx = rig.unit->trace().size();
    // A section starts at "enter update mode".
    if (rig.unit->identity().vid == 0x0C60 && s.bmRequestType == 0x40 && s.bRequest == 0xF1) startSection(*rig.unit);
    if (idx < g->lo || idx >= g->hi) return;
    if (idx >= g->n) {
      g->tally.fail("the worker's run has more requests than the clean run");
      return;
    }
    classOf(*rig.unit);  // refresh the cached answers the children inherit
    for (int k = 0; k < kKindCount; k++) {
      forkCase(idx, k);
      if (g->child) return;
    }
  };
  FlowResult f = runFlow(hook);
  if (g->child) childFinish(hook, f);
  if (!f.ok) g->tally.fail("the worker's own run, which carries no fault, stopped: " + f.stop.text());
  if (rig.unit->trace().size() != g->n) g->tally.fail("the worker's own run has a different number of requests than the clean run");
  writeTally(fd, g->tally);
  _exit(0);
}

unsigned jobs() {
  const char* env = std::getenv("SYMFW_FAULT_JOBS");
  long n = env ? std::atol(env) : 0;
  if (n <= 0) {
    long cpus = ::sysconf(_SC_NPROCESSORS_ONLN);
    n = std::max(1L, std::min(8L, cpus / 2));
  }
  return unsigned(std::min(n, 64L));
}

// ---------------------------------------------------------------- the test

void faultFlow(const FaultFlow& ff) {
  static ImageStore images(imageDir());
  {
    std::vector<std::string> bad;
    CHECK(images.verifyAll(bad));
  }
  Ctx ctx;
  ctx.flow = &ff;
  ctx.images = &images;
  g = &ctx;

  // The clean run, in this process.
  {
    Rig4 rig;
    makeRig(rig, ff.unit);
    ctx.rig = &rig;
    Hook hook(*rig.sim);
    FlowResult f = runFlow(hook);
    CHECK(f.ok);
    printStop(f);
    const symsim::Unit& u = *rig.unit;
    CHECK(auditClean(u));
    ctx.n = u.trace().size();
    ctx.cleanFinal = rawOf(u);
    ctx.finalImgs = imagesOf(u.bootFlash());
    ctx.finalSelector = u.bootFlash().bootSelector();
    ctx.finalRestore = u.bootFlash().restoreId();
    ctx.finalPid = u.identity().pid;
    ctx.finalLoaded[0] = u.app().mainFpgaLoaded;
    ctx.finalFpgaImage[0] = u.app().mainFpgaImage;
    for (int k = 0; k < 2; k++) {
      ctx.finalLoaded[k + 1] = u.app().moduleLoaded[k];
      ctx.finalFpgaImage[k + 1] = u.app().moduleImage[k];
    }
    CHECK(u.mode() == symsim::Mode::App);
    // Sections of the clean run: a new one at each "enter update mode".
    ctx.sections.push_back(SectionInfo());
    for (size_t i = 0; i < ctx.n; i++) {
      const symsim::TraceEntry& t = u.trace()[i];
      CleanReq q;
      q.vid = t.vid;
      q.pid = t.pid;
      q.type = t.request.bmRequestType;
      q.req = t.request.bRequest;
      q.value = t.request.wValue;
      q.length = t.request.wLength;
      ctx.clean.push_back(q);
      if (q.vid == 0x0C60 && q.type == 0x40 && q.req == 0xF1) ctx.sections.push_back(SectionInfo());
      SectionInfo& s = ctx.sections.back();
      ctx.sectionOf.push_back(int(ctx.sections.size()) - 1);
      if (q.vid == 0xFFFF && q.type == 0x40 && q.req == 0xF5) ctx.writesXmos = true;  // B.6 E2 is sent for XMOS images only
      if (q.vid != 0xFFFF) continue;
      if (q.type == 0x40 && q.req == 0xF4) s.target = int(q.value);  // 1 main, 2 slot 1, 3 slot 2 (A:1390-1407)
      if (q.type == 0x21 && q.req == 1) {
        if (s.d0 < 0) {
          s.d0 = long(i);
          if (s.target < 0) {
            s.target = 0;
            s.xmosId = t.request.data.size() >= 20 ? symsim::xmosHeaderWord(t.request.data.data(), 4) : 0;
          }
        }
        if (q.length == 0) s.dz = long(i);
        for (uint8_t byte : t.request.data)
          if (byte != 0xFF) {
            s.lastData = long(i);
            break;
          }
      }
    }
    ctx.rig = nullptr;
  }
  if (ctx.n == 0) {
    CHECK(false);
    g = nullptr;
    return;
  }

  // The fault runs: each worker walks the clean run and forks at the indices of its range.
  size_t span = ctx.n;
  if (ff.onlyBeforeBlock0) {
    span = 0;
    for (const SectionInfo& s : ctx.sections)
      if (s.d0 >= 0) {
        span = size_t(s.d0);
        break;
      }
    CHECK(span > 0);
  }
  unsigned W = std::min<unsigned>(jobs(), unsigned((span + 199) / 200));
  if (W == 0) W = 1;
  std::fflush(stdout);
  std::vector<pid_t> pids;
  std::vector<int> fds;
  for (unsigned w = 0; w < W; w++) {
    int p[2];
    if (::pipe(p) != 0) {
      CHECK(false);
      break;
    }
    size_t lo = span * w / W, hi = span * (w + 1) / W;
    pid_t pid = ::fork();
    if (pid == 0) {
      ::close(p[0]);
      for (int fd : fds) ::close(fd);
      worker(ff, lo, hi, p[1]);
    }
    ::close(p[1]);
    pids.push_back(pid);
    fds.push_back(p[0]);
  }
  FaultRow row;
  row.flow = ff.name;
  row.what = ff.what;
  row.requests = ctx.n;
  std::vector<std::string> messages;
  uint64_t tamperCaught = 0;
  for (size_t w = 0; w < fds.size(); w++) {
    FILE* in = fdopen(fds[w], "r");
    char* lineBuf = nullptr;
    size_t cap = 0;
    ssize_t len;
    bool gotC = false;
    while (in && (len = ::getline(&lineBuf, &cap, in)) > 0) {
      std::string s(lineBuf, size_t(len));
      while (!s.empty() && s.back() == '\n') s.pop_back();
      if (s.size() < 2) continue;
      std::string body = s.substr(2);
      if (s[0] == 'C') {
        uint64_t v[13] = {0};
        std::sscanf(body.c_str(),
                    "%" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
                    " %" SCNu64 " %" SCNu64 " %" SCNu64,
                    &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11], &v[12]);
        gotC = true;
        row.cases += v[0];
        row.stopped += v[1];
        row.completed += v[2];
        row.statedExact += v[3];
        row.statedWorse += v[4];
        row.statedNoFlashClaim += v[5];
        row.recoveryRun += v[6];
        row.recoveryShared += v[7];
        row.recoveryAudited += v[8];
        row.recovered += v[9];
        row.rerunsTotal += v[10];
        row.rerunsMax = std::max(row.rerunsMax, v[11]);
        row.failures += v[12];
      } else if (s[0] == 'P') {
        std::istringstream is(body);
        for (int k = 0; k < kKindCount; k++) {
          uint64_t x = 0;
          is >> x;
          row.perKind[k] += x;
        }
      } else if (s[0] == 'H' || s[0] == 'J') {
        char w2[64] = {0};
        uint64_t x = 0;
        std::sscanf(body.c_str(), "%63s %" SCNu64, w2, &x);
        (s[0] == 'H' ? row.byWhere : row.npByWhere)[w2] += x;
      } else if (s[0] == 'Q') {
        uint64_t v[7] = {0};
        std::sscanf(body.c_str(), "%" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64, &v[0], &v[1], &v[2],
                    &v[3], &v[4], &v[5], &v[6]);
        row.npCases += v[0];
        row.npExact += v[1];
        row.npWorse += v[2];
        row.npRecovered += v[3];
        row.npRerunsMax = std::max(row.npRerunsMax, v[4]);
        row.recoveredOtherMode += v[5];
        row.recoveredFpgaSameImage += v[6];
      } else if (s[0] == 'T') {
        tamperCaught += std::strtoull(body.c_str(), nullptr, 10);
      } else if (s[0] == 'M') {
        if (messages.size() < 30) messages.push_back(body);
      }
    }
    std::free(lineBuf);
    if (in) std::fclose(in);
    int status = 0;
    ::waitpid(pids[w], &status, 0);
    if (!gotC || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      row.failures++;
      messages.push_back("worker " + std::to_string(w) + " did not finish (exit status " + std::to_string(status) + ")");
    }
  }
  if (ff.tamper) {
    // Self-test of the check: every index before block 0, every kind; every
    // case that stopped carried the replaced sentence and must have been
    // reported with the expected message. Not a row of the report.
    std::printf("    %s: self-test of the check, %zu request positions before block 0, %" PRIu64 " cases, %" PRIu64 " stopped, %" PRIu64
                " of those reported as \"%s\"\n",
                ff.name.c_str(), span, row.cases, row.stopped, tamperCaught, ff.tamperMessage.c_str());
    CHECK_EQ(row.cases, uint64_t(span) * kKindCount);
    CHECK_EQ(row.stopped + row.completed, row.cases);
    CHECK(row.stopped > 0);
    CHECK_EQ(tamperCaught, row.stopped);
    g = nullptr;
    return;
  }
  for (const std::string& m : messages) std::printf("    %s\n", m.c_str());
  std::printf("    %s: %zu requests, %" PRIu64 " cases, %" PRIu64 " stopped, %" PRIu64 " completed, stated exact %" PRIu64
              " / worse case %" PRIu64 " / no flash claim %" PRIu64 ", recovery runs %" PRIu64 " (+%" PRIu64 " shared, %" PRIu64
              " of those run again), recovered %" PRIu64 ", failures %" PRIu64 "\n",
              ff.name.c_str(), ctx.n, row.cases, row.stopped, row.completed, row.statedExact, row.statedWorse, row.statedNoFlashClaim,
              row.recoveryRun, row.recoveryShared, row.recoveryAudited, row.recovered, row.failures);
  std::printf("    %s: recovered in another mode than the clean run %" PRIu64 ", with an FPGA flash not byte-identical but loading the same "
              "image %" PRIu64 "; nobody switched the unit back on when asked: %" PRIu64 " cases, stated exact %" PRIu64 " / worse case %"
              PRIu64 ", recovered %" PRIu64 "\n",
              ff.name.c_str(), row.recoveredOtherMode, row.recoveredFpgaSameImage, row.npCases, row.npExact, row.npWorse, row.npRecovered);
  for (const auto& kv : row.npByWhere) std::printf("    %s: nobody there, stopped as %s: %" PRIu64 "\n", ff.name.c_str(), kv.first.c_str(), kv.second);
  // Every index, every kind: nothing skipped.
  CHECK_EQ(row.cases, uint64_t(ctx.n) * kKindCount);
  for (int k = 0; k < kKindCount; k++) CHECK_EQ(row.perKind[k], ctx.n);
  CHECK_EQ(row.stopped + row.completed, row.cases);
  CHECK_EQ(row.statedExact + row.statedWorse + row.statedNoFlashClaim, row.stopped);
  // Every stop says what was or was not written.
  CHECK_EQ(row.statedNoFlashClaim, 0);
  // Nobody at the unit: every such case stops as "not returned", states the
  // flashes as the simulator has them, and recovers when its third sentence
  // is followed. A flow that restarts the unit has such cases.
  CHECK_EQ(row.npExact + row.npWorse, row.npCases);
  CHECK_EQ(row.npRecovered, row.npCases);
  CHECK_EQ(row.npByWhere["not-returned"], row.npCases);
  if (ff.restartsUnit) CHECK(row.npCases > 0);
  else CHECK_EQ(row.npCases, 0);
  // Only an Update or Force run that writes XMOS images may end in another mode.
  if (!(ctx.writesXmos && ff.forced)) CHECK_EQ(row.recoveredOtherMode, 0);
  CHECK_EQ(row.recoveryRun + row.recoveryShared, row.stopped);
  CHECK_EQ(row.recovered, row.stopped);
  CHECK_EQ(row.failures, 0);
  CHECK(row.stopped > 0);
  faultRows().push_back(row);
  g = nullptr;
}

symsim::UnitConfig oldMainUnit() {
  symsim::UnitConfig c = currentUnit(1);
  c.mainFpga.image = oldMainImage(c, 0x72);
  return c;
}

FaultFlow flashFlow(const std::string& name, const std::string& what, const symsim::UnitConfig& unit, Target target, uint32_t id = 0) {
  FaultFlow f;
  f.name = name;
  f.what = what;
  f.unit = unit;
  f.run = [target, id](Engine& e) { return e.flash(flashOf(target, id)); };
  return f;
}
FaultFlow simpleFlow(const std::string& name, const std::string& what, const symsim::UnitConfig& unit, std::function<FlowResult(Engine&)> run) {
  FaultFlow f;
  f.name = name;
  f.what = what;
  f.unit = unit;
  f.run = std::move(run);
  return f;
}
FaultFlow updateFlow(const std::string& name, const std::string& what, const symsim::UnitConfig& unit, bool force) {
  FaultFlow f = simpleFlow(name, what, unit, [force](Engine& e) { return e.update(force); });
  f.forced = [](Engine& e) { return e.update(true); };
  return f;
}

}  // namespace

TEST(faults_read) {
  FaultFlow f = simpleFlow("read", "SPEC B.2 on the owner's unit", ownerUnit(), [](Engine& e) { return e.read(); });
  f.restartsUnit = false;
  faultFlow(f);
}
TEST(faults_plan) {
  FaultFlow f = simpleFlow("plan", "read and decide, owner's unit", ownerUnit(), [](Engine& e) { return e.plan(false); });
  f.restartsUnit = false;
  faultFlow(f);
}
TEST(faults_enter_leave) {
  faultFlow(simpleFlow("enter-leave", "B.3, B.4 rows 1 to 4, B.7", ownerUnit(), [](Engine& e) { return e.enterLeave(); }));
}
TEST(faults_arm_leave) {
  faultFlow(simpleFlow("arm-leave", "B.3, B.4 complete, B.7", ownerUnit(), [](Engine& e) { return e.armLeave(); }));
}
TEST(faults_leave) {
  faultFlow(simpleFlow("leave", "B.7 on a unit found in update mode", currentUnit(0), [](Engine& e) { return e.leave(); }));
}
TEST(faults_start_image) {
  faultFlow(simpleFlow("start-image-3", "start image 3 (HD), owner's unit", ownerUnit(), [](Engine& e) { return e.startImage(3); }));
}
TEST(faults_flash_xmos_symphony) {
  faultFlow(flashFlow("flash-xmos-1", "Symphony image (the running one), owner's unit", ownerUnit(), Target::Xmos, 1));
}
TEST(faults_flash_xmos_standalone) { faultFlow(flashFlow("flash-xmos-2", "Standalone image, owner's unit", ownerUnit(), Target::Xmos, 2)); }
TEST(faults_flash_xmos_hd) { faultFlow(flashFlow("flash-xmos-3", "HD image, owner's unit", ownerUnit(), Target::Xmos, 3)); }
TEST(faults_flash_xmos_usb_audio) { faultFlow(flashFlow("flash-xmos-4", "USB Audio image, owner's unit", ownerUnit(), Target::Xmos, 4)); }
TEST(faults_flash_xmos_ethernet) {
  faultFlow(flashFlow("flash-xmos-6", "Ethernet test image (ended with id 1), owner's unit", ownerUnit(), Target::Xmos, 6));
}
TEST(faults_flash_main_fpga) { faultFlow(flashFlow("flash-main", "main FPGA 72 to 73", oldMainUnit(), Target::MainFpga)); }
TEST(faults_flash_slot1) {
  faultFlow(flashFlow("flash-slot1", "primary module, Optical revision 3, 01 to 33", moduleUnit(boards()[1], 0, false), Target::Slot1));
}
TEST(faults_flash_slot2) { faultFlow(flashFlow("flash-slot2", "secondary module, AD16 6 to F, owner's unit", ownerUnit(), Target::Slot2)); }
TEST(faults_update_one_section) {
  faultFlow(updateFlow("update-owner", "plain Update, owner's unit: secondary module only", ownerUnit(), false));
}
TEST(faults_update_force) {
  faultFlow(updateFlow("update-force", "Force Updates from Symphony mode: five XMOS images and the main FPGA", currentUnit(1), true));
}
TEST(faults_update_everything) {
  faultFlow(updateFlow("update-everything", "plain Update of a unit needing all eight sections", symref::makeFlow("everything").unit, false));
}
TEST(faults_update_from_update_mode) {
  faultFlow(updateFlow("update-from-update-mode", "plain Update of a unit found in update mode", currentUnit(0), false));
}

// ------------------------------------------------- tests of the check itself

// The rule for "erased or incomplete" said of a whole image, case by case.
TEST(faults_worse_case_rule) {
  WorseCase w;
  w.d0 = 40;
  w.lastData = 5000;
  w.dz = 5378;
  // Before block 0: never, whatever the flash looks like.
  for (long i = 0; i < w.d0; i++)
    for (int as = 0; as < 2; as++)
      for (int er = 0; er < 2; er++) {
        w.idx = i;
        w.asAtSectionStart = as != 0;
        w.erasedInSection = er != 0;
        CHECK(!worseCaseAccepted(w));
      }
  // Block 0 and its status request: the host cannot know whether the erase ran.
  w.asAtSectionStart = w.erasedInSection = false;
  w.idx = w.d0;
  CHECK(worseCaseAccepted(w));
  w.idx = w.d0 + 1;
  CHECK(worseCaseAccepted(w));
  // In the middle of the data: only a flash that was erased and holds its old content again.
  w.idx = 2000;
  CHECK(!worseCaseAccepted(w));
  w.asAtSectionStart = true;
  CHECK(!worseCaseAccepted(w));  // as before, but nothing was erased: the flash is intact, "erased" is false
  w.erasedInSection = true;
  CHECK(worseCaseAccepted(w));
  w.asAtSectionStart = false;
  CHECK(!worseCaseAccepted(w));
  // After the last block that carries data, up to the status of the zero-length block.
  w.erasedInSection = false;
  w.idx = w.lastData;
  CHECK(worseCaseAccepted(w));
  w.idx = w.dz + 1;
  CHECK(worseCaseAccepted(w));
  w.idx = w.dz + 2;
  CHECK(!worseCaseAccepted(w));
  // A section without a download has no such case.
  w = WorseCase();
  w.idx = 3;
  w.asAtSectionStart = true;
  CHECK(!worseCaseAccepted(w));
}

// The defect an independent review found in this test: a stop that says
// "erased or incomplete" before any block was sent passed, because the flash
// was "as before". Here the engine's own block-0 stop (taken from a real
// failed block 0) is put in place of the stop of every case whose fault is
// before block 0, on the same flow and unit as faults_flash_slot2. Every one
// of those cases must be reported.
TEST(faults_reject_erased_stated_before_block_0) {
  static ImageStore images(imageDir());
  // The engine's block-0 stop for this section.
  Stop block0;
  {
    Rig4 rig;
    makeRig(rig, ownerUnit());
    Hook hook(*rig.sim);
    symsim::Unit* u = rig.unit.get();
    bool armed = false;
    hook.before = [&](const Setup& s) {
      if (armed || u->identity().vid != 0xFFFF || s.bmRequestType != 0x21 || s.bRequest != 1) return;
      armed = true;
      symsim::FaultRule rule;
      rule.action = Act::Fail;
      rule.deviceExecutes = false;
      rule.label = "inj";
      u->addFault(rule);
    };
    Engine e(hook, rig.log, images, rig.options);
    FlowResult f = e.flash(flashOf(Target::Slot2));
    CHECK(armed);
    CHECK(!f.ok);
    CHECK(f.stop.where == Where::Block0);
    CHECK(has(f.stop.condition, "secondary module's FPGA image is erased or incomplete"));
    block0 = f.stop;
  }
  FaultFlow ff = flashFlow("self-test-erased-before-block-0", "secondary module, owner's unit: the block-0 stop said before block 0", ownerUnit(),
                           Target::Slot2);
  ff.onlyBeforeBlock0 = true;
  ff.tamperMessage = kNotAHostBlindSpot;
  ff.tamper = [block0](FlowResult& f) {
    std::string what = f.stop.what;
    f.stop = block0;
    f.stop.what = what;
  };
  faultFlow(ff);
}

// closingRestarts() and statedRestarts() read what they are meant to read.
TEST(faults_restart_clause_reading) {
  CHECK(statedRestarts("Nothing was written. The unit is still in update mode.").empty());
  std::vector<bool> a = statedRestarts("This run had already completed: a.bin was written to the XMOS flash and the unit was told to restart; "
                                       "b.bin was written to the XMOS flash and the request to restart (40 F0) was sent but not acknowledged (error). "
                                       "The unit is still in update mode.");
  CHECK_EQ(a.size(), 2u);
  if (a.size() == 2) CHECK(a[0] && !a[1]);
  std::vector<bool> b = statedRestarts("This run had already completed: the unit was told to start image 3 (Pro Tools HD mode) and to restart. x");
  CHECK_EQ(b.size(), 1u);
  if (b.size() == 1) CHECK(b[0]);
}
