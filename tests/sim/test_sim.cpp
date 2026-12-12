// Unit tests for the simulated unit alone (stage 1).
//
// Expected values come from SPEC.md tables, from the firmware source cited
// next to each test, or from Apogee's shipped image files read in place.
// None is copied from the simulator's own output.
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

#include "harness.hpp"
#include "sim.hpp"

using namespace symsim;

namespace {

// ------------------------------------------------------------ shipped files
const char* kVolumeDir = "/Volumes/Symphony 5.4 C/SymphonyIO Firmware Updater.app/Contents/Resources";
const char* kSourceDir =
    "/Users/danielraffel/Code/symphony-maestro/og_source/symphonymk1/ext/SymphonyIO/Software/Tools/"
    "FirmwareUpdateGUI/Updater Bin Files";

Bytes readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return {};
  return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
// Images are referenced by path, never copied into the repository. A missing
// file makes the test that needs it fail; it is never skipped.
Bytes shipped(const char* name) {
  const char* env = std::getenv("SYMFW_IMAGE_DIR");
  for (const char* dir : {env, kVolumeDir, kSourceDir}) {
    if (!dir) continue;
    Bytes b = readFile(std::string(dir) + "/" + name);
    if (!b.empty()) return b;
  }
  return {};
}

// ------------------------------------------------------- synthetic fixtures
struct Fixture {
  Bytes xmos[5];            // index = image id 1..4
  Bytes mainImg, modA, modB, modNew;
  ImageRegistry registry = ImageRegistry::withShippedImages();
  Fixture() {
    XmosImageInfo v;
    v.version[0] = 0x01;
    v.version[1] = 0x06;
    v.version[2] = 0x48;
    for (uint32_t id = 1; id <= 4; id++) {
      xmos[id] = makeXmosImage(id, 20000 + id * 1000, id);
      v.name = "synthetic-xmos-" + std::to_string(id);
      registry.addXmos(xmos[id], v);
    }
    mainImg = makeFpgaImage(3000, 1);
    modA = makeFpgaImage(2000, 2);
    modB = makeFpgaImage(2000, 3);
    modNew = makeFpgaImage(2500, 4);
    registry.addFpga(mainImg, FpgaKind::Main, 0x73, "synthetic-main");
    registry.addFpga(modA, FpgaKind::Module, 0x33, "synthetic-mod-a");
    registry.addFpga(modB, FpgaKind::Module, 0x06, "synthetic-mod-b");
    registry.addFpga(modNew, FpgaKind::Module, 0x0F, "synthetic-mod-new");
  }
};
const Fixture& fx() {
  static Fixture f;
  return f;
}

// The owner's unit as SPEC F describes it: Symphony mode, main FPGA 73,
// slot 1 8x8 (33), slot 2 AD16 (6).
UnitConfig appConfig(uint32_t selector = 1) {
  UnitConfig c;
  c.registry = fx().registry;
  for (int id = 1; id <= 4; id++) c.xmosImages.push_back(fx().xmos[id]);
  c.bootSelector = selector;
  c.restoreId = selector;
  c.mainFpga.image = fx().mainImg;
  c.slot[0].type = BoardType::AnalogAES;
  c.slot[0].hardwareRev = 2;
  c.slot[0].flash.image = fx().modA;
  c.slot[1].type = BoardType::AD16;
  c.slot[1].hardwareRev = 1;
  c.slot[1].flash.image = fx().modB;
  return c;
}
// Same unit, started in update mode (selector 0, restore id 1).
UnitConfig updateConfig() {
  UnitConfig c = appConfig();
  c.bootSelector = 0;
  return c;
}

Reply in(Unit& u, uint8_t bm, uint8_t req, uint16_t wValue, uint16_t wIndex, uint16_t len,
         uint32_t timeoutMs = 5000) {
  return u.control(makeIn(bm, req, wValue, wIndex, len, timeoutMs));
}
Reply out(Unit& u, uint8_t bm, uint8_t req, uint16_t wValue, uint16_t wIndex, Bytes data = {},
          uint32_t timeoutMs = 5000) {
  return u.control(makeOut(bm, req, wValue, wIndex, std::move(data), timeoutMs));
}
int getState(Unit& u, uint16_t wIndex = 0) {
  Reply r = in(u, 0xA1, 5, 0, wIndex, 1);
  if (r.result != Result::Ok || r.data.size() != 1) return -1;
  return r.data[0];
}
Bytes getStatus(Unit& u) { return in(u, 0xA1, 3, 0, 0, 6, 10000).data; }
bool isStatus(const Bytes& b, uint8_t state) {
  const uint8_t want[6] = {0, 0, 0, 0, state, 0};
  return b.size() == 6 && std::memcmp(b.data(), want, 6) == 0;
}
uint8_t read1(Unit& u, uint8_t req, uint16_t wIndex) {
  Reply r = in(u, 0xC0, req, 0, wIndex, 1);
  return r.result == Result::Ok && r.data.size() == 1 ? r.data[0] : 0xEE;
}

// SPEC B.3: 40 F1, wait 12 s.
void enterUpdate(Unit& u) {
  out(u, 0x40, 0xF1, 0, 0);
  u.advanceMs(12000);
}
// SPEC B.4 rows 5-8 and 11.
void arm(Unit& u, int type) {
  if (type) {
    out(u, 0x40, 0xF4, uint16_t(type), 0);
    u.advanceMs(200);
  }
  out(u, 0x21, 0, 0, 0);
  u.hostReEnumerate();
  u.advanceMs(7000);
}
// SPEC B.5 block numbering. Returns the state byte of the last GETSTATUS, or
// -1 as soon as a request or an expected status fails.
int download(Unit& u, const Bytes& file) {
  size_t n = file.size() / 64, rem = file.size() % 64;
  for (size_t b = 0; b < n; b++) {
    Bytes blk(file.begin() + long(b * 64), file.begin() + long(b * 64 + 64));
    if (out(u, 0x21, 1, uint16_t(b), 0, blk, 10000).result != Result::Ok) return -1;
    if (!isStatus(getStatus(u), 5)) return -1;
  }
  if (rem) {
    Bytes blk(file.begin() + long(n * 64), file.end());
    if (out(u, 0x21, 1, uint16_t(n), 0, blk, 10000).result != Result::Ok) return -1;
    if (!isStatus(getStatus(u), 5)) return -1;
  }
  if (out(u, 0x21, 1, uint16_t(n + 1), 0, {}, 10000).result != Result::Ok) return -1;
  Bytes st = getStatus(u);
  return st.size() == 6 ? st[4] : -1;
}
// SPEC B.6 E1-E5 / E3-E4, then wait for the unit to come back.
void endXmos(Unit& u, uint16_t id) {
  out(u, 0x40, 0xF3, id, 0);
  u.advanceMs(200);
  out(u, 0x40, 0xF5, 0, 0);
  u.advanceMs(13000);
  out(u, 0x40, 0xF2, 0, 0);
  u.advanceMs(200);
  out(u, 0x40, 0xF0, 0, 0);
  u.advanceMs(12000);
}
void endFpga(Unit& u) {
  out(u, 0x40, 0xF2, 0, 0);
  u.advanceMs(200);
  out(u, 0x40, 0xF0, 0, 0);
  u.advanceMs(12000);
}
bool imagePresent(const Unit& u, uint32_t id, bool* crcOk = nullptr) {
  for (const auto& e : u.bootFlash().images())
    if (e.version == id) {
      if (crcOk) *crcOk = e.imageCrcOk;
      return true;
    }
  return false;
}
bool flashHolds(const Unit& u, const Bytes& image) {
  for (const auto& e : u.bootFlash().images())
    if (e.start + image.size() <= u.bootFlash().mem.size() &&
        std::memcmp(&u.bootFlash().mem[e.start], image.data(), image.size()) == 0)
      return true;
  return false;
}

}  // namespace

// =================================================================== images

// FIPS 180-4 test vectors.
TEST(sha256_known_vectors) {
  CHECK(toHex(sha256(reinterpret_cast<const uint8_t*>("abc"), 3)) ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(toHex(sha256(nullptr, 0)) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

// SPEC section C (file, bytes, sha256, id) against Apogee's files, and the
// header facts of 03 section 9.2: magic, page CRC, announced size. The image
// CRC rule the loader model relies on (MODEL.md A-LOADER-CRC) is checked
// against header word 2 of all five files.
TEST(shipped_xmos_images_match_spec_and_crc_model) {
  struct Row { const char* name; size_t bytes; const char* sha; uint32_t id; uint32_t announced; };
  const Row rows[] = {
      {"SymphonyIOUpgrade.bin", 119296, "362866f780e744f8849d7ad8971615de6a4b7dd173e5e359ad021b696c191ce2", 1, 119148},
      {"SymphonyIOStandaloneUpgrade.bin", 130560, "2c44f1133bc7093f39c0343451557cf563d126f134a34d605d81bcde65f8d29e", 2, 130560},
      {"SymphonyIOHDUpgrade.bin", 124928, "bfe3ad5c9b4444ab412ccf772860d7080ee0f9801e345224aad8487c762f3278", 3, 124924},
      {"SymphonyIOUSBAudioUpgrade.bin", 129792, "afbcc057c7c72154890a0fe541abcf12ae9ab4285b0c39e0361a8a749a0d8c44", 4, 129740},
      {"EthernetFunctionalTestUpgrade.bin", 127744, "384b4fd995c4f5328e4294673ec1555a80220739cc7a544f393c367ed1f0734b", 6, 127588},
  };
  ImageRegistry reg = ImageRegistry::withShippedImages();
  for (const Row& r : rows) {
    Bytes f = shipped(r.name);
    CHECK_EQ(f.size(), r.bytes);
    if (f.size() != r.bytes) continue;
    Sha256Digest d = sha256(f.data(), f.size());
    CHECK(toHex(d) == r.sha);
    const uint8_t magic[4] = {0xa7, 0x8a, 0xa5, 0x80};  // SPEC C check 3
    CHECK(std::memcmp(f.data(), magic, 4) == 0);
    XmosHeader h = parseXmosHeader(f.data());
    CHECK_EQ(h.magic, 0x01A551E5);
    CHECK_EQ(h.version, r.id);
    CHECK_EQ(h.size, r.announced);
    CHECK_EQ(xmosPageCrc(f.data()), h.pageCrc);
    CHECK_EQ(xmosImageCrc(f.data(), h.size), h.imageCrc);
    const XmosImageInfo* info = reg.findXmos(d);
    CHECK(info != nullptr);
    if (info) CHECK(info->version[0] == 1 && info->version[1] == 6 && info->version[2] == 0x48);
  }
}

// SPEC section C: the 14 FPGA files (size, sha256, version) and check 3.
TEST(shipped_fpga_images_match_spec) {
  struct Row { const char* name; size_t bytes; uint8_t version; size_t leadFF; bool main; };
  const Row rows[] = {
      {"symphonyiomainfpga.bin", 594450, 0x73, 70, true},
      {"SafeFPGAsymphonyiomainfpga.bin", 594450, 0x74, 70, true},
      {"optionfpga_p2.bin", 341618, 0x33, 70, false},
      {"optionfpga_p3.bin", 341618, 0x33, 70, false},
      {"optionfpga_ad16.bin", 341618, 0x0F, 70, false},
      {"optionfpga_da16.bin", 341618, 0x0A, 70, false},
      {"optionfpga_16x16.bin", 341618, 0x0A, 70, false},
      {"optionfpga_analog_2x6.bin", 341618, 0x06, 70, false},
      {"SafeFPGAoptionfpga_p2.bin", 341580, 0x31, 32, false},
      {"SafeFPGAoptionfpga_p3.bin", 341580, 0x31, 32, false},
      {"SafeFPGAoptionfpga_ad16.bin", 341580, 0x0E, 32, false},
      {"SafeFPGAoptionfpga_da16.bin", 341580, 0x09, 32, false},
      {"SafeFPGAoptionfpga_16x16.bin", 341580, 0x08, 32, false},
      {"SafeFPGAoptionfpga_analog_2x6.bin", 341580, 0x05, 32, false},
  };
  ImageRegistry reg = ImageRegistry::withShippedImages();
  for (const Row& r : rows) {
    Bytes f = shipped(r.name);
    CHECK_EQ(f.size(), r.bytes);
    if (f.size() != r.bytes) continue;
    const FpgaImageInfo* info = reg.findFpga(sha256(f.data(), f.size()));
    CHECK(info != nullptr);
    if (!info) continue;
    CHECK_EQ(info->version, r.version);
    CHECK(info->kind == (r.main ? FpgaKind::Main : FpgaKind::Module));
    bool ff = true;
    for (size_t i = 0; i < r.leadFF; i++) ff = ff && f[i] == 0xFF;
    CHECK(ff);
    CHECK(f[r.leadFF] == 0xAA && f[r.leadFF + 1] == 0x99);
  }
}

// BL buildheader.c:60-96: words 0..5 = magic, page CRC, 0, size, 0x7FFFFFFF, size.
TEST(filler_header_as_buildheader_c) {
  Bytes p = buildFillerImageHeader(0x120000);
  CHECK_EQ(p.size(), 256);
  const uint8_t magic[4] = {0xa7, 0x8a, 0xa5, 0x80};  // 0x01A551E5, each byte bit-reversed
  CHECK(std::memcmp(p.data(), magic, 4) == 0);
  XmosHeader h = parseXmosHeader(p.data());
  CHECK_EQ(h.imageCrc, 0);
  CHECK_EQ(h.size, 0x120000);
  CHECK_EQ(h.version, 0x7FFFFFFF);
  CHECK_EQ(h.size2, 0x120000);
  CHECK_EQ(h.pageCrc, xmosPageCrc(p.data()));
  bool restZero = true;
  for (size_t i = 24; i < 256; i++) restZero = restZero && p[i] == 0;
  CHECK(restZero);
}

// ==================================================================== AT45

// BL SPIFlash.xc:74 (block erase address n << 13) and :327 (page << 10).
TEST(at45_528_mode_addressing) {
  At45 chip;
  uint8_t page[528];
  for (int i = 0; i < 528; i++) page[i] = uint8_t(i);
  chip.programThroughBuffer(3u << 10, page, 528);
  CHECK(chip.pageErased(2));
  CHECK(std::memcmp(chip.page(3), page, 528) == 0);
  Bytes lin = chip.linear(3 * 528, 528);
  CHECK(std::memcmp(lin.data(), page, 528) == 0);
  chip.programThroughBuffer(8u << 10, page, 528);
  chip.blockErase(0u << 13);  // block 0 = pages 0..7
  CHECK(chip.pageErased(3));
  CHECK(!chip.pageErased(8));
  chip.blockErase(1u << 13);  // block 1 = pages 8..15
  CHECK(chip.pageErased(8));
  CHECK_EQ(chip.statusReady(), 0xB4);
}

// 512-byte mode (INFERRED chip behaviour, 03 section 7.4): the page number
// sits one bit lower, 528 bytes wrap in a 512-byte buffer.
TEST(at45_512_mode_misplaces_528_byte_writes) {
  At45 chip;
  chip.page512 = true;
  CHECK_EQ(chip.statusReady(), 0xB5);
  uint8_t page[528];
  for (int i = 0; i < 528; i++) page[i] = uint8_t(i * 3 + 1);
  chip.programThroughBuffer(1u << 10, page, 528);  // firmware's "page 1"
  CHECK(chip.pageErased(1));                       // lands in 512-byte page 2
  CHECK_EQ(chip.page(2)[0], page[512]);            // last 16 bytes wrapped over the start
  CHECK_EQ(chip.page(2)[15], page[527]);
  CHECK_EQ(chip.page(2)[16], page[16]);
  CHECK_EQ(chip.page(2)[511], page[511]);
  uint8_t zero[528] = {0};
  chip.programThroughBuffer(16u << 10, zero, 528);  // 512-byte page 32
  chip.blockErase(1u << 13);                        // firmware's "block 1" = 512-byte pages 16..23
  CHECK(!chip.pageErased(2));
  CHECK(!chip.pageErased(32));
  chip.blockErase(2u << 13);                        // pages 32..39
  CHECK(chip.pageErased(32));
}

// ============================================================ application

// APP SymphonyIOUSBDescriptor.h:39-53, ApogeeUSBProductID.h:33-36, SPEC B.2 row 12.
TEST(app_four_mode_images_and_their_pids) {
  const uint16_t pid[5] = {0, 0x0D, 0x0E, 0x0F, 0x10};
  for (uint32_t id = 1; id <= 4; id++) {
    Unit u(appConfig(id));
    Identity i = u.identity();
    CHECK(i.present);
    CHECK(i.mode == Mode::App);
    CHECK_EQ(i.vid, 0x0C60);
    CHECK_EQ(i.pid, pid[id]);
    CHECK_EQ(i.bcdDevice, 0x1648);
    CHECK_EQ(i.location, 0x01130000);
    CHECK_EQ(i.deviceDescriptor.size(), 18);
    CHECK_EQ(i.deviceDescriptor[10], pid[id]);
    CHECK_EQ(read1(u, 0xA6, 0), id);
    Reply v = in(u, 0xC0, 0xA0, 0, 0, 3);
    CHECK(v.result == Result::Ok);
    CHECK(v.data == Bytes({0x01, 0x06, 0x48}));
  }
}

// SPEC B.2 rows 1-12 on the SPEC F unit.
TEST(app_read_versions_table_b2) {
  Unit u(appConfig());
  CHECK(out(u, 0x40, 0x33, 0, 0, {0x01}).result == Result::Ok);
  CHECK(u.app().identify);
  CHECK(in(u, 0xC0, 0xA0, 0, 0, 3).data == Bytes({0x01, 0x06, 0x48}));
  CHECK_EQ(read1(u, 0xA0, 1), 0x73);
  CHECK_EQ(read1(u, 0xA1, 0), 2);  // AnalogAES
  CHECK_EQ(read1(u, 0xA1, 1), 4);  // AD16
  CHECK_EQ(read1(u, 0xF2, 0), 0xB4);
  CHECK_EQ(read1(u, 0xF3, 0), 0xB4);
  CHECK_EQ(read1(u, 0xA0, 5), 2);
  CHECK_EQ(read1(u, 0xA0, 6), 1);
  CHECK_EQ(read1(u, 0xA0, 2), 0x33);
  CHECK_EQ(read1(u, 0xA0, 3), 0x06);
  CHECK_EQ(read1(u, 0xA6, 0), 1);
  CHECK(out(u, 0x40, 0x33, 0, 0, {0x00}).result == Result::Ok);
  CHECK(!u.app().identify);
  CHECK_EQ(u.trace().size(), 13);
  CHECK(u.mode() == Mode::App);  // none of the reads restarted the unit
}

// APP SymphonyIOMainFPGA.cpp:296-379 and SymphonyIOHAL.cpp:189-217.
TEST(app_option_board_combinations) {
  {  // no primary: the secondary nibble is not decoded
    UnitConfig c = appConfig();
    c.slot[0].type = BoardType::None;
    Unit u(c);
    CHECK_EQ(read1(u, 0xA1, 0), 0);
    CHECK_EQ(read1(u, 0xA1, 1), 0);
    CHECK_EQ(read1(u, 0xF2, 0), 0x00);  // "return 0 if board wouldn't exist", MainController.cpp:369
    CHECK_EQ(read1(u, 0xF3, 0), 0x00);
  }
  {  // MicPre in slot 2: type 1, hidden from the board lookup
    UnitConfig c = appConfig();
    c.slot[1].type = BoardType::MicPre8;
    Unit u(c);
    CHECK_EQ(read1(u, 0xA1, 0), 2);
    CHECK_EQ(read1(u, 0xA1, 1), 1);
    CHECK_EQ(read1(u, 0xF3, 0), 0x00);
  }
  {  // every analog type is reported with its enum value, both slots
    const BoardType types[] = {BoardType::AnalogAES, BoardType::Optical, BoardType::AD16,
                               BoardType::DA16, BoardType::ADDA16, BoardType::TwoBySix};
    for (BoardType t : types) {
      UnitConfig c = appConfig();
      c.slot[0].type = t;
      c.slot[1].type = t;
      c.slot[0].hardwareRev = 7;
      Unit u(c);
      CHECK_EQ(read1(u, 0xA1, 0), int(t));
      CHECK_EQ(read1(u, 0xA1, 1), int(t));
      CHECK_EQ(read1(u, 0xA0, 5), 7);
    }
  }
}

// A read for a board that has no object leaves the EP0 buffer as it was
// (MainController.cpp:451-457): assumption A-APP-STALE, both settings.
TEST(app_absent_module_version_read_returns_stale_buffer) {
  UnitConfig c = appConfig();
  c.slot[1].type = BoardType::None;
  {
    Unit u(c);
    CHECK_EQ(read1(u, 0xA0, 1), 0x73);  // previous reply byte 0 is now in the buffer
    CHECK_EQ(read1(u, 0xA0, 3), 0x73);  // absent slot 2: unchanged buffer
  }
  c.assume.appReplyTail = Assumptions::AppReplyTail::Zero;
  {
    Unit u(c);
    CHECK_EQ(read1(u, 0xA0, 1), 0x73);
    CHECK_EQ(read1(u, 0xA0, 3), 0x00);
  }
}

TEST(app_module_512_page_flash_status) {
  UnitConfig c = appConfig();
  c.slot[0].flash.page512 = true;
  Unit u(c);
  CHECK_EQ(read1(u, 0xF2, 0), 0xB5);  // bit 0 set = 512-byte pages, SPEC B.2
  CHECK_EQ(read1(u, 0xF3, 0), 0xB4);
}

// 03.verify O6 (SymphonyIOMainBoard.cpp:142-160): a blank slot 1 FPGA keeps
// slot 2 from being configured. Board types come from the main FPGA.
TEST(app_blank_module_fpga) {
  UnitConfig c = appConfig();
  c.slot[0].flash.image.clear();
  Unit u(c);
  AppState a = u.app();
  CHECK(a.mainFpgaLoaded);
  CHECK(!a.moduleLoaded[0]);
  CHECK(!a.moduleLoaded[1]);
  CHECK_EQ(read1(u, 0xA1, 0), 2);
  CHECK_EQ(read1(u, 0xA1, 1), 4);
  CHECK_EQ(read1(u, 0xF2, 0), 0xB4);  // the flash chip itself still answers
  CHECK_EQ(read1(u, 0xA0, 2), 0x00);  // A-UNCONFIGURED default
  CHECK_EQ(read1(u, 0xA0, 3), 0x00);
  c.assume.unconfiguredModuleReadByte = 0xFF;
  Unit v(c);
  CHECK_EQ(read1(v, 0xA0, 2), 0xFF);
  CHECK_EQ(read1(v, 0xA0, 5), 7);  // register 1 bits 6..4 of 0xFF, SymphonyIOAnalogFPGA.cpp:186-187
}

// 03 section 8 and 03.verify O6: with no main FPGA the application never
// reads the board configuration; USB and "enter update mode" still work.
TEST(app_blank_main_fpga) {
  UnitConfig c = appConfig();
  c.mainFpga.image.clear();
  Unit u(c);
  CHECK(u.identity().present);
  CHECK(!u.app().mainFpgaLoaded);
  CHECK_EQ(read1(u, 0xA1, 0), 0);
  CHECK_EQ(read1(u, 0xA1, 1), 0);
  CHECK_EQ(read1(u, 0xF2, 0), 0);
  CHECK_EQ(read1(u, 0xA0, 1), 0);
  CHECK(in(u, 0xC0, 0xA0, 0, 0, 3).data == Bytes({0x01, 0x06, 0x48}));
  enterUpdate(u);
  CHECK_EQ(u.identity().pid, 0xFFFE);
}

// A partly written main FPGA flash is not a known image: not loaded.
TEST(app_partial_main_fpga_image_is_not_loaded) {
  UnitConfig c = appConfig();
  c.mainFpga.image.resize(c.mainFpga.image.size() - 600);
  Unit u(c);
  CHECK(!u.app().mainFpgaLoaded);
}

// SymphonyIOCore3MainController.cpp:1026-1056: 0xCD exists only outside the
// Symphony-mode image; token word 0x1234, token byte 0xAB (VS.h:1139-1140).
TEST(app_disable_daemon_request_per_image) {
  Unit sym(appConfig(1));
  CHECK(out(sym, 0x40, 0xCD, 0, 0x1234, {0xAB}).result == Result::Ok);
  CHECK(!sym.app().daemonCommunicationsDisabled);
  Unit sa(appConfig(2));
  CHECK(out(sa, 0x40, 0xCD, 0, 0x1234, {0xAB}).result == Result::Ok);
  CHECK(sa.app().daemonCommunicationsDisabled);
  CHECK_EQ(in(sa, 0xC0, 0xCD, 0, 0x1234, 1).data[0], 0xAB);
  CHECK(out(sa, 0x40, 0xCD, 0, 0x1234, {0x00}).result == Result::Ok);
  CHECK(!sa.app().daemonCommunicationsDisabled);
}

// SPEC B.3 row 3 / 03 section 3: selector 0, restore id and local settings
// kept, rest of the 4 KB sector erased, restart into FFFF:FFFE bcd 0x0008.
TEST(app_enter_update_mode_writes_selector_and_restarts) {
  UnitConfig c = appConfig(3);
  Unit u(c);
  // give the settings page some content to preserve (bytes 8..255) and to lose (beyond the page)
  BootFlash& bf = const_cast<BootFlash&>(u.bootFlash());
  bf.mem[BootFlash::kBootPartitionSize + 8] = 0x5A;
  bf.mem[BootFlash::kBootPartitionSize + 255] = 0xA5;
  bf.mem[BootFlash::kBootPartitionSize + 256] = 0x11;
  size_t eventsBefore = u.events().size();
  Reply r = out(u, 0x40, 0xF1, 0, 0);
  CHECK(r.result == Result::Ok);
  CHECK_EQ(u.bootFlash().mem[BootFlash::kBootPartitionSize + 8], 0x5A);
  CHECK_EQ(u.bootFlash().mem[BootFlash::kBootPartitionSize + 255], 0xA5);
  CHECK_EQ(u.bootFlash().mem[BootFlash::kBootPartitionSize + 256], 0xFF);
  CHECK_EQ(u.bootFlash().restoreId(), 3);
  u.advanceMs(12000);
  Identity i = u.identity();
  CHECK(i.present);
  CHECK(i.mode == Mode::Update);
  CHECK_EQ(i.vid, 0xFFFF);
  CHECK_EQ(i.pid, 0xFFFE);
  CHECK_EQ(i.bcdDevice, 0x0008);
  CHECK_EQ(i.location, 0x01130000);
  bool sawDisconnect = false, sawEnumerate = false;
  for (size_t k = eventsBefore; k < u.events().size(); k++) {
    const Event& e = u.events()[k];
    if (e.kind == Event::Kind::Disconnect) sawDisconnect = true;
    if (e.kind == Event::Kind::Enumerate && e.vid == 0xFFFF && e.pid == 0xFFFE && e.bcdDevice == 0x0008 &&
        e.location == 0x01130000)
      sawEnumerate = true;
  }
  CHECK(sawDisconnect);
  CHECK(sawEnumerate);
  // BL SymphonyIOCore0.xc:187: the bootloader copies the restore id back at start.
  CHECK_EQ(u.bootFlash().bootSelector(), 3);
  // 03 section 9.4: update mode is one-shot; a power cycle returns to the restore image.
  u.powerCycle();
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x0F);
}

// CheckDFURevert tests bRequest only (SymphonyIOCore0.xc:385-398): the IN
// form also restarts the unit, and its reply never arrives.
TEST(app_enter_update_mode_in_direction_and_race) {
  Unit u(appConfig());
  Reply r = in(u, 0xC0, 0xF1, 0, 0, 1);
  CHECK(r.result != Result::Ok);
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0xFFFE);
  UnitConfig c = appConfig();
  c.assume.enterUpdateStatusCompletes = false;  // A-F1-RACE, the other outcome
  Unit v(c);
  CHECK(out(v, 0x40, 0xF1, 0, 0).result == Result::NoDevice);
  v.advanceMs(12000);
  CHECK_EQ(v.identity().pid, 0xFFFE);
}

// VS.h:346 / flash_interface.c:303-327: the write form of 0xA6 sets the
// restore id (not the selector) and restarts.
TEST(app_a6_write_changes_restore_id_and_restarts) {
  Unit u(appConfig(1));
  CHECK(out(u, 0x40, 0xA6, 0, 0, {0x02}).result == Result::Ok);
  CHECK_EQ(u.bootFlash().restoreId(), 2);
  CHECK_EQ(u.bootFlash().bootSelector(), 1);
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x0D);  // selector still 1
}

// 03 section 9.4: the front panel writes the selector only, so the restore
// id goes stale and an FPGA-style end sequence (no 0xF3) returns the unit to
// the older mode (SPEC B.6, 07 section 2 contradiction 1).
TEST(app_front_panel_mode_change_leaves_restore_id_stale) {
  Unit u(appConfig(1));
  CHECK(!u.frontPanelSelectMode(9));  // no such image: refused, flash_interface.c:268-299
  CHECK(u.frontPanelSelectMode(2));
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x0E);
  CHECK_EQ(u.bootFlash().restoreId(), 1);
  enterUpdate(u);
  endFpga(u);
  CHECK_EQ(u.identity().pid, 0x0D);
}

// Project memory "No short-timeout USB reads at Symphony boot" (hardware
// 2026-12-08), SPEC R2: a just-started unit holds its first request ~3.4 s;
// a probe abandoned inside that window wedges the control endpoint.
TEST(app_boot_hold_and_short_timeout_wedge) {
  UnitConfig c = appConfig();
  c.startReady = false;
  {
    Unit u(c);
    u.advanceMs(2600);  // just enumerated
    CHECK(u.identity().present);
    Reply r = in(u, 0xC0, 0xA0, 0, 0, 3, 5000);
    CHECK(r.result == Result::Ok);
    CHECK(r.elapsedUs > 3000000 && r.elapsedUs < 3500000);
  }
  {
    Unit u(c);
    u.advanceMs(2600);
    CHECK(in(u, 0xC0, 0xA0, 0, 0, 3, 150).result == Result::Timeout);
    CHECK(u.app().wedged);
    u.advanceMs(10000);
    CHECK(in(u, 0xC0, 0xA0, 0, 0, 3, 5000).result == Result::NotResponding);
    u.powerCycle();
    u.advanceMs(12000);
    CHECK(in(u, 0xC0, 0xA0, 0, 0, 3, 5000).result == Result::Ok);
  }
}

// ============================================================ update mode

// SPEC B.1 row 3 (hardware 2026-12-11) and BL dfu.h:22-75.
TEST(update_mode_descriptors_are_the_measured_bytes) {
  Unit u(updateConfig());
  const uint8_t cfgDesc[25] = {0x09, 0x02, 0x19, 0x00, 0x01, 0x01, 0x00, 0xc0, 0x32, 0x09, 0x04, 0x00, 0x01,
                               0x00, 0xfe, 0x01, 0x00, 0x00, 0x07, 0x21, 0x07, 0xfa, 0x00, 0x40, 0x00};
  Identity i = u.identity();
  CHECK_EQ(i.vid, 0xFFFF);
  CHECK_EQ(i.pid, 0xFFFE);
  CHECK_EQ(i.bcdDevice, 0x0008);
  CHECK(i.configDescriptor == Bytes(cfgDesc, cfgDesc + 25));
  Reply r = in(u, 0x80, 6, 0x0200, 0, 255);
  CHECK(r.result == Result::Ok);
  CHECK(r.data == Bytes(cfgDesc, cfgDesc + 25));
  CHECK_EQ(in(u, 0x80, 6, 0x0200, 0, 9).data.size(), 9);
  Reply d = in(u, 0x80, 6, 0x0100, 0, 18);
  CHECK_EQ(d.data.size(), 18);
  CHECK_EQ(d.data[0], 12);  // bLength as the source has it, dfu.h:23
  CHECK(d.data[8] == 0xFF && d.data[9] == 0xFF && d.data[10] == 0xFE && d.data[11] == 0xFF);
  CHECK(d.data[12] == 0x08 && d.data[13] == 0x00);
  CHECK(d.data[4] == 0xFE && d.data[5] == 0x01);
}

// BL endpoint0.xc:100,184-209,388-399; 03.verify O1; SPEC G.0-1.
TEST(update_mode_windex_dispatch_and_dfu_active_flag) {
  Unit u(updateConfig());
  CHECK(u.bootloader().dfuModeActive);
  CHECK_EQ(getState(u, 0), 0);
  CHECK(in(u, 0xA1, 5, 0, 5, 1).result == Result::Timeout);  // wIndex 5 not served while active
  u.hostBusReset();  // a reset in appIDLE clears the flag
  u.advanceMs(100);
  CHECK(!u.bootloader().dfuModeActive);
  CHECK(in(u, 0xA1, 5, 0, 0, 1).result == Result::Timeout);
  CHECK_EQ(getState(u, 5), 0);
  // the way back: DETACH on wIndex 5, reset inside the window
  CHECK(out(u, 0x21, 0, 0, 5).result == Result::Ok);
  u.hostBusReset();
  u.advanceMs(100);
  CHECK(u.bootloader().dfuModeActive);
  CHECK_EQ(getState(u, 0), 2);
  // A-UNHANDLED, the other setting
  UnitConfig c = updateConfig();
  c.assume.unhandledRequest = Assumptions::Unhandled::Stall;
  Unit v(c);
  CHECK(in(v, 0xA1, 5, 0, 5, 1).result == Result::Stall);
}

// A-ENUM-RESET set: the first enumeration clears the flag, wIndex 0 is silent.
TEST(update_mode_first_enumeration_reset_assumption) {
  UnitConfig c = updateConfig();
  c.assume.firstEnumerationResetClearsDfuActive = true;
  Unit u(c);
  CHECK(!u.bootloader().dfuModeActive);
  CHECK(in(u, 0xA1, 5, 0, 0, 1).result == Result::Timeout);
  CHECK_EQ(getState(u, 5), 0);
}

// Every transition of BL dfu.xc:28-284, as tabulated in 03 section 5.1/5.2.
// Each case starts from a fresh unit driven into the "from" state.
namespace {
enum Req { rDetach, rDnload64, rDnload0, rUpload, rGetStatus, rClrStatus, rGetState, rAbort, kReqs };
bool driveTo(Unit& u, int state) {
  switch (state) {
    case 0: break;
    case 1: out(u, 0x21, 0, 0, 0); break;
    case 2: arm(u, 1); break;
    case 3: arm(u, 1); out(u, 0x21, 1, 0, 0, Bytes(64, 0x11), 10000); break;
    case 5: arm(u, 1); out(u, 0x21, 1, 0, 0, Bytes(64, 0x11), 10000); getStatus(u); break;
    case 6:
      arm(u, 1); out(u, 0x21, 1, 0, 0, Bytes(64, 0x11), 10000); getStatus(u);
      out(u, 0x21, 1, 2, 0, {}, 10000);
      break;
    case 9: arm(u, 1); in(u, 0xA1, 2, 0, 0, 64); break;
    case 10: out(u, 0x21, 0, 0, 0); out(u, 0x21, 0, 0, 0); break;
    default: return false;
  }
  return u.bootloader().dfuState == state;
}
int expectedNext(int s, Req r) {
  switch (r) {
    case rDetach: return s == 0 ? 1 : 10;
    case rDnload64: return (s == 2 || s == 5) ? 3 : 10;
    case rDnload0: return s == 5 ? 6 : 10;
    case rUpload: return (s == 2 || s == 9) ? 9 : 10;  // an FPGA flash is selected in these cases
    case rGetStatus: return s == 3 ? 5 : s == 6 ? 2 : s;
    case rClrStatus: return s == 10 ? 2 : 10;
    case rGetState: return s;
    case rAbort: return 2;
    default: return -1;
  }
}
}  // namespace
TEST(dfu_state_machine_every_transition) {
  const int states[] = {0, 1, 2, 3, 5, 6, 9, 10};
  for (int s : states) {
    for (int r = 0; r < kReqs; r++) {
      Unit u(updateConfig());
      bool reached = driveTo(u, s);
      CHECK(reached);
      if (!reached) continue;
      Reply rep;
      switch (Req(r)) {
        case rDetach: rep = out(u, 0x21, 0, 0, 0); break;
        case rDnload64: rep = out(u, 0x21, 1, 1, 0, Bytes(64, 0x22), 10000); break;
        case rDnload0: rep = out(u, 0x21, 1, 9, 0, {}, 10000); break;
        case rUpload: rep = in(u, 0xA1, 2, 0, 0, 64); break;
        case rGetStatus: rep = in(u, 0xA1, 3, 0, 0, 6); break;
        case rClrStatus: rep = out(u, 0x21, 4, 0, 0); break;
        case rGetState: rep = in(u, 0xA1, 5, 0, 0, 1); break;
        case rAbort: rep = out(u, 0x21, 6, 0, 0); break;
        default: break;
      }
      CHECK(rep.result == Result::Ok);
      int want = expectedNext(s, Req(r));
      CHECK_EQ(u.bootloader().dfuState, want);
      if (r == rGetStatus) CHECK(isStatus(rep.data, uint8_t(want)));  // byte 4 = state after the transition
      if (r == rGetState) CHECK(rep.data == Bytes({uint8_t(s)}));
    }
  }
}

// BL dfu.xc:287-325 and :24 (250,000,000 ticks of 10 ns = 2.5 s); 03.verify E1.
TEST(detach_window_and_bus_resets) {
  {  // reset inside the window: dfuIDLE; a second one inside it changes nothing
    Unit u(updateConfig());
    out(u, 0x21, 0, 0, 0);
    CHECK_EQ(u.bootloader().dfuState, 1);
    u.advanceMs(1000);
    u.hostBusReset();
    CHECK_EQ(u.bootloader().dfuState, 2);
    u.advanceMs(1000);
    u.hostBusReset();
    CHECK_EQ(u.bootloader().dfuState, 2);
    CHECK(u.bootloader().dfuModeActive);
  }
  {  // no reset at all: stays appDETACH; GETSTATE answers 01 (SPEC B.4 row 11)
    Unit u(updateConfig());
    out(u, 0x21, 0, 0, 0);
    u.advanceMs(7000);
    CHECK_EQ(getState(u), 1);
  }
  {  // reset after 2.5 s: back to appIDLE and interface 0 no longer served
    Unit u(updateConfig());
    out(u, 0x21, 0, 0, 0);
    u.advanceMs(2600);
    u.hostBusReset();
    u.advanceMs(100);
    CHECK_EQ(u.bootloader().dfuState, 0);
    CHECK(!u.bootloader().dfuModeActive);
  }
  {  // in dfuIDLE, a late second reset (the 7 s gap before block 0) undoes the arming
    Unit u(updateConfig());
    out(u, 0x21, 0, 0, 0);
    u.advanceMs(100);
    u.hostBusReset();
    u.advanceMs(4000);
    u.hostBusReset();
    u.advanceMs(100);
    CHECK_EQ(u.bootloader().dfuState, 0);
    CHECK(in(u, 0xA1, 5, 0, 0, 1).result == Result::Timeout);
  }
  {  // 32-bit tick wrap every 42.9 s: a reset 44 s after DETACH counts as in time
    Unit u(updateConfig());
    out(u, 0x21, 0, 0, 0);
    u.advanceMs(44000);
    u.hostBusReset();
    CHECK_EQ(u.bootloader().dfuState, 2);
  }
  {  // one USBDeviceReEnumerate, default host timing: armed, device back at the same location
    Unit u(updateConfig());
    out(u, 0x21, 0, 0, 0);
    u.hostReEnumerate();
    CHECK(!u.identity().present);
    CHECK(in(u, 0xA1, 5, 0, 0, 1).result == Result::NoDevice);
    u.advanceMs(7000);
    CHECK(u.identity().present);
    CHECK_EQ(u.identity().location, 0x01130000);
    CHECK_EQ(getState(u), 2);
  }
}

// BL endpoint0.xc:222-230, dfu.xc:416-479; SPEC R6.
TEST(set_interface_alt1_makes_dnload_a_no_op) {
  Unit u(updateConfig());
  arm(u, 2);
  CHECK(out(u, 0x01, 11, 1, 0).result == Result::Ok);
  CHECK_EQ(in(u, 0x81, 10, 0, 0, 1).data[0], 1);
  uint64_t erasesBefore = u.fpgaFlash(FlashId::Slot1Fpga).blockErases;
  CHECK(out(u, 0x21, 1, 0, 0, Bytes(64, 0x55), 10000).result == Result::Ok);  // acknowledged
  CHECK_EQ(u.bootloader().dfuState, 2);                                        // and dropped
  CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, erasesBefore);
  Reply st = in(u, 0xA1, 3, 0, 0, 6);
  CHECK(st.result == Result::Ok);
  CHECK_EQ(st.data.size(), 0);  // GETSTATUS returns zero bytes
  CHECK(out(u, 0x01, 11, 0, 0).result == Result::Ok);
  CHECK_EQ(getState(u), 2);
}

// BL dfu.xc:104-151, fpga_flash_interface.c:46-157, SPIFlash.xc:67-83:
// erase of 128 blocks inside block 0, then 64-byte blocks packed into
// 528-byte pages. File: 1000 bytes, file[i] = i % 251 (15 full blocks, a
// 40-byte block, the zero-length block numbered 17).
TEST(fpga_page_assembly_hand_computed_example) {
  Bytes file(1000);
  for (size_t i = 0; i < file.size(); i++) file[i] = uint8_t(i % 251);
  Unit u(updateConfig());
  arm(u, 3);
  CHECK_EQ(getState(u), 2);
  // block 0 alone: 128 block erases at the configured 45 ms each, then 250 ms
  Reply d0 = out(u, 0x21, 1, 0, 0, Bytes(file.begin(), file.begin() + 64), 10000);
  CHECK(d0.result == Result::Ok);
  CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).blockErases, 128);
  CHECK(d0.elapsedUs >= 128 * 45000 + 250000 && d0.elapsedUs < 128 * 45000 + 250000 + 10000);
  CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).pagePrograms, 0);  // nothing is written until a page is full
  CHECK(u.fpgaFlash(FlashId::Slot2Fpga).pageErased(0));       // old module image gone
  CHECK(isStatus(getStatus(u), 5));
  for (uint16_t b = 1; b < 15; b++) {
    out(u, 0x21, 1, b, 0, Bytes(file.begin() + b * 64, file.begin() + b * 64 + 64), 10000);
    CHECK(isStatus(getStatus(u), 5));
  }
  // after blocks 0..8 (576 bytes) exactly one page has been programmed
  CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).pagePrograms, 1);
  out(u, 0x21, 1, 15, 0, Bytes(file.begin() + 960, file.end()), 10000);  // 40 bytes, not padded by the host
  CHECK(isStatus(getStatus(u), 5));
  CHECK(out(u, 0x21, 1, 17, 0, {}, 10000).result == Result::Ok);  // block number 16 skipped: not used here
  CHECK(isStatus(getStatus(u), 2));
  const At45& chip = u.fpgaFlash(FlashId::Slot2Fpga);
  CHECK_EQ(chip.pagePrograms, 2);
  Bytes got = chip.linear(0, 3 * 528);
  // Hand-computed. Stream = 1000 file bytes, then the 24 stale bytes the
  // bootloader forwards after the short block (always 64, dfu.xc:143-148):
  // with A-STALE = PreviousFrame they are bytes 40..63 of block 14, i.e.
  // file[936..959]. Blocks 12..15 form a complete group of four, so the
  // zero-length block adds no pad blocks. 1024 bytes = page 0 (528) + 496
  // bytes of page 1; the last 32 bytes of page 1 are 0xFF.
  CHECK_EQ(got[0], 0);
  CHECK_EQ(got[250], 250);
  CHECK_EQ(got[251], 0);
  CHECK_EQ(got[527], 25);    // 527 % 251
  CHECK_EQ(got[528], 26);    // first byte of page 1
  CHECK_EQ(got[999], 246);   // 999 % 251, last file byte
  CHECK_EQ(got[1000], 183);  // file[936] = 936 % 251
  CHECK_EQ(got[1023], 206);  // file[959] = 959 % 251
  bool ff = true;
  for (size_t i = 1024; i < 3 * 528; i++) ff = ff && got[i] == 0xFF;
  CHECK(ff);
  bool body = true;
  for (size_t i = 0; i < 1000; i++) body = body && got[i] == file[i];
  CHECK(body);
  // Only slot 2's chip select was driven.
  CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 0);
  CHECK_EQ(u.fpgaFlash(FlashId::MainFpga).blockErases, 0);
  CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).pagePrograms, 0);
}

// The zero-length block completes the group of four with 0x00 blocks
// (dfu.xc:80-87): 14 full blocks (896 bytes) leave two to add.
TEST(fpga_zero_length_block_pads_group_of_four_with_zeros) {
  Bytes file(896);
  for (size_t i = 0; i < file.size(); i++) file[i] = uint8_t(0x80 | (i % 100));
  Unit u(updateConfig());
  arm(u, 2);
  CHECK_EQ(download(u, file), 2);  // 14 full blocks (0..13); the zero-length block is number 15
  const Request& last = u.trace()[u.trace().size() - 2].request;
  CHECK(last.bRequest == 1 && last.wLength == 0 && last.wValue == 15);
  Bytes got = u.fpgaFlash(FlashId::Slot1Fpga).linear(0, 2 * 528);
  bool body = true, zeros = true, ff = true;
  for (size_t i = 0; i < 896; i++) body = body && got[i] == file[i];
  for (size_t i = 896; i < 1024; i++) zeros = zeros && got[i] == 0x00;
  for (size_t i = 1024; i < 1056; i++) ff = ff && got[i] == 0xFF;
  CHECK(body);
  CHECK(zeros);
  CHECK(ff);
}

// A-STALE settings for the bytes after a short block.
TEST(short_block_tail_assumption_settings) {
  Bytes file(100, 0x21);  // one full block, one 36-byte block
  for (int mode = 0; mode < 3; mode++) {
    UnitConfig c = updateConfig();
    c.assume.shortBlockTail = mode == 0 ? Assumptions::StaleTail::PreviousFrame
                              : mode == 1 ? Assumptions::StaleTail::Zero : Assumptions::StaleTail::Marker;
    Unit u(c);
    arm(u, 2);
    CHECK_EQ(download(u, file), 2);
    Bytes got = u.fpgaFlash(FlashId::Slot1Fpga).linear(0, 528);
    CHECK_EQ(got[99], 0x21);
    // bytes 100..127: tail of the short block; 128..255: two pad blocks of zeros
    CHECK_EQ(got[100], mode == 0 ? 0x21 : mode == 1 ? 0x00 : 0xEE);
    CHECK_EQ(got[127], mode == 0 ? 0x21 : mode == 1 ? 0x00 : 0xEE);
    CHECK_EQ(got[128], 0x00);
    CHECK_EQ(got[255], 0x00);
    CHECK_EQ(got[256], 0xFF);
  }
}

// 03 section 5.2 step 5: a block sent without the GETSTATUS in between is
// dropped and the state becomes ERROR; GETSTATUS then reports 0x0A.
TEST(dnload_without_getstatus_goes_to_error) {
  Unit u(updateConfig());
  arm(u, 2);
  out(u, 0x21, 1, 0, 0, Bytes(64, 1), 10000);
  CHECK(out(u, 0x21, 1, 1, 0, Bytes(64, 2), 10000).result == Result::Ok);
  CHECK(isStatus(getStatus(u), 0x0A));
}

// DNLOAD with no DETACH first is rejected: nothing is erased (SPEC B.4, "after row 11
// nothing has been erased" depends on it).
TEST(dnload_in_app_idle_erases_nothing) {
  Unit u(updateConfig());
  out(u, 0x40, 0xF4, 2, 0);
  u.advanceMs(200);
  CHECK(out(u, 0x21, 1, 0, 0, Bytes(64, 1), 10000).result == Result::Ok);
  CHECK_EQ(u.bootloader().dfuState, 10);
  CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 0);
}

// SPEC B.4 row 5 / BL FlashCommandHandler.c:52: with no image-type request
// the XMOS flash is the target. Observable default, and what an FPGA file
// then does: block 0 carries id and size 0xFFFFFFFF (70 bytes of FF).
TEST(image_type_not_sent_default_is_xmos_flash) {
  Unit u(updateConfig());
  CHECK(u.bootloader().selectedFlash == FlashId::Xmos);
  arm(u, 0);
  CHECK(u.bootloader().protectionOff);  // flash_interface.c:219-220
  CHECK(imagePresent(u, kFillerImageVersion));
  Bytes file = fx().modNew;  // an FPGA image
  // The bootloader's start already wrote the settings page once (selector <- restore id).
  uint64_t programsBefore = u.bootFlash().pagePrograms;
  CHECK_EQ(download(u, file), 2);  // the unit reports success
  for (FlashId f : {FlashId::MainFpga, FlashId::Slot1Fpga, FlashId::Slot2Fpga}) {
    CHECK_EQ(u.fpgaFlash(f).blockErases, 0);
    CHECK_EQ(u.fpgaFlash(f).pagePrograms, 0);
  }
  CHECK(!imagePresent(u, kFillerImageVersion));  // the filler is always deleted, flash_interface.c:471
  for (int id = 1; id <= 4; id++) CHECK(flashHolds(u, fx().xmos[id]));
  CHECK(u.bootFlash().factoryIntact());
  CHECK_EQ(u.bootFlash().pagePrograms, programsBefore);  // A-FLASHLIB-OVERRUN off: the oversized add fails
  // The other setting: flashlib erases on past the boot partition. Block 0
  // outlasts its 10 s timeout (hundreds of sector erases) and the settings
  // page, selector included, is erased.
  UnitConfig c = updateConfig();
  c.assume.flashlib.addBeyondPartitionOverruns = true;
  Unit v(c);
  arm(v, 0);
  CHECK(out(v, 0x21, 1, 0, 0, Bytes(file.begin(), file.begin() + 64), 10000).result == Result::Timeout);
  CHECK(isStatus(getStatus(v), 5));
  CHECK_EQ(v.bootFlash().bootSelector(), 0xFFFFFFFFu);
  CHECK(v.bootFlash().factoryIntact());
}

// 03.verify O2: image type sent twice. Before DETACH the last one wins; after
// DETACH the chip select stays with the one that was initialised.
TEST(image_type_sent_twice) {
  {
    Unit u(updateConfig());
    out(u, 0x40, 0xF4, 1, 0);
    u.advanceMs(200);
    arm(u, 2);
    CHECK_EQ(download(u, fx().modNew), 2);
    CHECK_EQ(u.fpgaFlash(FlashId::MainFpga).blockErases, 0);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 128);
  }
  {
    Unit u(updateConfig());
    arm(u, 2);
    out(u, 0x40, 0xF4, 3, 0);
    u.advanceMs(200);
    CHECK(u.bootloader().selectedFlash == FlashId::Slot2Fpga);
    CHECK_EQ(download(u, fx().modNew), 2);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 128);  // still slot 1
    CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).blockErases, 0);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).pagePrograms, 0);
  }
  {  // XMOS initialised, then an FPGA type: no chip select, nothing erased; the first page write never ends
    Unit u(updateConfig());
    arm(u, 0);
    out(u, 0x40, 0xF4, 1, 0);
    u.advanceMs(200);
    Bytes file = fx().modNew;
    bool hung = false;
    for (uint16_t b = 0; b < 12 && !hung; b++) {
      Reply r = out(u, 0x21, 1, b, 0, Bytes(file.begin() + b * 64, file.begin() + b * 64 + 64), 10000);
      if (r.result != Result::Ok) hung = true;
      else getStatus(u);
    }
    CHECK(hung);  // A-MISO low: ready-poll with no chip selected
    CHECK(u.bootloader().hung);
    CHECK_EQ(u.fpgaFlash(FlashId::MainFpga).blockErases, 0);
    CHECK_EQ(u.fpgaFlash(FlashId::MainFpga).pagePrograms, 0);
  }
}

// Each FPGA target reaches only its own chip (BL SymphonyIOFPGAFlash.xc:177-211).
TEST(three_fpga_flashes_on_separate_chip_selects) {
  const FlashId ids[4] = {FlashId::Xmos, FlashId::MainFpga, FlashId::Slot1Fpga, FlashId::Slot2Fpga};
  for (int type = 1; type <= 3; type++) {
    Unit u(updateConfig());
    arm(u, type);
    uint64_t sectorErasesBefore = u.bootFlash().sectorErases;
    CHECK(u.bootloader().progEnLow);
    CHECK_EQ(download(u, fx().modNew), 2);
    for (int k = 1; k <= 3; k++) {
      CHECK_EQ(u.fpgaFlash(ids[k]).blockErases, k == type ? 128 : 0);
      CHECK(u.fpgaFlash(ids[k]).pagePrograms == (k == type ? 5u : 0u));  // 2500 bytes -> 2560 -> 5 pages
    }
    CHECK_EQ(u.bootFlash().sectorErases, sectorErasesBefore);  // the XMOS flash is not touched
  }
}

// SPEC B.5 DZ / A:1155-1156: when the size is a multiple of 64 the block
// number N is skipped. The unit does not use the number (dfu.xc:75-96).
TEST(zero_length_block_number_is_ignored) {
  Bytes file(64 * 8, 0x3C);
  for (uint16_t z : {uint16_t(9), uint16_t(8), uint16_t(1234)}) {
    Unit u(updateConfig());
    arm(u, 2);
    for (uint16_t b = 0; b < 8; b++) {
      out(u, 0x21, 1, b, 0, Bytes(64, 0x3C), 10000);
      getStatus(u);
    }
    CHECK(out(u, 0x21, 1, z, 0, {}, 10000).result == Result::Ok);
    CHECK(isStatus(getStatus(u), 2));
    Bytes got = u.fpgaFlash(FlashId::Slot1Fpga).linear(0, 528);
    CHECK(got[511] == 0x3C && got[512] == 0xFF);
  }
}

// BL dfu.xc:158-216, fpga_flash_interface.c:159-207, flash_interface.c:245-249.
TEST(upload_is_broken) {
  {  // FPGA flash: the first 64 bytes, again and again, without end
    Unit u(updateConfig());
    arm(u, 3);
    Bytes first(fx().modB.begin(), fx().modB.begin() + 64);
    for (int k = 0; k < 20; k++) {
      Reply r = in(u, 0xA1, 2, uint16_t(k), 0, 64);
      CHECK(r.result == Result::Ok);
      CHECK(r.data == first);
    }
    CHECK_EQ(u.bootloader().dfuState, 9);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).blockErases, 0);  // no write
  }
  {  // XMOS flash: nothing
    Unit u(updateConfig());
    arm(u, 0);
    Reply r = in(u, 0xA1, 2, 0, 0, 64);
    CHECK(r.result == Result::Ok);
    CHECK_EQ(r.data.size(), 0);
    CHECK_EQ(u.bootloader().dfuState, 2);
  }
}

// BL endpoint0.xc:122-156: a vendor request is answered first, runs 50 ms
// later, and the direction bit is ignored: C0 F3 sets the restore id to 0
// and returns zeros (SPEC B.2 note, R1).
TEST(update_mode_vendor_requests_ignore_direction) {
  Unit u(updateConfig());
  CHECK_EQ(u.bootFlash().restoreId(), 1);
  Reply r = in(u, 0xC0, 0xF3, 0, 0, 1);
  CHECK(r.result == Result::Ok);
  CHECK(r.data == Bytes({0x00}));
  CHECK_EQ(u.bootFlash().restoreId(), 0);
  // the next request waits for the EP0 thread (50 ms plus the settings write)
  Reply g = in(u, 0xA1, 5, 0, 0, 1);
  CHECK(g.result == Result::Ok);
  CHECK(g.elapsedUs >= 50000);
}

// SPEC B.6 E4: the unit restarts 50 ms after acknowledging 0xF0.
TEST(update_mode_f0_restarts_50ms_after_reply) {
  Unit u(updateConfig());
  CHECK(out(u, 0x40, 0xF0, 0, 0).result == Result::Ok);
  u.advanceMs(40);
  CHECK(u.identity().present);
  u.advanceMs(20);
  CHECK(!u.identity().present);
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x0D);  // selector was restored to 1 when the bootloader started
}

// SPEC E.2 / 03 section 4: 0xF1 in update mode = REVERTFACTORY, an erase on
// the selected flash with an uninitialised id (A-F1-ID).
TEST(update_mode_f1_is_an_erase) {
  {  // FPGA flash selected and initialised: its image is destroyed
    Unit u(updateConfig());
    arm(u, 2);
    CHECK(out(u, 0x40, 0xF1, 0, 0).result == Result::Ok);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 128);
    CHECK(u.fpgaFlash(FlashId::Slot1Fpga).pageErased(0));
    endFpga(u);
    CHECK(!u.app().moduleLoaded[0]);
  }
  {  // FPGA flash selected but never initialised (no DETACH): sector count is 0, nothing erased
    Unit u(updateConfig());
    out(u, 0x40, 0xF4, 2, 0);
    u.advanceMs(200);
    out(u, 0x40, 0xF1, 0, 0);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 0);
  }
  {  // XMOS flash not opened by DETACH: 0xF3 disconnects the flash ports when it
     // ends (flash_interface.c:181-197), so the erase that follows finds no flash
    Unit u(updateConfig());
    out(u, 0x40, 0xF3, 3, 0);
    u.advanceMs(200);
    out(u, 0x40, 0xF1, 0, 0);
    for (int id = 1; id <= 4; id++) CHECK(flashHolds(u, fx().xmos[id]));
    CHECK(imagePresent(u, kFillerImageVersion));
  }
  {  // XMOS flash opened by DETACH, id word left by an earlier 0xF3 3 (A-F1-ID):
     // the HD image and the filler are deleted
    Unit u(updateConfig());
    arm(u, 0);
    out(u, 0x40, 0xF3, 3, 0);
    u.advanceMs(200);
    out(u, 0x40, 0xF1, 0, 0);
    CHECK(!imagePresent(u, 3));
    CHECK(!imagePresent(u, kFillerImageVersion));
    CHECK(imagePresent(u, 1) && imagePresent(u, 2) && imagePresent(u, 4));
    CHECK(u.bootFlash().factoryIntact());
  }
  {  // XMOS flash, default id word 0xFFFFFFFF: mode images stay, the filler goes
    Unit u(updateConfig());
    out(u, 0x40, 0xF1, 0, 0);
    for (int id = 1; id <= 4; id++) CHECK(flashHolds(u, fx().xmos[id]));
    CHECK(!imagePresent(u, kFillerImageVersion));
  }
  {  // id word 0: "Never delete factory image!" returns at once (flash_interface.c:454-457)
    UnitConfig c = updateConfig();
    c.assume.vendorStackWord = 0;
    Unit u(c);
    out(u, 0x40, 0xF1, 0, 0);
    CHECK(imagePresent(u, kFillerImageVersion));
    CHECK_EQ(u.bootFlash().sectorErases, 1);  // only the settings sector, written when the bootloader started
  }
}

// ----------------------------------------------- XMOS multi-image flash

// Complete XMOS flow of SPEC B.9 with a new HD image (id 3), unit in
// Symphony mode. Erase is per id; the factory image is never touched.
TEST(xmos_image_update_full_flow) {
  UnitConfig c = appConfig(1);
  Bytes newHd = makeXmosImage(3, 30000, 99);
  XmosImageInfo info;
  info.version[0] = 1;
  info.version[1] = 7;
  info.version[2] = 0x02;
  info.name = "new-hd";
  c.registry.addXmos(newHd, info);
  Unit u(c);
  enterUpdate(u);
  CHECK_EQ(getState(u), 0);
  arm(u, 0);
  CHECK_EQ(getState(u), 2);
  CHECK_EQ(download(u, newHd), 2);
  CHECK(!flashHolds(u, fx().xmos[3]));  // old id 3 deleted
  CHECK(flashHolds(u, newHd));
  for (int id : {1, 2, 4}) CHECK(flashHolds(u, fx().xmos[id]));
  CHECK(u.bootFlash().factoryIntact());
  CHECK(!imagePresent(u, kFillerImageVersion));
  endXmos(u, 3);
  CHECK(imagePresent(u, kFillerImageVersion));  // 0xF5 created it again
  Identity i = u.identity();
  CHECK(i.present);
  CHECK_EQ(i.vid, 0x0C60);
  CHECK_EQ(i.pid, 0x0F);
  CHECK_EQ(i.bcdDevice, 0x1702);
  CHECK(in(u, 0xC0, 0xA0, 0, 0, 3).data == Bytes({1, 7, 2}));
  CHECK_EQ(read1(u, 0xA6, 0), 3);
  CHECK_EQ(u.bootFlash().restoreId(), 3);
  CHECK_EQ(u.bootFlash().bootSelector(), 3);
}

// 03 section 9.6 / SPEC E.3: an interrupted download of the selected id
// leaves the unit in update mode at every start; of another id, the unit
// starts its restore image. The image can then be written again.
TEST(xmos_incomplete_image_fallback) {
  Bytes newImg = makeXmosImage(1, 30000, 7);
  {
    Unit u(appConfig(1));
    enterUpdate(u);
    arm(u, 0);
    for (uint16_t b = 0; b < 100; b++) {  // 100 of 469 blocks, then the unit loses power
      out(u, 0x21, 1, b, 0, Bytes(newImg.begin() + b * 64, newImg.begin() + b * 64 + 64), 10000);
      getStatus(u);
    }
    u.powerCycle();
    u.advanceMs(12000);
    bool crcOk = true;
    CHECK(imagePresent(u, 1, &crcOk));
    CHECK(!crcOk);
    CHECK_EQ(u.identity().pid, 0xFFFE);
    u.powerCycle();
    u.advanceMs(12000);
    CHECK_EQ(u.identity().pid, 0xFFFE);
    CHECK(u.bootFlash().factoryIntact());
    // repeat the flow from update mode: it completes
    XmosImageInfo info;
    info.version[0] = 1; info.version[1] = 6; info.version[2] = 0x48;
    arm(u, 0);
    CHECK_EQ(download(u, newImg), 2);
    endXmos(u, 1);
    CHECK_EQ(u.identity().pid, 0x0D);
    CHECK(flashHolds(u, newImg));
  }
  {
    Bytes other = makeXmosImage(3, 30000, 8);
    Unit u(appConfig(1));
    enterUpdate(u);
    arm(u, 0);
    for (uint16_t b = 0; b < 100; b++) {
      out(u, 0x21, 1, b, 0, Bytes(other.begin() + b * 64, other.begin() + b * 64 + 64), 10000);
      getStatus(u);
    }
    u.powerCycle();
    u.advanceMs(12000);
    CHECK_EQ(u.identity().pid, 0x0D);
    CHECK(!u.frontPanelSelectMode(9));
  }
}

// BL flash_interface.c:127-150: 0xF2 copies the restore id only if an image
// with that id exists; 0xF3 stores any id unchecked (:154-198).
TEST(restore_id_and_boot_selector_rules) {
  Unit u(updateConfig());
  CHECK_EQ(u.bootFlash().bootSelector(), 1);  // copied at bootloader start
  out(u, 0x40, 0xF3, 9, 0);
  u.advanceMs(200);
  CHECK_EQ(u.bootFlash().restoreId(), 9);
  out(u, 0x40, 0xF2, 0, 0);
  u.advanceMs(200);
  CHECK_EQ(u.bootFlash().bootSelector(), 1);  // 9 names no image: unchanged
  out(u, 0x40, 0xF3, 4, 0);
  u.advanceMs(200);
  out(u, 0x40, 0xF2, 0, 0);
  u.advanceMs(200);
  CHECK_EQ(u.bootFlash().bootSelector(), 4);
  out(u, 0x40, 0xF0, 0, 0);
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x10);
  // restore id 0 is "always valid" (flash_interface.c:85-88): the unit stays in update mode
  enterUpdate(u);
  out(u, 0x40, 0xF3, 0, 0);
  u.advanceMs(200);
  endFpga(u);
  CHECK_EQ(u.identity().pid, 0xFFFE);
}

// A file whose header id is 0 erases nothing and starts no image add
// (flash_interface.c:454-457); the unit still answers as if it had written.
TEST(xmos_download_with_header_id_zero_writes_nothing) {
  Bytes img = makeXmosImage(0, 20000, 5);
  Unit u(updateConfig());
  arm(u, 0);
  uint64_t programsBefore = u.bootFlash().pagePrograms;
  CHECK_EQ(download(u, img), 2);
  CHECK(!flashHolds(u, img));
  CHECK_EQ(u.bootFlash().pagePrograms, programsBefore);
  for (int id = 1; id <= 4; id++) CHECK(flashHolds(u, fx().xmos[id]));
}

// ------------------------------- FPGA "configures from flash" after restart

TEST(fpga_module_update_changes_reported_version) {
  Unit u(appConfig(1));
  CHECK_EQ(read1(u, 0xA0, 3), 0x06);
  enterUpdate(u);
  arm(u, 3);
  CHECK_EQ(download(u, fx().modNew), 2);
  endFpga(u);
  CHECK_EQ(u.identity().pid, 0x0D);
  CHECK_EQ(read1(u, 0xA0, 3), 0x0F);
  CHECK_EQ(read1(u, 0xA0, 2), 0x33);
  CHECK_EQ(read1(u, 0xA0, 1), 0x73);
  CHECK(u.app().moduleImage[1] == "synthetic-mod-new");
}

// An interrupted module write leaves that module unconfigured (SPEC E.4).
TEST(fpga_partial_module_write_leaves_module_unloaded) {
  Unit u(appConfig(1));
  enterUpdate(u);
  arm(u, 3);
  const Bytes& f = fx().modNew;
  for (uint16_t b = 0; b < 20; b++) {
    out(u, 0x21, 1, b, 0, Bytes(f.begin() + b * 64, f.begin() + b * 64 + 64), 10000);
    getStatus(u);
  }
  u.powerCycle();
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x0D);
  CHECK(!u.app().moduleLoaded[1]);
  CHECK(u.app().moduleLoaded[0]);
  CHECK_EQ(read1(u, 0xA1, 1), 4);  // type still reported by the main FPGA
}

// 512-byte-page module flash (SPEC E.4, INFERRED): the unit reports success,
// the flash does not hold the image, the module does not configure.
TEST(fpga_write_to_512_byte_page_module) {
  UnitConfig c = appConfig(1);
  c.slot[1].flash.page512 = true;
  Unit u(c);
  CHECK_EQ(read1(u, 0xF3, 0), 0xB5);
  CHECK(u.app().moduleLoaded[1]);
  enterUpdate(u);
  arm(u, 3);
  CHECK_EQ(download(u, fx().modNew), 2);
  Bytes got = u.fpgaFlash(FlashId::Slot2Fpga).linear(0, fx().modNew.size());
  CHECK(got != fx().modNew);
  endFpga(u);
  CHECK(!u.app().moduleLoaded[1]);
}

// The real files, read in place: Apogee's AD16 module image written to slot
// 2 with SPEC B.5's numbers (5337 full blocks, a 50-byte block, zero-length
// block 5338), then the unit restarts and reports F.
TEST(real_module_image_download_and_version_after_restart) {
  Bytes f = shipped("optionfpga_ad16.bin");
  CHECK_EQ(f.size(), 341618);
  if (f.size() != 341618) return;
  Unit u(appConfig(1));
  enterUpdate(u);
  arm(u, 3);
  size_t before = u.trace().size();
  CHECK_EQ(download(u, f), 2);
  // request count: (5337 + 1 + 1) DNLOAD, each followed by GETSTATUS
  CHECK_EQ(u.trace().size() - before, 2 * 5339);
  const Request& rem = u.trace()[u.trace().size() - 4].request;
  CHECK(rem.wValue == 5337 && rem.wLength == 50);
  const Request& z = u.trace()[u.trace().size() - 2].request;
  CHECK(z.wValue == 5338 && z.wLength == 0);
  const At45& chip = u.fpgaFlash(FlashId::Slot2Fpga);
  CHECK_EQ(chip.blockErases, 128);
  // 5338 blocks + 2 pad blocks = 341760 bytes = 647 pages and 144 bytes -> 648 page programs
  CHECK_EQ(chip.pagePrograms, 648);
  CHECK(chip.linear(0, f.size()) == f);
  endFpga(u);
  CHECK_EQ(read1(u, 0xA0, 3), 0x0F);
  CHECK(u.app().moduleImage[1] == "optionfpga_ad16.bin");
}

// Apogee's HD mode image written over the synthetic one (1952 blocks, zero-
// length block 1953), then the unit starts it: PID 0x0F, 1.6.48, image id 3.
TEST(real_hd_image_download_and_start) {
  Bytes f = shipped("SymphonyIOHDUpgrade.bin");
  CHECK_EQ(f.size(), 124928);
  if (f.size() != 124928) return;
  Unit u(appConfig(1));
  enterUpdate(u);
  arm(u, 0);
  size_t before = u.trace().size();
  CHECK_EQ(download(u, f), 2);
  CHECK_EQ(u.trace().size() - before, 2 * 1953);
  const Request& z = u.trace()[u.trace().size() - 2].request;
  CHECK(z.wValue == 1953 && z.wLength == 0);
  CHECK(flashHolds(u, f));
  CHECK(u.bootFlash().factoryIntact());
  endXmos(u, 3);
  CHECK_EQ(u.identity().pid, 0x0F);
  CHECK_EQ(u.identity().bcdDevice, 0x1648);
  CHECK(in(u, 0xC0, 0xA0, 0, 0, 3).data == Bytes({0x01, 0x06, 0x48}));
  CHECK_EQ(read1(u, 0xA6, 0), 3);
  CHECK(u.app().imageKnown);
}

// ========================================================= fault injection

TEST(fault_fail_nth_request_matching_pattern) {
  Unit u(updateConfig());
  arm(u, 2);
  FaultRule f;
  f.bmRequestType = 0x21;
  f.bRequest = 1;
  f.nth = 3;
  f.label = "third DNLOAD";
  size_t idx = u.addFault(f);
  Bytes blk(64, 0x44);
  CHECK(out(u, 0x21, 1, 0, 0, blk, 10000).result == Result::Ok);
  getStatus(u);
  CHECK(out(u, 0x21, 1, 1, 0, blk, 10000).result == Result::Ok);
  getStatus(u);
  CHECK_EQ(u.bootloader().dfuState, 5);
  Reply r = out(u, 0x21, 1, 2, 0, blk, 10000);
  CHECK(r.result == Result::TransferError);
  CHECK_EQ(u.bootloader().dfuState, 5);  // the unit never saw it
  CHECK(u.trace().back().fault == "third DNLOAD");
  CHECK_EQ(u.fault(idx).fired, 1);
  CHECK(out(u, 0x21, 1, 2, 0, blk, 10000).result == Result::Ok);  // count = 1: only that one
}

TEST(fault_timeout_stall_and_executed_but_lost) {
  Unit u(updateConfig());
  FaultRule t;
  t.bRequest = 5;
  t.action = FaultRule::Action::Timeout;
  u.addFault(t);
  Reply r = in(u, 0xA1, 5, 0, 0, 1, 5000);
  CHECK(r.result == Result::Timeout);
  CHECK_EQ(r.elapsedUs, 5000000);
  u.clearFaults();
  FaultRule s;
  s.bmRequestType = 0x40;
  s.wValue = 2;
  s.action = FaultRule::Action::Stall;
  u.addFault(s);
  CHECK(out(u, 0x40, 0xF4, 1, 0).result == Result::Ok);  // pattern does not match wValue 1
  CHECK(out(u, 0x40, 0xF4, 2, 0).result == Result::Stall);
  CHECK(u.bootloader().selectedFlash == FlashId::MainFpga);
  u.clearFaults();
  u.advanceMs(200);
  FaultRule e;  // the unit executes DETACH, the host sees a failure
  e.bRequest = 0;
  e.bmRequestType = 0x21;
  e.deviceExecutes = true;
  u.addFault(e);
  CHECK(out(u, 0x21, 0, 0, 0).result == Result::TransferError);
  CHECK_EQ(u.bootloader().dfuState, 1);
}

TEST(fault_any_request_fails_forever) {
  Unit u(appConfig());
  FaultRule f;
  f.count = 0;  // every request from the first match on
  f.mode = Mode::App;
  u.addFault(f);
  CHECK(in(u, 0xC0, 0xA0, 0, 0, 3).result == Result::TransferError);
  CHECK(out(u, 0x40, 0xF1, 0, 0).result == Result::TransferError);
  u.advanceMs(12000);
  CHECK_EQ(u.identity().pid, 0x0D);  // 0xF1 never reached the unit
}

TEST(fault_device_vanishes) {
  Unit u(updateConfig());
  arm(u, 2);
  FaultRule f;
  f.bmRequestType = 0x21;
  f.bRequest = 1;
  f.nth = 2;
  f.action = FaultRule::Action::Vanish;
  u.addFault(f);
  CHECK(out(u, 0x21, 1, 0, 0, Bytes(64, 1), 10000).result == Result::Ok);
  getStatus(u);
  CHECK(out(u, 0x21, 1, 1, 0, Bytes(64, 1), 10000).result == Result::NoDevice);
  CHECK(!u.identity().present);
  CHECK(u.mode() == Mode::Off);
  CHECK(in(u, 0xA1, 3, 0, 0, 6).result == Result::NoDevice);
  CHECK(u.events().back().kind == Event::Kind::PowerOff);
  u.powerOn();
  u.advanceMs(12000);
  CHECK(u.identity().present);
  CHECK(!u.app().moduleLoaded[0]);  // slot 1 was erased by block 0
}

// 03 section 7.2: no chip on the chip select. A-MISO low: the erase loop of
// block 0 never ends and the bootloader stops answering until power-cycled.
// A-MISO high: the unit reports success having written nothing.
TEST(fault_flash_absent_on_a_chip_select) {
  UnitConfig c = updateConfig();
  c.slot[1].type = BoardType::None;
  c.slot[1].flash.present = false;
  {
    Unit u(c);
    arm(u, 3);
    CHECK_EQ(getState(u), 2);  // the failed id check does not stop DETACH (dfu.xc:33)
    Reply r = out(u, 0x21, 1, 0, 0, Bytes(64, 1), 10000);
    CHECK(r.result == Result::Timeout);
    CHECK(u.bootloader().hung);
    CHECK(in(u, 0xA1, 3, 0, 0, 6, 10000).result == Result::Timeout);
    CHECK(out(u, 0x40, 0xF0, 0, 0).result == Result::Timeout);
    bool hangEvent = false;
    for (const Event& e : u.events()) hangEvent = hangEvent || e.kind == Event::Kind::Hang;
    CHECK(hangEvent);
    u.powerCycle();
    u.advanceMs(12000);
    CHECK_EQ(u.identity().pid, 0x0D);
  }
  c.assume.absentFlashMisoHigh = true;
  {
    Unit u(c);
    arm(u, 3);
    CHECK_EQ(download(u, fx().modNew), 2);
    CHECK(!u.bootloader().hung);
    CHECK_EQ(u.fpgaFlash(FlashId::Slot2Fpga).pagePrograms, 0);
  }
}

// SPEC B.5 D0/S0: a slow erase outlasts the 10 s timeout of block 0. The
// block is not resent; GETSTATUS waits for the bootloader and reports state 5.
TEST(fault_slow_erase_times_out_block_zero) {
  UnitConfig c = updateConfig();
  c.slot[0].flash.blockEraseUs = 100000;  // 128 x 100 ms = 12.8 s
  Unit u(c);
  arm(u, 2);
  Reply d0 = out(u, 0x21, 1, 0, 0, Bytes(64, 0x10), 10000);
  CHECK(d0.result == Result::Timeout);
  CHECK_EQ(d0.elapsedUs, 10000000);
  Reply st = in(u, 0xA1, 3, 0, 0, 6, 10000);
  CHECK(st.result == Result::Ok);
  CHECK(isStatus(st.data, 5));
  CHECK(st.elapsedUs > 3000000 && st.elapsedUs < 3200000);  // 12.8 s + 0.25 s - 10 s
  CHECK_EQ(u.fpgaFlash(FlashId::Slot1Fpga).blockErases, 128);
  // A-BUSY: a request abandoned while the thread is busy is lost by default
  UnitConfig c2 = c;
  Unit v(c2);
  arm(v, 2);
  out(v, 0x21, 1, 0, 0, Bytes(64, 0x10), 10000);
  CHECK(out(v, 0x21, 6, 0, 0, {}, 1000).result == Result::Timeout);  // ABORT, abandoned after 1 s
  v.advanceMs(5000);
  CHECK_EQ(v.bootloader().dfuState, 3);
  c2.assume.busyEp0 = Assumptions::BusyEp0::RunsLater;
  Unit w(c2);
  arm(w, 2);
  out(w, 0x21, 1, 0, 0, Bytes(64, 0x10), 10000);
  CHECK(out(w, 0x21, 6, 0, 0, {}, 1000).result == Result::Timeout);
  w.advanceMs(5000);
  CHECK_EQ(w.bootloader().dfuState, 2);  // it ran after the erase
}

// dfu.xc:136-149: a first block whose number is not a multiple of four never
// sets subPagesLeft; the zero-length block then pads about 2^32 times.
TEST(first_block_number_not_multiple_of_four_then_zero_length_hangs) {
  Unit u(updateConfig());
  arm(u, 2);
  CHECK(out(u, 0x21, 1, 1, 0, Bytes(64, 0x10), 10000).result == Result::Ok);
  getStatus(u);
  CHECK(out(u, 0x21, 1, 2, 0, {}, 10000).result == Result::Timeout);
  CHECK(u.bootloader().hung);
}

// ================================================================ records

TEST(trace_events_and_final_flash_contents_are_recorded) {
  Unit u(appConfig(1));
  read1(u, 0xA0, 1);
  enterUpdate(u);
  arm(u, 3);
  download(u, fx().modNew);
  endFpga(u);
  const auto& tr = u.trace();
  CHECK(tr.size() > 80);
  bool ordered = true, seqOk = true;
  for (size_t i = 0; i < tr.size(); i++) {
    seqOk = seqOk && tr[i].seq == i + 1;
    ordered = ordered && tr[i].endUs >= tr[i].startUs && (i == 0 || tr[i].startUs >= tr[i - 1].endUs);
    ordered = ordered && tr[i].reply.elapsedUs == tr[i].endUs - tr[i].startUs;
  }
  CHECK(seqOk);
  CHECK(ordered);
  CHECK(tr[0].mode == Mode::App && tr[0].vid == 0x0C60 && tr[0].pid == 0x0D);
  CHECK(tr[0].reply.data == Bytes({0x73}));
  CHECK(tr[1].request.bRequest == 0xF1 && !tr[1].effects.empty());
  CHECK(tr[2].mode == Mode::Update && tr[2].vid == 0xFFFF && tr[2].pid == 0xFFFE);
  // 12 s between the 0xF1 and the next request
  CHECK(tr[2].startUs - tr[1].endUs == 12000000);
  int enumerations = 0, resets = 0, busResets = 0;
  for (const Event& e : u.events()) {
    if (e.kind == Event::Kind::Enumerate) enumerations++;
    if (e.kind == Event::Kind::Reset) resets++;
    if (e.kind == Event::Kind::BusReset) busResets++;
  }
  CHECK_EQ(resets, 3);        // power on, enter update mode, 0xF0
  CHECK_EQ(enumerations, 4);  // app, update, after host re-enumeration, app
  CHECK_EQ(busResets, 1);
  std::ostringstream os;
  u.dump(os);
  std::string text = os.str();
  CHECK(text.find("== requests ==") != std::string::npos);
  CHECK(text.find("slot2-fpga") != std::string::npos);
  CHECK(text.find("21 01 00 00 00 00 40 00") != std::string::npos);  // block 0 as SPEC writes requests
  CHECK(text.find("factory intact") != std::string::npos);
  // final flash contents are readable: slot 2 holds the new image, slot 1 the old
  CHECK(u.fpgaFlash(FlashId::Slot2Fpga).linear(0, fx().modNew.size()) == fx().modNew);
  CHECK(u.fpgaFlash(FlashId::Slot1Fpga).linear(0, fx().modA.size()) == fx().modA);
}

int main(int argc, char** argv) { return t::runAll(argc > 1 ? argv[1] : nullptr); }
