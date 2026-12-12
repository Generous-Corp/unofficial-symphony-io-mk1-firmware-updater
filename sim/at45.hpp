// Model of one Atmel AT45DB321D SPI flash as the firmware drives it.
//
// The firmware's own description of the part is
//   BL XMOS/SymphonyIOFlash/SymphonyIOFPGAFlash.xh:32-57
// (id 0x1F2701, 528-byte pages, opcode 0x50 block erase, 0x82 "write main
// mem thru buffer1 w/erase", 0x0B read, 0xD7 status, ready bit 0x80).
// The data sheet is not in the tree. What the chip does with each opcode,
// and how addressing changes in 512-byte-page mode, is INFERRED from the
// part's documented command set (03 section 7.4, 07 section 4): see
// MODEL.md assumption A-AT45.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace symsim {

class At45 {
 public:
  static constexpr size_t kPages = 8192;
  static constexpr size_t kPhysPage = 528;  // bytes of storage per page
  static constexpr size_t kPagesPerBlock = 8;

  At45();

  bool page512 = false;  // one-time "power of two" page size configuration

  // 0x9F: manufacturer/device id, four bytes MSB first (1F 27 01 00).
  uint32_t rdid() const { return 0x1F270100u; }
  // 0xD7: bit 7 ready, bits 5..2 = 1101 (density), bit 0 = page size.
  uint8_t statusReady() const { return uint8_t(0xB4 | (page512 ? 1 : 0)); }

  // 0x50 + 3 address bytes.
  void blockErase(uint32_t addr24);
  // 0x82 + 3 address bytes + n data bytes, then the built-in page erase and
  // program from buffer 1.
  void programThroughBuffer(uint32_t addr24, const uint8_t* data, size_t n);
  // 0x0B + 3 address bytes + 1 dummy: continuous array read.
  void read(uint32_t addr24, uint8_t* out, size_t n) const;

  size_t pageSize() const { return page512 ? 512 : 528; }

  // What an FPGA configuring from this flash reads: the pages in order, each
  // contributing pageSize() bytes.
  std::vector<uint8_t> linear(size_t offset, size_t n) const;
  // Factory programming helper for initial state: stores `bytes` so that
  // linear(0, n) returns them, in the chip's current page mode.
  void programLinear(const std::vector<uint8_t>& bytes);
  // Raw page storage (first pageSize() bytes are the page).
  const uint8_t* page(size_t index) const { return &mem_[index * kPhysPage]; }
  bool pageErased(size_t index) const;

  // Counters for tests and the trace.
  uint64_t blockErases = 0;
  uint64_t pagePrograms = 0;

 private:
  void decode(uint32_t addr24, size_t& page, size_t& offset) const;
  std::vector<uint8_t> mem_;
  uint8_t buffer1_[kPhysPage];
};

}  // namespace symsim
