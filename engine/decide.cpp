#include "decide.hpp"

#include <sstream>

#include "log.hpp"

namespace symfw {

std::string describe(const Reads& r) {
  if (!r.have) return "not read";
  std::ostringstream os;
  os << "pid " << hex16(r.pid) << ", xmos " << hex8(r.xmos[0]) << "." << hex8(r.xmos[1]) << "." << hex8(r.xmos[2])
     << ", main fpga " << hex8(r.mainFpga);
  for (int i = 0; i < 2; i++) {
    os << ", slot " << (i + 1) << ": board type " << int(r.boardType[i]);
    os << " rev " << (r.revRead[i] ? hex8(r.hwRev[i]) : std::string("not read"));
    os << " fpga " << (r.moduleRead[i] ? hex8(r.moduleFpga[i]) : std::string("not read"));
    os << " flash status " << (r.statusRead[i] ? hex8(r.status[i]) : std::string("not read"));
  }
  os << ", running image id " << (r.imageIdRead ? std::to_string(int(r.imageId)) : std::string("not read"));
  return os.str();
}

uint32_t imageIdOfPid(uint16_t pid) {
  switch (pid) {
    case 0x000D: return 1;
    case 0x000E: return 2;
    case 0x000F: return 3;
    case 0x0010: return 4;
  }
  return 0;
}
uint16_t pidOfImageId(uint32_t id) {
  switch (id) {
    case 1: return 0x000D;
    case 2: return 0x000E;
    case 3: return 0x000F;
    case 4: return 0x0010;
  }
  return 0;
}
const char* modeName(uint32_t id) {
  switch (id) {
    case 1: return "Symphony";
    case 2: return "Standalone";
    case 3: return "Pro Tools HD";
    case 4: return "USB Audio";
  }
  return "unknown";
}

// GUI:1320-1344, statement for statement.
bool canReportPageSize(const uint8_t v[3]) {
  bool pre = true;
  if (v[0] == 1) {
    if (v[1] == 6) {
      if (v[2] >= 0x43) pre = false;
    } else {
      if (v[2] > 6) pre = false;
    }
  } else {
    if (v[0] > 1) pre = false;
  }
  return !pre;
}

const char* toString(PageSize p) {
  switch (p) {
    case PageSize::P528: return "528";
    case PageSize::P512: return "512";
    case PageSize::Unknown: return "unknown";
  }
  return "?";
}
PageSize pageSizeFromStatus(uint8_t status) {
  if ((status & 0x3C) != 0x34) return PageSize::Unknown;
  return (status & 0x01) ? PageSize::P512 : PageSize::P528;
}
PageSize originalPageSizeFromStatus(uint8_t status) { return (status & 0x01) ? PageSize::P512 : PageSize::P528; }

bool boardInstalled(uint8_t t) { return t >= 2 && t <= 7; }

std::string moduleImageKey(uint8_t type, uint8_t rev) {
  switch (type) {
    case 3:  // Optical
    case 2:  // AnalogAES
      return rev == 7 ? "optionfpga_p2" : "optionfpga_p3";
    case 4: return "ad16FPGA";
    case 5: return "da16FPGA";
    case 6: return "adda16FPGA";
    case 7: return "optionfpga_analog_2x6";
  }
  return "";
}

const char* toString(Mark m) {
  switch (m) {
    case Mark::No: return "No";
    case Mark::Yes: return "Yes";
    case Mark::Unknown: return "Unknown";
    case Mark::NotApplicable: return "NA";
  }
  return "?";
}

bool Decision::anyYes() const {
  return xmos == Mark::Yes || main == Mark::Yes || module[0].mark == Mark::Yes || module[1].mark == Mark::Yes;
}

Decision decide(const Reads& r) {
  Decision d;
  d.canReport = canReportPageSize(r.xmos);

  for (int i = 0; i < 2; i++) {
    ModuleDecision& m = d.module[i];
    m.installed = boardInstalled(r.boardType[i]);
    m.pageSize = PageSize::Unknown;
    if (m.installed && d.canReport && r.statusRead[i]) m.pageSize = pageSizeFromStatus(r.status[i]);
  }

  // Safe rule, GUI:949-974.
  if (!d.canReport) {
    d.safe = true;
    d.safeReason = "the unit's XMOS version cannot report module flash page size";
  } else {
    for (int i = 0; i < 2 && !d.safe; i++) {
      const ModuleDecision& m = d.module[i];
      if (m.pageSize == PageSize::P512) {
        d.safe = true;
        d.safeReason = "slot " + std::to_string(i + 1) + " reports 512-byte flash pages";
      } else if (m.pageSize == PageSize::Unknown && m.installed) {
        d.safe = true;
        d.safeReason = "slot " + std::to_string(i + 1) + " has a board and its flash page size is unknown" +
                       (r.statusRead[i] ? " (status byte " + hex8(r.status[i]) + " is not a plausible status)"
                                        : std::string(" (status byte not read)"));
      }
    }
    if (!d.safe) d.safeReason = "every installed module reports 528-byte flash pages";
  }

  // XMOS: equality only (GUI:1348-1458).
  bool same = r.xmos[0] == 0x01 && r.xmos[1] == 0x06 && r.xmos[2] == 0x48;
  d.xmos = same ? Mark::No : Mark::Yes;
  d.xmosReason = "unit reports " + hex8(r.xmos[0]) + "." + hex8(r.xmos[1]) + "." + hex8(r.xmos[2]) +
                 (same ? ", equal to 1.6.48" : ", not equal to 1.6.48");

  d.mainImage = findFpgaImage("main_fpga", d.safe);
  if (!d.canReport) {
    // GUI:1429-1433: a unit that cannot report page size gets "TBD" and
    // eFPGANeedsUpdate_Unknown for the main FPGA; no comparison is made until
    // the XMOS images have been written and the versions are read again.
    d.main = Mark::Unknown;
    d.mainReason = "decided after the XMOS images are written (the unit cannot report page size yet; it reports " +
                   hex8(r.mainFpga) + " now)";
  } else {
    d.main = r.mainFpga == d.mainImage->version[0] ? Mark::No : Mark::Yes;
    d.mainReason = "unit reports " + hex8(r.mainFpga) + ", list value " + hex8(d.mainImage->version[0]) +
                   (d.safe ? " (Safe)" : "");
  }

  for (int i = 0; i < 2; i++) {
    ModuleDecision& m = d.module[i];
    if (!m.installed) {
      m.mark = Mark::NotApplicable;
      m.reason = "board type " + std::to_string(int(r.boardType[i])) + ": no module image";
      continue;
    }
    if (!r.revRead[i]) {
      m.mark = Mark::Unknown;
      m.reason = "hardware revision not read";
      continue;
    }
    m.key = moduleImageKey(r.boardType[i], r.hwRev[i]);
    m.image = findFpgaImage(m.key, d.safe);
    // GUI:1192-1224.
    if (d.canReport) {
      m.doNotForce = m.pageSize == PageSize::P512;
    } else if (r.moduleRead[i]) {
      if ((r.boardType[i] == 2 || r.boardType[i] == 3) && r.moduleFpga[i] == 0x31) m.doNotForce = true;
      if (r.boardType[i] == 6 && r.moduleFpga[i] == 0x08) m.doNotForce = true;
    }
    if (!d.canReport) {
      m.mark = Mark::Unknown;
      m.reason = "decided after the XMOS images are written (the unit cannot report page size yet)";
    } else if (!r.moduleRead[i]) {
      m.mark = Mark::Unknown;
      m.reason = "module FPGA version not read";
    } else {
      bool eq = r.moduleFpga[i] == m.image->version[0];
      m.mark = eq ? Mark::No : Mark::Yes;
      m.reason = "unit reports " + hex8(r.moduleFpga[i]) + ", list value " + hex8(m.image->version[0]) + " for " +
                 m.image->file;
    }
  }
  return d;
}

void applyForce(Decision& d) {
  d.xmos = Mark::Yes;
  d.xmosReason += "; Force Updates";
  d.main = Mark::Yes;
  d.mainReason += "; Force Updates";
  for (int i = 0; i < 2; i++) {
    ModuleDecision& m = d.module[i];
    if (m.doNotForce) {
      m.mark = Mark::No;
      m.reason += "; Force Updates: not forced (512-byte-page rule, GUI:1192-1224)";
    } else if (m.installed) {
      // GUI:1859-1864. The original marks "Yes" at once when the unit cannot
      // report page size; this engine decides those after the XMOS images
      // are written, from a fresh read, like every other Unknown.
      m.mark = Mark::Unknown;
      m.reason += "; Force Updates: re-evaluated after the XMOS and main FPGA sections";
    }
  }
}

Decision decideUpdateMode() {
  Decision d;
  d.xmos = Mark::Yes;
  d.xmosReason = "the unit is in update mode and has no readable version";
  d.main = Mark::Unknown;
  d.mainReason = "not readable in update mode; decided once the unit is back";
  for (int i = 0; i < 2; i++) {
    d.module[i].mark = Mark::Unknown;
    d.module[i].reason = "not readable in update mode; decided once the unit is back";
  }
  d.safeReason = "not decided in update mode";
  return d;
}

std::vector<XmosSection> xmosOrder(uint32_t running) {
  const ImageSpec* sym = findXmosImage(1);
  const ImageSpec* sa = findXmosImage(2);
  const ImageSpec* hd = findXmosImage(3);
  const ImageSpec* usb = findXmosImage(4);
  const ImageSpec* eth = findXmosImage(6);
  auto s = [](const ImageSpec* i) { return XmosSection{i, i->endId}; };
  switch (running) {
    case 2: return {s(sym), s(hd), s(usb), s(eth), s(sa)};
    case 3: return {s(sym), s(sa), s(usb), s(eth), s(hd)};
    case 4: return {s(sym), s(hd), s(sa), s(eth), s(usb)};
    default: return {s(hd), s(sa), s(usb), s(eth), s(sym)};
  }
}

std::string refuseXmosWrite(const ImageSpec* image, uint32_t endId, const Bytes& bytes) {
  if (!image || image->kind != ImageKind::Xmos) return "the file is not one of the five verified XMOS images";
  if (endId < 1 || endId > 4) return "the id for the end sequence must be 1 to 4";
  uint32_t header = xmosHeaderWord(bytes, 4);
  if (header != image->headerId) return "the image's header id is not the one in the table";
  if (image->headerId == 6) {
    if (endId != 1) return "the Ethernet test image's end sequence uses id 1";
  } else if (endId != header) {
    return "the id for the end sequence does not equal the image's header id";
  }
  return "";
}

std::string refuseMainWrite(const Reads& r, const ImageSpec* image) {
  if (!r.have) return "the unit's versions and board types were not read before the write";
  if (!image || image->kind != ImageKind::MainFpga) return "the file is not a main FPGA image";
  bool canReport = canReportPageSize(r.xmos);
  // GUI:1429-1433: on such a unit the original leaves the main FPGA undecided
  // until the XMOS images have been written; it is never written before.
  if (!canReport)
    return "the unit's XMOS version cannot report module flash page size, so the main FPGA is decided only after "
           "the XMOS images have been written (write those first)";
  for (int i = 0; i < 2; i++)
    if (canReport && boardInstalled(r.boardType[i]) && !r.statusRead[i])
      return "the Safe decision cannot be made: slot " + std::to_string(i + 1) + " flash status was not read";
  Decision d = decide(r);
  if (d.mainImage != image)
    return std::string("the rule gives ") + d.mainImage->file + " for this unit (" + d.safeReason + "), not " +
           image->file;
  return "";
}

std::string refuseModuleWrite(const Reads& r, int slot, const ImageSpec* image) {
  std::string name = "slot " + std::to_string(slot + 1);
  if (!r.have) return "the unit's versions and board types were not read before the write";
  if (!boardInstalled(r.boardType[slot]))
    return name + " reports board type " + std::to_string(int(r.boardType[slot])) +
           ", which has no module image (an empty slot is never written)";
  if (!image || image->kind != ImageKind::Module) return "the file is not a module FPGA image";
  if (r.mainFpga == 0x00 || r.mainFpga == 0xFF)
    return "the main FPGA version does not read back (" + hex8(r.mainFpga) +
           "); module sections must not run until it does";
  bool canReport = canReportPageSize(r.xmos);
  if (!r.revRead[slot] || !r.moduleRead[slot] || (canReport && !r.statusRead[slot]))
    return name + ": board type, hardware revision, FPGA version and flash status were not all recorded";
  if (canReport && pageSizeFromStatus(r.status[slot]) == PageSize::Unknown)
    return name + " flash status byte " + hex8(r.status[slot]) + " is not a plausible status";
  Decision d = decide(r);
  if (d.module[slot].image != image)
    return std::string("the rule gives ") + (d.module[slot].image ? d.module[slot].image->file : "no image") +
           " for " + name + " (" + d.safeReason + "), not " + image->file;
  return "";
}

}  // namespace symfw
