// Stage 3 unit tests: decisions, refusals, the image table and its checks,
// the request guard, host inspection, log parsing.
//
// Expected values are typed from SPEC.md (sections A.3, A.4, A.5, B.5, C,
// E) or read from Apogee's files and version list in place.
#include "support.hpp"

#include "host_inspect.hpp"

using namespace symfw;
using namespace es;

namespace {

Reads ownerReads() {  // SPEC F: the owner's unit as B.2 would report it
  Reads r;
  r.have = true;
  r.pid = 0x000D;
  r.xmos[0] = 0x01; r.xmos[1] = 0x06; r.xmos[2] = 0x48;
  r.mainFpga = 0x73;
  r.boardType[0] = 2; r.boardType[1] = 4;
  r.statusRead[0] = r.statusRead[1] = true;
  r.status[0] = r.status[1] = 0xB4;
  r.revRead[0] = r.revRead[1] = true;
  r.hwRev[0] = 3; r.hwRev[1] = 1;
  r.moduleRead[0] = r.moduleRead[1] = true;
  r.moduleFpga[0] = 0x33; r.moduleFpga[1] = 0x06;
  r.imageIdRead = true;
  r.imageId = 1;
  return r;
}

}  // namespace

// ------------------------------------------------------------- decisions

TEST(decide_can_report_page_size_rule) {
  // SPEC A.3 item 3: major > 1 yes; 1.6.x iff build >= 0x43; 1.x (x != 6) iff build > 6; major 0 no.
  struct { uint8_t v[3]; bool want; } cases[] = {
      {{2, 0, 0}, true},    {{3, 9, 1}, true},    {{1, 6, 0x48}, true}, {{1, 6, 0x43}, true},
      {{1, 6, 0x42}, false}, {{1, 6, 0x00}, false}, {{1, 5, 7}, true},   {{1, 5, 6}, false},
      {{1, 7, 0x50}, true}, {{1, 2, 0x15}, true},  {{1, 0, 6}, false},  {{0, 6, 0x48}, false},
      {{0, 0, 0xFF}, false}};
  for (auto& c : cases) CHECK_EQ(canReportPageSize(c.v), c.want);
}

TEST(decide_page_size_from_status_byte_d9) {
  // SPEC B.2: only (status & 0x3C) == 0x34 is accepted; 0xB4 = 528, 0xB5 = 512.
  CHECK(pageSizeFromStatus(0xB4) == PageSize::P528);
  CHECK(pageSizeFromStatus(0xB5) == PageSize::P512);
  CHECK(pageSizeFromStatus(0x34) == PageSize::P528);  // not-ready bit clear, same density field
  CHECK(pageSizeFromStatus(0x00) == PageSize::Unknown);
  CHECK(pageSizeFromStatus(0xFF) == PageSize::Unknown);
  CHECK(pageSizeFromStatus(0x01) == PageSize::Unknown);
  CHECK(pageSizeFromStatus(0xAC) == PageSize::Unknown);  // another density
  int accepted = 0;
  for (int s = 0; s < 256; s++)
    if (pageSizeFromStatus(uint8_t(s)) != PageSize::Unknown) {
      accepted++;
      CHECK_EQ(s & 0x3C, 0x34);
    }
  CHECK_EQ(accepted, 16);
  // The original trusted bit 0 of anything: 0x00 read as 528 (D9).
  CHECK(originalPageSizeFromStatus(0x00) == PageSize::P528);
  CHECK(originalPageSizeFromStatus(0xFF) == PageSize::P512);
}

TEST(decide_safe_rule) {
  // SPEC A.3 item 4 / 07 section 3.4.
  Reads r = ownerReads();
  CHECK(!decide(r).safe);
  CHECK(std::string(decide(r).mainImage->file) == "symphonyiomainfpga.bin");
  // The unit cannot report page size.
  Reads old = r;
  old.xmos[2] = 0x42;
  old.statusRead[0] = old.statusRead[1] = false;
  CHECK(decide(old).safe);
  CHECK(std::string(decide(old).mainImage->file) == "SafeFPGAsymphonyiomainfpga.bin");
  // Either slot 512.
  for (int i = 0; i < 2; i++) {
    Reads p = r;
    p.status[i] = 0xB5;
    Decision d = decide(p);
    CHECK(d.safe);
    // Whole unit: main FPGA and both modules take the Safe names (GUI:1160-1167).
    CHECK(d.mainImage->safe && d.module[0].image->safe && d.module[1].image->safe);
  }
  // Unknown page size with a board installed.
  Reads u = r;
  u.status[0] = 0x00;
  CHECK(decide(u).safe);
  Reads notRead = r;
  notRead.statusRead[1] = false;
  CHECK(decide(notRead).safe);
  // Unknown page size in an empty slot does not trigger it.
  Reads empty = r;
  empty.boardType[1] = 0;
  empty.statusRead[1] = false;
  CHECK(!decide(empty).safe);
  Reads mic = r;
  mic.boardType[0] = 1;  // MicPre8: not "installed" for this rule (GUI:1006-1025)
  mic.statusRead[0] = false;
  CHECK(!decide(mic).safe);
}

TEST(decide_module_image_by_board_type_and_revision) {
  // SPEC A.3 item 5 and the "Selected when" column of section C.
  struct { uint8_t type, rev; const char* normal; const char* safe; } cases[] = {
      {3, 7, "optionfpga_p2.bin", "SafeFPGAoptionfpga_p2.bin"},
      {3, 1, "optionfpga_p3.bin", "SafeFPGAoptionfpga_p3.bin"},
      {3, 0, "optionfpga_p3.bin", "SafeFPGAoptionfpga_p3.bin"},
      {2, 7, "optionfpga_p2.bin", "SafeFPGAoptionfpga_p2.bin"},
      {2, 3, "optionfpga_p3.bin", "SafeFPGAoptionfpga_p3.bin"},
      {4, 0, "optionfpga_ad16.bin", "SafeFPGAoptionfpga_ad16.bin"},
      {4, 7, "optionfpga_ad16.bin", "SafeFPGAoptionfpga_ad16.bin"},
      {5, 1, "optionfpga_da16.bin", "SafeFPGAoptionfpga_da16.bin"},
      {6, 1, "optionfpga_16x16.bin", "SafeFPGAoptionfpga_16x16.bin"},
      {7, 1, "optionfpga_analog_2x6.bin", "SafeFPGAoptionfpga_analog_2x6.bin"}};
  for (auto& c : cases) {
    Reads r = ownerReads();
    r.boardType[1] = c.type;
    r.hwRev[1] = c.rev;
    Decision d = decide(r);
    CHECK(d.module[1].image && std::string(d.module[1].image->file) == c.normal);
    r.status[1] = 0xB5;
    d = decide(r);
    CHECK(d.module[1].image && std::string(d.module[1].image->file) == c.safe);
  }
  // Board type 0 or 1: no module image, row "NA".
  for (uint8_t t : {uint8_t(0), uint8_t(1), uint8_t(8), uint8_t(0xFF)}) {
    Reads r = ownerReads();
    r.boardType[1] = t;
    r.statusRead[1] = r.revRead[1] = r.moduleRead[1] = false;
    Decision d = decide(r);
    CHECK(d.module[1].image == nullptr);
    CHECK(d.module[1].mark == Mark::NotApplicable);
    CHECK(moduleImageKey(t, 3).empty());
  }
}

TEST(decide_version_comparison_is_equality_only) {
  // SPEC A.3 items 1, 2, 6 and the target table.
  Reads r = ownerReads();
  Decision d = decide(r);
  CHECK(d.xmos == Mark::No);
  CHECK(d.main == Mark::No);
  CHECK(d.module[0].mark == Mark::No);   // 33 == 33
  CHECK(d.module[1].mark == Mark::Yes);  // 6 != F
  CHECK(d.anyYes());
  // A NEWER version is still "Yes": never "older than".
  Reads newer = r;
  newer.xmos[2] = 0x49;
  newer.mainFpga = 0x75;
  newer.moduleFpga[0] = 0x34;
  d = decide(newer);
  CHECK(d.xmos == Mark::Yes);
  CHECK(d.main == Mark::Yes);
  CHECK(d.module[0].mark == Mark::Yes);
  // Each byte of the XMOS version matters.
  for (int i = 0; i < 3; i++) {
    Reads x = r;
    x.xmos[i] ^= 1;
    if (canReportPageSize(x.xmos)) CHECK(decide(x).xmos == Mark::Yes);
  }
  // Main FPGA 73 on a unit that takes the Safe set (list value 74): Yes; 74: No.
  Reads safe = r;
  safe.status[0] = 0xB5;
  CHECK(decide(safe).main == Mark::Yes);
  safe.mainFpga = 0x74;
  CHECK(decide(safe).main == Mark::No);
  // Safe module list values: p3 31, ad16 E.
  safe.moduleFpga[0] = 0x31;
  safe.moduleFpga[1] = 0x0E;
  d = decide(safe);
  CHECK(d.module[0].mark == Mark::No);
  CHECK(d.module[1].mark == Mark::No);
  CHECK(!d.anyYes());
}

TEST(decide_unit_that_cannot_report_page_size_defers_modules) {
  // SPEC A.3 item 7: XMOS first, modules decided afterwards ("TBD").
  Reads r = ownerReads();
  r.xmos[2] = 0x40;
  r.statusRead[0] = r.statusRead[1] = false;
  Decision d = decide(r);
  CHECK(!d.canReport);
  CHECK(d.xmos == Mark::Yes);
  CHECK(d.module[0].mark == Mark::Unknown);
  CHECK(d.module[1].mark == Mark::Unknown);
}

TEST(decide_force_rules) {
  // SPEC A.4 (GUI:1839-1892).
  Reads r = ownerReads();
  r.moduleFpga[1] = 0x0F;  // everything current
  Decision d = decide(r);
  CHECK(!d.anyYes());
  applyForce(d);
  CHECK(d.xmos == Mark::Yes);
  CHECK(d.main == Mark::Yes);
  CHECK(d.module[0].mark == Mark::Unknown);  // re-evaluated later, never forced blindly
  CHECK(d.module[1].mark == Mark::Unknown);
  // fDoNotForce: a 512-byte-page module is set to "No" (GUI:1192-1224, 1855).
  Reads p = r;
  p.status[0] = 0xB5;
  d = decide(p);
  CHECK(d.module[0].doNotForce);
  CHECK(!d.module[1].doNotForce);
  applyForce(d);
  CHECK(d.module[0].mark == Mark::No);
  CHECK(d.module[1].mark == Mark::Unknown);
  // An empty slot stays NA.
  Reads e = r;
  e.boardType[1] = 0;
  e.statusRead[1] = e.revRead[1] = e.moduleRead[1] = false;
  d = decide(e);
  applyForce(d);
  CHECK(d.module[1].mark == Mark::NotApplicable);
}

TEST(decide_update_mode_unit) {
  // SPEC A.3 item 1: no readable version, all five "Yes".
  Decision d = decideUpdateMode();
  CHECK(d.xmos == Mark::Yes);
  CHECK(d.main == Mark::Unknown);
  CHECK(d.module[0].mark == Mark::Unknown && d.module[1].mark == Mark::Unknown);
}

TEST(decide_section_order_per_running_mode) {
  // SPEC A.5 table, typed here: file and the id given to the end sequence.
  struct Row { const char* file; uint32_t id; };
  const Row HD{"SymphonyIOHDUpgrade.bin", 3}, SA{"SymphonyIOStandaloneUpgrade.bin", 2},
      USB{"SymphonyIOUSBAudioUpgrade.bin", 4}, ETH{"EthernetFunctionalTestUpgrade.bin", 1},
      SYM{"SymphonyIOUpgrade.bin", 1};
  struct { uint32_t running; Row rows[5]; } table[] = {
      {1, {HD, SA, USB, ETH, SYM}},   // Symphony
      {0, {HD, SA, USB, ETH, SYM}},   // update mode
      {2, {SYM, HD, USB, ETH, SA}},   // Standalone
      {3, {SYM, SA, USB, ETH, HD}},   // Pro Tools HD
      {4, {SYM, HD, SA, ETH, USB}}};  // USB Audio
  for (auto& t : table) {
    std::vector<XmosSection> o = xmosOrder(t.running);
    CHECK_EQ(o.size(), 5);
    for (size_t i = 0; i < 5 && i < o.size(); i++) {
      CHECK(std::string(o[i].image->file) == t.rows[i].file);
      CHECK_EQ(o[i].endId, t.rows[i].id);
    }
    // The image of the mode the unit is in goes last.
    if (t.running) CHECK_EQ(o.back().image->headerId, t.running);
  }
  CHECK_EQ(imageIdOfPid(0x0D), 1);
  CHECK_EQ(imageIdOfPid(0x0E), 2);
  CHECK_EQ(imageIdOfPid(0x0F), 3);
  CHECK_EQ(imageIdOfPid(0x10), 4);
  CHECK_EQ(imageIdOfPid(0x11), 0);  // never searched (SPEC B.1)
  CHECK_EQ(imageIdOfPid(0x12), 0);
  for (uint32_t id = 1; id <= 4; id++) CHECK_EQ(imageIdOfPid(pidOfImageId(id)), id);
}

// --------------------------------------------------------------- refusals

TEST(refuse_module_write_e4) {
  Reads r = ownerReads();
  const ImageSpec* ad16 = findImage("optionfpga_ad16.bin");
  const ImageSpec* p3 = findImage("optionfpga_p3.bin");
  CHECK(refuseModuleWrite(r, 1, ad16).empty());
  CHECK(refuseModuleWrite(r, 0, p3).empty());
  // Nothing recorded.
  CHECK(!refuseModuleWrite(Reads(), 1, ad16).empty());
  // Board type not 2..7 (an empty slot is never written).
  for (uint8_t t : {uint8_t(0), uint8_t(1), uint8_t(8)}) {
    Reads e = r;
    e.boardType[1] = t;
    CHECK(has(refuseModuleWrite(e, 1, ad16), "board type"));
  }
  // Status byte not plausible while the unit claims it can report it.
  for (uint8_t s : {uint8_t(0x00), uint8_t(0xFF), uint8_t(0x80)}) {
    Reads e = r;
    e.status[1] = s;
    CHECK(has(refuseModuleWrite(e, 1, findImage("SafeFPGAoptionfpga_ad16.bin")), "not a plausible status"));
  }
  // One of the four values missing.
  Reads m = r; m.revRead[1] = false;
  CHECK(has(refuseModuleWrite(m, 1, ad16), "not all recorded"));
  m = r; m.moduleRead[1] = false;
  CHECK(has(refuseModuleWrite(m, 1, ad16), "not all recorded"));
  m = r; m.statusRead[1] = false;
  CHECK(has(refuseModuleWrite(m, 1, ad16), "not all recorded"));
  // Wrong family or wrong board key.
  CHECK(has(refuseModuleWrite(r, 1, findImage("SafeFPGAoptionfpga_ad16.bin")), "the rule gives optionfpga_ad16.bin"));
  CHECK(has(refuseModuleWrite(r, 1, findImage("optionfpga_da16.bin")), "the rule gives optionfpga_ad16.bin"));
  CHECK(has(refuseModuleWrite(r, 0, findImage("optionfpga_p2.bin")), "the rule gives optionfpga_p3.bin"));
  // 512-byte pages: the rule gives the Safe file, the normal one is refused.
  Reads p = r; p.status[1] = 0xB5;
  CHECK(has(refuseModuleWrite(p, 1, ad16), "SafeFPGAoptionfpga_ad16.bin"));
  CHECK(refuseModuleWrite(p, 1, findImage("SafeFPGAoptionfpga_ad16.bin")).empty());
  // Not a module image at all.
  CHECK(!refuseModuleWrite(r, 1, findImage("symphonyiomainfpga.bin")).empty());
  CHECK(!refuseModuleWrite(r, 1, findImage("SymphonyIOUpgrade.bin")).empty());
  CHECK(!refuseModuleWrite(r, 1, nullptr).empty());
  // E.5: no module write while the main FPGA version does not read back.
  Reads blank = r; blank.mainFpga = 0x00;
  CHECK(has(refuseModuleWrite(blank, 1, ad16), "main FPGA version does not read back"));
}

TEST(refuse_main_fpga_write_e5) {
  Reads r = ownerReads();
  CHECK(refuseMainWrite(r, findImage("symphonyiomainfpga.bin")).empty());
  CHECK(has(refuseMainWrite(r, findImage("SafeFPGAsymphonyiomainfpga.bin")), "the rule gives symphonyiomainfpga.bin"));
  CHECK(!refuseMainWrite(Reads(), findImage("symphonyiomainfpga.bin")).empty());
  CHECK(!refuseMainWrite(r, findImage("optionfpga_ad16.bin")).empty());
  // Safe decision cannot be made: an installed slot's status was not read.
  Reads m = r; m.statusRead[0] = false;
  CHECK(has(refuseMainWrite(m, findImage("SafeFPGAsymphonyiomainfpga.bin")), "Safe decision cannot be made"));
  Reads p = r; p.status[0] = 0xB5;
  CHECK(refuseMainWrite(p, findImage("SafeFPGAsymphonyiomainfpga.bin")).empty());
  CHECK(!refuseMainWrite(p, findImage("symphonyiomainfpga.bin")).empty());
}

TEST(refuse_xmos_write_e3) {
  // The id given to 40 F3 must be 1..4 and, except for the Ethernet image, equal header word 4.
  struct { const char* file; uint32_t id; } good[] = {{"SymphonyIOUpgrade.bin", 1}, {"SymphonyIOStandaloneUpgrade.bin", 2},
                                                     {"SymphonyIOHDUpgrade.bin", 3}, {"SymphonyIOUSBAudioUpgrade.bin", 4},
                                                     {"EthernetFunctionalTestUpgrade.bin", 1}};
  for (auto& g : good) {
    Bytes b = file(g.file);
    CHECK(!b.empty());
    for (uint32_t id = 0; id <= 6; id++) {
      std::string why = refuseXmosWrite(findImage(g.file), id, b);
      CHECK_EQ(why.empty(), id == g.id);
    }
  }
  Bytes hd = file("SymphonyIOHDUpgrade.bin");
  CHECK(!refuseXmosWrite(findImage("optionfpga_ad16.bin"), 3, hd).empty());
  CHECK(!refuseXmosWrite(nullptr, 3, hd).empty());
  // Bytes that are not the table's file for that entry.
  CHECK(!refuseXmosWrite(findImage("SymphonyIOHDUpgrade.bin"), 3, file("SymphonyIOUpgrade.bin")).empty());
}

// ------------------------------------------------------------ image table

TEST(images_table_is_spec_section_c) {
  CHECK_EQ(imageTable().size(), 19);
  int xmos = 0, mainN = 0, module = 0, safe = 0;
  for (const ImageSpec& s : imageTable()) {
    CHECK_EQ(std::strlen(s.sha256), 64);
    if (s.kind == ImageKind::Xmos) xmos++;
    if (s.kind == ImageKind::MainFpga) { mainN++; CHECK_EQ(s.size, 594450); }
    if (s.kind == ImageKind::Module) { module++; CHECK_EQ(s.size, s.safe ? 341580 : 341618); }
    if (s.safe) safe++;
    CHECK(findImage(s.file) == &s);
    CHECK(findImageBySha(s.sha256) == &s);
  }
  CHECK_EQ(xmos, 5); CHECK_EQ(mainN, 2); CHECK_EQ(module, 12); CHECK_EQ(safe, 7);
  // Spot rows typed from SPEC section C.
  CHECK_EQ(findImage("SymphonyIOUpgrade.bin")->size, 119296);
  CHECK_EQ(findImage("SymphonyIOHDUpgrade.bin")->size, 124928);
  CHECK_EQ(findImage("SymphonyIOStandaloneUpgrade.bin")->size, 130560);
  CHECK_EQ(findImage("SymphonyIOUSBAudioUpgrade.bin")->size, 129792);
  CHECK_EQ(findImage("EthernetFunctionalTestUpgrade.bin")->size, 127744);
  CHECK(std::string(findImage("optionfpga_ad16.bin")->sha256) == "b16ed540481097ea8f573288ddf7d00b6bbfe74a50d9807b6c576b460760257b");
  CHECK(std::string(findImage("SymphonyIOHDUpgrade.bin")->sha256) == "bfe3ad5c9b4444ab412ccf772860d7080ee0f9801e345224aad8487c762f3278");
  CHECK_EQ(findImage("EthernetFunctionalTestUpgrade.bin")->headerId, 6);
  CHECK_EQ(findImage("EthernetFunctionalTestUpgrade.bin")->endId, 1);
}

TEST(images_target_versions_match_spec_a3_and_apogee_version_list) {
  // SPEC A.3 table, typed.
  struct { const char* key; uint8_t normal, safe; } t[] = {{"main_fpga", 0x73, 0x74}, {"optionfpga_p2", 0x33, 0x31},
      {"optionfpga_p3", 0x33, 0x31}, {"ad16FPGA", 0x0F, 0x0E}, {"da16FPGA", 0x0A, 0x09}, {"adda16FPGA", 0x0A, 0x08},
      {"optionfpga_analog_2x6", 0x06, 0x05}};
  for (auto& r : t) {
    CHECK(findFpgaImage(r.key, false) && findFpgaImage(r.key, false)->version[0] == r.normal);
    CHECK(findFpgaImage(r.key, true) && findFpgaImage(r.key, true)->version[0] == r.safe);
  }
  // Apogee's own list, parsed by CoreFoundation (ref/flows.cpp), not by the engine.
  std::map<std::string, std::string> list = symref::loadUpdatesList(symref::versionsListPath());
  CHECK(!list.empty());
  for (const ImageSpec& s : imageTable()) {
    std::string prefix = s.safe ? "SafeFPGA" : "";
    CHECK(list[prefix + s.key] + ".bin" == s.file);
    if (s.kind == ImageKind::Xmos) continue;
    std::string vkey = prefix + (s.kind == ImageKind::MainFpga ? "fpga_main_version" : std::string(s.key) + "_version");
    CHECK_EQ(std::strtoul(list[vkey].c_str(), nullptr, 16), s.version[0]);
  }
  CHECK(list["xmos_symphony_version"] == "1.6.48");
  // The engine's own small plist reader agrees with CoreFoundation on every top-level string.
  Bytes raw;
  CHECK(readFile(symref::versionsListPath(), raw));
  std::map<std::string, std::string> mine = parsePlistStrings(raw);
  CHECK_EQ(mine.size(), list.size());
  for (auto& kv : list) CHECK(mine[kv.first] == kv.second);
}

TEST(images_block_numbers_of_spec_b5) {
  // SPEC B.5 "Per-file numbers", typed: size, full blocks, remainder, zero-length block wValue.
  struct { const char* file; uint32_t size, full, rem, zero; } t[] = {
      {"SymphonyIOUpgrade.bin", 119296, 1864, 0, 1865},        {"SymphonyIOHDUpgrade.bin", 124928, 1952, 0, 1953},
      {"SymphonyIOStandaloneUpgrade.bin", 130560, 2040, 0, 2041}, {"SymphonyIOUSBAudioUpgrade.bin", 129792, 2028, 0, 2029},
      {"EthernetFunctionalTestUpgrade.bin", 127744, 1996, 0, 1997}, {"symphonyiomainfpga.bin", 594450, 9288, 18, 9289},
      {"SafeFPGAsymphonyiomainfpga.bin", 594450, 9288, 18, 9289}, {"optionfpga_ad16.bin", 341618, 5337, 50, 5338},
      {"SafeFPGAoptionfpga_ad16.bin", 341580, 5337, 12, 5338}};
  for (auto& r : t) {
    Bytes b = file(r.file);
    CHECK_EQ(b.size(), r.size);
    std::vector<Rq> d = specDownload(b);
    // full blocks + optional remainder + zero-length, each followed by GETSTATUS
    CHECK_EQ(d.size(), 2 * (r.full + (r.rem ? 1 : 0) + 1));
    const Rq& z = d[d.size() - 2];
    CHECK_EQ(z.s[2] | (z.s[3] << 8), r.zero);
    CHECK_EQ(z.s[6], 0);
    if (r.rem) {
      const Rq& last = d[d.size() - 4];
      CHECK_EQ(last.s[2] | (last.s[3] << 8), r.full);
      CHECK_EQ(last.s[6], r.rem);
      CHECK_EQ(last.out.size(), r.rem);
    }
  }
}

TEST(images_all_19_shipped_files_pass_the_checks) {
  ImageStore store(imageDir());
  std::vector<std::string> failures;
  bool ok = store.verifyAll(failures);
  for (const std::string& f : failures) std::printf("    %s\n", f.c_str());
  CHECK(ok);
  int loaded = 0;
  for (const ImageSpec& s : imageTable()) {
    const Bytes* b = nullptr;
    std::string e;
    CHECK(store.load(s, b, e));
    if (b) {
      loaded++;
      CHECK_EQ(b->size(), s.size);
      CHECK(checkImage(s, *b).empty());
    }
  }
  CHECK_EQ(loaded, 19);
  CHECK(store.checkVersionsList().empty());
}

TEST(images_sha_size_and_structure_checks_refuse) {
  const ImageSpec* hd = findImage("SymphonyIOHDUpgrade.bin");
  Bytes good = file(hd->file);
  CHECK(checkImage(*hd, good).empty());
  // One bit anywhere: sha256.
  for (size_t at : {size_t(0), size_t(20), good.size() / 2, good.size() - 1}) {
    Bytes b = good;
    b[at] ^= 0x01;
    CHECK(has(checkImage(*hd, b), "sha256"));
  }
  Bytes shorter(good.begin(), good.end() - 1);
  CHECK(!checkImage(*hd, shorter).empty());
  // Another table file under this name.
  CHECK(has(checkImage(*hd, file("SymphonyIOUpgrade.bin")), "sha256"));

  // Size and structure checks, reached by giving the spec the sha of the altered bytes.
  auto with = [](const ImageSpec& base, const Bytes& bytes, std::string& shaStore) {
    ImageSpec s = base;
    shaStore = sha256Hex(bytes);
    s.sha256 = shaStore.c_str();
    return s;
  };
  std::string sha;
  {
    Bytes b = good; b.push_back(0);
    CHECK(has(checkImage(with(*hd, b, sha), b), "size"));
  }
  {
    ImageSpec s = with(*hd, good, sha);
    s.size = uint32_t(good.size());
    Bytes b = good; b[0] ^= 0xFF;
    s = with(*hd, b, sha);
    CHECK(has(checkImage(s, b), "first four bytes"));
  }
  {  // header word 4 (the image id) is not the table's
    ImageSpec s = with(*hd, good, sha);
    s.headerId = 2;
    CHECK(has(checkImage(s, good), "header word 4"));
  }
  {  // announced size does not fit the file
    Bytes b = good; b[13] ^= 0xFF; b[14] ^= 0xFF;  // bits 8..23 of the word: off by at least one page
    CHECK(has(checkImage(with(*hd, b, sha), b), "header word 3"));
  }
  {  // non-zero byte after the announced size
    Bytes b = good; b[b.size() - 1] = 0x55;
    CHECK(has(checkImage(with(*hd, b, sha), b), "after the announced size"));
  }
  const ImageSpec* mainS = findImage("symphonyiomainfpga.bin");
  const ImageSpec* mod = findImage("optionfpga_ad16.bin");
  const ImageSpec* safeMod = findImage("SafeFPGAoptionfpga_ad16.bin");
  Bytes mainB = file(mainS->file), modB = file(mod->file), safeB = file(safeMod->file);
  CHECK(checkImage(*mainS, mainB).empty() && checkImage(*mod, modB).empty() && checkImage(*safeMod, safeB).empty());
  {  // a module image is not accepted as a main FPGA image even with matching hash and size: device ID word
    ImageSpec s = with(*mainS, modB, sha);
    s.size = uint32_t(modB.size());
    CHECK(has(checkImage(s, modB), "device ID"));
    ImageSpec m = with(*mod, mainB, sha);
    m.size = uint32_t(mainB.size());
    CHECK(has(checkImage(m, mainB), "device ID"));
  }
  {  // Safe wrapper (32 FF) offered as a normal module image and the reverse
    ImageSpec s = with(*mod, safeB, sha);
    s.size = uint32_t(safeB.size());
    CHECK(!checkImage(s, safeB).empty());
    ImageSpec n = with(*safeMod, modB, sha);
    n.size = uint32_t(modB.size());
    CHECK(!checkImage(n, modB).empty());
  }
  {  // sync bytes moved
    Bytes b = modB; b[70] = 0xFF;
    CHECK(!checkImage(with(*mod, b, sha), b).empty());
  }
}

TEST(images_store_refuses_missing_directory_and_missing_file) {
  const ImageSpec* hd = findImage("SymphonyIOHDUpgrade.bin");
  const Bytes* b = nullptr;
  std::string e;
  ImageStore none("");
  CHECK(!none.load(*hd, b, e));
  CHECK(has(e, "no image directory"));
  ImageStore wrong("build/engine/tmp/does-not-exist");
  e.clear();
  CHECK(!wrong.load(*hd, b, e));
  CHECK(has(e, "cannot be read"));
  CHECK(!wrong.checkVersionsList().empty());
  std::vector<std::string> failures;
  CHECK(!wrong.verifyAll(failures));
  CHECK_EQ(failures.size(), 20);
}

// ------------------------------------------------------------------- guard

namespace {
Setup S(uint8_t type, uint8_t req, uint16_t value = 0, uint16_t index = 0, uint16_t length = 0) {
  Setup s;
  s.bmRequestType = type; s.bRequest = req; s.wValue = value; s.wIndex = index; s.wLength = length;
  return s;
}
std::string upd(const Guard& g, const Setup& s, size_t out = 0) {
  return g.check(0xFFFF, 0xFFFE, 0xFFFF, 0xFFFE, s, out, 5000, 5000, 0);
}
std::string app(const Guard& g, const Setup& s, size_t out = 0) {
  return g.check(0x0C60, 0x000D, 0x0C60, 0x000D, s, out, 5000, 5000, 0);
}
Guard armedFor(Target t, ImageKind k) {  // a session as B.4 leaves it
  Guard g;
  g.newBootloaderSession(true);
  g.declareDownload(t, k);
  if (imageTypeOf(t)) g.sent(0xFFFF, S(0x40, 0xF4, imageTypeOf(t)), Io::Ok);
  g.sent(0xFFFF, S(0x21, 0), Io::Ok);
  g.noteArmed();
  return g;
}
}  // namespace

TEST(guard_never_sent_to_update_mode_e2) {
  Guard g = armedFor(Target::Slot2, ImageKind::Module);
  // 0xF1 under any circumstances, with any value.
  for (uint16_t v : {uint16_t(0), uint16_t(1), uint16_t(3)}) CHECK(has(upd(g, S(0x40, 0xF1, v)), "0xF1 is never sent"));
  // Any IN vendor request (C0 F2 / C0 F3 are writes there).
  for (uint8_t req : {uint8_t(0xF1), uint8_t(0xF2), uint8_t(0xF3), uint8_t(0xA0), uint8_t(0xA6)})
    CHECK(has(upd(g, S(0xC0, req, 0, 0, 1)), "IN vendor request is never sent"));
  CHECK(!upd(g, S(0xA1, 2, 0, 0, 64)).empty());   // UPLOAD
  CHECK(!upd(g, S(0x21, 4)).empty());             // CLRSTATUS
  CHECK(!upd(g, S(0x21, 6)).empty());             // ABORT
  CHECK(!upd(g, S(0x01, 0x0B, 1, 0)).empty());    // SET_INTERFACE(0, alt 1)
  CHECK(!upd(g, S(0x00, 0x0B, 1, 0)).empty());
  CHECK(has(upd(g, S(0x21, 0)), "second DETACH"));
  CHECK(has(upd(g, S(0x40, 0xF4, 3)), "second image-type"));
  CHECK(!upd(g, S(0x00, 9, 0)).empty());          // SET_CONFIGURATION(0)
  CHECK(!upd(g, S(0x40, 0xF3, 0)).empty());       // restore id 0
  CHECK(!upd(g, S(0x40, 0xF3, 5)).empty());
  CHECK(!upd(g, S(0x40, 0xF6)).empty());
  CHECK(!upd(g, S(0xA1, 5, 0, 5, 1)).empty());    // wIndex 5
  CHECK(!upd(g, S(0x40, 0xF2, 0, 1)).empty());
  // What IS in the tables passes.
  CHECK(upd(g, S(0x00, 9, 1)).empty());
  CHECK(upd(g, S(0xA1, 5, 0, 0, 1)).empty());
  CHECK(upd(g, S(0xA1, 3, 0, 0, 6)).empty());
  CHECK(upd(g, S(0x40, 0xF2)).empty());
  CHECK(upd(g, S(0x40, 0xF0)).empty());
  CHECK(upd(g, S(0x40, 0xF5)).empty());
  for (uint16_t id = 1; id <= 4; id++) CHECK(upd(g, S(0x40, 0xF3, id)).empty());
  CHECK(upd(g, S(0x21, 1, 0, 0, 64), 64).empty());
}

TEST(guard_dnload_block_rules_r3) {
  Guard g = armedFor(Target::Slot2, ImageKind::Module);
  CHECK(has(upd(g, S(0x21, 1, 1, 0, 64), 64), "first DNLOAD block is not block 0"));
  CHECK(upd(g, S(0x21, 1, 0, 0, 64), 64).empty());
  g.sent(0xFFFF, S(0x21, 1, 0, 0, 64), Io::Timeout);  // even a block that timed out is never sent again
  CHECK(has(upd(g, S(0x21, 1, 0, 0, 64), 64), "already sent"));
  CHECK(upd(g, S(0x21, 1, 1, 0, 64), 64).empty());
  g.sent(0xFFFF, S(0x21, 1, 7, 0, 64), Io::Ok);
  for (uint16_t n = 0; n <= 7; n++) CHECK(has(upd(g, S(0x21, 1, n, 0, 64), 64), "already sent"));
  CHECK(upd(g, S(0x21, 1, 8, 0, 64), 64).empty());
  CHECK(!upd(g, S(0x21, 1, 8, 0, 65), 65).empty());   // longer than the transfer size
  CHECK(!upd(g, S(0x21, 1, 8, 0, 64), 63).empty());   // data length != wLength
  g.sent(0xFFFF, S(0x21, 1, 9, 0, 0), Io::Ok);        // zero-length block
  CHECK(has(upd(g, S(0x21, 1, 10, 0, 64), 64), "after the zero-length block"));
}

TEST(guard_dnload_needs_confirmed_selection_for_the_declared_flash) {
  const Setup d0 = S(0x21, 1, 0, 0, 64);
  // Not armed.
  Guard a;
  a.newBootloaderSession(true);
  a.declareDownload(Target::Slot2, ImageKind::Module);
  a.sent(0xFFFF, S(0x40, 0xF4, 3), Io::Ok);
  a.sent(0xFFFF, S(0x21, 0), Io::Ok);
  CHECK(has(upd(a, d0, 64), "before the bootloader answered dfuIDLE"));
  // FPGA target, image type never sent.
  Guard b;
  b.newBootloaderSession(true);
  b.declareDownload(Target::Slot2, ImageKind::Module);
  b.sent(0xFFFF, S(0x21, 0), Io::Ok);
  b.noteArmed();
  CHECK(has(upd(b, d0, 64), "without a confirmed image-type selection"));
  // Sent but not acknowledged (every failure result).
  for (Io io : {Io::Timeout, Io::Stall, Io::TransferError, Io::NoDevice, Io::NotResponding}) {
    Guard c;
    c.newBootloaderSession(true);
    c.declareDownload(Target::Slot2, ImageKind::Module);
    c.sent(0xFFFF, S(0x40, 0xF4, 3), io);
    c.sent(0xFFFF, S(0x21, 0), Io::Ok);
    c.noteArmed();
    CHECK(has(upd(c, d0, 64), "without a confirmed image-type selection"));
  }
  // Acknowledged, but for another flash than the declared target: all 6 wrong pairs.
  const Target fp[3] = {Target::MainFpga, Target::Slot1, Target::Slot2};
  for (Target declared : fp)
    for (Target selected : fp) {
      Guard c;
      c.newBootloaderSession(true);
      c.declareDownload(declared, declared == Target::MainFpga ? ImageKind::MainFpga : ImageKind::Module);
      // The guard would not have let this F4 out; record it as if it had been sent.
      c.sent(0xFFFF, S(0x40, 0xF4, imageTypeOf(selected)), Io::Ok);
      c.sent(0xFFFF, S(0x21, 0), Io::Ok);
      c.noteArmed();
      CHECK_EQ(upd(c, d0, 64).empty(), declared == selected);
    }
  // The F4 itself is refused for another flash than the declared one.
  Guard e;
  e.newBootloaderSession(true);
  e.declareDownload(Target::Slot2, ImageKind::Module);
  CHECK(!upd(e, S(0x40, 0xF4, 2)).empty());
  CHECK(!upd(e, S(0x40, 0xF4, 1)).empty());
  CHECK(!upd(e, S(0x40, 0xF4, 0)).empty());
  CHECK(!upd(e, S(0x40, 0xF4, 4)).empty());
  CHECK(upd(e, S(0x40, 0xF4, 3)).empty());
  Guard undeclared;
  undeclared.newBootloaderSession(true);
  CHECK(!upd(undeclared, S(0x40, 0xF4, 3)).empty());
  // Image kind must belong on the flash: a module image declared for the main FPGA, an XMOS image for a module.
  Guard k = armedFor(Target::MainFpga, ImageKind::Module);
  CHECK(has(upd(k, d0, 64), "does not belong"));
  Guard k2 = armedFor(Target::Slot1, ImageKind::Xmos);
  CHECK(has(upd(k2, d0, 64), "does not belong"));
  Guard k3 = armedFor(Target::Slot1, ImageKind::MainFpga);
  CHECK(has(upd(k3, d0, 64), "does not belong"));
  // An image-type request after DETACH is refused.
  Guard late;
  late.newBootloaderSession(true);
  late.declareDownload(Target::Slot2, ImageKind::Module);
  late.sent(0xFFFF, S(0x21, 0), Io::Ok);
  CHECK(has(upd(late, S(0x40, 0xF4, 3)), "after DETACH"));
}

TEST(guard_xmos_dnload_needs_a_session_with_default_selection) {
  const Setup d0 = S(0x21, 1, 0, 0, 64);
  Guard ok = armedFor(Target::Xmos, ImageKind::Xmos);
  CHECK(upd(ok, d0, 64).empty());
  // A session this run did not see start: an earlier 40 F4 may still be in force.
  Guard stale;
  stale.newBootloaderSession(false);
  stale.declareDownload(Target::Xmos, ImageKind::Xmos);
  stale.sent(0xFFFF, S(0x21, 0), Io::Ok);
  stale.noteArmed();
  CHECK(has(upd(stale, d0, 64), "did not see start"));
  // An image type was selected in this session.
  Guard typed;
  typed.newBootloaderSession(true);
  typed.declareDownload(Target::Xmos, ImageKind::Xmos);
  typed.sent(0xFFFF, S(0x40, 0xF4, 3), Io::TransferError);
  typed.sent(0xFFFF, S(0x21, 0), Io::Ok);
  typed.noteArmed();
  CHECK(has(upd(typed, d0, 64), "an image type was selected"));
  // A new session forgets all of it.
  typed.newBootloaderSession(true);
  CHECK(!typed.session().typeSent && !typed.session().detachSent && !typed.session().armed);
}

TEST(guard_r1_identity_and_r2_timeouts) {
  Guard g;
  // Handle is the bootloader, the table row is for app mode (and the reverse).
  CHECK(has(g.check(0xFFFF, 0xFFFE, 0x0C60, 0x000D, S(0x40, 0xF1), 0, 5000, 5000, 0), "the open device is FFFF:FFFE"));
  CHECK(has(g.check(0x0C60, 0x000D, 0xFFFF, 0xFFFE, S(0x40, 0xF2), 0, 5000, 5000, 0), "the open device is 0C60:000D"));
  CHECK(!g.check(0x0C60, 0x000F, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 5000, 5000, 0).empty());
  CHECK(!g.check(0x1234, 0x5678, 0x1234, 0x5678, S(0xC0, 0xA0, 0, 0, 3), 0, 5000, 5000, 0).empty());
  // Timeouts.
  CHECK(has(g.check(0x0C60, 0x000D, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 4999, 5000, 0), "timeout"));
  CHECK(has(g.check(0x0C60, 0x000D, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 5000, 150, 0), "timeout"));
  CHECK(has(g.check(0x0C60, 0x000D, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 0, 0, 0), "timeout"));
  CHECK(g.check(0x0C60, 0x000D, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 5000, 5000, 0).empty());
  // Not before 12 s after the unit appeared.
  g.setNotBefore(12000000);
  CHECK(has(g.check(0x0C60, 0x000D, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 5000, 5000, 11999999), "12 s"));
  CHECK(g.check(0x0C60, 0x000D, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), 0, 5000, 5000, 12000000).empty());
}

TEST(guard_app_mode_whitelist) {
  Guard g;
  // SPEC B.2 rows and B.3 row 3 pass.
  CHECK(app(g, S(0x40, 0x33, 0, 0, 1), 1).empty());
  CHECK(app(g, S(0xC0, 0xA0, 0, 0, 3)).empty());
  for (uint16_t i : {uint16_t(1), uint16_t(2), uint16_t(3), uint16_t(5), uint16_t(6)}) CHECK(app(g, S(0xC0, 0xA0, 0, i, 3)).empty());
  CHECK(app(g, S(0xC0, 0xA1, 0, 0, 1)).empty() && app(g, S(0xC0, 0xA1, 0, 1, 1)).empty());
  CHECK(app(g, S(0xC0, 0xF2, 0, 0, 1)).empty() && app(g, S(0xC0, 0xF3, 0, 0, 1)).empty());
  CHECK(app(g, S(0xC0, 0xA6, 0, 0, 1)).empty());
  CHECK(app(g, S(0x40, 0xF1)).empty());
  // Never: the write form of 0xA6 (changes the restore id and restarts), 0xCD (D2), 0xD0 (D3), 0xF0, 0xF4, 0xF5, class requests.
  CHECK(!app(g, S(0x40, 0xA6, 0, 0, 1), 1).empty());
  CHECK(!app(g, S(0x40, 0xCD, 0, 0x1234, 1), 1).empty());
  CHECK(!app(g, S(0xC0, 0xD0, 0, 0, 4)).empty());
  CHECK(!app(g, S(0x40, 0xF0)).empty());
  CHECK(!app(g, S(0x40, 0xF2)).empty());
  CHECK(!app(g, S(0x40, 0xF4, 3)).empty());
  CHECK(!app(g, S(0x40, 0xF5)).empty());
  CHECK(!app(g, S(0x21, 0)).empty());
  CHECK(!app(g, S(0x21, 1, 0, 0, 64), 64).empty());
  CHECK(!app(g, S(0xC0, 0xA0, 0, 4, 3)).empty());
  CHECK(!app(g, S(0xC0, 0xA0, 1, 0, 3)).empty());
  CHECK(!app(g, S(0x40, 0xF1, 0, 0, 1), 1).empty());
}

// --------------------------------------------------------- host inspection

TEST(host_inspection_finds_what_can_hold_the_unit) {
  auto none = [](const std::string&) { return false; };
  CHECK(findHolders({"Finder", "launchd", "coreaudiod", "Logic Pro X"}, none).empty());
  // Processes of GUI/KillDaemons.sh, case-insensitive.
  for (const char* p : {"usbApogeeDaemon", "symphonyIOUSBDaemon", "SymphonyIOUSBDaemon", "symphonyDaemon", "ApogeePopup"})
    CHECK_EQ(findHolders({"Finder", p}, none).size(), 1);
  // Maestro (Apogee's or this project's).
  CHECK_EQ(findHolders({"Maestro"}, none).size(), 1);
  CHECK_EQ(findHolders({"Apogee Maestro 2", "MaestroHelper"}, none).size(), 2);
  // A root process has no proc_name() for a non-root caller; its executable
  // path names it (the Maestro USB helper was missed this way on hardware).
  CHECK(processName("", "/usr/local/bin/MaestroVolumeProxy") == "MaestroVolumeProxy");
  CHECK(processName("MaestroApp", "/Applications/Maestro.app/Contents/MacOS/MaestroApp") == "MaestroApp");
  CHECK(processName("", "").empty());
  CHECK_EQ(findHolders({processName("", "/usr/local/bin/MaestroVolumeProxy")}, none).size(), 1);
  // This project's ThunderBridge DriverKit driver is not a holder.
  CHECK(findHolders({processName("", "/Library/SystemExtensions/C8D969A1-3A8B-4D59-A27E-B7E57D418D18/"
                                     "com.danielraffel.maestro.thunderbridge.dext/com.danielraffel.maestro.thunderbridge")},
                    none).empty());
  // launchd job files and the audio plug-in, by path.
  std::vector<std::string> asked;
  auto all = [&](const std::string& p) { asked.push_back(p); return true; };
  std::vector<HolderFinding> f = findHolders({}, all);
  CHECK_EQ(f.size(), 5);
  auto askedFor = [&](const char* p) { return std::find(asked.begin(), asked.end(), p) != asked.end(); };
  CHECK(askedFor("/Library/LaunchDaemons/com.usbApogeeDaemon.plist"));
  CHECK(askedFor("/Library/LaunchDaemons/com.SymphonyIOUSBDaemon.plist"));
  CHECK(askedFor("/Library/LaunchDaemons/com.symphonyDaemon.plist"));
  CHECK(askedFor("/Library/LaunchAgents/com.ApogeePopup.plist"));
  CHECK(askedFor("/Library/Audio/Plug-Ins/HAL/Apogee/Symphony Systems"));
  auto one = [](const std::string& p) { return p == "/Library/LaunchDaemons/com.symphonyDaemon.plist"; };
  f = findHolders({}, one);
  CHECK_EQ(f.size(), 1);
  CHECK(f.size() == 1 && has(f[0].what, "com.symphonyDaemon"));
}

TEST(host_inspection_classifies_usb_parent_fixtures) {
  UsbParentFact root;
  root.className = "AppleUSBXHCI Root Hub";
  root.hostController = true;
  root.location = 0x01000000;
  CHECK(classifyExternalHub({root}) == Tri::No);

  UsbParentFact external;
  external.className = "IOUSBHostDevice";
  external.vid = 0x1234;
  external.pid = 0x5678;
  external.location = 0x02000000;
  external.speed = 3;
  external.entryId = 42;
  external.hasVendorProduct = true;
  CHECK(classifyExternalHub({root, external}) == Tri::Yes);
  CHECK(has(describeUsbParent(external), "class=IOUSBHostDevice") && has(describeUsbParent(external), "entry=0x2A"));

  UsbParentFact second = external;
  second.entryId = 43;
  CHECK(classifyExternalHub({root, external, second}) == Tri::Yes);

  UsbParentFact dockHub = external;
  dockHub.className = "IOUSBHostDevice (dock internal hub)";
  dockHub.vid = 0x05AC;
  dockHub.pid = 0x1234;
  dockHub.entryId = 44;
  CHECK(classifyExternalHub({root, dockHub}) == Tri::Yes);
  CHECK(classifyExternalHub({}) == Tri::Unknown);
}

// --------------------------------------------------------------- log format

TEST(log_request_line_round_trips_and_is_flushed_in_two_parts) {
  ::mkdir("build", 0755); ::mkdir("build/engine", 0755); ::mkdir(kTmp, 0755);
  std::string path = std::string(kTmp) + "/unit-log.log";
  ParsedLog p;
  std::string e;
  {
    Log log;
    CHECK(log.open(path));
    log.header("tool", "t 1");
    log.header("arguments", "a b --c d: e");
    Setup s = S(0x21, 0x01, 0x14DA, 0, 3);
    log.requestBegin(123456, 0xFFFF, 0xFFFE, s, Bytes{0xAA, 0x00, 0xFF}, 10000, 10000);
    // Before the reply: the request is already on disk, marked incomplete.
    CHECK(parseLog(path, p, e));
    CHECK_EQ(p.requests.size(), 1);
    CHECK(p.requests.size() == 1 && !p.requests[0].complete);
    Transfer r;
    r.io = Io::Ok; r.transferred = 3; r.durationUs = 777;
    log.requestEnd(r);
    Setup g = S(0xA1, 0x03, 0, 0, 6);
    log.requestBegin(123999, 0xFFFF, 0xFFFE, g, {}, 10000, 10000);
    Transfer r2;
    r2.io = Io::Timeout; r2.durationUs = 10000000;
    log.requestEnd(r2);
    log.requestBegin(200000, 0x0C60, 0x000D, S(0xC0, 0xA0, 0, 0, 3), {}, 5000, 5000);
    Transfer r3;
    r3.io = Io::Ok; r3.data = Bytes{0x01, 0x06, 0x48}; r3.transferred = 3; r3.durationUs = 3300;
    log.requestEnd(r3);
    log.line('D', 5, "decision | reason: because\nsecond line");
  }
  p = ParsedLog();
  CHECK(parseLog(path, p, e));
  CHECK_EQ(p.requests.size(), 3);
  if (p.requests.size() == 3) {
    const LoggedRequest& a = p.requests[0];
    CHECK(a.complete && a.seq == 1 && a.tUs == 123456 && a.vid == 0xFFFF && a.pid == 0xFFFE);
    CHECK(a.setup.bmRequestType == 0x21 && a.setup.bRequest == 1 && a.setup.wValue == 0x14DA && a.setup.wLength == 3);
    CHECK(a.out == (Bytes{0xAA, 0x00, 0xFF}) && a.noDataMs == 10000 && a.completionMs == 10000);
    CHECK(a.result == "OK" && a.transferred == 3 && a.in.empty() && a.durationUs == 777);
    CHECK(p.requests[1].result == "TIMEOUT" && p.requests[1].durationUs == 10000000);
    CHECK(p.requests[2].in == (Bytes{0x01, 0x06, 0x48}) && p.requests[2].vid == 0x0C60 && p.requests[2].completionMs == 5000);
  }
  CHECK_EQ(p.header.size(), 2);
  CHECK(p.header.size() == 2 && p.header[1].second == "a b --c d: e");
  CHECK_EQ(p.count('D'), 1);  // a newline inside a message cannot forge a line
  CHECK_EQ(p.lines.size(), 7);
}
