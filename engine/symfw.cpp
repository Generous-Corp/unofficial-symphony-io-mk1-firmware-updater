// symfw: command-line tool for the Symphony I/O mk1 firmware engine.
//
//   symfw <observe|read|enter-leave|arm-leave|plan|flash|update|leave|start-image> [options]
//
// See usage() below. The first line printed is always the path of the log.
#include <sys/stat.h>
#include <unistd.h>

#include <csignal>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "engine.hpp"
#include "real_transport.hpp"
#include "sim_transport.hpp"

using namespace symfw;

namespace {

// ---- SPEC D17: quitting is refused while an image is being written ----
//
// Between block 0 of a download and the end of the end sequence the engine
// calls writeWindow(true) ... writeWindow(false). Inside, Ctrl-C (SIGINT),
// kill (SIGTERM), a closed terminal (SIGHUP) and Ctrl-\ (SIGQUIT) are refused
// with a line of text and the write goes on; Ctrl-Z (SIGTSTP) is ignored.
// Outside, each does what it always does. A closed pipe on the output
// (SIGPIPE) never ends the tool. SIGKILL, a crash and loss of power cannot be
// refused by any program.
volatile sig_atomic_t gInWriteWindow = 0;
volatile sig_atomic_t gQuitRefused = 0;  // the last signal refused inside the window

void onQuitSignal(int sig) {
  if (gInWriteWindow) {
    gQuitRefused = sig;
    static const char text[] =
        "\nREFUSED: an image is being written to the unit. Quitting now would leave it incomplete; "
        "the tool goes on until the write has ended. Do not switch the unit off.\n";
    ssize_t n = ::write(STDOUT_FILENO, text, sizeof text - 1);
    (void)n;
    return;
  }
  std::signal(sig, SIG_DFL);
  ::raise(sig);
}

void installQuitHandling() {
  struct sigaction sa;
  std::memset(&sa, 0, sizeof sa);
  sa.sa_handler = onQuitSignal;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_RESTART;
  for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) ::sigaction(sig, &sa, nullptr);
  std::signal(SIGPIPE, SIG_IGN);
}

const char* signalName(int sig) {
  switch (sig) {
    case SIGINT: return "SIGINT (Ctrl-C)";
    case SIGTERM: return "SIGTERM";
    case SIGHUP: return "SIGHUP (terminal closed)";
    case SIGQUIT: return "SIGQUIT";
  }
  return "a signal";
}

// Simulator only, for the tests of the handling above: SYMFW_SIM_TEST_SIGNAL
// = "start:<n>" raises signal n in this process before the flow starts,
// "window:<n>" raises it immediately after the write window has opened.
// Never read with --transport real.
int testSignal(const char* when) {
  const char* env = std::getenv("SYMFW_SIM_TEST_SIGNAL");
  if (!env) return 0;
  std::string v = env, w = std::string(when) + ":";
  if (v.rfind(w, 0) != 0) return 0;
  return std::atoi(v.c_str() + w.size());
}

void usage() {
  std::puts(
      "symfw <subcommand> --transport sim|real [options]\n"
      "\n"
      "Subcommands\n"
      "  observe       list the unit from the registry and report software that can hold it; sends nothing\n"
      "  read          read versions, board types and flash status (SPEC B.2)\n"
      "  enter-leave   enter update mode, ask the bootloader its state, leave again; enter-leave downloads no image and touches no firmware image, but rewrites the boot-setting sector (selector 0, then restored)\n"
      "  arm-leave     enter update mode, arm the bootloader for a download, leave again; arm-leave downloads no image and touches no firmware image, but rewrites the boot-setting sector (selector 0, then restored) and runs flash init\n"
      "  plan          read, then print what Update (or --force) would write; writes nothing\n"
      "  flash         write one image: --target xmos:<symphony|standalone|hd|usbaudio|ethernet>|main|slot1|slot2\n"
      "  update        the original's Update flow; --force for Force Updates\n"
      "  leave         leave update mode without writing (unit must be in update mode)\n"
      "  start-image   --id <1..4>: set the restore id and restart into that image (recovery)\n"
      "\n"
      "Options\n"
      "  --transport sim|real       which unit: the simulator, or a real one over USB\n"
      "  --i-have-owner-approval    required with --transport real; without it nothing real is touched\n"
      "  --sim-config <file>        sim: description of the simulated unit (see engine/sim_transport.hpp)\n"
      "  --sim-report <file>        sim: write the simulated unit's final state to this file\n"
      "  --images <dir>             folder with Apogee's 19 images and UpdateVersionsList.plist (or SYMFW_IMAGES)\n"
      "  --log <file>               log file (default: $SYMFW_LOG_DIR or ./symfw-logs, one file per run)\n"
      "  --location <hex>           the unit's USB location ID, when more than one is attached\n"
      "  --dry-run                  print what would be sent; send nothing, open nothing\n"
      "  --verbose                  observe: print registry class and every USB parent fact\n"
      "  --force                    plan, update: Force Updates\n"
      "\n"
      "While an image is being written (from its first block to the end of its end sequence) the tool refuses\n"
      "to quit: Ctrl-C, kill, a closed terminal and Ctrl-\\ print a line and the write goes on. With --transport\n"
      "real the Mac is kept from idle sleep for the whole run; a closed lid still puts it to sleep.\n"
      "\n"
      "Guard flags (a write is refused without them)\n"
      "  flash:  --confirm-target <the same text as --target>\n"
      "          --accept-one-way-write     slot1/slot2: the module's present image cannot be put back\n"
      "          --image <file>             only a file of the table, and only the one the rule gives\n"
      "          --recovery --recorded type=<n>,rev=<n>,status=<hex>,version=<hex>\n"
      "                                     module values recorded before a failed write\n"
      "          --recovery-from-log <file> values from a complete stopped engine log of that failed write\n"
      "  update: --confirm-update\n"
      "  start-image: --confirm-start-image\n");
}

struct Args {
  std::string sub, transport, simConfig, simReport, images, log, target, confirmTarget, image, recorded, recoveryFromLog;
  uint32_t location = 0;
  uint32_t id = 0;
  bool approval = false, dryRun = false, verbose = false, force = false, acceptOneWay = false, recovery = false,
       confirmUpdate = false, confirmStart = false;
};

bool parseArgs(int argc, char** argv, Args& a, std::string& error) {
  if (argc < 2) {
    error = "no subcommand";
    return false;
  }
  a.sub = argv[1];
  for (int i = 2; i < argc; i++) {
    std::string k = argv[i];
    auto value = [&](std::string& out) {
      if (i + 1 >= argc) {
        error = k + " needs a value";
        return false;
      }
      out = argv[++i];
      return true;
    };
    std::string v;
    if (k == "--transport") { if (!value(a.transport)) return false; }
    else if (k == "--sim-config") { if (!value(a.simConfig)) return false; }
    else if (k == "--sim-report") { if (!value(a.simReport)) return false; }
    else if (k == "--images") { if (!value(a.images)) return false; }
    else if (k == "--log") { if (!value(a.log)) return false; }
    else if (k == "--target") { if (!value(a.target)) return false; }
    else if (k == "--confirm-target") { if (!value(a.confirmTarget)) return false; }
    else if (k == "--image") { if (!value(a.image)) return false; }
    else if (k == "--recorded") { if (!value(a.recorded)) return false; }
    else if (k == "--recovery-from-log") { if (!value(a.recoveryFromLog)) return false; }
    else if (k == "--location") {
      if (!value(v)) return false;
      char* end = nullptr;
      a.location = uint32_t(std::strtoul(v.c_str(), &end, 16));
      if (*end || v.empty()) {
        error = "--location needs a hex number";
        return false;
      }
    } else if (k == "--id") {
      if (!value(v)) return false;
      a.id = uint32_t(std::atoi(v.c_str()));
    } else if (k == "--i-have-owner-approval") a.approval = true;
    else if (k == "--dry-run") a.dryRun = true;
    else if (k == "--verbose") a.verbose = true;
    else if (k == "--force") a.force = true;
    else if (k == "--accept-one-way-write") a.acceptOneWay = true;
    else if (k == "--recovery") a.recovery = true;
    else if (k == "--confirm-update") a.confirmUpdate = true;
    else if (k == "--confirm-start-image") a.confirmStart = true;
    else {
      error = "unknown option " + k;
      return false;
    }
  }
  return true;
}

bool parseTarget(const std::string& text, FlashRequest& q) {
  if (text == "main") q.target = Target::MainFpga;
  else if (text == "slot1") q.target = Target::Slot1;
  else if (text == "slot2") q.target = Target::Slot2;
  else if (text.rfind("xmos:", 0) == 0) {
    std::string m = text.substr(5);
    q.target = Target::Xmos;
    if (m == "symphony") q.xmosHeaderId = 1;
    else if (m == "standalone") q.xmosHeaderId = 2;
    else if (m == "hd") q.xmosHeaderId = 3;
    else if (m == "usbaudio") q.xmosHeaderId = 4;
    else if (m == "ethernet") q.xmosHeaderId = 6;
    else return false;
  } else {
    return false;
  }
  return true;
}

bool parseRecorded(const std::string& text, FlashRequest& q) {
  bool have[4] = {false, false, false, false};
  std::istringstream is(text);
  std::string item;
  while (std::getline(is, item, ',')) {
    size_t eq = item.find('=');
    if (eq == std::string::npos) return false;
    std::string k = item.substr(0, eq), v = item.substr(eq + 1);
    char* end = nullptr;
    unsigned long n = std::strtoul(v.c_str(), &end, (k == "type" || k == "rev") ? 10 : 16);
    if (*end || v.empty() || n > 0xFF) return false;
    if (k == "type") { q.recordedType = uint8_t(n); have[0] = true; }
    else if (k == "rev") { q.recordedRev = uint8_t(n); have[1] = true; }
    else if (k == "status") { q.recordedStatus = uint8_t(n); have[2] = true; }
    else if (k == "version") { q.recordedVersion = uint8_t(n); have[3] = true; }
    else return false;
  }
  q.haveRecorded = have[0] && have[1] && have[2] && have[3];
  return q.haveRecorded;
}

std::string defaultLogPath(const std::string& sub) {
  const char* env = std::getenv("SYMFW_LOG_DIR");
  std::string dir = env && *env ? env : "symfw-logs";
  ::mkdir(dir.c_str(), 0755);
  char stamp[32];
  std::time_t now = std::time(nullptr);
  std::tm tmv;
  localtime_r(&now, &tmv);
  std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tmv);
  return dir + "/symfw-" + stamp + "-" + std::to_string(int(getpid())) + "-" + sub + ".log";
}

int refuse(const std::string& why) {
  std::printf("refused: %s\n", why.c_str());
  return 2;
}

void printResult(const FlowResult& r, bool verbose = false) {
  for (const DeviceInfo& d : r.devices)
    std::printf("device: %04X:%04X release %04X location %08X\n", d.vid, d.pid, d.bcdDevice, d.location);
  if (verbose)
    for (const DeviceInfo& d : r.devices) {
      std::printf("  registry: class=%s entry=0x%llX speed=%d hub=%d%s\n", d.registryClass.c_str(),
                  static_cast<unsigned long long>(d.sessionId), int(d.speed), int(d.throughHub),
                  d.registryError.empty() ? "" : (" error=" + d.registryError).c_str());
      for (const std::string& p : d.usbParents) std::printf("  usb-parent: %s\n", p.c_str());
    }
  for (const std::string& f : r.findings) std::printf("finding: %s\n", f.c_str());
  if (r.before.have) std::printf("before: %s\n", describe(r.before).c_str());
  for (const SectionResult& s : r.sections) {
    const char* o = s.outcome == SectionResult::Outcome::Verified ? "verified"
                    : s.outcome == SectionResult::Outcome::SentUnconfirmable ? "sent, the unit cannot confirm it"
                    : s.outcome == SectionResult::Outcome::Failed ? "failed" : "not written";
    std::printf("section: %s %s -> %s%s%s\n", s.name.c_str(), s.file.c_str(), o, s.note.empty() ? "" : " | ", s.note.c_str());
  }
  if (r.after.have) std::printf("after: %s\n", describe(r.after).c_str());
  if (r.ok) {
    std::printf("result: %s\n", r.summary.c_str());
  } else {
    std::printf("STOPPED\n  what: %s\n  unit: %s\n  next: %s\n", r.stop.what.c_str(), r.stop.condition.c_str(),
                r.stop.next.c_str());
  }
}

}  // namespace

int main(int argc, char** argv) {
  Args a;
  std::string error;
  if (argc >= 2 && (!std::strcmp(argv[1], "--help") || !std::strcmp(argv[1], "-h") || !std::strcmp(argv[1], "help"))) {
    usage();
    return 0;
  }
  if (!parseArgs(argc, argv, a, error)) {
    std::printf("error: %s\n\n", error.c_str());
    usage();
    return 2;
  }
  static const char* const subs[] = {"observe", "read", "enter-leave", "arm-leave", "plan",
                                     "flash",   "update", "leave",     "start-image"};
  bool known = false;
  for (const char* s : subs) known = known || a.sub == s;
  if (!known) {
    std::printf("error: unknown subcommand %s\n\n", a.sub.c_str());
    usage();
    return 2;
  }

  // ---- everything that can be refused without touching anything ----
  if (a.transport != "sim" && a.transport != "real") return refuse("--transport sim or --transport real is required");
  if (a.transport == "real" && !a.approval)
    return refuse("--transport real needs --i-have-owner-approval; nothing was opened and nothing was sent");
  if (a.transport == "real" && !a.simConfig.empty()) return refuse("--sim-config is for --transport sim");
  if (a.images.empty()) {
    const char* env = std::getenv("SYMFW_IMAGES");
    if (env) a.images = env;
  }
  FlashRequest fq;
  if (a.sub == "flash") {
    if (!parseTarget(a.target, fq))
      return refuse("flash needs --target xmos:<symphony|standalone|hd|usbaudio|ethernet>, main, slot1 or slot2");
    fq.explicitImage = a.image;
    fq.recovery = a.recovery;
    fq.recoveryFromLog = a.recoveryFromLog;
    if (!a.recorded.empty() && !parseRecorded(a.recorded, fq))
      return refuse("--recorded needs type=<n>,rev=<n>,status=<hex>,version=<hex>");
    if (a.recovery && (a.image.empty() || (!fq.haveRecorded && a.recoveryFromLog.empty())))
      return refuse("--recovery needs --recorded or --recovery-from-log, and --image");
    if (a.recovery && fq.target != Target::Slot1 && fq.target != Target::Slot2)
      return refuse("--recovery applies to slot1 and slot2 only");
    if (!a.dryRun) {
      if (a.confirmTarget != a.target)
        return refuse("flash writes to the unit: repeat the target with --confirm-target " + a.target);
      if ((fq.target == Target::Slot1 || fq.target == Target::Slot2) && !a.acceptOneWay)
        return refuse("a module write is one-way (the present image cannot be read out or put back): add --accept-one-way-write");
    }
  }
  if (a.sub == "update" && !a.dryRun && !a.confirmUpdate) return refuse("update writes to the unit: add --confirm-update");
  if (a.sub == "start-image") {
    if (a.id < 1 || a.id > 4) return refuse("start-image needs --id 1..4");
    if (!a.dryRun && !a.confirmStart) return refuse("start-image changes the unit's restore id: add --confirm-start-image");
  }

  // ---- log: its path is the first thing printed ----
  Log log;
  std::string logPath = a.log.empty() ? defaultLogPath(a.sub) : a.log;
  if (!log.open(logPath)) {
    std::printf("error: cannot create the log file %s; nothing was sent\n", logPath.c_str());
    return 2;
  }
  std::printf("log: %s\n", logPath.c_str());
  std::fflush(stdout);
  log.header("tool", kToolVersion);
  {
    std::string all;
    for (int i = 0; i < argc; i++) all += (i ? " " : "") + std::string(argv[i]);
    log.header("arguments", all);
    char stamp[40];
    std::time_t now = std::time(nullptr);
    std::tm tmv;
    localtime_r(&now, &tmv);
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S %z", &tmv);
    log.header("started", stamp);
  }
  log.header("transport", a.transport);
  log.header("images", a.images.empty() ? "(none given)" : a.images);
  log.header("dry-run", a.dryRun ? "yes" : "no");

  ImageStore images(a.images);

  // ---- dry run: nothing is opened, nothing is sent ----
  if (a.dryRun) {
    const ImageSpec* image = nullptr;
    uint32_t endId = 0;
    if (a.sub == "flash") {
      if (fq.target == Target::Xmos) image = findXmosImage(fq.xmosHeaderId);
      else if (!a.image.empty()) image = findImage(a.image);
      else image = fq.target == Target::MainFpga ? findFpgaImage("main_fpga", false) : findFpgaImage("ad16FPGA", false);
      if (!image) return refuse("the image named is not in the table of SPEC section C");
      endId = image->endId;
      if (fq.target != Target::Xmos && a.image.empty())
        std::printf("dry-run: the FPGA image is chosen from what the unit reports; block numbers below are for the "
                    "normal family (%u bytes)\n", image->size);
      if (!a.images.empty()) {
        const Bytes* b = nullptr;
        std::string e;
        if (!images.load(*image, b, e)) {
          log.line('E', 0, "image check failed: " + e);
          return refuse("image check failed: " + e);
        }
        std::printf("dry-run: %s passes sha256, size and structure checks\n", image->file);
      }
    }
    std::vector<std::string> lines = plannedRequests(a.sub == "leave" || a.sub == "start-image" ? "observe" : a.sub.c_str(),
                                                     fq.target, image, endId);
    if (a.sub == "leave") lines = {"FFFF:FFFE  00 09 01 00 00 00 00 00", "FFFF:FFFE  40 F2 00 00 00 00 00 00",
                                   "           wait 200 ms", "FFFF:FFFE  40 F0 00 00 00 00 00 00"};
    if (a.sub == "start-image")
      lines = {"0C60:<pid>  40 F1 00 00 00 00 00 00 (after the reads of B.2)", "FFFF:FFFE  00 09 01 00 00 00 00 00",
               "FFFF:FFFE  40 F3 " + hex8(uint8_t(a.id)) + " 00 00 00 00 00", "FFFF:FFFE  40 F2 00 00 00 00 00 00",
               "FFFF:FFFE  40 F0 00 00 00 00 00 00"};
    std::printf("dry-run: nothing is opened and nothing is sent. A clean run would send:\n");
    for (const std::string& l : lines) {
      std::printf("  %s\n", l.c_str());
      log.line('N', 0, "dry-run: " + l);
    }
    log.line('S', 0, "dry run finished; no request was sent");
    return 0;
  }

  // ---- transport ----
  std::unique_ptr<symsim::Unit> simUnit;
  std::unique_ptr<Transport> transport;
  if (a.transport == "sim") {
    SimSetup setup;
    std::string text;
    if (!a.simConfig.empty()) {
      std::ifstream f(a.simConfig);
      if (!f) return refuse("cannot read --sim-config " + a.simConfig);
      std::stringstream ss;
      ss << f.rdbuf();
      text = ss.str();
    }
    if (a.images.empty()) return refuse("--transport sim needs --images <dir> (or SYMFW_IMAGES) to build the simulated unit");
    if (!parseSimConfig(text, a.images, setup, error)) return refuse(error);
    simUnit.reset(new symsim::Unit(setup.unit));
    for (const symsim::FaultRule& f : setup.faults) simUnit->addFault(f);
    transport.reset(new SimTransport(*simUnit, setup.host));
    log.header("sim-config", a.simConfig.empty() ? "(defaults)" : a.simConfig);
  } else {
    transport = makeRealTransport();
    if (!transport) return refuse("this binary was built without the real transport (symfw-nohw); nothing was opened");
  }

  EngineOptions opt;
  opt.location = a.location;
  opt.tellUser = [](const std::string& m) {
    std::printf("ACTION NEEDED: %s\n", m.c_str());
    std::fflush(stdout);
  };
  opt.status = [](int percent, const std::string& text) {
    std::printf("%3d %%  %s\n", percent, text.c_str());
    std::fflush(stdout);
  };
  // SPEC D17.
  const bool sim = a.transport == "sim";
  opt.keepAwake = [sim](bool on) { return sim ? std::string() : hostKeepAwake(on); };
  opt.writeWindow = [sim](bool inside) -> std::string {
    if (inside) {
      gQuitRefused = 0;
      gInWriteWindow = 1;
      std::signal(SIGTSTP, SIG_IGN);
      if (sim)
        if (int sig = testSignal("window")) ::raise(sig);
      return "SIGINT, SIGTERM, SIGHUP and SIGQUIT are refused and SIGTSTP is ignored from here";
    }
    gInWriteWindow = 0;
    std::signal(SIGTSTP, SIG_DFL);
    int refused = gQuitRefused;
    gQuitRefused = 0;
    if (!refused) return "no request to quit arrived during the write";
    std::printf("A request to quit (%s) was refused while the image was being written. The write has ended; "
                "quitting is possible again.\n", signalName(refused));
    std::fflush(stdout);
    return std::string("a request to quit (") + signalName(refused) + ") arrived during the write and was refused";
  };
  installQuitHandling();
  if (sim)
    if (int sig = testSignal("start")) ::raise(sig);
  Engine engine(*transport, log, images, opt);

  FlowResult r;
  if (a.sub == "observe") r = engine.observe();
  else if (a.sub == "read") r = engine.read();
  else if (a.sub == "enter-leave") r = engine.enterLeave();
  else if (a.sub == "arm-leave") r = engine.armLeave();
  else if (a.sub == "plan") r = engine.plan(a.force);
  else if (a.sub == "flash") r = engine.flash(fq);
  else if (a.sub == "update") r = engine.update(a.force);
  else if (a.sub == "leave") r = engine.leave();
  else r = engine.startImage(a.id);

  printResult(r, a.verbose);
  if (simUnit && !a.simReport.empty()) {
    simUnit->advanceMs(15000);  // let a restart that is under way finish before describing the unit
    std::ofstream f(a.simReport);
    f << describeSimUnit(*simUnit);
  }
  return r.ok ? 0 : 1;
}
