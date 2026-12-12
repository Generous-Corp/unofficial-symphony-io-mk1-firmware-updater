#include "images.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include "sha256.hpp"  // sim/sha256.hpp: written for this repository, FIPS 180-4

namespace symfw {

const char* const kVersionsListFile = "UpdateVersionsList.plist";
const char* const kVersionsListSha256 = "c8c34af86e86952b3566d8c257240b97325f262f3f73e337495de139f3711f2a";

// SPEC section C, row for row. Sizes and hashes are the table's.
const std::vector<ImageSpec>& imageTable() {
  static const std::vector<ImageSpec> t = {
      {"SymphonyIOUpgrade.bin", 119296, "362866f780e744f8849d7ad8971615de6a4b7dd173e5e359ad021b696c191ce2",
       ImageKind::Xmos, false, "xmos_symphony", 1, 1, {0x01, 0x06, 0x48}, "Symphony"},
      {"SymphonyIOStandaloneUpgrade.bin", 130560,
       "2c44f1133bc7093f39c0343451557cf563d126f134a34d605d81bcde65f8d29e", ImageKind::Xmos, false,
       "xmos_standalone", 2, 2, {0x01, 0x06, 0x48}, "Standalone"},
      {"SymphonyIOHDUpgrade.bin", 124928, "bfe3ad5c9b4444ab412ccf772860d7080ee0f9801e345224aad8487c762f3278",
       ImageKind::Xmos, false, "xmos_HD", 3, 3, {0x01, 0x06, 0x48}, "HD"},
      {"SymphonyIOUSBAudioUpgrade.bin", 129792,
       "afbcc057c7c72154890a0fe541abcf12ae9ab4285b0c39e0361a8a749a0d8c44", ImageKind::Xmos, false,
       "xmos_usb_audio", 4, 4, {0x01, 0x06, 0x48}, "USB Audio"},
      // Header id 6; the end sequence uses id 1 (GUI:484 section, SPEC A.5).
      {"EthernetFunctionalTestUpgrade.bin", 127744,
       "384b4fd995c4f5328e4294673ec1555a80220739cc7a544f393c367ed1f0734b", ImageKind::Xmos, false,
       "ethernet_functional_test", 6, 1, {0x01, 0x06, 0x48}, "Ethernet"},
      {"symphonyiomainfpga.bin", 594450, "daa59b301b72de56dd6cf4de6111d866ad1a4572d2dbcdfe77446edbd9e9326b",
       ImageKind::MainFpga, false, "main_fpga", 0, 0, {0x73, 0, 0}, "Main FPGA"},
      {"SafeFPGAsymphonyiomainfpga.bin", 594450,
       "13721240a2ca5a90ff7fd641a77e592c7c2eb438c0479e9311e721de3fae82df", ImageKind::MainFpga, true,
       "main_fpga", 0, 0, {0x74, 0, 0}, "Main FPGA"},
      {"optionfpga_p2.bin", 341618, "e128eb75063040e1898e11e498e2cfdbc1db3ea5d8cffd9580560d51d0b184f5",
       ImageKind::Module, false, "optionfpga_p2", 0, 0, {0x33, 0, 0}, "module"},
      {"optionfpga_p3.bin", 341618, "6bba1c5edfde602eabb1ef7c0d6e4bc050a217d043769b0e23e594cf6922240e",
       ImageKind::Module, false, "optionfpga_p3", 0, 0, {0x33, 0, 0}, "module"},
      {"optionfpga_ad16.bin", 341618, "b16ed540481097ea8f573288ddf7d00b6bbfe74a50d9807b6c576b460760257b",
       ImageKind::Module, false, "ad16FPGA", 0, 0, {0x0F, 0, 0}, "module"},
      {"optionfpga_da16.bin", 341618, "9450a894e49783d1af15dad4b4ca1bddc562baef0cabe1b0abd82d9c7537d905",
       ImageKind::Module, false, "da16FPGA", 0, 0, {0x0A, 0, 0}, "module"},
      {"optionfpga_16x16.bin", 341618, "7276c9e737c84267d435e8254e4eea0a296752206a162ed17f99f5b38ab6c974",
       ImageKind::Module, false, "adda16FPGA", 0, 0, {0x0A, 0, 0}, "module"},
      {"optionfpga_analog_2x6.bin", 341618,
       "4dde5ceeef67ada713a6a87e3f5d76396b907d2b1889dc4986d5cf5cddba20bf", ImageKind::Module, false,
       "optionfpga_analog_2x6", 0, 0, {0x06, 0, 0}, "module"},
      {"SafeFPGAoptionfpga_p2.bin", 341580, "4d37e51ea1ff346640244b593cb4401b3ecadb1831a323d1ff85eb1b61049014",
       ImageKind::Module, true, "optionfpga_p2", 0, 0, {0x31, 0, 0}, "module"},
      {"SafeFPGAoptionfpga_p3.bin", 341580, "16def112354c1eb895175725b18dafac7b9f4e9bf4babda2d162ff008ca817a5",
       ImageKind::Module, true, "optionfpga_p3", 0, 0, {0x31, 0, 0}, "module"},
      {"SafeFPGAoptionfpga_ad16.bin", 341580,
       "aa5fad28b993eb35a70653ec531330b5f00e0ff65aec5f5f4c7defcf34bba20f", ImageKind::Module, true, "ad16FPGA",
       0, 0, {0x0E, 0, 0}, "module"},
      {"SafeFPGAoptionfpga_da16.bin", 341580,
       "b511eb3a2c70e97e2980204515203530e8e8d5958abbbfb5fbe535789377bafa", ImageKind::Module, true, "da16FPGA",
       0, 0, {0x09, 0, 0}, "module"},
      {"SafeFPGAoptionfpga_16x16.bin", 341580,
       "f8bbb61a50aa22d9f71f194779c68f25bcffa76791d166bb285e79b721f949f3", ImageKind::Module, true,
       "adda16FPGA", 0, 0, {0x08, 0, 0}, "module"},
      {"SafeFPGAoptionfpga_analog_2x6.bin", 341580,
       "fd243e3530956473e62d07525cae9d6d879d54ed5d2a78ffdecaf952afb9a743", ImageKind::Module, true,
       "optionfpga_analog_2x6", 0, 0, {0x05, 0, 0}, "module"},
  };
  return t;
}

const ImageSpec* findImage(const std::string& file) {
  for (const ImageSpec& s : imageTable())
    if (file == s.file) return &s;
  return nullptr;
}
const ImageSpec* findImageBySha(const std::string& sha) {
  for (const ImageSpec& s : imageTable())
    if (sha == s.sha256) return &s;
  return nullptr;
}
const ImageSpec* findFpgaImage(const std::string& key, bool safe) {
  for (const ImageSpec& s : imageTable())
    if (s.kind != ImageKind::Xmos && s.safe == safe && key == s.key) return &s;
  return nullptr;
}
const ImageSpec* findXmosImage(uint32_t headerId) {
  for (const ImageSpec& s : imageTable())
    if (s.kind == ImageKind::Xmos && s.headerId == headerId) return &s;
  return nullptr;
}

std::string sha256Hex(const Bytes& bytes) { return symsim::toHex(symsim::sha256(bytes.data(), bytes.size())); }

static uint8_t bitReverse8(uint8_t v) {
  uint8_t r = 0;
  for (int i = 0; i < 8; i++)
    if (v & (1u << i)) r |= uint8_t(0x80u >> i);
  return r;
}
uint32_t xmosHeaderWord(const Bytes& image, unsigned n) {
  if (image.size() < 4 * size_t(n + 1)) return 0;
  const uint8_t* p = &image[4 * size_t(n)];
  return uint32_t(bitReverse8(p[0])) | uint32_t(bitReverse8(p[1])) << 8 | uint32_t(bitReverse8(p[2])) << 16 |
         uint32_t(bitReverse8(p[3])) << 24;
}

std::string checkImage(const ImageSpec& spec, const Bytes& b) {
  // 1. sha256. A mismatch is a refusal; there is no override.
  if (sha256Hex(b) != spec.sha256) return "sha256 does not match the table";
  // 2. size.
  if (b.size() != spec.size) return "size does not match the table";
  // 3. structure.
  if (spec.kind == ImageKind::Xmos) {
    static const uint8_t magic[4] = {0xA7, 0x8A, 0xA5, 0x80};
    if (b.size() < 256 || std::memcmp(b.data(), magic, 4) != 0) return "first four bytes are not a7 8a a5 80";
    if (b.size() % 256 != 0) return "length is not a multiple of 256";
    // Header word 3 is the image's announced size; the file is that size
    // rounded up to a whole 256-byte page, the rest zero (DISCREPANCIES D-E3).
    uint32_t announced = xmosHeaderWord(b, 3);
    if (announced == 0 || announced > b.size() || (announced + 255) / 256 * 256 != b.size())
      return "header word 3 (announced size) does not fit the file length";
    for (size_t i = announced; i < b.size(); i++)
      if (b[i] != 0) return "bytes after the announced size are not zero";
    if (xmosHeaderWord(b, 4) != spec.headerId) return "header word 4 is not the image id of the table";
    return "";
  }
  size_t ff = (spec.kind == ImageKind::Module && spec.safe) ? 32 : 70;
  static const uint8_t idMain[4] = {0x02, 0x23, 0x00, 0x93};
  static const uint8_t idModule[4] = {0x02, 0x22, 0x80, 0x93};
  if (b.size() < ff + 32) return "file too short";
  for (size_t i = 0; i < ff; i++)
    if (b[i] != 0xFF) return "leading 0xFF run is shorter than expected";
  if (b[ff] != 0xAA || b[ff + 1] != 0x99) return "sync bytes aa 99 are not where expected";
  // The device ID word follows the IDCODE register write (31 C2), 24 bytes
  // after the sync bytes in all 14 shipped FPGA files.
  if (b[ff + 24] != 0x31 || b[ff + 25] != 0xC2) return "IDCODE write is not where expected";
  if (std::memcmp(&b[ff + 26], spec.kind == ImageKind::MainFpga ? idMain : idModule, 4) != 0)
    return "FPGA device ID word is not the one for this target";
  return "";
}

bool readFile(const std::string& path, Bytes& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

bool ImageStore::load(const ImageSpec& spec, const Bytes*& bytes, std::string& error) {
  auto it = cache_.find(spec.file);
  if (it != cache_.end()) {
    bytes = &it->second;
    return true;
  }
  if (dir_.empty()) {
    error = std::string(spec.file) + ": no image directory given (--images <dir> or SYMFW_IMAGES)";
    return false;
  }
  Bytes b;
  if (!readFile(dir_ + "/" + spec.file, b)) {
    error = std::string(spec.file) + ": cannot be read in " + dir_;
    return false;
  }
  std::string why = checkImage(spec, b);
  if (!why.empty()) {
    error = std::string(spec.file) + ": " + why;
    return false;
  }
  bytes = &(cache_[spec.file] = std::move(b));
  return true;
}

std::map<std::string, std::string> parsePlistStrings(const Bytes& xml) {
  std::map<std::string, std::string> out;
  std::string s(xml.begin(), xml.end());
  size_t pos = s.find("<dict>");
  if (pos == std::string::npos) return out;
  pos += 6;
  int depth = 1;
  std::string key;
  bool haveKey = false;
  while (pos < s.size() && depth > 0) {
    size_t lt = s.find('<', pos);
    if (lt == std::string::npos) break;
    size_t gt = s.find('>', lt);
    if (gt == std::string::npos) break;
    std::string tag = s.substr(lt + 1, gt - lt - 1);
    pos = gt + 1;
    if (tag == "dict") {
      depth++;
      haveKey = false;
    } else if (tag == "/dict") {
      depth--;
    } else if (tag == "key" || tag == "string") {
      size_t end = s.find("</" + tag + ">", pos);
      if (end == std::string::npos) break;
      std::string text = s.substr(pos, end - pos);
      pos = end + tag.size() + 3;
      if (depth != 1) continue;
      if (tag == "key") {
        key = text;
        haveKey = true;
      } else if (haveKey) {
        out[key] = text;
        haveKey = false;
      }
    }
  }
  return out;
}

std::string ImageStore::checkVersionsList() {
  if (dir_.empty()) return std::string(kVersionsListFile) + ": no image directory given";
  Bytes b;
  if (!readFile(dir_ + "/" + kVersionsListFile, b)) return std::string(kVersionsListFile) + ": cannot be read in " + dir_;
  if (sha256Hex(b) != kVersionsListSha256) return std::string(kVersionsListFile) + ": sha256 does not match the table";
  std::map<std::string, std::string> list = parsePlistStrings(b);
  for (const ImageSpec& s : imageTable()) {
    std::string prefix = s.safe ? "SafeFPGA" : "";
    auto file = list.find(prefix + s.key);
    if (file == list.end() || file->second + ".bin" != s.file)
      return std::string(kVersionsListFile) + ": entry " + prefix + s.key + " does not name " + s.file;
    if (s.kind == ImageKind::Xmos) continue;
    std::string vkey = prefix + (s.kind == ImageKind::MainFpga ? "fpga_main_version" : std::string(s.key) + "_version");
    auto v = list.find(vkey);
    if (v == list.end() || std::strtoul(v->second.c_str(), nullptr, 16) != s.version[0])
      return std::string(kVersionsListFile) + ": " + vkey + " is not the version in the table";
  }
  auto x = list.find("xmos_symphony_version");
  if (x == list.end() || x->second != "1.6.48") return std::string(kVersionsListFile) + ": xmos_symphony_version is not 1.6.48";
  return "";
}

bool ImageStore::verifyAll(std::vector<std::string>& failures) {
  for (const ImageSpec& s : imageTable()) {
    const Bytes* b = nullptr;
    std::string e;
    if (!load(s, b, e)) failures.push_back(e);
  }
  std::string l = checkVersionsList();
  if (!l.empty()) failures.push_back(l);
  return failures.empty();
}

}  // namespace symfw
