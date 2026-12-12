// Simulated Symphony I/O mk1. See sim.hpp and MODEL.md.
//
// Citations: BL = og_source/symphonymk1/ext/SymphonyIO/Software/XMOS/DFU/src,
// APP = .../Software/XMOS/SymphonyIO/src. Functions below that carry the name
// of a firmware function follow that function statement by statement.
#include "sim.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace symsim {

const char* toString(Result r) {
  switch (r) {
    case Result::Ok: return "ok";
    case Result::Timeout: return "timeout";
    case Result::Stall: return "stall";
    case Result::NoDevice: return "no-device";
    case Result::NotResponding: return "not-responding";
    case Result::TransferError: return "transfer-error";
  }
  return "?";
}
const char* toString(Mode m) {
  switch (m) {
    case Mode::Off: return "off";
    case Mode::Booting: return "booting";
    case Mode::App: return "app";
    case Mode::Update: return "update";
  }
  return "?";
}
const char* toString(FlashId f) {
  switch (f) {
    case FlashId::Xmos: return "xmos";
    case FlashId::MainFpga: return "main-fpga";
    case FlashId::Slot1Fpga: return "slot1-fpga";
    case FlashId::Slot2Fpga: return "slot2-fpga";
  }
  return "?";
}
const char* toString(Event::Kind k) {
  switch (k) {
    case Event::Kind::PowerOn: return "power-on";
    case Event::Kind::PowerOff: return "power-off";
    case Event::Kind::Reset: return "chip-reset";
    case Event::Kind::Disconnect: return "disconnect";
    case Event::Kind::Enumerate: return "enumerate";
    case Event::Kind::BusReset: return "bus-reset";
    case Event::Kind::Hang: return "hang";
    case Event::Kind::Wedge: return "wedge";
    case Event::Kind::DeferredRequest: return "deferred-request";
  }
  return "?";
}

Request makeOut(uint8_t bm, uint8_t req, uint16_t wValue, uint16_t wIndex, Bytes data,
                uint32_t timeoutMs) {
  Request r;
  r.bmRequestType = bm;
  r.bRequest = req;
  r.wValue = wValue;
  r.wIndex = wIndex;
  r.wLength = uint16_t(data.size());
  r.data = std::move(data);
  r.timeoutMs = timeoutMs;
  return r;
}
Request makeIn(uint8_t bm, uint8_t req, uint16_t wValue, uint16_t wIndex, uint16_t wLength,
               uint32_t timeoutMs) {
  Request r;
  r.bmRequestType = bm;
  r.bRequest = req;
  r.wValue = wValue;
  r.wIndex = wIndex;
  r.wLength = wLength;
  r.timeoutMs = timeoutMs;
  return r;
}

namespace {
// FLASH_ID_* of BL XMOS/SymphonyIOFlash/SymphonyIOFPGAFlash.xh:14-20
enum { kFpgaMain = 0, kFpgaIo1 = 1, kFpgaIo2 = 2, kFpgaNone = 3 };
// BL XMOS/USB/DFU/dfu.h:22-41 (bLength is 12 in source for an 18-byte array)
const uint8_t kBlDeviceDescriptor[18] = {12, 1, 0, 1, 0xfe, 1, 0, 64, 0xFF, 0xFF,
                                         0xFE, 0xFF, 0x08, 0x00, 1, 2, 0, 1};
// BL dfu.h:43-75; equals the bytes measured on hardware 2026-12-11 (SPEC B.1 row 3)
const uint8_t kBlConfigDescriptor[25] = {0x09, 0x02, 0x19, 0x00, 1,    0x01, 0x00, 0xC0, 0x32,
                                         0x09, 0x04, 0x00, 0x01, 0x00, 0xFE, 0x01, 0x00, 0x00,
                                         0x07, 0x21, 0x07, 0xFA, 0x00, 0x40, 0x00};
// BL dfu.h:77-91
const uint8_t kBlDevQual[10] = {10, 6, 0x00, 0x02, 0xFE, 0x01, 0x00, 64, 0x01, 0x00};
// BL XMOS/USB/endpoint0.xc:72-96
const uint8_t kBlOtherSpeed[18] = {0x09, 7, 0x12, 0x00, 0x01, 0x00, 0x00, 0xC0, 0x32,
                                   0x09, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
const uint64_t kTicks50ms = 50000;    // 5,000,000 ticks of 10 ns
const uint64_t kTicks250ms = 250000;  // 25,000,000 ticks
const uint32_t kDfuResetTimeoutTicks = 250000000;  // BL dfu.xc:24
uint32_t roundUp256(uint32_t n) { return (n + 255) & ~255u; }
std::string hex(uint32_t v) {
  char b[16];
  std::snprintf(b, sizeof b, "0x%X", v);
  return b;
}
}  // namespace

struct Outcome {
  enum Kind { None, Ack, Data } kind = None;
  Bytes data;
  uint64_t beforeUs = 0;  // device work before the data/status stage
  uint64_t afterUs = 0;   // EP0 thread busy after it
};

struct Unit::Impl {
  UnitConfig cfg;
  uint64_t now = 0;
  BootFlash boot;
  At45 fpga[3];
  bool fpgaPresent[3] = {true, true, true};
  uint32_t fpgaBlockEraseUs[3] = {0, 0, 0}, fpgaPageProgramUs[3] = {0, 0, 0};

  bool powered = false;
  Mode mode = Mode::Off;
  bool attached = false;    // firmware up and on the bus
  bool hostHidden = false;  // host is re-enumerating the port
  Identity ident;
  uint64_t holdUntil = 0;
  uint64_t epoch = 0;       // bumped at every chip reset / power off

  struct Sched {
    uint64_t t, order;
    std::function<void()> fn;
  };
  std::vector<Sched> sched;
  uint64_t schedOrder = 0;

  // ---- bootloader RAM ----
  BootloaderState bl;
  uint32_t dfuTimerStart = 0;       // DFUTimerStart, ticks
  uint8_t dfuBuf[68];               // data_buffer of DFUDeviceRequests, dfu.xc:408
  uint8_t xmosPage[256];            // current_flash_page_data, flash_interface.c:29
  int xmosSubIdx = 0;               // current_flash_subpage_index
  int pagesWritten = 0;
  uint8_t fpgaPage[528];            // fpga_flash_interface.c:26
  int fpgaSub = 0;                  // current_flash_subpage_address
  int fpgaAddr = 0;                 // current_flash_address
  uint64_t ep0BusyUntil = 0;
  uint64_t flashUs = 0;             // FPGA flash time of the command in progress
  uint64_t bootSettingSectorWrites = 0;

  // ---- application RAM ----
  AppState app;
  uint8_t ep0buf[128];              // data_buffer of SymphonyIORequests
  uint8_t moduleHwRev[2] = {0, 0};

  std::vector<FaultRule> faults;
  std::vector<TraceEntry> trace;
  std::vector<Event> events;
  TraceEntry* cur = nullptr;

  // ------------------------------------------------------------ plumbing
  void fx(const std::string& s) {
    if (cur) cur->effects.push_back(s);
  }
  void event(Event::Kind k, const std::string& note = "") {
    Event e;
    e.timeUs = now;
    e.kind = k;
    e.vid = ident.vid;
    e.pid = ident.pid;
    e.bcdDevice = ident.bcdDevice;
    e.location = ident.location;
    e.note = note;
    events.push_back(e);
  }
  bool visible() const { return attached && !hostHidden; }
  void at(uint64_t t, std::function<void()> fn) { sched.push_back({t, schedOrder++, std::move(fn)}); }
  void advanceTo(uint64_t to) {
    for (;;) {
      size_t best = sched.size();
      for (size_t i = 0; i < sched.size(); i++)
        if (sched[i].t <= to &&
            (best == sched.size() || sched[i].t < sched[best].t ||
             (sched[i].t == sched[best].t && sched[i].order < sched[best].order)))
          best = i;
      if (best == sched.size()) break;
      Sched s = std::move(sched[best]);
      sched.erase(sched.begin() + long(best));
      if (s.t > now) now = s.t;
      s.fn();
    }
    if (to > now) now = to;
  }
  At45* activeChip() {
    int id = bl.activeFpgaFlashId;
    if (id < 0 || id > 2 || !fpgaPresent[id]) return nullptr;
    return &fpga[id];
  }

  // ------------------------------------------------------- power and reset
  void detach(const char* why) {
    bool was = visible();
    attached = false;
    if (was) event(Event::Kind::Disconnect, why);
    ident.present = false;
  }
  void powerOff() {
    if (!powered) return;
    epoch++;
    detach("power off");
    powered = false;
    mode = Mode::Off;
    ident = Identity();
    event(Event::Kind::PowerOff);
  }
  void powerOn() {
    if (powered) return;
    powered = true;
    event(Event::Kind::PowerOn);
    chipReset("power on");
  }
  // The XMOS chip resets (power on, or the PLL register rewrite of
  // flash_cmd_reboot: BL flash_interface.c:509-515, APP flash_interface.c:329-335).
  void chipReset(const std::string& why) {
    epoch++;
    detach("chip reset");
    ident = Identity();
    mode = Mode::Booting;
    event(Event::Kind::Reset, why);
    boot.resetRam();
    bl = BootloaderState();
    bl.upgradeImageSize = 1024 * 256;  // MAX_UPGRADE_IMAGE_SIZE, BL flash_interface.c:10,31
    bl.currentFpgaFlash = kFpgaMain;   // zero-initialised static, FlashCommandHandler.c:34
    bl.activeFpgaFlashId = kFpgaNone;  // SymphonyIOFPGAFlash.xc:44
    bl.vendorStackWord = cfg.assume.vendorStackWord;
    app = AppState();
    std::memset(dfuBuf, 0, sizeof dfuBuf);
    std::memset(xmosPage, 0, sizeof xmosPage);
    std::memset(fpgaPage, 0, sizeof fpgaPage);
    std::memset(ep0buf, 0, sizeof ep0buf);
    xmosSubIdx = pagesWritten = fpgaSub = fpgaAddr = 0;
    dfuTimerStart = 0;
    ep0BusyUntil = 0;
    BootImageInfo sel = boot.loaderSelect();  // BL loader.c:10-32
    uint64_t e = epoch;
    if (sel.factory) {
      bootloaderStart();
      at(now + uint64_t(cfg.timing.resetToEnumerateUpdateMs) * 1000, [this, e] {
        if (e != epoch) return;
        mode = Mode::Update;
        ident.mode = Mode::Update;
        ident.vid = 0xFFFF;
        ident.pid = 0xFFFE;
        ident.bcdDevice = 0x0008;  // BL SymphonyIOBootloaderVersionInfo.h:7-9, dfu.h:19-20
        ident.location = cfg.updateModeLocation ? cfg.updateModeLocation : cfg.location;
        ident.deviceDescriptor.assign(kBlDeviceDescriptor, kBlDeviceDescriptor + 18);
        ident.configDescriptor.assign(kBlConfigDescriptor, kBlConfigDescriptor + 25);
        holdUntil = now + uint64_t(cfg.timing.updateFirstRequestHoldMs) * 1000;
        attach();
        if (cfg.assume.firstEnumerationResetClearsDfuActive) deviceBusReset("first enumeration");
      });
    } else {
      at(now + uint64_t(cfg.timing.resetToEnumerateAppMs) * 1000, [this, e, sel] {
        if (e != epoch) return;
        appStart(sel);
        holdUntil = now + uint64_t(cfg.timing.appFirstRequestHoldMs) * 1000;
        attach();
      });
    }
  }
  void attach() {
    attached = true;
    ident.present = !hostHidden;
    if (!hostHidden) event(Event::Kind::Enumerate);
  }

  // ---------------------------------------------- bootloader: XMOS flash
  // BL XMOS/Core0/SymphonyIOCore0.xc:71-91: flash_cmd_enable_ports
  void blEnablePorts() {
    if (!bl.bootFlashConnected) {
      boot.connected = true;
      bl.bootFlashConnected = true;
    }
  }
  // BL SymphonyIOCore0.xc:100-114
  void blDisablePorts() {
    if (bl.bootFlashConnected) {
      boot.connected = false;
      bl.bootFlashConnected = false;
    }
  }
  // BL flash_interface.c:54-90
  int checkBootConfig(unsigned address, uint32_t& identifier) {
    boot.fl_readDataPage(0, xmosPage);
    std::memcpy(&identifier, xmosPage + address, 4);
    BootImageInfo b;
    boot.fl_getFactoryImage(b);
    if (identifier) {
      while (boot.fl_getNextBootImage(b) == 0)
        if (boot.fl_getImageVersion(b) == identifier) return 1;
      return 0;
    }
    return 1;
  }
  // BL flash_interface.c:94-113
  void setBootConfig(uint32_t identifier) {
    std::memcpy(xmosPage, &identifier, 4);
    boot.fl_eraseDataSector(0);
    boot.fl_writeDataPage(0, xmosPage);
    bootSettingSectorWrites++;
    fx("boot selector <- " + hex(identifier));
  }
  // BL flash_interface.c:127-150
  int flashCmdRestoreBootConfig() {
    uint32_t identifier = 0;
    int retval = 0;
    if (!bl.flashDeviceOpen) blEnablePorts();
    if (checkBootConfig(4, identifier)) {
      setBootConfig(identifier);
      retval = 1;
    } else {
      fx("restore id " + hex(identifier) + " names no image: boot selector unchanged");
    }
    return retval;
  }
  // BL flash_interface.c:154-198
  int flashCmdSetRevertConfig(uint32_t identifier) {
    if (!bl.flashDeviceOpen) blEnablePorts();
    boot.fl_readDataPage(0, xmosPage);
    std::memcpy(xmosPage + 4, &identifier, 4);
    boot.fl_eraseDataSector(0);
    boot.fl_writeDataPage(0, xmosPage);
    bootSettingSectorWrites++;
    fx("restore id <- " + hex(identifier));
    if (!bl.flashDeviceOpen) blDisablePorts();
    return 1;
  }
  // BL flash_interface.c:200-234
  void flashCmdInit() {
    uint32_t identifier = 0;
    if (!bl.flashDeviceOpen) {
      blEnablePorts();
      bl.flashDeviceOpen = true;
      if (!checkBootConfig(0, identifier)) setBootConfig(0);
    }
    boot.protectionOff = true;  // fl_setProtection(0), :220
    bl.protectionOff = true;
    fx("xmos flash initialised, write protection off");
  }
  // BL flash_interface.c:371-400 (loop bound is a count, not an end index)
  void deleteImage(const BootImageInfo& image) {
    uint32_t sectorSize = boot.fl_getSectorSize(0);
    uint32_t sectorCount = image.size / sectorSize;
    if (image.size % sectorSize) sectorCount++;
    for (uint32_t i = image.startAddress / sectorSize; i < sectorCount; i++) boot.fl_eraseSector(i);
  }
  static uint32_t sectorCountForSize(uint32_t n) { return n / 4096 + ((n % 4096) ? 1 : 0); }
  // BL flash_interface.c:422-445 (unsigned arithmetic as in source)
  static bool isSpaceAvailable(const BootImageInfo& first, const BootImageInfo& next, uint32_t fit) {
    uint32_t toFit = sectorCountForSize(fit);
    uint32_t cand = sectorCountForSize(first.startAddress + first.size);
    uint32_t nextStart = sectorCountForSize(next.startAddress);
    return toFit <= uint32_t(nextStart - cand);
  }
  // BL flash_interface.c:447-507
  void flashCmdEraseAll(uint32_t id) {
    if (int32_t(id) == 0) {
      fx("xmos erase: id 0, nothing erased, no image add started");
      return;
    }
    BootImageInfo image, last;
    if (boot.fl_getFactoryImage(image) != 0) {
      fx("xmos erase: flash not connected, nothing done");
      return;
    }
    while (boot.fl_getNextBootImage(image) == 0) {
      uint32_t v = boot.fl_getImageVersion(image);
      if (v == id || v == kFillerImageVersion) {
        boot.fl_deleteImage(image);
        if (v != kFillerImageVersion) deleteImage(image);
        fx("xmos erase: deleted image id " + hex(v) + " at " + hex(image.startAddress));
      }
    }
    if (boot.fl_getFactoryImage(image) != 0) return;
    last = image;
    while (boot.fl_getNextBootImage(image) == 0) {
      if (isSpaceAvailable(last, image, bl.upgradeImageSize)) break;
      last = image;
    }
    int result = boot.fl_startImageAdd(last, bl.upgradeImageSize);
    fx("xmos image add after " + hex(last.startAddress) + "+" + hex(last.size) + " size " +
       hex(bl.upgradeImageSize) + (result < 0 ? " FAILED (ignored by firmware)" : ""));
  }
  // BL flash_interface.c:299-331
  void flashCmdWritePage(uint32_t flag) {
    switch (flag) {
      case 0: pagesWritten = 0; break;
      case 1: break;
      case 2: {
        boot.fl_endWriteImage();
        BootImageInfo image;
        boot.fl_getFactoryImage(image);
        boot.fl_getNextBootImage(image);  // "sanity check", result ignored
        fx("xmos image closed after " + std::to_string(pagesWritten) + " pages");
        break;
      }
      default: break;
    }
    xmosSubIdx = 0;
  }
  // BL flash_interface.c:343-368
  void flashCmdWritePageData(const uint8_t* data) {
    if (xmosSubIdx >= 4) return;
    std::memcpy(xmosPage + xmosSubIdx * 64, data, 64);
    xmosSubIdx++;
    if (xmosSubIdx == 4) {
      boot.fl_writeImagePage(xmosPage);
      pagesWritten++;
    }
  }
  // BL flash_interface.c:517-614
  void flashCmdFinalizeBootPartition() {
    if (!bl.flashDeviceOpen) blEnablePorts();
    BootImageInfo info, last;
    if (boot.fl_getFactoryImage(info) != 0) return;
    last = info;
    while (boot.fl_getNextBootImage(info) == 0) last = info;
    uint32_t fillerSize = boot.fl_getBootPartitionSize() - (last.startAddress + last.size);
    if (fillerSize > 0x20000) {
      fillerSize -= 0x10000 + (fillerSize % 0x10000);
      Bytes header = buildFillerImageHeader(fillerSize);
      std::memcpy(xmosPage, header.data(), 256);  // built in current_flash_page_data, :562
      int r = boot.fl_startImageAdd(last, fillerSize);
      if (r == 0) {
        if (boot.fl_writeImagePage(xmosPage) == 0) boot.fl_endWriteImage();
        fx("filler image of " + hex(fillerSize) + " bytes created");
      } else {
        fx("filler image add failed (ignored by firmware)");
      }
    } else {
      fx("no filler image: free space " + hex(fillerSize) + " is not above 0x20000");
    }
  }

  // ---------------------------------------------- bootloader: FPGA flash
  // BL SymphonyIOFPGAFlash.xc:129-139 with SPIFlash.xc:141-168: the ready
  // poll has no exit while bit 7 of the status byte stays clear.
  bool fpgaWaitReady() {
    At45* chip = activeChip();
    if (chip) return true;
    if (cfg.assume.absentFlashMisoHigh) return true;
    hang("FPGA flash ready-poll never completes: no chip answers on the selected chip select");
    return false;
  }
  void hang(const std::string& why) {
    if (bl.hung) return;
    bl.hung = true;
    fx("EP0 thread hangs: " + why);
    event(Event::Kind::Hang, why);
  }
  // BL SymphonyIOFPGAFlash.xc:54-69
  int fpgaGetSectors() const { return bl.activeFpgaFlashId <= kFpgaIo2 ? 128 : 0; }
  // BL fpga_flash_interface.c:46-57 and SPIFlash.xc:67-83
  void fpgaEraseAll() {
    int n = fpgaGetSectors();
    int done = 0;
    for (int i = 0; i < n; i++) {
      if (At45* chip = activeChip()) {
        chip->blockErase(uint32_t(i) << 13);
        flashUs += fpgaBlockEraseUs[bl.activeFpgaFlashId];
        done++;
      }
      if (!fpgaWaitReady()) break;
    }
    fx("fpga erase: " + std::to_string(done) + " of " + std::to_string(n) +
       " block erases on chip select " + std::to_string(bl.activeFpgaFlashId));
  }
  // BL SymphonyIOFPGAFlash.xc:144-151, SPIFlash.xc:234-258, :318-328
  void fpgaWritePage(uint32_t address, const uint8_t* buf) {
    uint32_t pageNum = address / 528;
    uint32_t off = address - pageNum * 528;
    uint32_t a = (pageNum << 10) | (off & 0x3F);
    if (At45* chip = activeChip()) {
      chip->programThroughBuffer(a & 0xFFFFFF, buf, 528);
      flashUs += fpgaPageProgramUs[bl.activeFpgaFlashId];
    }
    fpgaWaitReady();
  }
  // BL SPIFlash.xc:260-282
  void fpgaReadPage(uint32_t address, uint8_t* buf) {
    uint32_t pageNum = address / 528;
    uint32_t a = (pageNum << 10) | ((address - pageNum * 528) & 0x3F);
    if (At45* chip = activeChip()) chip->read(a & 0xFFFFFF, buf, 528);
    else std::memset(buf, cfg.assume.absentFlashMisoHigh ? 0xFF : 0x00, 528);
  }
  // BL fpga_flash_interface.c:71-107
  void fpgaCmdWritePage(uint32_t flag) {
    switch (flag) {
      case 0:
        pagesWritten = 0;
        fpgaAddr = 0;
        fpgaSub = 0;
        break;
      case 1: break;
      case 2: {
        if (fpgaSub == 0) break;
        std::memset(fpgaPage + fpgaSub, 0xFF, size_t(528 - fpgaSub));
        fpgaWritePage(uint32_t(fpgaAddr), fpgaPage);
        fx("fpga terminate: last page padded with 0xFF from offset " + std::to_string(fpgaSub));
        break;
      }
      default: break;
    }
  }
  // BL fpga_flash_interface.c:110-157
  void fpgaCmdWritePageData(const uint8_t* data) {
    if (bl.hung) return;
    if (fpgaSub >= 528) return;
    if (fpgaSub < 528 - 64) {
      std::memcpy(fpgaPage + fpgaSub, data, 64);
      fpgaSub += 64;
    } else {
      int thisSize = 528 - fpgaSub;
      int remainder = 64 - thisSize;
      std::memcpy(fpgaPage + fpgaSub, data, size_t(thisSize));
      fpgaWritePage(uint32_t(fpgaAddr), fpgaPage);
      fpgaSub = 0;
      fpgaAddr += 528;
      std::memcpy(fpgaPage, data + thisSize, size_t(remainder));
      fpgaSub = remainder;
    }
  }
  // BL fpga_flash_interface.c:170-207
  void fpgaCmdReadPageData(uint8_t* data) {
    if (fpgaAddr == 0) {
      fpgaReadPage(0, fpgaPage);
      fpgaAddr += 528;
    }
    if (fpgaSub < 528 - 64) {
      std::memcpy(data, fpgaPage + fpgaSub, 64);  // offset never advanced: same 64 bytes again
    } else {
      int thisSize = 528 - fpgaSub;
      int remainder = 64 - thisSize;
      std::memcpy(data, fpgaPage + fpgaSub, size_t(thisSize));
      fpgaSub = 0;
      fpgaAddr += 528;
      fpgaReadPage(uint32_t(fpgaAddr), fpgaPage);
      std::memcpy(data + thisSize, fpgaPage, size_t(remainder));
      fpgaSub += remainder;
    }
  }

  // ----------------------------- bootloader: flash handler (FlashCommandHandler.c)
  bool xmosSelected() const { return bl.selectedFlash == FlashId::Xmos; }
  // BL FlashCommandHandler.c:111-114 -> flash_cmd_init / SymphonyIOFPGAFlashInit
  void flashHandlerInit() {
    if (xmosSelected()) {
      flashCmdInit();
    } else {
      // BL SymphonyIOFPGAFlash.xc:71-113; return value discarded at dfu.xc:33
      bl.progEnLow = true;
      bl.activeFpgaFlashId = bl.currentFpgaFlash;
      bool idOk = activeChip() != nullptr;
      fx(std::string("fpga flash initialised on chip select ") + std::to_string(bl.activeFpgaFlashId) +
         (idOk ? ", id 1F2701" : ", id check FAILED (ignored by firmware)"));
    }
  }
  void handlerEraseAll(uint32_t id) {
    if (xmosSelected()) flashCmdEraseAll(id);
    else fpgaEraseAll();  // id ignored, fpga_flash_interface.c:46
  }
  void handlerWritePage(uint32_t flag) {
    if (xmosSelected()) flashCmdWritePage(flag);
    else fpgaCmdWritePage(flag);
  }
  void handlerWritePageData(const uint8_t* d) {
    if (xmosSelected()) flashCmdWritePageData(d);
    else fpgaCmdWritePageData(d);
  }
  // BL FlashCommandHandler.c:58-90
  void flashHandlerSetId(FlashId id) {
    switch (id) {
      case FlashId::MainFpga: bl.currentFpgaFlash = kFpgaMain; break;
      case FlashId::Slot1Fpga: bl.currentFpgaFlash = kFpgaIo1; break;
      case FlashId::Slot2Fpga: bl.currentFpgaFlash = kFpgaIo2; break;
      case FlashId::Xmos: bl.currentFpgaFlash = kFpgaNone; break;
    }
    bl.selectedFlash = id;
  }

  // ------------------------------------------------ bootloader: start
  // BL SymphonyIOCore0.xc:159-207: FlashInit() then Endpoint0()
  void bootloaderStart() {
    bl.progEnLow = false;  // XCore0FPGAFlashInit, :116-127
    flashCmdRestoreBootConfig();
    boot.takeElapsedUs();
  }

  // ------------------------------------------------ bootloader: DFU (dfu.xc)
  uint32_t ticksNow() const { return uint32_t(now * 100); }
  // dfu.xc:28-40
  void dfuDetach() {
    if (bl.dfuState == kAppIdle) {
      bl.dfuState = kAppDetach;
      flashHandlerInit();
      dfuTimerStart = ticksNow();
    } else {
      bl.dfuState = kDfuError;
    }
  }
  // dfu.xc:42-155
  void dfuDnload(unsigned requestLen, unsigned blockNum, const uint8_t* requestData) {
    bool fromDfuIdle = false;
    switch (bl.dfuState) {
      case kDfuIdle:
      case kDnloadIdle: break;
      default:
        bl.dfuState = kDfuError;
        fx("DNLOAD outside dfuIDLE/dnload-idle: state <- ERROR, data dropped");
        return;
    }
    if (bl.dfuState == kDfuIdle && requestLen == 0) {
      bl.dfuState = kDfuError;
      return;
    } else if (bl.dfuState == kDfuIdle) {
      fromDfuIdle = true;
    }
    if (requestLen == 0) {
      if (bl.subPagesLeft) {
        uint8_t pad[64] = {0};
        if (bl.subPagesLeft > 4) {
          // unsigned underflow of subPagesLeft (dfu.xc:149): the loop at :83 runs ~2^32 times
          runawayPad();
          return;
        }
        for (unsigned i = 0; i < bl.subPagesLeft; i++) handlerWritePageData(pad);
        fx("zero-length block: " + std::to_string(bl.subPagesLeft) + " pad block(s) of 0x00");
      }
      handlerWritePage(2);
      bl.dfuState = kManifestSync;
    } else {
      if (fromDfuIdle) {
        uint32_t w3 = xmosHeaderWord(requestData, 3), w4 = xmosHeaderWord(requestData, 4);
        bl.upgradeImageSize = w3;  // flash_handler_set_image_size, dfu.xc:126
        fx("first block: id " + hex(w4) + ", announced size " + hex(w3));
        handlerEraseAll(w4);       // dfu.xc:123,129
        flashUs += kTicks250ms;    // dfu.xc:130-131
        if (bl.hung) return;
      }
      if (!(blockNum % 4)) {
        handlerWritePage(fromDfuIdle ? 0 : 1);
        bl.subPagesLeft = 4;
      }
      handlerWritePageData(requestData);  // always 64 bytes, dfu.xc:143-148
      bl.subPagesLeft--;
      bl.dfuState = kDnloadSync;
    }
  }
  // The pad loop of dfu.xc:83-86 with subPagesLeft near 2^32. XMOS flash: the
  // first calls complete the open page, the rest return at once
  // (flash_interface.c:351-353); the loop still runs for minutes. FPGA flash:
  // every call appends, the page address wraps and every page is rewritten
  // with zeros. Both are modelled as "EP0 thread never returns".
  void runawayPad() {
    if (xmosSelected()) {
      uint8_t pad[64] = {0};
      for (int i = 0; i < 4; i++) flashCmdWritePageData(pad);
    } else {
      if (At45* chip = activeChip()) {
        uint8_t zero[528] = {0};
        for (size_t p = 0; p < At45::kPages; p++) chip->programThroughBuffer(uint32_t(p) << 10, zero, 528);
      }
    }
    hang("zero-length block with subPagesLeft underflowed: about 2^32 pad blocks are written");
  }
  // dfu.xc:158-216. Returns the number of bytes for the data stage.
  int dfuUpload(unsigned requestLen, uint8_t* requestData) {
    bool firstRead = false;
    switch (bl.dfuState) {
      case kDfuIdle:
      case kUploadIdle: break;
      default: bl.dfuState = kDfuError; return 0;
    }
    if (bl.dfuState == kDfuIdle && requestLen == 0) {
      bl.dfuState = kDfuError;
      return 0;
    } else if (bl.dfuState == kDfuIdle) {
      firstRead = true;
      bl.subPagesLeft = 0;
    }
    if (!bl.subPagesLeft) {
      uint32_t word = !firstRead;
      if (xmosSelected()) {
        word = 1;  // flash_cmd_read_page: upgrade_image_valid is never set, flash_interface.c:245-249
      } else {     // fpga_flash_cmd_read_page, fpga_flash_interface.c:159-168
        if (word == 0) {
          fpgaAddr = 0;
          fpgaSub = 0;
        }
        word = 0;
      }
      bl.subPagesLeft = 4;
      if (word == 1) {
        bl.subPagesLeft = 0;
        bl.dfuState = kDfuIdle;
        fx("UPLOAD on xmos flash: nothing to read");
        return 0;
      }
    }
    if (xmosSelected()) {  // flash_cmd_read_page_data, flash_interface.c:262-269
      if (xmosSubIdx >= 0 && xmosSubIdx < 4) std::memcpy(requestData, xmosPage + xmosSubIdx * 64, 64);
      xmosSubIdx++;
    } else {
      fpgaCmdReadPageData(requestData);
    }
    bl.subPagesLeft--;
    bl.dfuState = kUploadIdle;
    return 64;
  }
  // dfu.xc:218-248
  int dfuGetStatus(uint8_t* requestData) {
    std::memset(requestData, 0, 4);  // word 0 = timeout << 8 | DFU_status, both always 0
    switch (bl.dfuState) {
      case kManifest:
      case kManifestWaitReset: bl.dfuState = kDfuError; break;
      case kDnloadSync: bl.dfuState = kDnloadIdle; break;
      case kManifestSync: bl.dfuState = kDfuIdle; break;
      default: break;
    }
    uint32_t st = uint32_t(bl.dfuState);
    std::memcpy(requestData + 4, &st, 4);
    return 6;
  }
  // dfu.xc:287-325
  int dfuReportResetState() {
    switch (bl.dfuState) {
      case kAppDetach:
      case kDfuIdle:
        bl.dfuState = kDfuIdle;
        if (uint32_t(ticksNow() - dfuTimerStart) > kDfuResetTimeoutTicks) {
          bl.dfuState = kAppIdle;
          return 0;
        }
        return 1;
      case kAppIdle: case kDnloadSync: case kDnloadBusy: case kDnloadIdle: case kManifestSync:
      case kManifest: case kManifestWaitReset: case kUploadIdle: case kDfuError:
        return 0;
      default:
        bl.dfuState = kDfuError;
        return 1;
    }
  }
  // BL endpoint0.xc:184-209
  void deviceBusReset(const std::string& note) {
    event(Event::Kind::BusReset, note);
    if (mode != Mode::Update || bl.hung) return;
    uint64_t base = std::max(now, ep0BusyUntil);
    if (dfuReportResetState()) {
      if (!bl.dfuModeActive) {
        bl.dfuModeActive = true;
        ep0BusyUntil = base + kTicks50ms;
      }
    } else if (bl.dfuModeActive) {
      bl.dfuModeActive = false;
      ep0BusyUntil = base + kTicks50ms;
    }
  }
  // dfu.xc:404-482
  Outcome dfuDeviceRequests(const Request& rq, int altInterface) {
    Outcome o;
    bool in = (rq.bmRequestType & 0x80) != 0;
    if (cfg.assume.shortBlockTail == Assumptions::StaleTail::Zero) std::memset(dfuBuf, 0, 68);
    if (cfg.assume.shortBlockTail == Assumptions::StaleTail::Marker)
      std::memset(dfuBuf, cfg.assume.staleMarker, 68);
    if (!in && rq.wLength) {  // one data packet, at most 64 bytes, :410-414
      size_t n = std::min<size_t>(std::min<size_t>(rq.wLength, rq.data.size()), 64);
      std::memcpy(dfuBuf, rq.data.data(), n);
    }
    int returnLen = 0;
    flashUs = 0;
    if (!altInterface) {
      switch (rq.bRequest) {
        case 0: dfuDetach(); break;
        case 1: dfuDnload(rq.wLength, rq.wValue, dfuBuf); break;
        case 2: returnLen = dfuUpload(rq.wLength, dfuBuf); break;
        case 3: returnLen = dfuGetStatus(dfuBuf); break;
        case 4: bl.dfuState = (bl.dfuState == kDfuError) ? kDfuIdle : kDfuError; break;  // :250-261
        case 5: {  // :263-278
          uint32_t st = uint32_t(bl.dfuState);
          std::memcpy(dfuBuf, &st, 4);
          if (bl.dfuState == kDnloadBusy || bl.dfuState == kManifest || bl.dfuState == kManifestWaitReset)
            bl.dfuState = kDfuError;
          returnLen = 1;
          break;
        }
        case 6: bl.dfuState = kDfuIdle; break;  // :280-284
        default: break;
      }
    } else {
      switch (rq.bRequest) {  // :453-470: only these three, without the 50 ms wait
        case 0xF0: chipReset("class request 0xF0 on a non-zero alternate setting"); return o;
        case 0xF1: xmosDfuRevertFactory(); break;
        case 0xF2: flashCmdRestoreBootConfig(); break;
        default: fx("alternate setting " + std::to_string(altInterface) + ": request acknowledged and dropped"); break;
      }
    }
    o.beforeUs = flashUs + boot.takeElapsedUs();
    if (bl.hung) return o;  // never reaches the data/status stage
    if (in && rq.wLength != 0) {
      o.kind = Outcome::Data;
      size_t n = std::min<size_t>(size_t(returnLen), rq.wLength);
      o.data.assign(dfuBuf, dfuBuf + n);
    } else {
      o.kind = Outcome::Ack;
    }
    return o;
  }
  // dfu.xc:337-348. The id word is an uninitialised local: assumption A-F1-ID.
  void xmosDfuRevertFactory() {
    uint32_t id = bl.vendorStackWord;
    fx("REVERTFACTORY: erase on " + std::string(toString(bl.selectedFlash)) +
       " flash with uninitialised id " + hex(id));
    handlerEraseAll(id);
    flashUs += kTicks250ms;
  }
  // BL endpoint0.xc:122-156 and VendorSpecifics.xc:9-41
  Outcome vendorSpecificRequests(const Request& rq) {
    Outcome o;
    bool in = (rq.bmRequestType & 0x80) != 0;
    if (in && rq.wLength != 0) {
      o.kind = Outcome::Data;
      o.data.assign(rq.wLength, 0);  // zero-filled data_buffer[16], :126,138-141
    } else {
      o.kind = Outcome::Ack;
    }
    flashUs = 0;
    switch (rq.bRequest) {
      case 0xF0: {
        uint64_t e = epoch;
        fx("RESETDEVICE: chip reset 50 ms after the reply");
        at(now + cfg.timing.controlTransferUs + kTicks50ms, [this, e] {
          if (e == epoch) chipReset("bootloader vendor request 0xF0");
        });
        break;
      }
      case 0xF1: xmosDfuRevertFactory(); break;
      case 0xF2: flashCmdRestoreBootConfig(); break;
      case 0xF3:
        flashCmdSetRevertConfig(rq.wValue);
        if (cfg.assume.revertFactoryReusesSetRevertSlot) bl.vendorStackWord = rq.wValue;
        break;
      case 0xF4: {  // dfu.xc:367-390
        FlashId id = FlashId::Xmos;
        if (rq.wValue == 2) id = FlashId::Slot1Fpga;
        else if (rq.wValue == 3) id = FlashId::Slot2Fpga;
        else if (rq.wValue == 1) id = FlashId::MainFpga;
        flashHandlerSetId(id);
        fx(std::string("image type <- ") + toString(id) +
           (bl.dfuState != kAppIdle ? " (after DETACH: nothing is initialised for it)" : ""));
        break;
      }
      case 0xF5: flashCmdFinalizeBootPartition(); break;
      default: fx("unknown vendor request: acknowledged, ignored"); break;
    }
    o.afterUs = kTicks50ms + flashUs + boot.takeElapsedUs();
    return o;
  }
  // XUD_DoEnumReqs.xc:37-177 then endpoint0.xc:215-415
  Outcome bootloaderRequest(const Request& rq) {
    Outcome o;
    unsigned key = unsigned(rq.bmRequestType & 0x1F) | (unsigned((rq.bmRequestType >> 5) & 3) << 5);
    auto data = [&](const uint8_t* p, size_t n) {
      o.kind = Outcome::Data;
      o.data.assign(p, p + std::min<size_t>(n, rq.wLength));
    };
    if (key == 0x00 && rq.bRequest == 6) {
      switch (rq.wValue & 0xff00) {
        case 0x0100: data(kBlDeviceDescriptor, 18); return o;
        case 0x0200: data(kBlConfigDescriptor, 25); return o;
        case 0x0600: data(kBlDevQual, 10); return o;
        case 0x0700: data(kBlOtherSpeed, 18); return o;
        case 0x0300: {
          unsigned id = rq.wValue & 0xff;
          if (rq.wValue == 0x03ee) id = 2;
          uint8_t buf[40] = {0};
          if (id == 0) {  // "Langids" overwritten with 09 04 00, endpoint0.xc:24-29,167
            const uint8_t d[4] = {4, 3, 0x09, 0x04};
            data(d, 4);
          } else if (id <= 2) {
            const char* s = "Unknown";  // endpoint0.xc:49-53
            buf[0] = 16;
            buf[1] = 3;
            for (int i = 0; i < 7; i++) buf[2 + 2 * i] = uint8_t(s[i]);
            data(buf, 16);
          } else {
            fx("string index beyond the table: not modelled, no reply");
          }
          return o;
        }
        default: break;
      }
    }
    switch (key) {
      case 0x01:
        if (rq.bRequest == 11) {  // SET_INTERFACE, endpoint0.xc:222-230
          if (rq.wIndex < 6) bl.interfaceAlt[rq.wIndex] = rq.wValue;
          fx("interfaceAlt[" + std::to_string(rq.wIndex) + "] <- " + std::to_string(rq.wValue));
          o.kind = Outcome::Ack;
        } else if (rq.bRequest == 10) {
          uint8_t b = rq.wIndex < 6 ? uint8_t(bl.interfaceAlt[rq.wIndex]) : 0;
          data(&b, 1);
        }
        break;
      case 0x00:
        if (rq.bRequest == 5 || rq.bRequest == 9) {
          if (rq.bRequest == 9) bl.config = rq.wValue;
          o.kind = Outcome::Ack;
        } else if (rq.bRequest == 8) {
          uint8_t b = uint8_t(bl.config);
          o.kind = Outcome::Data;
          o.data.assign(1, b);
        } else if (rq.bRequest == 0) {
          const uint8_t b[2] = {1, 0};
          data(b, 2);
        }
        break;
      case 0x02:
        if ((rq.bRequest == 1 && rq.wValue == 0) || rq.bRequest == 3) {
          o.kind = Outcome::Ack;
        } else if (rq.bRequest == 0) {
          const uint8_t b[2] = {0, 0};
          data(b, 2);
        }
        break;
      case 0x21: {  // endpoint0.xc:388-399
        unsigned dfuIf = bl.dfuModeActive ? 0 : 5;
        if (rq.wIndex == dfuIf) return dfuDeviceRequests(rq, bl.interfaceAlt[rq.wIndex]);
        fx("class request on wIndex " + std::to_string(rq.wIndex) + " while DFU_IF is " +
           std::to_string(dfuIf) + ": not dispatched, no reply");
        break;
      }
      case 0x40: return vendorSpecificRequests(rq);  // endpoint0.xc:401-405
      default: fx("unrecognised request type: no data or status stage"); break;
    }
    return o;
  }

  // ------------------------------------------------------- application
  static uint16_t pidForImage(uint32_t id, uint16_t ethPid) {
    switch (id) {
      case 1: return 0x000D;  // APP generic/ApogeeUSBProductID.h:33-36,
      case 2: return 0x000E;  // SymphonyIOUSBDescriptor.h:41-51
      case 3: return 0x000F;
      case 4: return 0x0010;
      default: return ethPid;
    }
  }
  const FpgaImageInfo* fpgaConfigure(int chip, FpgaKind kind) {
    if (!fpgaPresent[chip]) return nullptr;
    for (size_t len : cfg.registry.fpgaLengths(kind)) {
      Bytes b = fpga[chip].linear(0, len);
      const FpgaImageInfo* info = cfg.registry.findFpga(sha256(b.data(), b.size()));
      if (info && info->kind == kind && info->length == len) return info;
    }
    return nullptr;
  }
  uint8_t statusRead(int chip) {  // APP SymphonyIOCore0.xc:1212-1252
    if (fpgaPresent[chip]) return fpga[chip].statusReady();
    return cfg.assume.absentFlashMisoHigh ? 0xFF : 0x00;
  }
  void appStart(const BootImageInfo& sel) {
    mode = Mode::App;
    boot.connected = true;  // flashlib is connected on first use, APP flash_interface.c:61-68
    app.imageId = sel.version;
    uint32_t len = roundUp256(sel.size);
    const XmosImageInfo* xi = nullptr;
    if (uint64_t(sel.startAddress) + len <= BootFlash::kBootPartitionSize)
      xi = cfg.registry.findXmos(sha256(&boot.mem[sel.startAddress], len));
    if (xi) {
      app.imageKnown = true;
      std::memcpy(app.version, xi->version, 3);
    }
    // Main FPGA configures from its flash (APP SymphonyIOMainBoard.cpp:194-263).
    if (const FpgaImageInfo* m = fpgaConfigure(0, FpgaKind::Main)) {
      app.mainFpgaLoaded = true;
      app.mainFpgaVersion = m->version;
      app.mainFpgaImage = m->name;
    }
    BoardType phys[2] = {cfg.slot[0].type, cfg.slot[1].type};
    if (app.mainFpgaLoaded) {
      // Board types as SymphonyIOMainFPGA.cpp:296-379 decodes BoardCfg1: the
      // primary nibble has no MicPre code; the secondary is decoded only
      // when a primary board is connected.
      bool primaryConnected = phys[0] != BoardType::None;
      app.boardType[0] = phys[0] == BoardType::MicPre8 ? BoardType::None : phys[0];
      app.boardType[1] = primaryConnected ? phys[1] : BoardType::None;
      // Modules: SymphonyIOMainBoard.cpp:124-192. Secondary is configured only
      // after the primary's LOAD_OK (:160).
      const FpgaImageInfo* mi[2] = {nullptr, nullptr};
      if (primaryConnected) mi[0] = fpgaConfigure(1, FpgaKind::Module);
      if (phys[1] != BoardType::None && mi[0]) mi[1] = fpgaConfigure(2, FpgaKind::Module);
      for (int i = 0; i < 2; i++) {
        if (mi[i]) {
          app.moduleLoaded[i] = true;
          app.moduleVersion[i] = mi[i]->version;
          app.moduleImage[i] = mi[i]->name;
        }
      }
      bool allLoaded = (!primaryConnected || app.moduleLoaded[0]) &&
                       (phys[1] == BoardType::None || app.moduleLoaded[1]);
      bool objects = allLoaded || cfg.assume.boardObjectWhenModuleNotLoaded;
      // SymphonyIOHAL.cpp:38-119: analog board objects; a MicPre secondary is
      // hidden from getSymphonyIOBoard (:209).
      for (int i = 0; i < 2; i++) {
        BoardType t = app.boardType[i];
        app.boardObject[i] = objects && t != BoardType::None && t != BoardType::MicPre8;
      }
      // Status byte is read in the board's first main() (SymphonyIOAnalogFPGA.cpp:20-25).
      // The secondary's main() runs only once the primary is ready (SymphonyIOHAL.cpp:107-111).
      if (app.boardObject[0]) app.flashStatus[0] = statusRead(1);
      if (app.boardObject[1]) {
        bool runs = app.boardObject[0] ? app.moduleLoaded[0] : true;
        app.flashStatus[1] = runs ? statusRead(2) : cfg.assume.unconfiguredModuleReadByte;
      }
    }
    for (int i = 0; i < 2; i++) moduleHwRev[i] = cfg.slot[i].hardwareRev & 7;
    ident.mode = Mode::App;
    ident.vid = 0x0C60;
    ident.pid = pidForImage(app.imageId, cfg.assume.ethernetTestImagePid);
    ident.bcdDevice = uint16_t(((app.version[0] << 4 | app.version[1]) << 8) | app.version[2]);
    ident.location = cfg.location;
    // APP XMOS/USB/SymphonyIOUSBDescriptor.h:23-74
    ident.deviceDescriptor = {18, 1, 0x00, 0x02, 0xFF, 0, 0, 64, 0x60, 0x0C,
                              uint8_t(ident.pid), 0x00, uint8_t(ident.bcdDevice),
                              uint8_t(ident.bcdDevice >> 8), 12, 13, 0, 1};
    ident.configDescriptor = {0x09, 0x02, 0x09, 0, 1, 0x01, 0x00, 0xC0, 0x32};
  }
  uint8_t moduleRegRead(int i, uint8_t loadedValue) const {
    return app.moduleLoaded[i] ? loadedValue : cfg.assume.unconfiguredModuleReadByte;
  }
  void appReboot(const std::string& why, uint64_t delayUs) {
    uint64_t e = epoch;
    at(now + delayUs, [this, e, why] {
      if (e == epoch) chipReset(why);
    });
  }
  // APP flash_interface.c:231-255, :303-327 (selector at byte 0, restore id at byte 4)
  void appWriteBootWord(unsigned offset, uint32_t value) {
    uint8_t page[256];
    boot.fl_readDataPage(0, page);
    std::memcpy(page + offset, &value, 4);
    boot.fl_eraseDataSector(0);
    boot.fl_writeDataPage(0, page);
    bootSettingSectorWrites++;
    boot.takeElapsedUs();
  }
  // APP XMOS/USB/SymphonyIOVendorSpecifics.xc:8-119, then
  // SymphonyIOCore3MainController.cpp:955-2514 and SymphonyIOMainController.cpp:188-741.
  // Returns false when no reply is ever produced.
  Outcome appRequest(const Request& rq) {
    Outcome o;
    unsigned type = (rq.bmRequestType >> 5) & 3;
    bool in = (rq.bmRequestType & 0x80) != 0;
    if (type == 0 && (rq.bmRequestType & 0x1F) == 0) {
      if (rq.bRequest == 6 && (rq.wValue >> 8) == 1) {
        o.kind = Outcome::Data;
        o.data = ident.deviceDescriptor;
      } else if (rq.bRequest == 6 && (rq.wValue >> 8) == 2) {
        o.kind = Outcome::Data;
        o.data = ident.configDescriptor;
      } else if (rq.bRequest == 9) {
        o.kind = Outcome::Ack;
      } else {
        fx("standard request not modelled for the application");
      }
      if (o.data.size() > rq.wLength) o.data.resize(rq.wLength);
      return o;
    }
    if (type != 2) {
      fx("non-vendor request not modelled for the application");
      return o;
    }
    if (cfg.assume.appReplyTail == Assumptions::AppReplyTail::Zero) std::memset(ep0buf, 0, 128);
    uint32_t nValue = (uint32_t(rq.wValue) << 16) | rq.wIndex;  // SymphonyIOCore2.xc:95-101
    unsigned wLength = std::min<unsigned>(rq.wLength, 64);       // SymphonyIOVendorSpecifics.xc:100-101
    if (!in && rq.wLength) std::memcpy(ep0buf, rq.data.data(), std::min<size_t>(rq.data.size(), 128));
    uint8_t* pData = ep0buf;
    uint8_t req = rq.bRequest;
    // CheckDFURevert, SymphonyIOCore0.xc:385-398: bRequest only, direction not tested.
    if (req == 0xF1) {
      appWriteBootWord(0, 0);
      fx("enter update mode: boot selector <- 0, chip reset");
      appReboot("application request 0xF1 (enter update mode)", cfg.timing.appEnterUpdateDelayUs);
      if (!in && cfg.assume.enterUpdateStatusCompletes) o.kind = Outcome::Ack;
      else o.beforeUs = cfg.timing.appEnterUpdateDelayUs;  // reply never arrives: the chip resets first
      return o;
    }
    bool symphonyImage = app.imageId == 1;
    if (!in) {
      o.kind = Outcome::Ack;  // status stage does not wait for the command, :29-39
      switch (req) {
        case 0x33:  // SymphonyIOCore3MainController.cpp:1804-1816
          if (wLength == 1) {
            app.identify = pData[0] != 0;
            fx(std::string("identify light ") + (app.identify ? "on" : "off"));
          }
          break;
        case 0xCD:  // :1026-1056, not compiled into the Symphony-mode image
          if (!symphonyImage && nValue == 0x1234) {
            app.daemonCommunicationsDisabled = pData[0] == 0xAB;
            fx("daemon communications flag <- " + std::to_string(app.daemonCommunicationsDisabled));
          } else {
            fx("0xCD: no handler in this image (or wrong token), ignored");
          }
          break;
        case 0xA6: {  // SymphonyIOMainController.cpp:526-531, flash_interface.c:303-327
          appWriteBootWord(4, pData[0]);
          fx("0xA6 write: restore id <- " + hex(pData[0]) + ", chip reset");
          appReboot("application request 0xA6 write", cfg.timing.appEnterUpdateDelayUs);
          break;
        }
        default: fx("application OUT request not modelled: acknowledged, no effect"); break;
      }
      return o;
    }
    // Vendor IN. The handler changes pData[0..]; the reply is always the
    // host's wLength bytes of the EP0 buffer (:60).
    switch (req) {
      case 0xA0:  // SymphonyIOMainController.cpp:417-490
        switch (nValue) {
          case 0: std::memcpy(pData, app.version, 3); break;
          case 1:
            pData[0] = app.mainFpgaLoaded ? app.mainFpgaVersion : cfg.assume.unloadedMainFpgaVersionByte;
            pData[1] = pData[2] = 0;
            break;
          case 2: case 3:
            if (app.boardObject[nValue - 2]) {
              pData[0] = moduleRegRead(int(nValue - 2), app.moduleVersion[nValue - 2]);
              pData[1] = pData[2] = 0;
            }
            break;
          case 4:
            pData[0] = pData[1] = pData[2] = 0;
            pData[0] = app.mainFpgaLoaded ? cfg.mainHardwareRev : cfg.assume.unloadedMainFpgaVersionByte;
            break;
          case 5: case 6:
            pData[0] = pData[1] = pData[2] = 0;
            if (app.boardObject[nValue - 5]) {
              // SymphonyIOAnalogFPGA.cpp:174-196: register 1, bits 6..4
              uint8_t reg = moduleRegRead(int(nValue - 5), uint8_t(moduleHwRev[nValue - 5] << 4));
              pData[0] = uint8_t((reg & 0x70) >> 4);
            }
            break;
          default: break;
        }
        break;
      case 0xA1:  // :491-510
        if (nValue == 0) pData[0] = uint8_t(app.boardType[0]);
        else if (nValue == 1) pData[0] = uint8_t(app.boardType[1]);
        break;
      case 0xD0: {  // SymphonyIOCommands_MainBoardP2P, unique id words 4 and 5
        uint32_t word = rq.wIndex == 4 ? uint32_t(cfg.uniqueId >> 32) : uint32_t(cfg.uniqueId);
        pData[0] = uint8_t(word >> 24);
        pData[1] = uint8_t(word >> 16);
        pData[2] = uint8_t(word >> 8);
        pData[3] = uint8_t(word);
        break;
      }
      case 0xF2: case 0xF3: {  // :364-392
        int i = req - 0xF2;
        pData[0] = 0x00;
        if (app.boardObject[i]) pData[0] = app.flashStatus[i];
        break;
      }
      case 0xA6:  // :511-525: compiled-in constant of the image
        if (app.imageId >= 1 && app.imageId <= 4) pData[0] = uint8_t(app.imageId);
        break;
      case 0xCD:
        if (!symphonyImage)
          pData[0] = (nValue == 0x1234 && app.daemonCommunicationsDisabled) ? 0xAB : 0;
        break;
      default: fx("application IN request not modelled: reply is the unchanged EP0 buffer"); break;
    }
    o.kind = Outcome::Data;
    o.beforeUs = cfg.timing.appReadLatencyUs;
    o.data.assign(rq.wLength, 0);
    std::memcpy(o.data.data(), ep0buf, std::min<size_t>(rq.wLength, 128));
    return o;
  }

  // ------------------------------------------------------- one transfer
  FaultRule* matchFault(const Request& rq) {
    FaultRule* fired = nullptr;
    for (FaultRule& f : faults) {
      if (f.bmRequestType && *f.bmRequestType != rq.bmRequestType) continue;
      if (f.bRequest && *f.bRequest != rq.bRequest) continue;
      if (f.wValue && *f.wValue != rq.wValue) continue;
      if (f.wIndex && *f.wIndex != rq.wIndex) continue;
      if (f.wLength && *f.wLength != rq.wLength) continue;
      if (f.mode && *f.mode != mode) continue;
      f.matched++;
      bool hit = f.matched >= f.nth && (f.count == 0 || f.matched < f.nth + f.count);
      if (hit && !fired) {
        f.fired++;
        fired = &f;
      }
    }
    return fired;
  }
  uint64_t timeoutUs(const Request& rq) const {
    return rq.timeoutMs ? uint64_t(rq.timeoutMs) * 1000 : uint64_t(3600) * 1000000;
  }
  // The unit handles the request; returns the host's view.
  Reply deviceHandle(const Request& rq) {
    Reply rp;
    uint64_t start = now, limit = start + timeoutUs(rq), e = epoch;
    auto timedOut = [&] {
      rp.result = Result::Timeout;
      advanceTo(limit);
      return rp;
    };
    if (mode == Mode::App && app.wedged) {
      rp.result = Result::NotResponding;
      advanceTo(std::min(limit, now + 5000000));
      return rp;
    }
    if (mode == Mode::Update && bl.hung) return timedOut();
    uint64_t freeAt = std::max(holdUntil, mode == Mode::Update ? ep0BusyUntil : 0);
    if (freeAt > now) {
      if (freeAt >= limit) {
        if (mode == Mode::App && now < holdUntil && cfg.assume.abandonedRequestAtBootWedges) {
          advanceTo(limit);
          if (e == epoch) {
            app.wedged = true;
            fx("request abandoned during the first-request hold: control endpoint wedged");
            event(Event::Kind::Wedge, "request abandoned inside the boot hold");
          }
          rp.result = Result::Timeout;
          return rp;
        }
        if (mode == Mode::Update && cfg.assume.busyEp0 == Assumptions::BusyEp0::RunsLater) {
          Request copy = rq;
          fx("EP0 busy: request will run when the thread is free, reply discarded");
          at(freeAt, [this, e, copy] {
            if (e != epoch || bl.hung) return;
            event(Event::Kind::DeferredRequest, "request abandoned by the host runs now");
            Outcome o = bootloaderRequest(copy);
            ep0BusyUntil = now + o.beforeUs + o.afterUs;
          });
        } else {
          fx("EP0 busy past the host timeout: request never seen by the unit");
        }
        return timedOut();
      }
      advanceTo(freeAt);
      if (e != epoch || !visible()) {
        rp.result = Result::NoDevice;
        return rp;
      }
    }
    Outcome o = mode == Mode::Update ? bootloaderRequest(rq) : appRequest(rq);
    if (e != epoch) {  // the chip reset inside the request
      rp.result = Result::NoDevice;
      advanceTo(now + cfg.timing.controlTransferUs);
      return rp;
    }
    uint64_t done = now + cfg.timing.controlTransferUs + o.beforeUs;
    if (mode == Mode::Update) ep0BusyUntil = done + o.afterUs;
    if (o.kind == Outcome::None) {
      if (mode == Mode::Update && !bl.hung && o.beforeUs == 0 &&
          cfg.assume.unhandledRequest == Assumptions::Unhandled::Stall) {
        rp.result = Result::Stall;
        advanceTo(now + cfg.timing.controlTransferUs);
        return rp;
      }
      advanceTo(limit);
      rp.result = (e != epoch || !visible()) ? Result::NoDevice : Result::Timeout;
      return rp;
    }
    if (done > limit) return timedOut();
    advanceTo(done);
    rp.result = Result::Ok;
    rp.data = std::move(o.data);
    rp.bytesTransferred = (rq.bmRequestType & 0x80) ? uint32_t(rp.data.size())
                                                   : uint32_t(std::min<size_t>(rq.wLength, rq.data.size()));
    return rp;
  }
  Reply control(const Request& rq) {
    TraceEntry te;
    te.seq = trace.size() + 1;
    te.startUs = now;
    te.mode = mode;
    te.vid = ident.vid;
    te.pid = ident.pid;
    te.request = rq;
    cur = &te;
    Reply rp;
    FaultRule* fired = visible() ? matchFault(rq) : nullptr;
    if (!visible()) {
      rp.result = Result::NoDevice;
      advanceTo(now + cfg.timing.controlTransferUs);
    } else {
      if (fired) te.fault = fired->label.empty() ? "fault" : fired->label;
      if (!fired || fired->deviceExecutes) rp = deviceHandle(rq);
      if (fired) {
        if (fired->deviceExecutes) fx("unit executed the request; the completion was lost");
        else fx("request never reached the unit");
        rp.data.clear();
        rp.bytesTransferred = 0;
        switch (fired->action) {
          case FaultRule::Action::Fail: rp.result = Result::TransferError; break;
          case FaultRule::Action::Stall: rp.result = Result::Stall; break;
          case FaultRule::Action::Timeout:
            rp.result = Result::Timeout;
            advanceTo(te.startUs + timeoutUs(rq));
            break;
          case FaultRule::Action::Vanish:
            rp.result = Result::NoDevice;
            powerOff();
            break;
        }
        if (now == te.startUs) advanceTo(now + cfg.timing.controlTransferUs);
      }
    }
    rp.elapsedUs = now - te.startUs;
    te.endUs = now;
    te.reply = rp;
    cur = nullptr;
    trace.push_back(te);
    return rp;
  }
};

// ---------------------------------------------------------------- Unit

Unit::Unit(UnitConfig config) : p_(new Impl) {
  Impl& s = *p_;
  s.cfg = std::move(config);
  s.boot.model = s.cfg.assume.flashlib;
  s.boot.factorySize = s.cfg.factoryImageSize;
  for (uint32_t a = 0; a < s.boot.factorySize; a++) s.boot.mem[a] = BootFlash::factoryPatternByte(a);
  for (const Bytes& img : s.cfg.xmosImages) s.boot.installImage(img);
  s.boot.setBootConfig(s.cfg.bootSelector, s.cfg.restoreId);
  if (s.cfg.createFiller) {
    // The state a completed 0xF5 leaves: run the firmware's own routine.
    s.boot.connected = true;
    s.flashCmdFinalizeBootPartition();
    s.boot.takeElapsedUs();
    s.boot.sectorErases = s.boot.pagePrograms = 0;
    s.boot.resetRam();
  }
  const FpgaFlashConfig* fc[3] = {&s.cfg.mainFpga, &s.cfg.slot[0].flash, &s.cfg.slot[1].flash};
  for (int i = 0; i < 3; i++) {
    s.fpgaPresent[i] = fc[i]->present;
    s.fpga[i].page512 = fc[i]->page512;
    s.fpga[i].programLinear(fc[i]->image);
    s.fpgaBlockEraseUs[i] = fc[i]->blockEraseUs;
    s.fpgaPageProgramUs[i] = fc[i]->pageProgramUs;
  }
  s.powerOn();
  if (s.cfg.startReady) {
    for (int i = 0; i < 100 && !s.attached; i++) s.advanceTo(s.now + 100000);
    if (s.holdUntil > s.now) s.advanceTo(s.holdUntil);
  }
}
Unit::~Unit() = default;

Reply Unit::control(const Request& request) { return p_->control(request); }
uint64_t Unit::nowUs() const { return p_->now; }
void Unit::advanceUs(uint64_t us) { p_->advanceTo(p_->now + us); }

void Unit::hostBusReset() {
  if (!p_->powered || !p_->attached) return;
  p_->deviceBusReset("host bus reset");
}
void Unit::hostReEnumerate() {
  Impl& s = *p_;
  if (!s.visible()) return;
  const Timing& t = s.cfg.timing;
  s.event(Event::Kind::Disconnect, "host re-enumerates the port");
  s.hostHidden = true;
  s.ident.present = false;
  for (uint32_t i = 0; i < t.hostReEnumerateResets; i++)
    s.at(s.now + uint64_t(t.hostReEnumerateResetDelayMs) * 1000 * (i + 1), [&s] {
      if (s.powered && s.attached) s.deviceBusReset("re-enumeration");
    });
  s.at(s.now + uint64_t(t.hostReEnumerateDurationMs) * 1000, [&s] {
    s.hostHidden = false;
    if (s.attached) {
      s.ident.present = true;
      s.event(Event::Kind::Enumerate, "after host re-enumeration");
    }
  });
}
void Unit::powerOff() { p_->powerOff(); }
void Unit::powerOn() { p_->powerOn(); }
void Unit::powerCycle(uint32_t offMs) {
  p_->powerOff();
  p_->advanceTo(p_->now + uint64_t(offMs) * 1000);
  p_->powerOn();
}
// APP XMOS/XCore/Core0/SymphonyIOFlash/flash_interface.c:257-300
bool Unit::frontPanelSelectMode(uint32_t imageId) {
  Impl& s = *p_;
  if (s.mode != Mode::App) return false;
  BootImageInfo info;
  bool exists = false;
  if (s.boot.fl_getFactoryImage(info) != 0) return false;
  while (!exists && s.boot.fl_getNextBootImage(info) == 0) exists = info.version == imageId;
  if (!exists) return false;
  s.appWriteBootWord(0, imageId);
  s.chipReset("front-panel mode change");
  return true;
}

Identity Unit::identity() const {
  Identity i = p_->ident;
  i.present = p_->visible();
  if (!i.present) i = Identity();
  return i;
}
size_t Unit::addFault(const FaultRule& rule) {
  p_->faults.push_back(rule);
  return p_->faults.size() - 1;
}
const FaultRule& Unit::fault(size_t index) const { return p_->faults.at(index); }
void Unit::clearFaults() { p_->faults.clear(); }
const std::vector<TraceEntry>& Unit::trace() const { return p_->trace; }
const std::vector<Event>& Unit::events() const { return p_->events; }
Mode Unit::mode() const { return p_->mode; }
BootloaderState Unit::bootloader() const { return p_->bl; }
AppState Unit::app() const { return p_->app; }
const BootFlash& Unit::bootFlash() const { return p_->boot; }
const At45& Unit::fpgaFlash(FlashId which) const {
  return p_->fpga[which == FlashId::Slot1Fpga ? 1 : which == FlashId::Slot2Fpga ? 2 : 0];
}
bool Unit::fpgaFlashPresent(FlashId which) const {
  return p_->fpgaPresent[which == FlashId::Slot1Fpga ? 1 : which == FlashId::Slot2Fpga ? 2 : 0];
}
const UnitConfig& Unit::config() const { return p_->cfg; }
uint64_t Unit::bootSettingSectorWrites() const { return p_->bootSettingSectorWrites; }

void Unit::dump(std::ostream& out) const {
  const Impl& s = *p_;
  char line[256];
  out << "== requests ==\n";
  for (const TraceEntry& t : s.trace) {
    const Request& r = t.request;
    std::snprintf(line, sizeof line,
                  "#%llu t=%llu..%llu us %s %04X:%04X  %02X %02X %02X %02X %02X %02X %02X %02X  -> %s, %u byte(s)",
                  (unsigned long long)t.seq, (unsigned long long)t.startUs, (unsigned long long)t.endUs,
                  toString(t.mode), t.vid, t.pid, r.bmRequestType, r.bRequest, r.wValue & 0xff,
                  r.wValue >> 8, r.wIndex & 0xff, r.wIndex >> 8, r.wLength & 0xff, r.wLength >> 8,
                  toString(t.reply.result), t.reply.bytesTransferred);
    out << line;
    if (!t.reply.data.empty()) {
      out << " [";
      for (size_t i = 0; i < t.reply.data.size() && i < 16; i++) {
        std::snprintf(line, sizeof line, i ? " %02X" : "%02X", t.reply.data[i]);
        out << line;
      }
      out << "]";
    }
    if (!t.fault.empty()) out << " FAULT(" << t.fault << ")";
    out << "\n";
    for (const std::string& e : t.effects) out << "      " << e << "\n";
  }
  out << "== events ==\n";
  for (const Event& e : s.events) {
    std::snprintf(line, sizeof line, "t=%llu us %s %04X:%04X bcd %04X loc %08X %s\n",
                  (unsigned long long)e.timeUs, toString(e.kind), e.vid, e.pid, e.bcdDevice,
                  e.location, e.note.c_str());
    out << line;
  }
  out << "== flashes ==\n";
  out << "xmos sha256 " << toHex(sha256(s.boot.mem.data(), s.boot.mem.size())) << " selector "
      << s.boot.bootSelector() << " restore " << s.boot.restoreId() << " factory "
      << (s.boot.factoryIntact() ? "intact" : "DAMAGED") << "\n";
  for (const BootFlash::ImageEntry& e : s.boot.images()) {
    std::snprintf(line, sizeof line, "  image id 0x%X at 0x%06X size 0x%X crc %s\n", e.version, e.start,
                  e.size, e.version == kFillerImageVersion ? "(filler)" : e.imageCrcOk ? "ok" : "BAD");
    out << line;
  }
  const char* names[3] = {"main-fpga", "slot1-fpga", "slot2-fpga"};
  for (int i = 0; i < 3; i++) {
    Bytes all = s.fpga[i].linear(0, At45::kPages * s.fpga[i].pageSize());
    out << names[i] << (s.fpgaPresent[i] ? "" : " (absent)") << " page " << s.fpga[i].pageSize()
        << " sha256 " << toHex(sha256(all.data(), all.size())) << " block-erases "
        << s.fpga[i].blockErases << " page-programs " << s.fpga[i].pagePrograms << "\n";
  }
}

}  // namespace symsim
