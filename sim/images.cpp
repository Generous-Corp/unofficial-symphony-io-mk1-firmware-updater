#include "images.hpp"

#include <algorithm>
#include <cstring>

namespace symsim {

uint8_t bitReverse8(uint8_t v) {
  v = uint8_t(((v & 0xF0) >> 4) | ((v & 0x0F) << 4));
  v = uint8_t(((v & 0xCC) >> 2) | ((v & 0x33) << 2));
  v = uint8_t(((v & 0xAA) >> 1) | ((v & 0x55) << 1));
  return v;
}

uint32_t xmosHeaderWord(const uint8_t* page, unsigned n) {
  const uint8_t* p = page + 4 * n;
  return uint32_t(bitReverse8(p[0])) | (uint32_t(bitReverse8(p[1])) << 8) |
         (uint32_t(bitReverse8(p[2])) << 16) | (uint32_t(bitReverse8(p[3])) << 24);
}

// buildheader.c:21-44. The loop runs i = 0..wordSize inclusive; the extra
// iteration feeds a zero word.
uint32_t xmosCrc(const uint32_t* words, size_t wordCount) {
  uint32_t crc = 0xffffffff;
  for (size_t i = 0; i <= wordCount; i++) {
    uint32_t word = (i < wordCount) ? words[i] : 0;
    for (int b = 0; b < 32; b++) {
      bool xorBit = (crc & 1) == 1;
      crc = (crc >> 1) | ((word & 1) << 31);
      word >>= 1;
      if (xorBit) crc ^= 0xedb88320;
    }
  }
  return ~crc;
}

namespace {
std::vector<uint32_t> unreversedWords(const uint8_t* stored, size_t firstWord, size_t wordCount) {
  std::vector<uint32_t> w(wordCount);
  for (size_t i = 0; i < wordCount; i++) w[i] = xmosHeaderWord(stored, unsigned(firstWord + i));
  return w;
}
}  // namespace

uint32_t xmosPageCrc(const uint8_t* storedFirstPage) {
  auto w = unreversedWords(storedFirstPage, 4, 60);
  return xmosCrc(w.data(), w.size());
}

uint32_t xmosImageCrc(const uint8_t* stored, uint32_t size) {
  if (size < 16 || (size % 4) != 0) return 0;
  auto w = unreversedWords(stored, 4, size / 4 - 4);
  return xmosCrc(w.data(), w.size());
}

XmosHeader parseXmosHeader(const uint8_t* p) {
  XmosHeader h;
  h.magic = xmosHeaderWord(p, 0);
  h.pageCrc = xmosHeaderWord(p, 1);
  h.imageCrc = xmosHeaderWord(p, 2);
  h.size = xmosHeaderWord(p, 3);
  h.version = xmosHeaderWord(p, 4);
  h.size2 = xmosHeaderWord(p, 5);
  return h;
}

namespace {
void storeWord(uint8_t* page, unsigned n, uint32_t value) {
  for (int j = 0; j < 4; j++) page[4 * n + j] = bitReverse8(uint8_t(value >> (8 * j)));
}
uint32_t lcg(uint32_t& state) {
  state = state * 1664525u + 1013904223u;
  return state;
}
}  // namespace

// buildheader.c:60-96. firstPage[0]=magic, [1]=page CRC, [2]=0, [3]=size,
// [4]=FILLER_IMAGE_VERSION, [5]=size, rest zero; only words 0..5 are copied
// into the page (loop at :83), the rest of the page is zero (:79-82).
Bytes buildFillerImageHeader(uint32_t imageSizeBytes) {
  Bytes page(256, 0);
  storeWord(page.data(), 0, kXmosImageMagic);
  storeWord(page.data(), 2, 0);
  storeWord(page.data(), 3, imageSizeBytes);
  storeWord(page.data(), 4, kFillerImageVersion);
  storeWord(page.data(), 5, imageSizeBytes);
  storeWord(page.data(), 1, xmosPageCrc(page.data()));
  return page;
}

Bytes makeXmosImage(uint32_t id, uint32_t announcedSize, uint32_t seed) {
  if (announcedSize < 256) announcedSize = 256;
  announcedSize = (announcedSize + 3) & ~3u;
  size_t fileLen = (size_t(announcedSize) + 255) & ~size_t(255);
  Bytes img(fileLen, 0);
  uint32_t state = seed * 2654435761u + id;
  for (uint32_t i = 256; i < announcedSize; i++) img[i] = uint8_t(lcg(state) >> 24);
  storeWord(img.data(), 0, kXmosImageMagic);
  storeWord(img.data(), 3, announcedSize);
  storeWord(img.data(), 4, id);
  storeWord(img.data(), 5, announcedSize);
  storeWord(img.data(), 6, 4);
  storeWord(img.data(), 7, 0x4c);
  storeWord(img.data(), 2, 0);
  storeWord(img.data(), 1, 0);
  storeWord(img.data(), 2, xmosImageCrc(img.data(), announcedSize));
  storeWord(img.data(), 1, xmosPageCrc(img.data()));
  return img;
}

Bytes makeFpgaImage(size_t length, uint32_t seed, size_t leadingFF) {
  Bytes img(length, 0xFF);
  uint32_t state = seed ^ 0x5eedf00d;
  size_t i = std::min(leadingFF, length);
  if (i < length) img[i++] = 0xAA;
  if (i < length) img[i++] = 0x99;
  for (; i < length; i++) img[i] = uint8_t(lcg(state) >> 24);
  return img;
}

void ImageRegistry::addXmos(const Sha256Digest& d, const XmosImageInfo& info) { xmos_[d] = info; }
void ImageRegistry::addXmos(const Bytes& file, const XmosImageInfo& info) {
  xmos_[sha256(file.data(), file.size())] = info;
}
void ImageRegistry::addFpga(const Sha256Digest& d, const FpgaImageInfo& info) { fpga_[d] = info; }
void ImageRegistry::addFpga(const Bytes& file, FpgaKind kind, uint8_t version,
                            const std::string& name) {
  FpgaImageInfo info;
  info.kind = kind;
  info.version = version;
  info.length = file.size();
  info.name = name;
  fpga_[sha256(file.data(), file.size())] = info;
}
const XmosImageInfo* ImageRegistry::findXmos(const Sha256Digest& d) const {
  auto it = xmos_.find(d);
  return it == xmos_.end() ? nullptr : &it->second;
}
const FpgaImageInfo* ImageRegistry::findFpga(const Sha256Digest& d) const {
  auto it = fpga_.find(d);
  return it == fpga_.end() ? nullptr : &it->second;
}
std::vector<size_t> ImageRegistry::fpgaLengths(FpgaKind kind) const {
  std::vector<size_t> out;
  for (const auto& kv : fpga_) {
    if (kv.second.kind != kind) continue;
    if (std::find(out.begin(), out.end(), kv.second.length) == out.end())
      out.push_back(kv.second.length);
  }
  return out;
}

// SPEC section C: file, bytes, sha256, target, version. Versions are the
// hexadecimal list values of SPEC A.3.
ImageRegistry ImageRegistry::withShippedImages() {
  ImageRegistry r;
  struct X { const char* name; const char* hash; };
  const X xmos[] = {
      {"SymphonyIOUpgrade.bin", "362866f780e744f8849d7ad8971615de6a4b7dd173e5e359ad021b696c191ce2"},
      {"SymphonyIOStandaloneUpgrade.bin", "2c44f1133bc7093f39c0343451557cf563d126f134a34d605d81bcde65f8d29e"},
      {"SymphonyIOHDUpgrade.bin", "bfe3ad5c9b4444ab412ccf772860d7080ee0f9801e345224aad8487c762f3278"},
      {"SymphonyIOUSBAudioUpgrade.bin", "afbcc057c7c72154890a0fe541abcf12ae9ab4285b0c39e0361a8a749a0d8c44"},
      {"EthernetFunctionalTestUpgrade.bin", "384b4fd995c4f5328e4294673ec1555a80220739cc7a544f393c367ed1f0734b"},
  };
  for (const X& x : xmos) {
    Sha256Digest d{};
    fromHex(x.hash, d);
    XmosImageInfo info;
    info.version[0] = 0x01;
    info.version[1] = 0x06;
    info.version[2] = 0x48;
    info.name = x.name;
    r.addXmos(d, info);
  }
  struct F { const char* name; size_t length; const char* hash; FpgaKind kind; uint8_t version; };
  const F fpga[] = {
      {"symphonyiomainfpga.bin", 594450, "daa59b301b72de56dd6cf4de6111d866ad1a4572d2dbcdfe77446edbd9e9326b", FpgaKind::Main, 0x73},
      {"SafeFPGAsymphonyiomainfpga.bin", 594450, "13721240a2ca5a90ff7fd641a77e592c7c2eb438c0479e9311e721de3fae82df", FpgaKind::Main, 0x74},
      {"optionfpga_p2.bin", 341618, "e128eb75063040e1898e11e498e2cfdbc1db3ea5d8cffd9580560d51d0b184f5", FpgaKind::Module, 0x33},
      {"optionfpga_p3.bin", 341618, "6bba1c5edfde602eabb1ef7c0d6e4bc050a217d043769b0e23e594cf6922240e", FpgaKind::Module, 0x33},
      {"optionfpga_ad16.bin", 341618, "b16ed540481097ea8f573288ddf7d00b6bbfe74a50d9807b6c576b460760257b", FpgaKind::Module, 0x0F},
      {"optionfpga_da16.bin", 341618, "9450a894e49783d1af15dad4b4ca1bddc562baef0cabe1b0abd82d9c7537d905", FpgaKind::Module, 0x0A},
      {"optionfpga_16x16.bin", 341618, "7276c9e737c84267d435e8254e4eea0a296752206a162ed17f99f5b38ab6c974", FpgaKind::Module, 0x0A},
      {"optionfpga_analog_2x6.bin", 341618, "4dde5ceeef67ada713a6a87e3f5d76396b907d2b1889dc4986d5cf5cddba20bf", FpgaKind::Module, 0x06},
      {"SafeFPGAoptionfpga_p2.bin", 341580, "4d37e51ea1ff346640244b593cb4401b3ecadb1831a323d1ff85eb1b61049014", FpgaKind::Module, 0x31},
      {"SafeFPGAoptionfpga_p3.bin", 341580, "16def112354c1eb895175725b18dafac7b9f4e9bf4babda2d162ff008ca817a5", FpgaKind::Module, 0x31},
      {"SafeFPGAoptionfpga_ad16.bin", 341580, "aa5fad28b993eb35a70653ec531330b5f00e0ff65aec5f5f4c7defcf34bba20f", FpgaKind::Module, 0x0E},
      {"SafeFPGAoptionfpga_da16.bin", 341580, "b511eb3a2c70e97e2980204515203530e8e8d5958abbbfb5fbe535789377bafa", FpgaKind::Module, 0x09},
      {"SafeFPGAoptionfpga_16x16.bin", 341580, "f8bbb61a50aa22d9f71f194779c68f25bcffa76791d166bb285e79b721f949f3", FpgaKind::Module, 0x08},
      {"SafeFPGAoptionfpga_analog_2x6.bin", 341580, "fd243e3530956473e62d07525cae9d6d879d54ed5d2a78ffdecaf952afb9a743", FpgaKind::Module, 0x05},
  };
  for (const F& f : fpga) {
    Sha256Digest d{};
    fromHex(f.hash, d);
    FpgaImageInfo info;
    info.kind = f.kind;
    info.version = f.version;
    info.length = f.length;
    info.name = f.name;
    r.addFpga(d, info);
  }
  return r;
}

}  // namespace symsim
