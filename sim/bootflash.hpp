// The XMOS boot flash (MX25L1605D layout) and a model of the parts of the
// XMOS flash library ("flashlib") that the firmware calls.
//
// Layout from source:
//   boot partition 0x000000-0x1BFFFF, data partition from 0x1C0000
//     (BL ../scripts/ProgramFlash.sh:5 --boot-partition-size 0x1C0000;
//      APP XMOS/XCore/Core0/SymphonyIOFlash/flash_interface.c:4-10)
//   4096-byte sectors, 256-byte pages (BL ../MX25L1605D.txt,
//      BL XMOS/Core0/SymphonyIOFlash.xh:93,102)
//   data page 0: bytes 0..3 boot selector, bytes 4..7 restore id
//     (BL XMOS/USB/FirmwareUpdate/flash_interface.c:44-47)
//
// flashlib itself is NOT in the tree (03 section 1.1). Every fl_* function
// below is a model: see MODEL.md, group A-FLASHLIB, for what is assumed.
#pragma once
#include <cstdint>
#include <vector>

#include "images.hpp"

namespace symsim {

struct BootImageInfo {  // fl_BootImageInfo, fields used by flash_interface.c:402-408
  uint32_t startAddress = 0;
  uint32_t size = 0;
  uint32_t version = 0;
  int factory = 0;
};

struct BootFlashModel {
  // A-FLASHLIB-HEADER-FIRST: fl_writeImagePage stores the first page at once
  // (true) or holds it back until fl_endWriteImage (false).
  bool headerWrittenFirst = true;
  // A-FLASHLIB-OVERRUN: fl_startImageAdd with a size that does not fit in
  // the boot partition fails and writes nothing (false) or erases and writes
  // to the end of the device, through the data partition (true).
  bool addBeyondPartitionOverruns = false;
  // A-FLASHLIB-PROTECT: erases and programs are ignored until
  // fl_setProtection(0) has been called in this bootloader run.
  bool protectionBlocksWrites = false;
  uint32_t sectorEraseUs = 40000;
  uint32_t pageProgramUs = 1500;
  uint32_t pageReadUs = 300;
};

class BootFlash {
 public:
  static constexpr uint32_t kDeviceSize = 0x200000;
  static constexpr uint32_t kBootPartitionSize = 0x1C0000;
  static constexpr uint32_t kSectorSize = 4096;
  static constexpr uint32_t kPageSize = 256;

  BootFlash();

  BootFlashModel model;
  std::vector<uint8_t> mem;      // whole device, erased = 0xFF
  uint32_t factorySize = 0;      // loader + factory image occupy [0, factorySize)

  // ---- RAM state of flashlib; cleared by resetRam() at every chip reset ----
  bool connected = false;        // fl_connectToDevice done
  bool protectionOff = false;    // fl_setProtection(0) called
  void resetRam();

  // ---- flashlib model ----
  int fl_getFactoryImage(BootImageInfo& out) const;       // 0 = ok
  int fl_getNextBootImage(BootImageInfo& inout) const;    // 0 = found
  uint32_t fl_getImageVersion(const BootImageInfo& i) const { return i.version; }
  int fl_deleteImage(const BootImageInfo& image);         // erases its first sector
  int fl_eraseSector(uint32_t sectorIndex);
  int fl_startImageAdd(const BootImageInfo& after, uint32_t size);  // 0 done, <0 error
  int fl_writeImagePage(const uint8_t* page);             // 0 = ok
  int fl_endWriteImage();                                 // 0 = ok
  int fl_readDataPage(uint32_t pageIndex, uint8_t* out);
  int fl_eraseDataSector(uint32_t sectorIndex);
  int fl_writeDataPage(uint32_t pageIndex, const uint8_t* page);
  uint32_t fl_getSectorSize(uint32_t) const { return kSectorSize; }
  uint32_t fl_getBootPartitionSize() const { return kBootPartitionSize; }

  // ---- first-stage loader model (BL loader.c:10-32 hooks) ----
  // Returns the image that would start after a chip reset; factory=1 means
  // the bootloader.
  BootImageInfo loaderSelect() const;

  // ---- inspection ----
  struct ImageEntry {
    uint32_t start = 0, size = 0, version = 0;
    bool imageCrcOk = false;
  };
  std::vector<ImageEntry> images() const;   // every header fl_getNextBootImage would find
  bool imageCrcOk(const BootImageInfo& image) const;
  uint32_t bootSelector() const;
  uint32_t restoreId() const;
  void setBootConfig(uint32_t selector, uint32_t restore);  // initial state only
  // True if `mem[0, factorySize)` still equals the factory pattern.
  bool factoryIntact() const;
  // Places an image after the last one, as a factory programmer would.
  // Returns its start address, or 0 on no space.
  uint32_t installImage(const Bytes& image);

  // Time spent by flash operations since the last call, in microseconds.
  uint64_t takeElapsedUs();
  uint64_t sectorErases = 0;
  uint64_t pagePrograms = 0;

  static uint8_t factoryPatternByte(uint32_t address);

 private:
  bool writable() const;
  void program(uint32_t address, const uint8_t* data, uint32_t n);
  void eraseRange(uint32_t address, uint32_t n);
  bool headerAt(uint32_t address, BootImageInfo& out) const;
  uint64_t elapsedUs_ = 0;
  // image add in progress
  bool adding_ = false;
  uint32_t addStart_ = 0, addSize_ = 0, addOffset_ = 0;
  uint8_t heldFirstPage_[kPageSize];
  bool haveHeldFirstPage_ = false;
};

}  // namespace symsim
