#include "flows.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace symref {

using namespace symsim;

namespace {
const char* kVolumeDir = "/Volumes/Symphony 5.4 C/SymphonyIO Firmware Updater.app/Contents/Resources";
const char* kSourceDir =
    "/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/Software/Tools/"
    "FirmwareUpdateGUI/Updater Bin Files";
const char* kSourcePlist =
    "/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/Software/Tools/"
    "FirmwareUpdateGUI/UpdateVersionsList.plist";

bool exists(const std::string& p) {
  struct stat st;
  return ::stat(p.c_str(), &st) == 0;
}
Bytes readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return {};
  return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
Bytes need(const std::string& name) {
  Bytes b = shippedFile(name);
  if (b.empty()) throw std::runtime_error("image file not found: " + name);
  return b;
}
}  // namespace

std::string resourceDir() {
  const char* env = std::getenv("SYMFW_IMAGE_DIR");
  if (env && *env) return exists(std::string(env) + "/SymphonyIOUpgrade.bin") ? env : "";
  if (exists(std::string(kVolumeDir) + "/SymphonyIOUpgrade.bin")) return kVolumeDir;
  if (exists(std::string(kSourceDir) + "/SymphonyIOUpgrade.bin")) return kSourceDir;
  return "";
}

std::string versionsListPath() {
  std::string p = resourceDir() + "/UpdateVersionsList.plist";
  if (exists(p)) return p;
  return exists(kSourcePlist) ? kSourcePlist : "";
}

std::map<std::string, std::string> loadUpdatesList(const std::string& path) {
  std::map<std::string, std::string> out;
  Bytes raw = readFile(path);
  if (raw.empty()) return out;
  CFDataRef data = CFDataCreate(kCFAllocatorDefault, raw.data(), CFIndex(raw.size()));
  CFPropertyListRef plist =
      CFPropertyListCreateWithData(kCFAllocatorDefault, data, kCFPropertyListImmutable, nullptr, nullptr);
  CFRelease(data);
  if (!plist) return out;
  if (CFGetTypeID(plist) == CFDictionaryGetTypeID()) {
    CFDictionaryRef d = CFDictionaryRef(plist);
    CFIndex n = CFDictionaryGetCount(d);
    std::vector<const void*> keys{}, values{};
    keys.resize(size_t(n));
    values.resize(size_t(n));
    CFDictionaryGetKeysAndValues(d, keys.data(), values.data());
    for (CFIndex i = 0; i < n; i++) {
      if (CFGetTypeID(values[size_t(i)]) != CFStringGetTypeID()) continue;  // FuncTestUpdateList is a dict
      char k[256] = {0}, v[256] = {0};
      CFStringGetCString(CFStringRef(keys[size_t(i)]), k, sizeof k, kCFStringEncodingUTF8);
      CFStringGetCString(CFStringRef(values[size_t(i)]), v, sizeof v, kCFStringEncodingUTF8);
      out[k] = v;
    }
  }
  CFRelease(plist);
  return out;
}

Bytes shippedFile(const std::string& name) {
  std::string dir = resourceDir();
  if (dir.empty()) return {};
  return readFile(dir + "/" + name);
}

std::vector<std::string> flowNames() {
  return {"update-secondary", "force-symphony", "force-standalone", "force-hd", "force-usbaudio",
          "everything",       "update-mode-start"};
}

// A unit whose every image is the one this updater carries: the five XMOS
// images at 1.6.48, main FPGA 73, slot 1 an 8x8 AES/analog board (FPGA 33,
// hardware revision 3 -> optionfpga_p3), slot 2 an AD16 (FPGA F).
static UnitConfig upToDateUnit(uint32_t runningImageId) {
  UnitConfig c;
  c.xmosImages = {need("SymphonyIOUpgrade.bin"), need("SymphonyIOStandaloneUpgrade.bin"),
                  need("SymphonyIOHDUpgrade.bin"), need("SymphonyIOUSBAudioUpgrade.bin"),
                  need("EthernetFunctionalTestUpgrade.bin")};
  c.bootSelector = runningImageId;
  c.restoreId = runningImageId ? runningImageId : 1;
  c.mainFpga.image = need("symphonyiomainfpga.bin");
  c.slot[0].type = BoardType::AnalogAES;
  c.slot[0].hardwareRev = 3;
  c.slot[0].flash.image = need("optionfpga_p3.bin");
  c.slot[1].type = BoardType::AD16;
  c.slot[1].hardwareRev = 1;
  c.slot[1].flash.image = need("optionfpga_ad16.bin");
  return c;
}

FlowSpec makeFlow(const std::string& name) {
  FlowSpec f;
  f.name = name;
  if (name == "update-secondary") {
    f.description = "The owner's unit (SPEC F): Symphony mode, XMOS 1.6.48, main FPGA 73, slot 1 FPGA 33, "
                    "slot 2 AD16 at FPGA version 6. Plain Update: only the secondary module is written.";
    f.unit = upToDateUnit(1);
    Bytes old = makeFpgaImage(341618, 0x0A16D006);
    f.unit.registry.addFpga(old, FpgaKind::Module, 0x06, "synthetic AD16 module image, version 6");
    f.unit.slot[1].flash.image = old;
    return f;
  }
  struct ModeName {
    const char* flow;
    uint32_t id;
    const char* text;
  };
  const ModeName modes[] = {{"force-symphony", 1, "Symphony"},
                            {"force-standalone", 2, "Standalone"},
                            {"force-hd", 3, "Pro Tools HD"},
                            {"force-usbaudio", 4, "USB Audio"}};
  for (const ModeName& m : modes) {
    if (name == m.flow) {
      f.description = std::string("An up-to-date unit running its ") + m.text +
                      " image. Force Updates: five XMOS images in the order for that mode, then the "
                      "main FPGA; the modules are re-read and left alone.";
      f.unit = upToDateUnit(m.id);
      f.script.force = true;
      return f;
    }
  }
  if (name == "everything") {
    f.description = "A unit needing everything: four mode images at 1.6.45 and no Ethernet image, main "
                    "FPGA 72, slot 1 Optical board revision 7 at FPGA 32, slot 2 a 2x6 at FPGA 5. Plain "
                    "Update writes five XMOS images, the main FPGA and both modules.";
    UnitConfig c;
    for (uint32_t id = 1; id <= 4; id++) {
      Bytes img = makeXmosImage(id, 118000 + id * 1280, 0x45000 + id);
      XmosImageInfo info;
      info.version[0] = 1;
      info.version[1] = 6;
      info.version[2] = 0x45;
      info.name = "synthetic mode image " + std::to_string(id) + ", 1.6.45";
      c.registry.addXmos(img, info);
      c.xmosImages.push_back(img);
    }
    c.bootSelector = 1;
    c.restoreId = 1;
    Bytes main = makeFpgaImage(594450, 0x72);
    c.registry.addFpga(main, FpgaKind::Main, 0x72, "synthetic main FPGA image, version 72");
    c.mainFpga.image = main;
    Bytes s1 = makeFpgaImage(341618, 0x32);
    c.registry.addFpga(s1, FpgaKind::Module, 0x32, "synthetic optical module image, version 32");
    c.slot[0].type = BoardType::Optical;
    c.slot[0].hardwareRev = 7;
    c.slot[0].flash.image = s1;
    Bytes s2 = makeFpgaImage(341618, 0x2605);
    c.registry.addFpga(s2, FpgaKind::Module, 0x05, "synthetic 2x6 module image, version 5");
    c.slot[1].type = BoardType::TwoBySix;
    c.slot[1].hardwareRev = 1;
    c.slot[1].flash.image = s2;
    f.unit = c;
    return f;
  }
  if (name == "update-mode-start") {
    f.description = "A unit that is in update mode when the updater starts (boot selector 0), all its "
                    "images otherwise current. Update writes the five XMOS images in the Symphony order; "
                    "the FPGA versions are read once the unit is back.";
    f.unit = upToDateUnit(0);
    return f;
  }
  throw std::runtime_error("unknown flow: " + name);
}

FlashSnapshot snapshot(const Unit& unit) {
  FlashSnapshot s;
  s.boot = unit.bootFlash().mem;
  const FlashId ids[3] = {FlashId::MainFpga, FlashId::Slot1Fpga, FlashId::Slot2Fpga};
  for (int i = 0; i < 3; i++) s.fpga[i] = unit.fpgaFlash(ids[i]).linear(0, At45::kPages * 528);
  return s;
}

FlowRun runFlow(const FlowSpec& spec, const ShimConfig& shim, unsigned maxTicks) {
  FlowRun r;
  r.spec = spec;
  r.shim = shim;
  std::string dir = resourceDir();
  if (dir.empty()) throw std::runtime_error("Apogee's image folder was not found");
  std::map<std::string, std::string> list = loadUpdatesList(versionsListPath());
  if (list.empty()) throw std::runtime_error("UpdateVersionsList.plist could not be read");
  r.unit.reset(new Unit(spec.unit));
  r.before = snapshot(*r.unit);
  for (const symsim::FaultRule& f : spec.faults) r.unit->addFault(f);
  clearCalls();
  attach(*r.unit, shim);
  {
    OriginalDelegate d(*r.unit, dir, list, spec.script);
    r.outcome = d.run(maxTicks);
    r.failedMessage = d.failedMessage();
    r.sections = d.sections();
    r.alerts = d.alerts();
    r.status = d.status();
    r.fields = d.fields();
    r.notExecuted = d.notExecuted();
    r.ticks = d.ticks();
    r.mainThreadCallsDuringWorker = d.mainThreadCallsDuringWorker();
    r.progressPercent = d.progressPercent();
    std::ostringstream os;
    os << "flow: " << spec.name << "\n" << spec.description << "\n";
    os << "shim: interface objects " << (shim.interfaceObjects == InterfaceObjects::Present ? "present" : "absent")
       << ", stale handles " << (shim.staleHandle == StaleHandle::NoDevice ? "return no-device" : "act on the port")
       << "\n";
    d.dump(os);
    // Let the unit finish whatever restart is under way before it is described.
    r.unit->advanceMs(15000);
    Identity id = r.unit->identity();
    char b[160];
    std::snprintf(b, sizeof b, "-- unit 15 s after the app exited --\n  %s, %04X:%04X bcdDevice %04X\n",
                  toString(r.unit->mode()), id.vid, id.pid, id.bcdDevice);
    os << b;
    r.summary = os.str();
  }
  detach();
  r.calls = calls();
  r.after = snapshot(*r.unit);
  return r;
}

std::vector<const Call*> requestsOf(const std::vector<Call>& calls, size_t first, size_t end) {
  std::vector<const Call*> out;
  for (size_t i = first; i < calls.size() && i < end; i++)
    if (calls[i].isRequest) out.push_back(&calls[i]);
  return out;
}

bool writeTraces(const FlowRun& run, const std::string& dir, const std::string& stem) {
  std::ofstream rq(dir + "/" + stem + ".requests");
  std::ofstream cl(dir + "/" + stem + ".calls");
  std::ofstream sm(dir + "/" + stem + ".summary");
  if (!rq || !cl || !sm) return false;
  for (const Call& c : run.calls) {
    if (c.isRequest) rq << requestLine(c) << "\n";
    cl << callLine(c) << "\n";
  }
  sm << run.summary;
  return bool(rq) && bool(cl) && bool(sm);
}

}  // namespace symref
