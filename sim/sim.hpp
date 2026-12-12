// Simulated Symphony I/O mk1 as a USB device.
//
// Derived from the firmware source (bootloader 0.0.8 and application
// 1.6.0x48). sim/MODEL.md maps every modelled behaviour to file:line and
// lists the named assumptions (struct Assumptions below) that stand in where
// the source does not decide. Nothing in this directory touches a real USB
// device.
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "at45.hpp"
#include "bootflash.hpp"
#include "images.hpp"

namespace symsim {

// ---------------------------------------------------------------- transfers

enum class Result {
  Ok,
  Timeout,        // no completion within the request's timeout
  Stall,          // endpoint stalled the request
  NoDevice,       // nothing on the bus at the unit's location
  NotResponding,  // control endpoint wedged (kIOReturnNotResponding)
  TransferError,  // injected transaction failure
};
const char* toString(Result r);

struct Request {
  uint8_t bmRequestType = 0;
  uint8_t bRequest = 0;
  uint16_t wValue = 0;
  uint16_t wIndex = 0;
  uint16_t wLength = 0;
  Bytes data;                 // OUT data stage; ignored for IN
  uint32_t timeoutMs = 5000;  // 0 = no timeout (the call never gives up)
};

struct Reply {
  Result result = Result::Ok;
  Bytes data;                 // IN data stage
  uint32_t bytesTransferred = 0;
  uint64_t elapsedUs = 0;     // virtual time the call took
};

// ------------------------------------------------------------------- device

enum class Mode { Off, Booting, App, Update };
const char* toString(Mode m);

struct Identity {
  bool present = false;       // enumerated on the bus right now
  Mode mode = Mode::Off;
  uint16_t vid = 0, pid = 0, bcdDevice = 0;
  uint32_t location = 0;
  Bytes deviceDescriptor;     // as cached by the host at enumeration
  Bytes configDescriptor;
};

// APP generic/Products/SymphonyIO/SymphonyIOVendorSpecific.h:800-810
enum class BoardType : uint8_t {
  None = 0, MicPre8 = 1, AnalogAES = 2, Optical = 3,
  AD16 = 4, DA16 = 5, ADDA16 = 6, TwoBySix = 7
};

enum class FlashId { Xmos, MainFpga, Slot1Fpga, Slot2Fpga };
const char* toString(FlashId f);

// DFU states, BL XMOS/USB/DFU/dfu_types.h:29-39
enum DfuState : int {
  kAppIdle = 0, kAppDetach = 1, kDfuIdle = 2, kDnloadSync = 3, kDnloadBusy = 4,
  kDnloadIdle = 5, kManifestSync = 6, kManifest = 7, kManifestWaitReset = 8,
  kUploadIdle = 9, kDfuError = 10
};

// --------------------------------------------------------------- assumptions
// Each member is a named, switchable assumption. MODEL.md section 3 gives the
// reason each exists and the source that fails to decide it.

struct Assumptions {
  // A-ENUM-RESET. Does the bus reset of the first enumeration after the
  // bootloader starts reach Endpoint0() and clear DFU_mode_active
  // (BL endpoint0.xc:184-207)? Decided inside binary libxud.a. SPEC G.0-1.
  bool firstEnumerationResetClearsDfuActive = false;

  // A-UNHANDLED. What the host sees for a request the bootloader's
  // Endpoint0() falls through without a data or status stage
  // (BL endpoint0.xc:395-398 wIndex mismatch, :407-414 default).
  enum class Unhandled { Timeout, Stall };
  Unhandled unhandledRequest = Unhandled::Timeout;

  // A-BUSY. A request sent while the EP0 thread is still inside an earlier
  // command, and which the host gives up on before the thread is free:
  // never seen by the unit (Lost) or executed once the thread is free with
  // its reply discarded (RunsLater). 03 section 14 item 4.
  enum class BusyEp0 { Lost, RunsLater };
  BusyEp0 busyEp0 = BusyEp0::Lost;

  // A-STALE. Bytes beyond wLength that DFU_Dnload forwards for a short
  // block (it always forwards 64, BL dfu.xc:143-148, from the uninitialised
  // local buffer of dfu.xc:408). PreviousFrame: the buffer keeps what the
  // previous DFU request left in the same stack slot. 03 section 14 item 11.
  enum class StaleTail { PreviousFrame, Zero, Marker };
  StaleTail shortBlockTail = StaleTail::PreviousFrame;
  uint8_t staleMarker = 0xEE;

  // A-F1-ID. The uninitialised id word XMOS_DFU_RevertFactory passes to the
  // erase (BL dfu.xc:339-342). vendorStackWord is its value after reset;
  // when revertFactoryReusesSetRevertSlot is true, a preceding 0xF3 leaves
  // its id in that slot (XMOS_DFU_SetRevert's cmd_data[0], dfu.xc:395-397).
  uint32_t vendorStackWord = 0xFFFFFFFF;
  bool revertFactoryReusesSetRevertSlot = true;

  // A-MISO. Level read on the FPGA flash data line when no chip answers
  // (flash absent, or no chip select asserted). Low makes every ready-poll
  // loop spin forever (BL SymphonyIOFPGAFlash.xc:136, SPIFlash.xc:141-168).
  bool absentFlashMisoHigh = false;

  // A-BOARD-OBJECT. A module whose FPGA did not configure still gets its
  // board object (and so a flash status byte) once the firmware gives up
  // waiting (APP SymphonyIOMainBoard.cpp:322-330). 03.verify unknown 5.
  bool boardObjectWhenModuleNotLoaded = true;

  // A-UNCONFIGURED. Byte read from a module FPGA register (version,
  // hardware revision) when that FPGA is not configured.
  uint8_t unconfiguredModuleReadByte = 0x00;
  // Main FPGA version byte reported while the main FPGA is not configured.
  uint8_t unloadedMainFpgaVersionByte = 0x00;

  // A-WEDGE. Hardware observation 2026-12-08 (project memory "No
  // short-timeout USB reads at Symphony boot"): a request the host abandons
  // while a just-started unit is still holding its first request wedges the
  // control endpoint until the unit is power-cycled.
  bool abandonedRequestAtBootWedges = true;

  // A-APP-STALE. The application's EP0 thread replies to a vendor IN request
  // with wLength bytes of a local buffer it never clears
  // (APP XMOS/USB/SymphonyIOVendorSpecifics.xc:15,60); a handler that sets
  // fewer bytes, or none (no board object, unknown request), leaves the rest
  // as it was. PreviousFrame: the buffer keeps the previous request's bytes.
  enum class AppReplyTail { PreviousFrame, Zero };
  AppReplyTail appReplyTail = AppReplyTail::PreviousFrame;

  // A-F1-RACE. Application 0xF1: the status stage is sent by the EP0 thread
  // without waiting for core 0 (SymphonyIOVendorSpecifics.xc:29-39), core 0
  // then rewrites the selector and resets the chip. true: the host sees the
  // request succeed. false: the chip resets first and the request fails.
  bool enterUpdateStatusCompletes = true;

  // A-BOARD-TYPE-BLANK-MODULE is not switchable: board types come from the
  // main FPGA's BoardCfg1 register (APP SymphonyIOMainFPGA.cpp:296-379), so a
  // module with a blank FPGA still reports its type while the main FPGA runs.

  // A-ETH-PID. Product id the Ethernet functional-test image (header id 6)
  // would enumerate with if it were ever started. Not in the tree.
  uint16_t ethernetTestImagePid = 0x000D;

  // A-FLASHLIB-*. Behaviour of the XMOS flash library, not in the tree.
  BootFlashModel flashlib;
};

struct Timing {
  // Chip reset to "device appears on the bus". Not from source.
  uint32_t resetToEnumerateAppMs = 2500;
  uint32_t resetToEnumerateUpdateMs = 1500;
  // After appearing, the application holds its first request this long
  // (3.4 s measured 2026-12-08, project memory).
  uint32_t appFirstRequestHoldMs = 3400;
  uint32_t updateFirstRequestHoldMs = 0;
  // Application: 0xF1 accepted -> chip reset (forwarding through two
  // threads plus one data-sector erase and page write).
  uint32_t appEnterUpdateDelayUs = 60000;
  uint32_t appReadLatencyUs = 3000;
  uint32_t controlTransferUs = 300;
  // Host side: what one USBDeviceReEnumerate does to the port. SPEC G.0-2.
  uint32_t hostReEnumerateResets = 1;
  uint32_t hostReEnumerateResetDelayMs = 20;
  uint32_t hostReEnumerateDurationMs = 500;
};

// ------------------------------------------------------------ configuration

struct FpgaFlashConfig {
  bool present = true;      // false: no chip answers on this chip select
  bool page512 = false;     // chip configured for 512-byte pages
  Bytes image;              // initial content, linear from offset 0; empty = blank
  uint32_t blockEraseUs = 45000;   // per 0x50 block erase ("slow erase" fault: raise)
  uint32_t pageProgramUs = 17000;  // per 0x82 page program
};

struct SlotConfig {
  BoardType type = BoardType::None;
  uint8_t hardwareRev = 0;
  FpgaFlashConfig flash;
};

struct UnitConfig {
  uint32_t location = 0x01130000;        // hardware 2026-12-11
  uint64_t uniqueId = 0x123456789ABCDEF0ULL; // app C0 D0 indices 4 and 5
  uint32_t updateModeLocation = 0;       // 0 = same as `location`
  uint32_t factoryImageSize = 0x28000;   // loader + bootloader; size not in tree
  std::vector<Bytes> xmosImages;         // upgrade images in flash order
  bool createFiller = true;              // as left by a completed 0xF5
  uint32_t bootSelector = 1;             // data page 0 bytes 0..3
  uint32_t restoreId = 1;                // data page 0 bytes 4..7
  uint8_t mainHardwareRev = 0;
  FpgaFlashConfig mainFpga;
  SlotConfig slot[2];
  ImageRegistry registry = ImageRegistry::withShippedImages();
  Assumptions assume;
  Timing timing;
  // true: the constructor runs virtual time forward until the unit has
  // enumerated and its first-request hold has passed.
  bool startReady = true;
};

// ---------------------------------------------------------- fault injection

struct FaultRule {
  // Pattern: unset fields match anything.
  std::optional<uint8_t> bmRequestType, bRequest;
  std::optional<uint16_t> wValue, wIndex, wLength;
  std::optional<Mode> mode;
  uint64_t nth = 1;    // fire on the nth request that matches the pattern
  uint64_t count = 1;  // and on the count-1 matching requests after it; 0 = all
  enum class Action { Fail, Timeout, Stall, Vanish };
  Action action = Action::Fail;
  // false: the unit never sees the request. true: the unit executes it and
  // only the completion is lost (Vanish: the unit loses power afterwards).
  bool deviceExecutes = false;
  std::string label;
  // bookkeeping
  uint64_t matched = 0;
  uint64_t fired = 0;
};

// ------------------------------------------------------------------- records

struct TraceEntry {
  uint64_t seq = 0;
  uint64_t startUs = 0, endUs = 0;
  Mode mode = Mode::Off;
  uint16_t vid = 0, pid = 0;
  Request request;
  Reply reply;
  std::string fault;                 // label of the fault rule that fired
  std::vector<std::string> effects;  // what the unit did
};

struct Event {
  enum class Kind {
    PowerOn, PowerOff, Reset, Disconnect, Enumerate, BusReset, Hang, Wedge, DeferredRequest
  };
  uint64_t timeUs = 0;
  Kind kind = Kind::Reset;
  uint16_t vid = 0, pid = 0, bcdDevice = 0;
  uint32_t location = 0;
  std::string note;
};
const char* toString(Event::Kind k);

struct BootloaderState {
  int dfuState = 0;                 // DFU_state, dfu.xc:18
  bool dfuModeActive = true;        // DFU_mode_active, endpoint0.xc:100
  int interfaceAlt[6] = {0, 0, 0, 0, 0, 0};  // endpoint0.xc:103
  unsigned config = 0;              // endpoint0.xc:47
  FlashId selectedFlash = FlashId::Xmos;  // current_flash / current_fpga_flash
  int currentFpgaFlash = 0;         // FlashCommandHandler.c:34 (0 main, 1 io1, 2 io2, 3 none)
  int activeFpgaFlashId = 3;        // nActiveFlashId, SymphonyIOFPGAFlash.xc:44
  bool progEnLow = false;           // XMOS owns the FPGA flash bus
  bool flashDeviceOpen = false;     // flash_interface.c:23
  bool bootFlashConnected = false;  // nCore0FlashDeviceOpen
  bool protectionOff = false;       // fl_setProtection(0) called
  uint32_t subPagesLeft = 0;        // dfu.xc:25
  uint32_t upgradeImageSize = 0;    // nUpgradeImageSize, flash_interface.c:31
  uint32_t vendorStackWord = 0;     // A-F1-ID slot
  bool hung = false;                // EP0 thread stuck in a loop with no exit
};

struct AppState {
  uint32_t imageId = 0;             // header id of the running image
  uint8_t version[3] = {0, 0, 0};
  bool imageKnown = false;          // found in the registry
  bool mainFpgaLoaded = false;
  uint8_t mainFpgaVersion = 0;
  std::string mainFpgaImage;        // registry name, empty if none
  BoardType boardType[2] = {BoardType::None, BoardType::None};  // as the firmware reports
  bool moduleLoaded[2] = {false, false};
  bool boardObject[2] = {false, false};
  uint8_t moduleVersion[2] = {0, 0};
  uint8_t flashStatus[2] = {0, 0};
  std::string moduleImage[2];
  bool identify = false;
  bool daemonCommunicationsDisabled = false;
  bool wedged = false;
};

// --------------------------------------------------------------------- unit

class Unit {
 public:
  explicit Unit(UnitConfig config);
  ~Unit();
  Unit(const Unit&) = delete;
  Unit& operator=(const Unit&) = delete;

  // One control transfer on the default pipe of whatever is enumerated at
  // the unit's location. Advances virtual time by the time the call takes.
  Reply control(const Request& request);

  // Virtual time.
  uint64_t nowUs() const;
  void advanceUs(uint64_t us);
  void advanceMs(uint64_t ms) { advanceUs(ms * 1000); }

  // Host port operations.
  void hostBusReset();     // one USB bus reset on the unit's port
  void hostReEnumerate();  // USBDeviceReEnumerate: Timing::hostReEnumerate*
  // The person at the unit.
  void powerOff();
  void powerOn();
  void powerCycle(uint32_t offMs = 2000);
  // Front-panel mode change: APP flash_interface.c:257-300 then reboot.
  // Returns false (and does nothing) when no image with that id exists or
  // the unit is not running an application image.
  bool frontPanelSelectMode(uint32_t imageId);

  // What the host can see without sending anything.
  Identity identity() const;

  // Fault injection. Returns an index usable with fault().
  size_t addFault(const FaultRule& rule);
  const FaultRule& fault(size_t index) const;
  void clearFaults();

  // Records.
  const std::vector<TraceEntry>& trace() const;
  const std::vector<Event>& events() const;
  void dump(std::ostream& out) const;

  // State inspection.
  Mode mode() const;
  BootloaderState bootloader() const;
  AppState app() const;
  const BootFlash& bootFlash() const;
  const At45& fpgaFlash(FlashId which) const;  // MainFpga, Slot1Fpga, Slot2Fpga
  bool fpgaFlashPresent(FlashId which) const;
  const UnitConfig& config() const;
  uint64_t bootSettingSectorWrites() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> p_;
};

// Convenience constructors for requests.
Request makeOut(uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue, uint16_t wIndex,
                Bytes data = {}, uint32_t timeoutMs = 5000);
Request makeIn(uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue, uint16_t wIndex,
               uint16_t wLength, uint32_t timeoutMs = 5000);

}  // namespace symsim
