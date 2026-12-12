// Image formats the simulated unit understands, and the table that maps a
// known image (by SHA-256 of the file) to what the unit reports when it runs
// or configures from it.
//
// Source paths are relative to og_source/symphonymk1/ext/SymphonyIO/Software.
//   BL  = XMOS/DFU/src            (bootloader 0.0.8)
//   APP = XMOS/SymphonyIO/src     (application firmware)
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "sha256.hpp"

namespace symsim {

using Bytes = std::vector<uint8_t>;

// BL XMOS/USB/FirmwareUpdate/buildheader.h:13, BL loader.c:4
constexpr uint32_t kFillerImageVersion = 0x7FFFFFFF;
// BL XMOS/USB/FirmwareUpdate/buildheader.c:66
constexpr uint32_t kXmosImageMagic = 0x01A551E5;

// Reverses the bits of one byte. The XMOS tools store every byte of an
// upgrade image bit-reversed; the bootloader undoes it with
// byterev(bitrev(word)) (BL XMOS/USB/DFU/dfu.xc:123,126) and the filler
// header is produced with swapover() (buildheader.c:46-58).
uint8_t bitReverse8(uint8_t value);

// Header word n (0..63) of an upgrade image as stored, i.e. bit-reversed
// bytes read as a little-endian word. `page` must hold at least 4*(n+1) bytes.
uint32_t xmosHeaderWord(const uint8_t* page, unsigned n);

// calcCRC of buildheader.c:21-44, over `wordCount` un-reversed words.
uint32_t xmosCrc(const uint32_t* words, size_t wordCount);

// Page CRC as buildheader.c:77 computes it: calcCRC(firstPage + 4, 240),
// i.e. header words 4..63 plus the one extra zero word of the loop.
uint32_t xmosPageCrc(const uint8_t* storedFirstPage);

// Image CRC: calcCRC over un-reversed bytes 16..size-1. The algorithm is not
// in the tree (the first-stage loader is XMOS tool code). It was established
// on 2026-12-11 by computing it over the shipped SymphonyIOUpgrade.bin and
// EthernetFunctionalTestUpgrade.bin and comparing with header word 2 of each
// (both equal). See MODEL.md assumption A-LOADER-CRC.
// `stored` points at the first byte of the image, `size` is header word 3.
uint32_t xmosImageCrc(const uint8_t* stored, uint32_t size);

struct XmosHeader {
  uint32_t magic = 0, pageCrc = 0, imageCrc = 0, size = 0, version = 0, size2 = 0;
};
XmosHeader parseXmosHeader(const uint8_t* storedFirstPage);

// buildFillerImageHeader of buildheader.c:60-96 (one 256-byte page).
Bytes buildFillerImageHeader(uint32_t imageSizeBytes);

// A structurally valid upgrade image for tests: correct magic, page CRC and
// image CRC, header version = id, header size = announcedSize, deterministic
// body from `seed`. The returned length is announcedSize rounded up to 256,
// with zero bytes after announcedSize, which is how the five shipped files
// are laid out (03.verify section 1; re-checked 2026-12-11).
Bytes makeXmosImage(uint32_t id, uint32_t announcedSize, uint32_t seed);

// A synthetic FPGA flash image for tests: `leadingFF` bytes of 0xFF, the
// sync bytes AA 99, then a deterministic body. Nothing on the unit inspects
// FPGA image content (03 section 8), so only identity by hash matters.
Bytes makeFpgaImage(size_t length, uint32_t seed, size_t leadingFF = 70);

enum class FpgaKind { Main, Module };

struct XmosImageInfo {
  uint8_t version[3] = {0, 0, 0};  // APP SymphonyIOVersionInfo.h:7-9
  std::string name;
};

struct FpgaImageInfo {
  FpgaKind kind = FpgaKind::Module;
  uint8_t version = 0;  // what the configured FPGA reports as its version
  size_t length = 0;    // file length in bytes
  std::string name;
};

// What a unit "is" when it runs or configures from given flash contents.
// The simulator cannot execute images; it recognises them by hash.
class ImageRegistry {
 public:
  // Registry preloaded with the 19 images of SPEC section C (hash, length,
  // version taken from that table; no image bytes are stored here).
  static ImageRegistry withShippedImages();

  void addXmos(const Sha256Digest& digest, const XmosImageInfo& info);
  void addXmos(const Bytes& file, const XmosImageInfo& info);
  void addFpga(const Sha256Digest& digest, const FpgaImageInfo& info);
  void addFpga(const Bytes& file, FpgaKind kind, uint8_t version, const std::string& name);

  const XmosImageInfo* findXmos(const Sha256Digest& digest) const;
  const FpgaImageInfo* findFpga(const Sha256Digest& digest) const;
  // Distinct lengths of registered FPGA images of one kind.
  std::vector<size_t> fpgaLengths(FpgaKind kind) const;

 private:
  std::map<Sha256Digest, XmosImageInfo> xmos_;
  std::map<Sha256Digest, FpgaImageInfo> fpga_;
};

}  // namespace symsim
