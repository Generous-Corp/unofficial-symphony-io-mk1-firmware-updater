#include "at45.hpp"

#include <cstring>

namespace symsim {

At45::At45() : mem_(kPages * kPhysPage, 0xFF) { std::memset(buffer1_, 0xFF, sizeof(buffer1_)); }

// 528-byte mode: 13 page bits at address bits 22..10, 10 byte-offset bits.
// 512-byte mode: 13 page bits at address bits 21..9, 9 byte-offset bits.
void At45::decode(uint32_t a, size_t& page, size_t& offset) const {
  if (page512) {
    page = (a >> 9) & 0x1FFF;
    offset = a & 0x1FF;
  } else {
    page = (a >> 10) & 0x1FFF;
    offset = a & 0x3FF;
  }
}

void At45::blockErase(uint32_t addr24) {
  size_t page, offset;
  decode(addr24 & 0xFFFFFF, page, offset);
  size_t first = (page / kPagesPerBlock) * kPagesPerBlock;
  std::memset(&mem_[first * kPhysPage], 0xFF, kPagesPerBlock * kPhysPage);
  blockErases++;
}

void At45::programThroughBuffer(uint32_t addr24, const uint8_t* data, size_t n) {
  size_t page, offset;
  decode(addr24 & 0xFFFFFF, page, offset);
  size_t bufSize = pageSize();
  // Bytes are clocked into buffer 1 starting at the offset; on reaching the
  // end of the buffer the chip wraps to its beginning.
  size_t pos = offset % bufSize;
  for (size_t i = 0; i < n; i++) {
    buffer1_[pos] = data[i];
    pos = (pos + 1) % bufSize;
  }
  uint8_t* dst = &mem_[page * kPhysPage];
  std::memset(dst, 0xFF, kPhysPage);       // built-in erase
  std::memcpy(dst, buffer1_, bufSize);     // program from buffer 1
  pagePrograms++;
}

void At45::read(uint32_t addr24, uint8_t* out, size_t n) const {
  size_t page, offset;
  decode(addr24 & 0xFFFFFF, page, offset);
  size_t size = pageSize();
  if (offset >= size) offset = 0;
  for (size_t i = 0; i < n; i++) {
    out[i] = mem_[page * kPhysPage + offset];
    if (++offset == size) {
      offset = 0;
      page = (page + 1) % kPages;
    }
  }
}

std::vector<uint8_t> At45::linear(size_t offset, size_t n) const {
  std::vector<uint8_t> out(n, 0xFF);
  size_t size = pageSize();
  for (size_t i = 0; i < n; i++) {
    size_t pos = offset + i;
    size_t page = pos / size;
    if (page >= kPages) break;
    out[i] = mem_[page * kPhysPage + pos % size];
  }
  return out;
}

void At45::programLinear(const std::vector<uint8_t>& bytes) {
  size_t size = pageSize();
  for (size_t i = 0; i < bytes.size(); i++) {
    size_t page = i / size;
    if (page >= kPages) break;
    mem_[page * kPhysPage + i % size] = bytes[i];
  }
}

bool At45::pageErased(size_t index) const {
  const uint8_t* p = page(index);
  for (size_t i = 0; i < kPhysPage; i++)
    if (p[i] != 0xFF) return false;
  return true;
}

}  // namespace symsim
