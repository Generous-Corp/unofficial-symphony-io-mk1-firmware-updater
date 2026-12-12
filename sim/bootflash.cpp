#include "bootflash.hpp"

#include <cstring>

namespace symsim {
namespace {
uint32_t roundUpSector(uint32_t a) {
  return (a + BootFlash::kSectorSize - 1) & ~(BootFlash::kSectorSize - 1);
}
uint32_t le32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
}  // namespace

BootFlash::BootFlash() : mem(kDeviceSize, 0xFF) { std::memset(heldFirstPage_, 0xFF, kPageSize); }

void BootFlash::resetRam() {
  connected = false;
  protectionOff = false;
  adding_ = false;
  haveHeldFirstPage_ = false;
  addStart_ = addSize_ = addOffset_ = 0;
}

uint8_t BootFlash::factoryPatternByte(uint32_t address) {
  // Recognisable, never 0xFF, never the upgrade-image magic at a sector start.
  return uint8_t(0x40 | ((address * 7 + (address >> 8)) & 0x3F));
}

bool BootFlash::factoryIntact() const {
  for (uint32_t a = 0; a < factorySize; a++)
    if (mem[a] != factoryPatternByte(a)) return false;
  return true;
}

bool BootFlash::writable() const {
  if (!connected) return false;
  if (model.protectionBlocksWrites && !protectionOff) return false;
  return true;
}

void BootFlash::program(uint32_t address, const uint8_t* data, uint32_t n) {
  // NOR flash: programming can only clear bits.
  for (uint32_t i = 0; i < n && address + i < kDeviceSize; i++) mem[address + i] &= data[i];
}

void BootFlash::eraseRange(uint32_t address, uint32_t n) {
  for (uint32_t i = 0; i < n && address + i < kDeviceSize; i++) mem[address + i] = 0xFF;
}

bool BootFlash::headerAt(uint32_t address, BootImageInfo& out) const {
  if (address + kPageSize > kBootPartitionSize) return false;
  const uint8_t* p = &mem[address];
  XmosHeader h = parseXmosHeader(p);
  if (h.magic != kXmosImageMagic) return false;
  if (h.pageCrc != xmosPageCrc(p)) return false;
  out.startAddress = address;
  out.size = h.size;
  out.version = h.version;
  out.factory = 0;
  return true;
}

int BootFlash::fl_getFactoryImage(BootImageInfo& out) const {
  if (!connected) return 1;
  out.startAddress = 0;
  out.size = factorySize;
  out.version = 0;
  out.factory = 1;
  return 0;
}

// Model: upgrade images start on sector boundaries after the previous image;
// an image is recognised by the magic word and a valid first-page CRC
// (BL buildheader.c:7-8 "valid first-page CRC, which will cause the
// bootloader to skip it").
int BootFlash::fl_getNextBootImage(BootImageInfo& io) const {
  if (!connected) return 1;
  uint64_t end = uint64_t(io.startAddress) + io.size;
  if (end > kBootPartitionSize) return 1;
  for (uint32_t a = roundUpSector(uint32_t(end)); a < kBootPartitionSize; a += kSectorSize) {
    BootImageInfo found;
    if (headerAt(a, found)) {
      io = found;
      return 0;
    }
  }
  return 1;
}

int BootFlash::fl_deleteImage(const BootImageInfo& image) {
  // "fl_deleteImage just erases 1st sector" (BL flash_interface.c:473).
  return fl_eraseSector(image.startAddress / kSectorSize);
}

int BootFlash::fl_eraseSector(uint32_t sectorIndex) {
  if (!writable()) return 1;
  uint32_t a = sectorIndex * kSectorSize;
  if (a >= kDeviceSize) return 1;
  eraseRange(a, kSectorSize);
  sectorErases++;
  elapsedUs_ += model.sectorEraseUs;
  return 0;
}

int BootFlash::fl_startImageAdd(const BootImageInfo& after, uint32_t size) {
  adding_ = false;
  haveHeldFirstPage_ = false;
  if (!writable()) return -1;
  uint64_t afterEnd = uint64_t(after.startAddress) + after.size;
  if (afterEnd > kDeviceSize) return -1;
  uint64_t start = roundUpSector(uint32_t(afterEnd));
  uint64_t end = start + size;
  uint64_t limit = kBootPartitionSize;
  if (end > limit) {
    if (!model.addBeyondPartitionOverruns) return -1;
    limit = kDeviceSize;
    if (start >= limit) return -1;
    if (end > limit) end = limit;
  }
  uint32_t eraseEnd = roundUpSector(uint32_t(end));
  for (uint32_t a = uint32_t(start); a < eraseEnd; a += kSectorSize) {
    eraseRange(a, kSectorSize);
    sectorErases++;
    elapsedUs_ += model.sectorEraseUs;
  }
  adding_ = true;
  addStart_ = uint32_t(start);
  addSize_ = uint32_t(end - start);
  addOffset_ = 0;
  return 0;
}

int BootFlash::fl_writeImagePage(const uint8_t* page) {
  if (!adding_ || !writable()) return 1;
  uint32_t roundedSize = (addSize_ + kPageSize - 1) & ~(kPageSize - 1);
  if (addOffset_ >= roundedSize) return 1;
  if (addOffset_ == 0 && !model.headerWrittenFirst) {
    std::memcpy(heldFirstPage_, page, kPageSize);
    haveHeldFirstPage_ = true;
  } else {
    program(addStart_ + addOffset_, page, kPageSize);
    pagePrograms++;
    elapsedUs_ += model.pageProgramUs;
  }
  addOffset_ += kPageSize;
  return 0;
}

int BootFlash::fl_endWriteImage() {
  if (!adding_) return 1;
  if (haveHeldFirstPage_ && writable()) {
    program(addStart_, heldFirstPage_, kPageSize);
    pagePrograms++;
    elapsedUs_ += model.pageProgramUs;
  }
  haveHeldFirstPage_ = false;
  adding_ = false;
  return 0;
}

int BootFlash::fl_readDataPage(uint32_t pageIndex, uint8_t* out) {
  uint32_t a = kBootPartitionSize + pageIndex * kPageSize;
  if (!connected || a + kPageSize > kDeviceSize) {
    std::memset(out, 0xFF, kPageSize);
    return 1;
  }
  std::memcpy(out, &mem[a], kPageSize);
  elapsedUs_ += model.pageReadUs;
  return 0;
}

int BootFlash::fl_eraseDataSector(uint32_t sectorIndex) {
  if (!writable()) return 1;
  uint32_t a = kBootPartitionSize + sectorIndex * kSectorSize;
  if (a + kSectorSize > kDeviceSize) return 1;
  eraseRange(a, kSectorSize);
  sectorErases++;
  elapsedUs_ += model.sectorEraseUs;
  return 0;
}

int BootFlash::fl_writeDataPage(uint32_t pageIndex, const uint8_t* page) {
  if (!writable()) return 1;
  uint32_t a = kBootPartitionSize + pageIndex * kPageSize;
  if (a + kPageSize > kDeviceSize) return 1;
  program(a, page, kPageSize);
  pagePrograms++;
  elapsedUs_ += model.pageProgramUs;
  return 0;
}

bool BootFlash::imageCrcOk(const BootImageInfo& image) const {
  if (image.size < kPageSize || (image.size % 4) != 0) return false;
  if (uint64_t(image.startAddress) + image.size > kBootPartitionSize) return false;
  const uint8_t* p = &mem[image.startAddress];
  XmosHeader h = parseXmosHeader(p);
  return h.imageCrc == xmosImageCrc(p, image.size);
}

// Loader model. BL loader.c:10-13 init(): dpVersion = first word of data
// page 0. :15-24 checkCandidateImageVersion(v): filler -> 0, v != 0 ->
// v == dpVersion, v == 0 -> 1. The framework that calls the hooks is XMOS
// tool code and not in the tree; that it CRC-checks an accepted candidate
// and falls back to the factory image is assumption A-LOADER.
BootImageInfo BootFlash::loaderSelect() const {
  BootImageInfo factory;
  factory.startAddress = 0;
  factory.size = factorySize;
  factory.version = 0;
  factory.factory = 1;
  int32_t dpVersion = int32_t(le32(&mem[kBootPartitionSize]));
  for (const ImageEntry& e : images()) {
    int32_t v = int32_t(e.version);
    int accept;
    if (v == int32_t(kFillerImageVersion)) accept = 0;
    else if (v) accept = (v == dpVersion);
    else accept = 1;
    if (accept && e.imageCrcOk) {
      BootImageInfo img;
      img.startAddress = e.start;
      img.size = e.size;
      img.version = e.version;
      return img;
    }
  }
  return factory;
}

std::vector<BootFlash::ImageEntry> BootFlash::images() const {
  std::vector<ImageEntry> out;
  for (uint32_t a = roundUpSector(factorySize); a < kBootPartitionSize;) {
    BootImageInfo found;
    if (headerAt(a, found)) {
      ImageEntry e;
      e.start = found.startAddress;
      e.size = found.size;
      e.version = found.version;
      e.imageCrcOk = found.version != kFillerImageVersion && imageCrcOk(found);
      out.push_back(e);
      uint64_t end = uint64_t(found.startAddress) + found.size;
      if (end > kBootPartitionSize) break;
      uint32_t next = roundUpSector(uint32_t(end));
      a = next > a ? next : a + kSectorSize;
    } else {
      a += kSectorSize;
    }
  }
  return out;
}

uint32_t BootFlash::bootSelector() const { return le32(&mem[kBootPartitionSize]); }
uint32_t BootFlash::restoreId() const { return le32(&mem[kBootPartitionSize + 4]); }

void BootFlash::setBootConfig(uint32_t selector, uint32_t restore) {
  uint8_t* p = &mem[kBootPartitionSize];
  for (int i = 0; i < 4; i++) {
    p[i] = uint8_t(selector >> (8 * i));
    p[4 + i] = uint8_t(restore >> (8 * i));
  }
}

uint32_t BootFlash::installImage(const Bytes& image) {
  uint32_t start = roundUpSector(factorySize);
  for (const ImageEntry& e : images()) {
    uint32_t end = roundUpSector(e.start + e.size);
    if (end > start) start = end;
  }
  if (uint64_t(start) + image.size() > kBootPartitionSize) return 0;
  std::memcpy(&mem[start], image.data(), image.size());
  return start;
}

uint64_t BootFlash::takeElapsedUs() {
  uint64_t t = elapsedUs_;
  elapsedUs_ = 0;
  return t;
}

}  // namespace symsim
