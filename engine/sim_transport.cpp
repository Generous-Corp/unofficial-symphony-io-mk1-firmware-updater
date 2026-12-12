#include "sim_transport.hpp"

#include <cstdlib>
#include <sstream>

#include "images.hpp"
#include "log.hpp"

namespace symfw {

using symsim::Unit;

SimTransport::SimTransport(Unit& unit, SimHost host) : unit_(unit), host_(std::move(host)) {}

uint64_t SimTransport::nowUs() { return unit_.nowUs(); }
void SimTransport::sleepMs(uint32_t ms) { unit_.advanceMs(ms); }

// One enumeration of the unit = one session: counted from the simulator's
// own event record.
uint64_t SimTransport::generation() {
  const std::vector<symsim::Event>& ev = unit_.events();
  for (; eventsScanned_ < ev.size(); eventsScanned_++)
    if (ev[eventsScanned_].kind == symsim::Event::Kind::Enumerate) generation_++;
  return generation_;
}

bool SimTransport::live() { return open_ && unit_.identity().present && generation() == handleGeneration_; }

std::vector<DeviceInfo> SimTransport::listDevices() {
  std::vector<DeviceInfo> out;
  symsim::Identity id = unit_.identity();
  if (id.present) {
    DeviceInfo d;
    d.vid = id.vid;
    d.pid = id.pid;
    d.bcdDevice = id.bcdDevice;
    d.location = id.location;
    d.sessionId = generation();
    d.productName = host_.productName;
    d.configDescriptor = id.configDescriptor;
    d.speed = host_.speed;
    d.throughHub = host_.throughHub;
    out.push_back(d);
  }
  for (const DeviceInfo& e : host_.extraDevices) out.push_back(e);
  return out;
}

Io SimTransport::open(const DeviceInfo& device) {
  symsim::Identity id = unit_.identity();
  if (!id.present || id.vid != device.vid || id.pid != device.pid || id.location != device.location ||
      generation() != device.sessionId)
    return Io::NoDevice;
  open_ = true;
  handleGeneration_ = device.sessionId;
  opens++;
  return Io::Ok;
}

void SimTransport::close() { open_ = false; }

Io SimTransport::handleIdentity(uint16_t& vid, uint16_t& pid) {
  if (!open_) return Io::NotOpen;
  if (!live()) return Io::NoDevice;
  symsim::Identity id = unit_.identity();
  vid = id.vid;
  pid = id.pid;
  return Io::Ok;
}

Transfer SimTransport::control(const Setup& s, const Bytes& out, uint32_t, uint32_t completionTimeoutMs) {
  Transfer t;
  if (!open_) {
    t.io = Io::NotOpen;
    return t;
  }
  if (!live()) {  // stale handle: nothing reaches the bus
    t.io = Io::NoDevice;
    return t;
  }
  symsim::Request rq;
  rq.bmRequestType = s.bmRequestType;
  rq.bRequest = s.bRequest;
  rq.wValue = s.wValue;
  rq.wIndex = s.wIndex;
  rq.wLength = s.wLength;
  rq.data = out;
  rq.timeoutMs = completionTimeoutMs;
  symsim::Reply rp = unit_.control(rq);
  switch (rp.result) {
    case symsim::Result::Ok: t.io = Io::Ok; break;
    case symsim::Result::Timeout: t.io = Io::Timeout; break;
    case symsim::Result::Stall: t.io = Io::Stall; break;
    case symsim::Result::NoDevice: t.io = Io::NoDevice; break;
    case symsim::Result::NotResponding: t.io = Io::NotResponding; break;
    case symsim::Result::TransferError: t.io = Io::TransferError; break;
  }
  t.data = rp.data;
  t.transferred = rp.bytesTransferred;
  t.durationUs = rp.elapsedUs;
  return t;
}

Transfer SimTransport::setConfiguration(uint8_t value) {
  Setup s;
  s.bmRequestType = 0x00;
  s.bRequest = 9;
  s.wValue = value;
  return control(s, {}, 5000, 5000);
}

Io SimTransport::reEnumerate() {
  if (!open_) return Io::NotOpen;
  if (!live()) return Io::NoDevice;
  unit_.hostReEnumerate();
  reEnumerations++;
  return Io::Ok;
}

// ------------------------------------------------------------ configuration

namespace {

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r");
  return s.substr(a, b - a + 1);
}
std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == sep) {
      out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  out.push_back(cur);
  return out;
}
bool number(const std::string& s, int base, unsigned long& out) {
  if (s.empty()) return false;
  char* end = nullptr;
  out = std::strtoul(s.c_str(), &end, base);
  return *end == 0;
}

bool boardOf(const std::string& name, symsim::BoardType& out) {
  static const struct {
    const char* n;
    symsim::BoardType t;
  } table[] = {{"micpre8", symsim::BoardType::MicPre8},   {"analogaes", symsim::BoardType::AnalogAES},
               {"optical", symsim::BoardType::Optical},   {"ad16", symsim::BoardType::AD16},
               {"da16", symsim::BoardType::DA16},         {"adda16", symsim::BoardType::ADDA16},
               {"2x6", symsim::BoardType::TwoBySix}};
  for (const auto& e : table)
    if (name == e.n) {
      out = e.t;
      return true;
    }
  return false;
}

bool shipped(const std::string& dir, const std::string& file, Bytes& out, std::string& error) {
  const ImageSpec* spec = findImage(file);
  if (!spec) {
    error = file + " is not an image of SPEC section C";
    return false;
  }
  if (!readFile(dir + "/" + file, out) || out.empty()) {
    error = "image file not found: " + dir + "/" + file;
    return false;
  }
  return true;
}

// image: file name | blank | synthetic:<version hex>
bool fpgaImage(const std::string& what, const std::string& dir, symsim::FpgaKind kind, size_t length, uint32_t seed,
               symsim::UnitConfig& unit, Bytes& out, std::string& error) {
  if (what == "blank") {
    out.clear();
    return true;
  }
  if (what.rfind("synthetic:", 0) == 0) {
    unsigned long v = 0;
    if (!number(what.substr(10), 16, v) || v > 0xFF) {
      error = "bad synthetic version: " + what;
      return false;
    }
    out = symsim::makeFpgaImage(length, seed ^ uint32_t(v << 8));
    unit.registry.addFpga(out, kind, uint8_t(v), "synthetic image, version " + hex8(uint8_t(v)));
    return true;
  }
  return shipped(dir, what, out, error);
}

}  // namespace

bool parseSimConfig(const std::string& text, const std::string& dir, SimSetup& out, std::string& error) {
  symsim::UnitConfig& u = out.unit;
  std::string running = "symphony", xmos = "shipped", mainImg = "shipped";
  std::string slot[2] = {"none", "none"};
  long restore = -1;
  std::istringstream is(text);
  std::string line;
  int lineNo = 0;
  auto bad = [&](const std::string& why) {
    error = "sim-config line " + std::to_string(lineNo) + ": " + why;
    return false;
  };
  while (std::getline(is, line)) {
    lineNo++;
    size_t hash = line.find('#');
    if (hash != std::string::npos) line.erase(hash);
    line = trim(line);
    if (line.empty()) continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) return bad("expected key = value");
    std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
    unsigned long n = 0;
    auto flag = [&](bool& target) {
      if (value != "0" && value != "1") return false;
      target = value == "1";
      return true;
    };
    if (key == "running") running = value;
    else if (key == "restore") {
      if (!number(value, 10, n) || n > 4) return bad("restore must be 0..4");
      restore = long(n);
    } else if (key == "xmos") xmos = value;
    else if (key == "main") mainImg = value;
    else if (key == "slot1") slot[0] = value;
    else if (key == "slot2") slot[1] = value;
    else if (key == "slot1.page512") { if (!flag(u.slot[0].flash.page512)) return bad("0 or 1"); }
    else if (key == "slot2.page512") { if (!flag(u.slot[1].flash.page512)) return bad("0 or 1"); }
    else if (key == "slot1.flash_present") { if (!flag(u.slot[0].flash.present)) return bad("0 or 1"); }
    else if (key == "slot2.flash_present") { if (!flag(u.slot[1].flash.present)) return bad("0 or 1"); }
    else if (key == "main.flash_present") { if (!flag(u.mainFpga.present)) return bad("0 or 1"); }
    else if (key == "main.block_erase_us" || key == "slot1.block_erase_us" || key == "slot2.block_erase_us") {
      if (!number(value, 10, n)) return bad("number expected");
      (key[0] == 'm' ? u.mainFpga : key[4] == '1' ? u.slot[0].flash : u.slot[1].flash).blockEraseUs = uint32_t(n);
    } else if (key == "location" || key == "update_location") {
      if (!number(value, 16, n)) return bad("hex number expected");
      (key == "location" ? u.location : u.updateModeLocation) = uint32_t(n);
    } else if (key == "holder") {
      out.host.holders.push_back({value, "sim-config"});
    } else if (key == "hub") {
      if (value == "yes") out.host.throughHub = Tri::Yes;
      else if (value == "no") out.host.throughHub = Tri::No;
      else if (value == "unknown") out.host.throughHub = Tri::Unknown;
      else return bad("hub must be yes, no or unknown");
    } else if (key == "speed") {
      if (value == "high") out.host.speed = Speed::High;
      else if (value == "full") out.host.speed = Speed::Full;
      else if (value == "unknown") out.host.speed = Speed::Unknown;
      else return bad("speed must be high, full or unknown");
    } else if (key == "extra_device") {
      std::vector<std::string> p = split(value, ':');
      unsigned long v[4];
      if (p.size() != 4) return bad("extra_device = vid:pid:bcd:location");
      for (int i = 0; i < 4; i++)
        if (!number(p[size_t(i)], 16, v[i])) return bad("hex numbers expected");
      DeviceInfo d;
      d.vid = uint16_t(v[0]);
      d.pid = uint16_t(v[1]);
      d.bcdDevice = uint16_t(v[2]);
      d.location = uint32_t(v[3]);
      d.sessionId = 1000000 + out.host.extraDevices.size();
      d.productName = "extra device";
      d.speed = Speed::High;
      d.throughHub = Tri::No;
      out.host.extraDevices.push_back(d);
    } else if (key == "fault") {
      symsim::FaultRule f;
      bool haveAction = false;
      std::istringstream fs(value);
      std::string tok;
      while (fs >> tok) {
        size_t e = tok.find('=');
        if (e == std::string::npos) return bad("fault: expected name=value");
        std::string k = tok.substr(0, e), v = tok.substr(e + 1);
        if (k == "mode") {
          if (v == "app") f.mode = symsim::Mode::App;
          else if (v == "update") f.mode = symsim::Mode::Update;
          else return bad("fault mode must be app or update");
        } else if (k == "action") {
          haveAction = true;
          if (v == "fail") f.action = symsim::FaultRule::Action::Fail;
          else if (v == "timeout") f.action = symsim::FaultRule::Action::Timeout;
          else if (v == "stall") f.action = symsim::FaultRule::Action::Stall;
          else if (v == "vanish") f.action = symsim::FaultRule::Action::Vanish;
          else return bad("fault action must be fail, timeout, stall or vanish");
        } else {
          int base = (k == "type" || k == "request") ? 16 : 10;
          if (!number(v, base, n)) return bad("fault: bad number for " + k);
          if (k == "type") f.bmRequestType = uint8_t(n);
          else if (k == "request") f.bRequest = uint8_t(n);
          else if (k == "value") f.wValue = uint16_t(n);
          else if (k == "index") f.wIndex = uint16_t(n);
          else if (k == "nth") f.nth = n;
          else if (k == "count") f.count = n;
          else if (k == "executes") f.deviceExecutes = n != 0;
          else return bad("fault: unknown field " + k);
        }
      }
      if (!haveAction) return bad("fault needs action=");
      f.label = "sim-config: " + value;
      out.faults.push_back(f);
    } else if (key == "assume.enter_status_completes") {
      if (!flag(u.assume.enterUpdateStatusCompletes)) return bad("0 or 1");
    } else if (key == "assume.first_enumeration_clears_dfu") {
      if (!flag(u.assume.firstEnumerationResetClearsDfuActive)) return bad("0 or 1");
    } else if (key == "timing.reenumerate_resets" || key == "timing.reenumerate_reset_delay_ms") {
      if (!number(value, 10, n)) return bad("number expected");
      (key == "timing.reenumerate_resets" ? u.timing.hostReEnumerateResets : u.timing.hostReEnumerateResetDelayMs) = uint32_t(n);
    } else {
      return bad("unknown key " + key);
    }
  }
  lineNo = 0;

  uint32_t runId = 0;
  if (running == "symphony") runId = 1;
  else if (running == "standalone") runId = 2;
  else if (running == "hd") runId = 3;
  else if (running == "usbaudio") runId = 4;
  else if (running != "update") return bad("running must be symphony, standalone, hd, usbaudio or update");
  u.bootSelector = runId;
  u.restoreId = restore >= 0 ? uint32_t(restore) : (runId ? runId : 1);

  if (xmos == "shipped") {
    for (const char* f : {"SymphonyIOUpgrade.bin", "SymphonyIOStandaloneUpgrade.bin", "SymphonyIOHDUpgrade.bin",
                          "SymphonyIOUSBAudioUpgrade.bin", "EthernetFunctionalTestUpgrade.bin"}) {
      Bytes b;
      if (!shipped(dir, f, b, error)) return false;
      u.xmosImages.push_back(b);
    }
  } else if (xmos.rfind("old:", 0) == 0) {
    std::vector<std::string> p = split(xmos.substr(4), '.');
    unsigned long v[3];
    if (p.size() != 3) return bad("xmos = old:<maj>.<min>.<build hex>");
    for (int i = 0; i < 3; i++)
      if (!number(p[size_t(i)], 16, v[i]) || v[i] > 0xFF) return bad("bad xmos version");
    for (uint32_t id = 1; id <= 4; id++) {
      Bytes img = symsim::makeXmosImage(id, 118000 + id * 1280, 0x45000 + id + uint32_t(v[2] << 8));
      symsim::XmosImageInfo info;
      for (int i = 0; i < 3; i++) info.version[i] = uint8_t(v[i]);
      info.name = "synthetic mode image " + std::to_string(id);
      u.registry.addXmos(img, info);
      u.xmosImages.push_back(img);
    }
  } else if (xmos != "none") {
    return bad("xmos must be shipped, old:<version> or none");
  }

  std::string m = mainImg == "shipped" ? "symphonyiomainfpga.bin" : mainImg == "safe" ? "SafeFPGAsymphonyiomainfpga.bin" : mainImg;
  if (!fpgaImage(m, dir, symsim::FpgaKind::Main, 594450, 0x3A1, u, u.mainFpga.image, error)) return false;
  for (int i = 0; i < 2; i++) {
    if (slot[i] == "none") continue;
    std::vector<std::string> p = split(slot[i], ':');
    if (p.size() == 4 && p[2] == "synthetic") {  // board:rev:synthetic:<v>
      p[2] += ":" + p[3];
      p.pop_back();
    }
    unsigned long rev = 0;
    if (p.size() != 3 || !boardOf(p[0], u.slot[i].type) || !number(p[1], 10, rev) || rev > 7)
      return bad("slot" + std::to_string(i + 1) + " = none | <board>:<rev>:<image>");
    u.slot[i].hardwareRev = uint8_t(rev);
    if (!fpgaImage(p[2], dir, symsim::FpgaKind::Module, 341618, 0x5107 + uint32_t(i), u, u.slot[i].flash.image, error)) return false;
  }
  return true;
}

std::string describeSimUnit(const Unit& unit) {
  std::ostringstream os;
  symsim::Identity id = unit.identity();
  os << "mode: " << symsim::toString(unit.mode()) << "\n";
  os << "present: " << (id.present ? 1 : 0) << "\n";
  os << "vid: " << hex16(id.vid) << "\npid: " << hex16(id.pid) << "\nbcdDevice: " << hex16(id.bcdDevice) << "\n";
  os << "requests: " << unit.trace().size() << "\n";
  os << "boot_selector: " << unit.bootFlash().bootSelector() << "\nrestore_id: " << unit.bootFlash().restoreId() << "\n";
  os << "xmos_sector_erases: " << unit.bootFlash().sectorErases << "\nxmos_page_programs: " << unit.bootFlash().pagePrograms << "\n";
  os << "factory_intact: " << (unit.bootFlash().factoryIntact() ? 1 : 0) << "\n";
  const symsim::FlashId ids[3] = {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga};
  const char* names[3] = {"main", "slot1", "slot2"};
  for (int i = 0; i < 3; i++) {
    const symsim::At45& f = unit.fpgaFlash(ids[i]);
    os << names[i] << "_block_erases: " << f.blockErases << "\n" << names[i] << "_page_programs: " << f.pagePrograms << "\n";
  }
  if (unit.mode() == symsim::Mode::App) {
    symsim::AppState a = unit.app();
    os << "xmos_version: " << hex8(a.version[0]) << "." << hex8(a.version[1]) << "." << hex8(a.version[2]) << "\n";
    os << "main_fpga_version: " << hex8(a.mainFpgaVersion) << "\n";
    os << "slot1_fpga_version: " << hex8(a.moduleVersion[0]) << "\nslot2_fpga_version: " << hex8(a.moduleVersion[1]) << "\n";
    os << "image_id: " << a.imageId << "\n";
  }
  return os.str();
}

}  // namespace symfw
