// The original updater's decisions (SPEC A.3, A.4, A.5) and this engine's
// refusals (SPEC E.3 to E.5), as pure functions of what was read from the
// unit. Nothing here sends anything.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "images.hpp"

namespace symfw {

// What flow B.2 returned. A field is meaningful only when its flag is set.
struct Reads {
  bool have = false;          // rows 2 to 5 were read
  uint16_t pid = 0;
  uint8_t xmos[3] = {0, 0, 0};
  uint8_t mainFpga = 0;
  uint8_t boardType[2] = {0, 0};
  bool statusRead[2] = {false, false};
  uint8_t status[2] = {0, 0};
  bool revRead[2] = {false, false};
  uint8_t hwRev[2] = {0, 0};
  bool moduleRead[2] = {false, false};
  uint8_t moduleFpga[2] = {0, 0};
  bool imageIdRead = false;
  uint8_t imageId = 0;
};
std::string describe(const Reads& r);  // one line for the log

// Image id (1 Symphony, 2 Standalone, 3 HD, 4 USB Audio) of an app-mode
// product id, 0 if the id is not one of the four current ones.
// 0x0D, 0x0E, 0x0F, 0x10: APP ApogeeUSBProductID.h:33-36, SPEC B.1.
uint32_t imageIdOfPid(uint16_t pid);
uint16_t pidOfImageId(uint32_t id);
const char* modeName(uint32_t imageId);

// SPEC A.3 item 3, GUI:1320-1344.
bool canReportPageSize(const uint8_t xmos[3]);

enum class PageSize { P528, P512, Unknown };
const char* toString(PageSize p);
// SPEC B.2 / D9: only (status & 0x3C) == 0x34 is a plausible AT45DB321D
// status; bit 0 then gives the page size. Anything else is Unknown.
PageSize pageSizeFromStatus(uint8_t status);
// What the original would have concluded (GUI:1028-1069): bit 0 alone.
PageSize originalPageSizeFromStatus(uint8_t status);

// GUI:1006-1025: a slot counts as installed for board types 2 to 7.
bool boardInstalled(uint8_t boardType);
// SPEC A.3 item 5, GUI:1104-1157. Empty string for board type 0 or 1.
std::string moduleImageKey(uint8_t boardType, uint8_t hardwareRev);

enum class Mark { No, Yes, Unknown, NotApplicable };
const char* toString(Mark m);

struct ModuleDecision {
  bool installed = false;
  PageSize pageSize = PageSize::Unknown;
  std::string key;                    // list key, empty when no image applies
  const ImageSpec* image = nullptr;   // chosen by Safe rule and key
  Mark mark = Mark::NotApplicable;
  bool doNotForce = false;            // GUI:1192-1224
  std::string reason;
};

struct Decision {
  bool canReport = false;
  bool safe = false;                  // SPEC A.3 item 4, GUI:949-974
  std::string safeReason;
  Mark xmos = Mark::No;               // applies to all five images
  std::string xmosReason;
  const ImageSpec* mainImage = nullptr;
  Mark main = Mark::No;
  std::string mainReason;
  ModuleDecision module[2];
  bool anyYes() const;
};

// Plain Update decisions for a unit in app mode (SPEC A.3 items 1 to 6).
Decision decide(const Reads& reads);
// Force Updates applied on top (SPEC A.4, GUI:1839-1892).
void applyForce(Decision& d);
// A unit found in update mode: no version is readable, all five XMOS images
// are "Yes", the FPGA rows cannot be decided yet (SPEC A.3 item 1).
Decision decideUpdateMode();

struct XmosSection {
  const ImageSpec* image;
  uint32_t endId;  // id given to 40 F3
};
// SPEC A.5, GUI:212-266. runningImageId 0 = update mode (Symphony order).
std::vector<XmosSection> xmosOrder(uint32_t runningImageId);

// ---- refusals (empty string = allowed) ----
// SPEC E.4: module write to slot (0 or 1) with this image.
std::string refuseModuleWrite(const Reads& reads, int slot, const ImageSpec* image);
// SPEC E.5: main FPGA write.
std::string refuseMainWrite(const Reads& reads, const ImageSpec* image);
// SPEC E.3: XMOS write of `image` with this end-sequence id.
std::string refuseXmosWrite(const ImageSpec* image, uint32_t endId, const Bytes& bytes);

}  // namespace symfw
