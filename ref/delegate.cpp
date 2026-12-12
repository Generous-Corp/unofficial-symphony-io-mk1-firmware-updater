// See delegate.hpp. GUI:<n> = line n of FirmwareUpdateGUIAppDelegate.mm.
//
// What replaces Cocoa:
//
// - NSTimer: a list of timers on virtual time (the simulated unit's clock).
//   A repeating timer keeps its grid and fires once if it is late, as
//   NSTimer does.
// - Alerts: recorded, and answered at once by the Script.
// - The worker thread (GUI:292, 396): its body runs synchronously at the
//   moment the thread would be detached, which moves the unit's clock to the
//   worker's end. The main thread's timers that fall inside that span are
//   then run at their own (logical) times with m_fIsUpdateThreadRunning
//   still true, and doneUpdating is applied at the worker's end time. This
//   is exact as long as the main thread sends nothing to the unit while a
//   worker is in flight; mainThreadCallsDuringWorker() counts violations.
// - AuthorizationExecuteWithPrivileges, KillDaemons.sh, RestoreDaemons.sh and
//   the preference-file migration are not executed (they send nothing to the
//   unit, 01 section 4); each skipped step is listed in notExecuted().
#include "delegate.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <ostream>

#include "DFU_functions.h"
#include "FirmwareUpdater_Defines.h"
#include "SymphonyIOVendorSpecific.h"
#include "shim/iokit_shim.hpp"

namespace symref {

namespace {
// FirmwareUpdateGUIAppDelegate.h:43-48, 32-41
enum { eFPGANeedsUpdate_Yes = 0, eFPGANeedsUpdate_No = 1, eFPGANeedsUpdate_Unknown = 2 };
enum {
  eIOModuleSPIFlashPageSize_Unknown = 0,
  eIOModuleSPIFlashPageSize_528BytePage = 1,
  eIOModuleSPIFlashPageSize_512BytePage = 2
};
// GUI:29-40
enum {
  eUpdateSections_xmosSymphony = 0,
  eUpdateSections_xmosHD = 1,
  eUpdateSections_xmosStandalone = 2,
  eUpdateSections_xmosEthernet = 3,
  eUpdateSections_mainFPGA = 4,
  eUpdateSections_primaryIOFPGA = 5,
  eUpdateSections_secondaryIOFPGA = 6,
  eUpdateSections_xmosUSBAudio = 7,
  eUpdateSections_updateComplete = 8
};
const int kIOBoardInfo_PrimaryIndex = 0, kIOBoardInfo_SecondaryIndex = 1, kIOBoardInfo_Count = 2;

std::string fmtX(unsigned v) {
  char b[16];
  std::snprintf(b, sizeof b, "%X", v);
  return b;
}
}  // namespace

const char* toString(Outcome o) {
  switch (o) {
    case Outcome::NotFinished: return "not finished";
    case Outcome::UpToDateNothingPressed: return "up to date, nothing pressed";
    case Outcome::Success: return "success reported";
    case Outcome::Failed: return "failure reported";
    case Outcome::RestartUnitAlert: return "restart-unit alert";
    case Outcome::NotFound: return "no unit found";
    case Outcome::Cancelled: return "cancelled";
    case Outcome::Stuck: return "update loop still running (tick budget exhausted)";
  }
  return "?";
}

bool scanHexInt(const std::string& s, size_t& loc, unsigned& value) {
  size_t i = loc;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n')) i++;
  if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) i += 2;
  size_t start = i;
  unsigned v = 0;
  while (i < s.size() && std::isxdigit(static_cast<unsigned char>(s[i]))) {
    char c = s[i];
    v = v * 16 + unsigned(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    i++;
  }
  if (i == start) return false;
  value = v;
  loc = i;
  return true;
}

OriginalDelegate::OriginalDelegate(symsim::Unit& unit, std::string resourceDir,
                                   std::map<std::string, std::string> updatesList, Script script)
    : unit_(unit),
      resourceDir_(std::move(resourceDir)),
      updatesList_(std::move(updatesList)),
      script_(script) {}

// ------------------------------------------------------------------ Cocoa

int OriginalDelegate::scheduleTimer(double seconds, bool repeats, Fn fn) {
  Timer t;
  t.id = nextTimerId_++;
  uint64_t now = workerInFlight_ ? logicalUs_ : std::max(logicalUs_, unit_.nowUs());
  t.intervalUs = repeats ? uint64_t(seconds * 1e6) : 0;
  t.at = now + uint64_t(seconds * 1e6);
  t.order = timerOrder_++;
  t.fn = std::move(fn);
  timers_.push_back(std::move(t));
  return timers_.back().id;
}
void OriginalDelegate::invalidateTimer(int id) {
  timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [id](const Timer& t) { return t.id == id; }),
                timers_.end());
}
void OriginalDelegate::runLoop(unsigned maxTicks) {
  while (!finished_ && !timers_.empty()) {
    size_t best = 0;
    for (size_t i = 1; i < timers_.size(); i++)
      if (timers_[i].at < timers_[best].at ||
          (timers_[i].at == timers_[best].at && timers_[i].order < timers_[best].order))
        best = i;
    Timer t = timers_[best];
    if (!t.intervalUs) timers_.erase(timers_.begin() + long(best));
    logicalUs_ = std::max(logicalUs_, t.at);
    if (unit_.nowUs() < logicalUs_) unit_.advanceUs(logicalUs_ - unit_.nowUs());
    if (ticks_ > maxTicks) {
      finish(Outcome::Stuck);
      break;
    }
    size_t callsBefore = calls().size();
    bool inFlight = workerInFlight_;
    t.fn();
    if (inFlight && workerInFlight_) mainCallsDuringWorker_ += unsigned(calls().size() - callsBefore);
    if (!workerInFlight_) logicalUs_ = std::max(logicalUs_, unit_.nowUs());
    if (t.intervalUs) {
      for (Timer& x : timers_)
        if (x.id == t.id) {
          x.at = t.at + t.intervalUs;
          while (x.at <= logicalUs_) x.at += t.intervalUs;  // a late timer fires once
          x.order = timerOrder_++;
        }
    }
  }
}
void OriginalDelegate::setStatus(const std::string& text) {
  uint64_t now = workerInFlight_ ? logicalUs_ : std::max(logicalUs_, unit_.nowUs());
  if (status_.empty() || status_.back().text != text) status_.push_back({now, text});
  fields_["displayTextOutlet"] = text;
}
void OriginalDelegate::setField(const char* outlet, const std::string& text) { fields_[outlet] = text; }
void OriginalDelegate::recordAlert(const std::string& message, const std::string& informative,
                                   const std::string& answer) {
  uint64_t now = workerInFlight_ ? logicalUs_ : std::max(logicalUs_, unit_.nowUs());
  alerts_.push_back({now, message, informative, answer});
}
void OriginalDelegate::finish(Outcome o) {
  if (outcome_ == Outcome::NotFinished) outcome_ = o;
  finished_ = true;
}
std::string OriginalDelegate::listValue(const std::string& key) const {
  auto f = updatesList_.find(key);
  return f == updatesList_.end() ? std::string() : f->second;
}
std::string OriginalDelegate::pathForResource(const std::string& name) const {
  if (name.empty()) return std::string();
  std::string p = resourceDir_ + "/" + name + ".bin";
  struct stat st;
  return ::stat(p.c_str(), &st) == 0 ? p : std::string();
}
// The worker's body runs now; its completion is applied at its end time.
void OriginalDelegate::startWorker(Fn body) {
  body();
  workerInFlight_ = true;
  Timer t;
  t.id = nextTimerId_++;
  t.at = unit_.nowUs();
  t.order = 0;  // ahead of any timer due at the same instant
  t.fn = [this] {
    workerInFlight_ = false;
    doneUpdating(pendingWorkerResult_);
  };
  timers_.push_back(std::move(t));
}
void OriginalDelegate::showButtons(const std::string& b1, const std::string& b2) {
  button1_ = b1;
  button2_ = b2;
  buttonsShown_ = true;
  if (pressScheduled_) return;
  pressScheduled_ = true;
  scheduleTimer(script_.reactionMs / 1000.0, false, [this] {
    if (button1_ == "Force Updates") {
      if (script_.force) Button1Pressed();
      else finish(Outcome::UpToDateNothingPressed);
    } else {
      if (script_.pressUpdate) Button2Pressed();
      else finish(Outcome::Cancelled);
    }
  });
}

Outcome OriginalDelegate::run(unsigned maxTicks) {
  applicationDidFinishLaunching();
  runLoop(maxTicks);
  return outcome_;
}

// ------------------------------------------------------- GUI:2192-2269

void OriginalDelegate::applicationDidFinishLaunching() {
  xmosSymNeedsUpdate = true;
  xmosEthernetNeedsUpdate = true;
  xmosHDNeedsUpdate = true;
  xmosStandaloneNeedsUpdate = true;
  m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Unknown;
  xmosUSBAudioNeedsUpdate = true;
  for (int brd = 0; brd < kIOBoardInfo_Count; brd++) {
    m_IOBoardInfo[brd].fpgaUpdateState = eFPGANeedsUpdate_Unknown;
    m_IOBoardInfo[brd].spiFlashPageSize = eIOModuleSPIFlashPageSize_Unknown;
    m_IOBoardInfo[brd].fVersionIsKnown = false;
    m_IOBoardInfo[brd].boardType = eSymphonyIOOptionBoardType_None;
    m_IOBoardInfo[brd].hasKey = false;
    m_IOBoardInfo[brd].key.clear();
    m_IOBoardInfo[brd].versionKey.clear();
    m_IOBoardInfo[brd].fDoNotForce = false;
  }
  m_fFirmwareUpdateNeedsToBeDisplayed = true;
  CheckingFirmwareUpdatedCorrectly_ = false;
  mustUpdateXMOSBeforeCheckingIOVersions = false;
  m_IOBoardInfo[kIOBoardInfo_SecondaryIndex].fIsInstalled = false;
  m_nNumberUpdateSections = 0;
  // GUI:2240-2245: updatesList = UpdateVersionsList.plist (loaded by the caller)
  detectedSymIO = false;
  m_nAtteptsToFindDevice = 0;
  updateIndex = 0;
  dfuFunctions = new DFUClass;  // GUI:2253
  m_fUpdateVerificationRequired = false;
  m_fIsUpdateThreadRunning = false;
  m_fLastUpdatePassed = false;
  m_fRequiresPlistUpdate = false;
  m_nNumberOfDevices = 0;
  scheduleTimer(QUICK_WAIT, false, [this] { CallBeginUpdateAlert(); });  // GUI:2267
}

// GUI:1822-1832
void OriginalDelegate::CallBeginUpdateAlert() {
  recordAlert("Symphony I/O Firmware Updater",
              "Please quit the following programs if they are open: Maestro, Logic, Audio Midi Setup.\n"
              "Connect Symphony I/O(s) to USB port(s) on your Mac and power on the Symphony I/O(s).",
              script_.launchOk ? "OK" : "Cancel");
  BeginUpdate(script_.launchOk);
}

// GUI:1786-1820
void OriginalDelegate::BeginUpdate(bool firstButton) {
  if (firstButton) {
    notExecuted_.push_back("GUI:1790 GetAuthorization (administrator password dialog): assumed granted");
    // GUI:1793-1799: "disable daemon communications" to the first unit found
    UInt8 cData = eSymphonyIODaemonCommunications_DisableTokenByte;
    static_cast<DFUClass*>(dfuFunctions)
        ->sendUSBCommand(SymphonyIOCommands_DisableDaemonCommunications, 1,
                         eSymphonyIODaemonCommunications_DisableTokenWord, 1, &cData);
    ::sleep(1);
    notExecuted_.push_back("GUI:1802-1804 KillDaemons.sh as root, createTemporaryFolder, "
                           "copyPreferenceFilesToTemporary");
    setStatus("Looking for a connected Symphony I/O...");
    scheduleTimer(2, false, [this] { DetectSymIO(); });
  } else {
    finish(Outcome::Cancelled);
    ExitProgram();
  }
}

void OriginalDelegate::DetectSymIO() { UpdateDeviceList(); }  // GUI:1680-1683

// GUI:1460-1466
uint32_t OriginalDelegate::GetLocationIdOfItemAtIndex(uint32_t nIndex) {
  if (nIndex < 20) return m_aLocationIDs[nIndex];
  return 0;
}

// GUI:1469-1495
void OriginalDelegate::UpdateDeviceList() {
  UInt32 ids[20] = {0};
  UInt32 n = 0;
  SymphonyIOUSB::detectDeviceLocationIDs(ids, &n);
  for (int i = 0; i < 20; i++) m_aLocationIDs[i] = ids[i];
  m_nNumberOfDevices = n;
  popupItems_.clear();
  for (unsigned int nIndex = 0; nIndex < m_nNumberOfDevices; nIndex++) {
    ApoUSB* pUSBDevice = new SymphonyIOUSB(GetLocationIdOfItemAtIndex(nIndex));
    if (pUSBDevice->init(0)) popupItems_.push_back("Symphony I/O  " + std::to_string(nIndex + 1));
    delete pUSBDevice;
    pUSBDevice = new ApoUSB(GetLocationIdOfItemAtIndex(nIndex));
    if (pUSBDevice->init(0xffff, 0xfffe, 0))
      popupItems_.push_back("Symphony I/O  " + std::to_string(nIndex + 1) + "  (Update Mode)");
    delete pUSBDevice;
  }
  // [popup indexOfSelectedItem]: 0 after items were added, -1 with none (01.verify O2)
  SelectDeviceAtIndex(popupItems_.empty() ? uint32_t(-1) : 0u);
}

// GUI:1670-1678 and setIdentify GUI:2007-2020
void OriginalDelegate::SetIdentify(bool fOn, uint32_t nIndex) {
  SymphonyIOUSB* pUSBDevice = new SymphonyIOUSB(GetLocationIdOfItemAtIndex(nIndex));
  if (pUSBDevice->init(0)) {
    UInt8 cIdentify = fOn ? 0x1 : 0x0;
    pUSBDevice->USBRequest(SymphonyIOCommands_IdentifyUnit, true, 0, &cIdentify, sizeof(UInt8));
  }
  delete pUSBDevice;
}

// GUI:1320-1344
bool OriginalDelegate::XMOSCanIdentifySPIFlashPageSize() {
  bool fXMosIsPre1_6_43 = true;
  if (xmosCurrentVer[0] == 1) {
    if (xmosCurrentVer[1] == 6) {
      if (xmosCurrentVer[2] >= 0x43) fXMosIsPre1_6_43 = false;
    } else {
      if (xmosCurrentVer[2] > 6) fXMosIsPre1_6_43 = false;
    }
  } else {
    if (xmosCurrentVer[0] > 1) fXMosIsPre1_6_43 = false;
  }
  return !fXMosIsPre1_6_43;
}

// GUI:949-974
bool OriginalDelegate::MustUseOlderFPGAImages() {
  if (!XMOSCanIdentifySPIFlashPageSize()) return true;
  for (int brdIdx = 0; brdIdx < kIOBoardInfo_Count; brdIdx++) {
    switch (m_IOBoardInfo[brdIdx].spiFlashPageSize) {
      case eIOModuleSPIFlashPageSize_512BytePage: return true;
      case eIOModuleSPIFlashPageSize_Unknown:
        if (m_IOBoardInfo[brdIdx].fIsInstalled) return true;
        break;
      case eIOModuleSPIFlashPageSize_528BytePage: break;
    }
  }
  return false;
}

// GUI:1296-1306
void OriginalDelegate::setMustUpdateXMOSBeforeCheckingIOVersions(bool fMust) {
  mustUpdateXMOSBeforeCheckingIOVersions = fMust;
  if (mustUpdateXMOSBeforeCheckingIOVersions) {
    setField("PrimaryIOFpgaUpdateVersion", "TBD");
    setField("primaryIOFpgaCurrentVersion", "TBD");
    setField("SecondaryIOFpgaUpdateVersion", "TBD");
    setField("secondaryIOFpgaCurrentVersion", "TBD");
  }
}

// GUI:58-134
void OriginalDelegate::DisplayVersionsToBeUpdated() {
  unsigned v = 0, a = 0, b = 0, c = 0;
  std::string s = listValue("xmos_symphony_version");
  size_t loc = 0;
  scanHexInt(s, loc, v);
  a = v;
  loc++;
  scanHexInt(s, loc, v);
  b = v;
  loc++;
  scanHexInt(s, loc, v);
  c = v;
  setField("xmosSymUpdateVersion", fmtX(a) + "." + fmtX(b) + "." + fmtX(c));
  s = listValue(MustUseOlderFPGAImages() ? "SafeFPGAfpga_main_version" : "fpga_main_version");
  loc = 0;
  scanHexInt(s, loc, v);
  setField("mainFpgaUpdateVersion", XMOSCanIdentifySPIFlashPageSize() ? fmtX(v) : "TBD");
  const char* outlet[2] = {"PrimaryIOFpgaUpdateVersion", "SecondaryIOFpgaUpdateVersion"};
  for (int brd = 0; brd < kIOBoardInfo_Count; brd++) {
    const IOBoardInfo& info = m_IOBoardInfo[brd];
    if (info.fIsInstalled) {
      if (!info.hasKey) continue;
      if (XMOSCanIdentifySPIFlashPageSize()) {
        s = listValue(info.versionKey);
        loc = 0;
        scanHexInt(s, loc, v);
        setField(outlet[brd],
                 fmtX(v) + (info.spiFlashPageSize == eIOModuleSPIFlashPageSize_512BytePage ? "b" : ""));
      } else {
        setField(outlet[brd], "TBD");
      }
    } else {
      setField(outlet[brd], mustUpdateXMOSBeforeCheckingIOVersions ? "TBD" : "NA");
    }
  }
}

void OriginalDelegate::SetupProgressBar() { UpdateProgress(); }  // GUI:136-173

// GUI:175-181
void OriginalDelegate::UpdateProgress() {
  if (m_nNumberUpdateSections == 0) {
    progressPercent_ = 0;  // the original divides by zero here (NaN shown as 0)
    return;
  }
  double progress = double(updateIndex) / double(m_nNumberUpdateSections);
  progress *= 100.0;
  progressPercent_ = int(progress);
}

// GUI:1348-1458
bool OriginalDelegate::CheckMainBoardFirmwareVersions(void* dev) {
  SymphonyIOUSB* USBDevice = static_cast<SymphonyIOUSB*>(dev);
  IOUSBDevRequest usbRequest;
  kern_return_t kr;
  unsigned char pData[3] = {0, 0, 0};

  usbRequest.bmRequestType = USBmakebmRequestType((kUSBIn), kUSBVendor, kUSBDevice);
  usbRequest.bRequest = SymphonyIOCommands_SymphonyIOVersion;
  usbRequest.wValue = 0;
  usbRequest.wIndex = eSymphonyIOVersionType_Overall;
  usbRequest.pData = pData;
  usbRequest.wLength = 3;
  kr = USBDevice->sendUSBRequest(&usbRequest);
  if (kIOReturnSuccess != kr) {
    AlertUserToRestartTheUnit();
    return false;
  }
  unsigned pListVersion = 0;
  std::string s = listValue("xmos_symphony_version");
  size_t loc = 0;
  scanHexInt(s, loc, pListVersion);
  xmosNewVersion[0] = static_cast<unsigned char>(pListVersion);
  loc++;
  scanHexInt(s, loc, pListVersion);
  xmosNewVersion[1] = static_cast<unsigned char>(pListVersion);
  loc++;
  scanHexInt(s, loc, pListVersion);
  xmosNewVersion[2] = static_cast<unsigned char>(pListVersion);

  if (pData[0] == xmosNewVersion[0] && pData[1] == xmosNewVersion[1] && pData[2] == xmosNewVersion[2]) {
    xmosSymNeedsUpdate = false;
    xmosHDNeedsUpdate = false;
    xmosStandaloneNeedsUpdate = false;
    xmosEthernetNeedsUpdate = false;
    xmosUSBAudioNeedsUpdate = false;
  }
  xmosCurrentVer[0] = pData[0];
  xmosCurrentVer[1] = pData[1];
  xmosCurrentVer[2] = pData[2];
  if ((xmosCurrentVer[0] == 0) ||
      ((xmosCurrentVer[0] == 1) && (xmosCurrentVer[1] == 0) && xmosCurrentVer[2] < 38))
    m_fRequiresPlistUpdate = true;
  setField("xmosSymCurrentVersion", fmtX(pData[0]) + "." + fmtX(pData[1]) + "." + fmtX(pData[2]));
  unsigned requiredVersion = 0x40;
  if ((xmosCurrentVer[2] < requiredVersion && xmosCurrentVer[0] == 0) ||
      !XMOSCanIdentifySPIFlashPageSize())
    setMustUpdateXMOSBeforeCheckingIOVersions(true);
  else
    setMustUpdateXMOSBeforeCheckingIOVersions(false);

  usbRequest.bmRequestType = USBmakebmRequestType((kUSBIn), kUSBVendor, kUSBDevice);
  usbRequest.bRequest = SymphonyIOCommands_SymphonyIOVersion;
  usbRequest.wValue = 0;
  usbRequest.wIndex = eSymphonyIOVersionType_MainFPGA;
  usbRequest.pData = pData;
  usbRequest.wLength = 3;
  kr = USBDevice->sendUSBRequest(&usbRequest);
  if (kIOReturnSuccess != kr) {
    AlertUserToRestartTheUnit();
    return false;
  }
  if (!XMOSCanIdentifySPIFlashPageSize()) {
    setField("mainFpgaCurrentVersion", "TBD");
    m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Unknown;
  } else {
    s = listValue(MustUseOlderFPGAImages() ? "SafeFPGAfpga_main_version" : "fpga_main_version");
    loc = 0;
    scanHexInt(s, loc, pListVersion);
    mainFPGANewVersion = static_cast<unsigned char>(pListVersion);
    if (pData[0] == mainFPGANewVersion)
      m_MainFPGANeedsUpdate = eFPGANeedsUpdate_No;  // GUI:1445-1448: the Unknown arm is unreachable
    else
      m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Yes;
    setField("mainFpgaCurrentVersion", fmtX(pData[0]));
  }
  DisplayVersionsToBeUpdated();
  return true;
}

// GUI:979-1294
bool OriginalDelegate::CheckIOBoardVersions(void* dev) {
  SymphonyIOUSB* USBDevice = static_cast<SymphonyIOUSB*>(dev);
  IOUSBDevRequest uSBRequest;
  kern_return_t kr;
  unsigned char pData[3] = {0, 0, 0};
  unsigned char pD[1] = {0};

  for (int nBoardIndex = 0; nBoardIndex < kIOBoardInfo_Count; nBoardIndex++) {  // GUI:987-1026
    uSBRequest.bmRequestType = USBmakebmRequestType((kUSBIn), kUSBVendor, kUSBDevice);
    uSBRequest.bRequest = SymphonyIOCommands_OptionBoardType;
    uSBRequest.wValue = 0;
    uSBRequest.wIndex = UInt16(nBoardIndex);
    uSBRequest.pData = pD;
    uSBRequest.wLength = 1;
    kr = USBDevice->sendUSBRequest(&uSBRequest);
    if (kIOReturnSuccess != kr) {
      AlertUserToRestartTheUnit();
      return false;
    }
    m_IOBoardInfo[nBoardIndex].fIsInstalled = true;
    switch (pD[0]) {
      case eSymphonyIOOptionBoardType_AnalogAD16:
      case eSymphonyIOOptionBoardType_AnalogDA16:
      case eSymphonyIOOptionBoardType_AnalogAES:
      case eSymphonyIOOptionBoardType_Optical:
      case eSymphonyIOOptionBoardType_AnalogADDA16:
      case eSymphonyIOOptionBoardType_2x6:
        m_IOBoardInfo[nBoardIndex].boardType = pD[0];
        break;
      default:
        m_IOBoardInfo[nBoardIndex].fIsInstalled = false;
        break;
    }
  }

  for (int nBoardIndex = 0; nBoardIndex < kIOBoardInfo_Count; nBoardIndex++) {  // GUI:1028-1069
    if (m_IOBoardInfo[nBoardIndex].fIsInstalled) {
      if (XMOSCanIdentifySPIFlashPageSize()) {
        uint8_t cspi_status_reg = 0;
        uSBRequest.bmRequestType = USBmakebmRequestType((kUSBIn), kUSBVendor, kUSBDevice);
        uSBRequest.bRequest = (0 == nBoardIndex) ? SymphonyIOCommands_GetPrimarySPIFlashStatus
                                                 : SymphonyIOCommands_GetSecondarySPIFlashStatus;
        uSBRequest.wValue = 0;
        uSBRequest.wIndex = 0;
        uSBRequest.pData = &cspi_status_reg;
        uSBRequest.wLength = sizeof(cspi_status_reg);
        uSBRequest.wLenDone = 0;
        kr = USBDevice->sendUSBRequest(&uSBRequest);
        if (kIOReturnSuccess == kr) {
          if (cspi_status_reg & 0x01)
            m_IOBoardInfo[nBoardIndex].spiFlashPageSize = eIOModuleSPIFlashPageSize_512BytePage;
          else
            m_IOBoardInfo[nBoardIndex].spiFlashPageSize = eIOModuleSPIFlashPageSize_528BytePage;
        }
      } else {
        m_IOBoardInfo[nBoardIndex].fpgaUpdateState = eFPGANeedsUpdate_Unknown;
      }
    }
  }

  const char* currentOutlet[2] = {"primaryIOFpgaCurrentVersion", "secondaryIOFpgaCurrentVersion"};
  const char* updateOutlet[2] = {"PrimaryIOFpgaUpdateVersion", "SecondaryIOFpgaUpdateVersion"};
  for (int nBoardIndex = 0; nBoardIndex < kIOBoardInfo_Count; nBoardIndex++) {  // GUI:1071-1277
    IOBoardInfo& info = m_IOBoardInfo[nBoardIndex];
    if (info.fIsInstalled) {
      uSBRequest.bmRequestType = USBmakebmRequestType((kUSBIn), kUSBVendor, kUSBDevice);
      uSBRequest.bRequest = SymphonyIOCommands_SymphonyIOVersion;
      uSBRequest.wValue = 0;
      uSBRequest.wIndex = (nBoardIndex == kIOBoardInfo_PrimaryIndex)
                              ? eSymphonyIOVersionType_PrimaryBoardHardware
                              : eSymphonyIOVersionType_SecondaryBoardHardware;
      uSBRequest.pData = pData;
      uSBRequest.wLength = 3;
      kr = USBDevice->sendUSBRequest(&uSBRequest);
      if (kIOReturnSuccess != kr) {
        AlertUserToRestartTheUnit();
        return false;
      }
      info.fDoNotForce = false;
      switch (info.boardType) {  // GUI:1104-1157
        case eSymphonyIOOptionBoardType_Optical:
        case eSymphonyIOOptionBoardType_AnalogAES:
          if (pData[0] == 7) {
            info.key = "optionfpga_p2";
            info.versionKey = "optionfpga_p2_version";
          } else {
            info.key = "optionfpga_p3";
            info.versionKey = "optionfpga_p3_version";
          }
          info.hasKey = true;
          break;
        case eSymphonyIOOptionBoardType_AnalogAD16:
          info.key = "ad16FPGA";
          info.versionKey = "ad16FPGA_version";
          info.hasKey = true;
          break;
        case eSymphonyIOOptionBoardType_AnalogDA16:
          info.key = "da16FPGA";
          info.versionKey = "da16FPGA_version";
          info.hasKey = true;
          break;
        case eSymphonyIOOptionBoardType_AnalogADDA16:
          info.key = "adda16FPGA";
          info.versionKey = "adda16FPGA_version";
          info.hasKey = true;
          break;
        case eSymphonyIOOptionBoardType_2x6:
          info.key = "optionfpga_analog_2x6";
          info.versionKey = "optionfpga_analog_2x6_version";
          info.hasKey = true;
          break;
        default: break;
      }
      if (MustUseOlderFPGAImages()) {  // GUI:1160-1164
        info.key = "SafeFPGA" + info.key;
        info.versionKey = "SafeFPGA" + info.versionKey;
      }
      uSBRequest.wIndex = (nBoardIndex == kIOBoardInfo_PrimaryIndex) ? eSymphonyIOVersionType_PrimaryFPGA
                                                                     : eSymphonyIOVersionType_SecondaryFPGA;
      uSBRequest.bmRequestType = USBmakebmRequestType((kUSBIn), kUSBVendor, kUSBDevice);
      uSBRequest.bRequest = SymphonyIOCommands_SymphonyIOVersion;
      uSBRequest.wValue = 0;
      uSBRequest.pData = pData;
      uSBRequest.wLength = 3;
      kr = USBDevice->sendUSBRequest(&uSBRequest);
      if (kIOReturnSuccess != kr) {
        AlertUserToRestartTheUnit();
        return false;
      }
      unsigned int nListVersion = 0;
      std::string s = listValue(info.versionKey);
      size_t loc = 0;
      scanHexInt(s, loc, nListVersion);

      if (XMOSCanIdentifySPIFlashPageSize()) {  // GUI:1192-1223
        info.fDoNotForce = info.spiFlashPageSize == eIOModuleSPIFlashPageSize_512BytePage;
      } else {
        switch (info.boardType) {
          case eSymphonyIOOptionBoardType_Optical:
          case eSymphonyIOOptionBoardType_AnalogAES:
            if (pData[0] == 0x31) info.fDoNotForce = true;
            break;
          case eSymphonyIOOptionBoardType_AnalogADDA16:
            if (pData[0] == 0x08) info.fDoNotForce = true;
            break;
          default: info.fDoNotForce = false;
        }
      }
      if (XMOSCanIdentifySPIFlashPageSize()) {  // GUI:1225-1258
        if (pData[0] == nListVersion) {
          info.fpgaUpdateState = eFPGANeedsUpdate_No;
        } else {
          info.fpgaUpdateState = eFPGANeedsUpdate_Yes;
          nListVersion = pData[0];
        }
        setField(currentOutlet[nBoardIndex],
                 fmtX(nListVersion) +
                     (info.spiFlashPageSize == eIOModuleSPIFlashPageSize_512BytePage ? "b" : ""));
      } else {
        setField("primaryIOFpgaCurrentVersion", "TBD");
        setField("secondaryIOFpgaCurrentVersion", "TBD");
      }
    } else {
      info.fpgaUpdateState = eFPGANeedsUpdate_No;
      setField(updateOutlet[nBoardIndex], "NA");
      setField(currentOutlet[nBoardIndex], "NA");
    }
  }

  if (mustUpdateXMOSBeforeCheckingIOVersions) {  // GUI:1280-1291
    if (m_IOBoardInfo[kIOBoardInfo_PrimaryIndex].fpgaUpdateState == eFPGANeedsUpdate_Yes)
      setStatus("Updating Primary IO FPGA Firmware...");
    else
      setStatus("Main FPGA Firmware Update Complete.");
    scheduleTimer(12.0, false, [this] { UpdateSymIO(); });
  }
  DisplayVersionsToBeUpdated();
  return true;
}

// GUI:1498-1668
void OriginalDelegate::SelectDeviceAtIndex(uint32_t nIndex) {
  if (nIndex != m_nIndexOfCurrentlySelectedItem) SetIdentify(false, m_nIndexOfCurrentlySelectedItem);
  SetIdentify(true, nIndex);
  m_nIndexOfCurrentlySelectedItem = nIndex;

  int aimToBootInto = eSymphonyIOAIM_Symphony;
  SymphonyIOUSB* pUSBDevice = new SymphonyIOUSB(GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem));
  if (pUSBDevice->init(0) && pUSBDevice->DeviceDetected()) {
    xmosSymNeedsUpdate = true;
    xmosEthernetNeedsUpdate = true;
    xmosHDNeedsUpdate = true;
    xmosStandaloneNeedsUpdate = true;
    xmosUSBAudioNeedsUpdate = true;
    m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Unknown;
    for (int brd = 0; brd < kIOBoardInfo_Count; brd++)
      m_IOBoardInfo[brd].fpgaUpdateState = eFPGANeedsUpdate_Unknown;
    m_IOBoardInfo[kIOBoardInfo_PrimaryIndex].fDoNotForce = false;
    m_IOBoardInfo[kIOBoardInfo_SecondaryIndex].fDoNotForce = false;
    m_fFirmwareUpdateNeedsToBeDisplayed = true;
    CheckingFirmwareUpdatedCorrectly_ = false;
    if (!CheckMainBoardFirmwareVersions(pUSBDevice) || !CheckIOBoardVersions(pUSBDevice) ||
        !CheckMainBoardFirmwareVersions(pUSBDevice) || !CheckIOBoardVersions(pUSBDevice)) {
      delete pUSBDevice;
      return;
    }
    SetupProgressBar();
    aimToBootInto = pUSBDevice->getCurrentAIM();
    detectedSymIO = true;
  } else {
    xmosSymNeedsUpdate = true;
    xmosEthernetNeedsUpdate = true;
    xmosHDNeedsUpdate = true;
    xmosStandaloneNeedsUpdate = true;
    xmosUSBAudioNeedsUpdate = true;
    m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Unknown;
    m_fFirmwareUpdateNeedsToBeDisplayed = true;
    ApoUSB DFUDevice(GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem));
    if (DFUDevice.init(0xffff, 0xfffe, 0)) {
      detectedSymIO = true;
      setField("xmosSymCurrentVersion", "NA");
      setField("mainFpgaCurrentVersion", "NA");
      setField("primaryIOFpgaCurrentVersion", "NA");
      setField("secondaryIOFpgaCurrentVersion", "NA");
      m_IOBoardInfo[kIOBoardInfo_PrimaryIndex].fIsInstalled = false;
      m_IOBoardInfo[kIOBoardInfo_SecondaryIndex].fIsInstalled = false;
      DisplayVersionsToBeUpdated();
      SetupProgressBar();
    }
  }
  SetUpdateOrderWithAIM(aimToBootInto);
  delete pUSBDevice;

  if (detectedSymIO == true) {
    DisplayVersionsToBeUpdated();
    SetupProgressBar();
    bool fAnyUpdatesNeeded = xmosSymNeedsUpdate;
    if (m_MainFPGANeedsUpdate != eFPGANeedsUpdate_No) fAnyUpdatesNeeded = true;
    for (int brd = 0; brd < kIOBoardInfo_Count; brd++)
      if (m_IOBoardInfo[brd].fIsInstalled && m_IOBoardInfo[brd].fpgaUpdateState != eFPGANeedsUpdate_No)
        fAnyUpdatesNeeded = true;
    if (!fAnyUpdatesNeeded) {
      setStatus("All Firmware Up to Date.");
      showButtons("Force Updates", "Quit");
    } else {
      setStatus("Press Update to Proceed.");
      showButtons("Cancel", "Update");
    }
  } else {
    m_nAtteptsToFindDevice += 1;
    if (m_nAtteptsToFindDevice > 5) {
      setStatus("");
      m_nAtteptsToFindDevice = 0;
      recordAlert("Could not find a Symphony I/O connected.",
                  "Make sure you have connected the Symphony I/O's USB port to a USB port on your Mac, "
                  "and power cycle the Symphony I/O. ",
                  "Quit");
      finish(Outcome::NotFound);
      ExitProgram();
    } else {
      scheduleTimer(2, false, [this] { DetectSymIO(); });
    }
  }
}

// GUI:212-266
void OriginalDelegate::SetUpdateOrderWithAIM(int eAIM) {
  m_nNumberUpdateSections = 0;
  int* a = updateOrderArray;
  int& n = m_nNumberUpdateSections;
  switch (eAIM) {
    case eSymphonyIOAIM_Standalone:
      a[n++] = eUpdateSections_xmosSymphony;
      a[n++] = eUpdateSections_xmosHD;
      a[n++] = eUpdateSections_xmosUSBAudio;
      a[n++] = eUpdateSections_xmosEthernet;
      a[n++] = eUpdateSections_xmosStandalone;
      break;
    case eSymphonyIOAIM_ProToolsHD:
      a[n++] = eUpdateSections_xmosSymphony;
      a[n++] = eUpdateSections_xmosStandalone;
      a[n++] = eUpdateSections_xmosUSBAudio;
      a[n++] = eUpdateSections_xmosEthernet;
      a[n++] = eUpdateSections_xmosHD;
      break;
    case eSymphonyIOAIM_USBAudio:
      a[n++] = eUpdateSections_xmosSymphony;
      a[n++] = eUpdateSections_xmosHD;
      a[n++] = eUpdateSections_xmosStandalone;
      a[n++] = eUpdateSections_xmosEthernet;
      a[n++] = eUpdateSections_xmosUSBAudio;
      break;
    case eSymphonyIOAIM_Symphony:
    case eSymphonyIOAIM_None:
    default:
      a[n++] = eUpdateSections_xmosHD;
      a[n++] = eUpdateSections_xmosStandalone;
      a[n++] = eUpdateSections_xmosUSBAudio;
      a[n++] = eUpdateSections_xmosEthernet;
      a[n++] = eUpdateSections_xmosSymphony;
      break;
  }
  a[n++] = eUpdateSections_mainFPGA;
  a[n++] = eUpdateSections_primaryIOFPGA;
  a[n++] = eUpdateSections_secondaryIOFPGA;
  a[n++] = eUpdateSections_updateComplete;
}

// GUI:185-198
void OriginalDelegate::StartSymIOUpdateProcess() {
  updateIndex = 0;
  UpdateProgress();
  m_pNSTimerUpdateLoop = scheduleTimer(QUICK_WAIT, true, [this] { UpdateSymIO(); });
  haveUpdateLoopTimer_ = true;
}

// GUI:200-209
void OriginalDelegate::StopSymIOUpdateProcess() {
  if (haveUpdateLoopTimer_) {
    invalidateTimer(m_pNSTimerUpdateLoop);
    haveUpdateLoopTimer_ = false;
  }
}

// GUI:1999-2004
void OriginalDelegate::doneUpdating(bool fResult) {
  m_fLastUpdatePassed = fResult;
  m_fIsUpdateThreadRunning = false;
}

// GUI:269-298
bool OriginalDelegate::UpdateXMOSwithKey(const std::string& key, int imageID) {
  if (!m_fIsUpdateThreadRunning) {
    if (m_fUpdateVerificationRequired) {
      m_fUpdateVerificationRequired = false;
      return true;
    }
    m_fUpdateVerificationRequired = true;
    m_fIsUpdateThreadRunning = true;
    uint32_t location = GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem);
    startWorker([this, key, imageID, location] { UpdateXMOSThread(key, imageID, location); });
  }
  return false;
}

// GUI:343-366
void OriginalDelegate::UpdateXMOSThread(const std::string& key, int imageID, uint32_t location) {
  unsigned int nResult = 1;
  std::string updatesPath = listValue(key);
  std::string path = pathForResource(updatesPath);
  Section sec;
  sec.key = key;
  sec.file = updatesPath + ".bin";
  sec.idOrType = imageID;
  sec.location = location;
  sec.startUs = unit_.nowUs();
  sec.firstCall = calls().size();
  if (!path.empty()) {
    nResult = unsigned(static_cast<DFUClass*>(dfuFunctions)->SymphonyIODFU(path.c_str(), unsigned(imageID), location));
    sec.returnCode = int(nResult);
  } else {
    recordAlert("Installation error, can't find " + updatesPath + ".bin", "Notify Apogee Electronics.", "OK");
  }
  ::sleep(5);
  updateLocationId();
  sec.endUs = unit_.nowUs();
  sec.endCall = calls().size();
  sec.passed = nResult == 0;
  sections_.push_back(sec);
  pendingWorkerResult_ = nResult ? false : true;  // doneUpdating: applied when the worker ends
}

// GUI:369-401
bool OriginalDelegate::UpdateFPGAwithKey(const std::string* key, int flashType) {
  if (!key) {
    m_fLastUpdatePassed = false;
    return true;
  }
  if (!m_fIsUpdateThreadRunning) {
    if (m_fUpdateVerificationRequired) {
      m_fUpdateVerificationRequired = false;
      return true;
    }
    m_fUpdateVerificationRequired = true;
    m_fIsUpdateThreadRunning = true;
    uint32_t location = GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem);
    std::string k = *key;
    startWorker([this, k, flashType, location] { UpdateFPGAThread(k, flashType, location); });
  }
  return false;
}

// GUI:403-425
void OriginalDelegate::UpdateFPGAThread(const std::string& key, int flashType, uint32_t location) {
  int nResult = 1;
  std::string updatesPath = listValue(key);
  std::string path = pathForResource(updatesPath);
  Section sec;
  sec.key = key;
  sec.file = updatesPath + ".bin";
  sec.fpga = true;
  sec.idOrType = flashType;
  sec.location = location;
  sec.startUs = unit_.nowUs();
  sec.firstCall = calls().size();
  if (!path.empty()) {
    nResult = static_cast<DFUClass*>(dfuFunctions)
                  ->SymphonyIODFUFPGA(path.c_str(), ApoUSB::eSymphonyIOFlashType(flashType), location);
    sec.returnCode = nResult;
  } else {
    recordAlert("Installation error, can't find " + updatesPath + ".bin", "Notify Apogee Electronics.", "OK");
  }
  sec.endUs = unit_.nowUs();
  sec.endCall = calls().size();
  sec.passed = nResult == 0;
  sections_.push_back(sec);
  pendingWorkerResult_ = nResult ? false : true;
}

// GUI:301-341
void OriginalDelegate::updateLocationId() {
  bool aMatchedLocationIds[20] = {false};
  UInt32 aCurrentDFULocationIDs[20] = {0};
  UInt32 nCurrentNumberOfLocationIDs = 0;
  SymphonyIOUSB::detectDeviceLocationIDs(aCurrentDFULocationIDs, &nCurrentNumberOfLocationIDs);
  UInt32 nLocationID = 0;
  for (unsigned int c = 0; c < nCurrentNumberOfLocationIDs; c++) {
    bool fLocationIdIsPreserved = false;
    for (unsigned int p = 0; p < m_nNumberOfDevices; p++) {
      if (aCurrentDFULocationIDs[c] == m_aLocationIDs[p]) {
        aMatchedLocationIds[p] = true;
        fLocationIdIsPreserved = true;
      }
    }
    if (!fLocationIdIsPreserved) nLocationID = aCurrentDFULocationIDs[c];
  }
  if (nLocationID) {
    for (unsigned int nIndex = 0; nIndex < m_nNumberOfDevices; nIndex++)
      if (!aMatchedLocationIds[nIndex]) m_aLocationIDs[nIndex] = nLocationID;
  }
}

// GUI:427-445
void OriginalDelegate::refreshFPGAVersionsToLoad() {
  SymphonyIOUSB* USBDevice = new SymphonyIOUSB(GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem));
  if (USBDevice->init(0) && USBDevice->DeviceDetected()) {
    CheckMainBoardFirmwareVersions(USBDevice);
    if (XMOSCanIdentifySPIFlashPageSize()) {
      CheckIOBoardVersions(USBDevice);
      CheckMainBoardFirmwareVersions(USBDevice);
    }
  }
  delete USBDevice;
}

// GUI:447-800
void OriginalDelegate::UpdateSymIO() {
  ticks_++;
  if (m_nWaitTimeIndex != NO_WAIT_TIME) {
    m_nWaitTimeIndex--;
    return;
  }
  m_nAtteptsToFindDevice = 0;
  if (!m_fIsUpdateThreadRunning) CheckFirmwareUpdatedCorrectly();
  if (finished_) return;  // the app is exiting; in the original the sheet is up and the timer stopped

  if (updateIndex >= m_nNumberUpdateSections) return;

  // The five XMOS cases (GUI:475-636) are the same code with different
  // names; `sectionName` is what the Section record and FailedToUpdate use.
  auto xmosSection = [this](bool& needsUpdate, const char* key, int imageID, const char* status,
                            const char* sectionName) {
    m_nWaitTimeIndex = QUICK_WAIT;
    if (needsUpdate) {
      if (!m_fIsUpdateThreadRunning) setStatus(status);
      size_t before = sections_.size();
      if (UpdateXMOSwithKey(key, imageID)) {
        if (m_fLastUpdatePassed) {
          UpdateProgress();
          needsUpdate = false;
          m_nWaitTimeIndex = int(SYMIO_BOOT_DELAY_SECONDS);
        } else {
          FailedToUpdate(sectionName);
        }
        updateIndex++;
      }
      if (sections_.size() > before) sections_.back().name = sectionName;
    } else {
      updateIndex++;
    }
  };

  switch (updateOrderArray[updateIndex]) {
    case eUpdateSections_xmosEthernet:  // GUI:475-505: note the image id is Symphony's
      xmosSection(xmosEthernetNeedsUpdate, "ethernet_functional_test", SymphonyIOAudioSystemMode_Symphony,
                  "Updating Ethernet...", "Ethernet");
      break;
    case eUpdateSections_xmosHD:  // GUI:506-538
      xmosSection(xmosHDNeedsUpdate, "xmos_HD", SymphonyIOAudioSystemMode_ProTools, "Updating HD...", "HD");
      break;
    case eUpdateSections_xmosStandalone:  // GUI:539-572
      xmosSection(xmosStandaloneNeedsUpdate, "xmos_standalone", SymphonyIOAudioSystemMode_Standalone,
                  "Updating Standalone...", "Standalone");
      break;
    case eUpdateSections_xmosSymphony:  // GUI:573-604
      xmosSection(xmosSymNeedsUpdate, "xmos_symphony", SymphonyIOAudioSystemMode_Symphony,
                  "Updating Symphony...", "Symphony");
      break;
    case eUpdateSections_xmosUSBAudio:  // GUI:605-636
      xmosSection(xmosUSBAudioNeedsUpdate, "xmos_usb_audio", SymphonyIOAudioSystemMode_USB2,
                  "Updating USB Audio...", "USB Audio");
      break;
    case eUpdateSections_mainFPGA: {  // GUI:637-684
      m_nWaitTimeIndex = QUICK_WAIT;
      switch (m_MainFPGANeedsUpdate) {
        case eFPGANeedsUpdate_Yes: {
          std::string nsstrKey = MustUseOlderFPGAImages() ? "SafeFPGAmain_fpga" : "main_fpga";
          if (!m_fIsUpdateThreadRunning) setStatus("Updating Main FPGA...");
          size_t before = sections_.size();
          if (UpdateFPGAwithKey(&nsstrKey, ApoUSB::eSymphonyIOImageType_MainFPGA)) {
            if (m_fLastUpdatePassed) {
              UpdateProgress();
              setStatus("Main FPGA Updated...");
              if (XMOSCanIdentifySPIFlashPageSize()) m_MainFPGANeedsUpdate = eFPGANeedsUpdate_No;
              else m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Unknown;
              m_nWaitTimeIndex = int(SYMIO_BOOT_DELAY_SECONDS);
            } else {
              FailedToUpdate("Main FGPA");
            }
            updateIndex++;
          }
          if (sections_.size() > before) sections_.back().name = "Main FPGA";
        } break;
        case eFPGANeedsUpdate_Unknown: refreshFPGAVersionsToLoad(); break;
        case eFPGANeedsUpdate_No: updateIndex++;
      }
    } break;
    case eUpdateSections_primaryIOFPGA: {  // GUI:685-731
      m_nWaitTimeIndex = QUICK_WAIT;
      bool fUpdateNeeded = false;
      IOBoardInfo& info = m_IOBoardInfo[kIOBoardInfo_PrimaryIndex];
      if (info.fIsInstalled) {
        switch (info.fpgaUpdateState) {
          case eFPGANeedsUpdate_Yes: fUpdateNeeded = true; break;
          case eFPGANeedsUpdate_Unknown:
            refreshFPGAVersionsToLoad();
            return;
          default: break;
        }
      }
      if (fUpdateNeeded) {
        if (!m_fIsUpdateThreadRunning) setStatus("Updating PrimaryIO FPGA...");
        size_t before = sections_.size();
        if (UpdateFPGAwithKey(info.hasKey ? &info.key : nullptr, ApoUSB::eSymphonyIOImageType_PrimaryFPGA)) {
          if (m_fLastUpdatePassed) {
            UpdateProgress();
            info.fpgaUpdateState = eFPGANeedsUpdate_No;
            m_nWaitTimeIndex = int(SYMIO_BOOT_DELAY_SECONDS);
          } else {
            FailedToUpdate("Primary I/O FGPA");
          }
          updateIndex++;
        }
        if (sections_.size() > before) sections_.back().name = "PrimaryIO FPGA";
      } else {
        updateIndex++;
      }
    } break;
    case eUpdateSections_secondaryIOFPGA: {  // GUI:732-781
      bool fUpdateNeeded = false;
      IOBoardInfo& info = m_IOBoardInfo[kIOBoardInfo_SecondaryIndex];
      if (info.fIsInstalled) {
        switch (info.fpgaUpdateState) {
          case eFPGANeedsUpdate_Yes: fUpdateNeeded = true; break;
          case eFPGANeedsUpdate_Unknown:
            refreshFPGAVersionsToLoad();
            return;  // before m_nWaitTimeIndex is set: this loop runs every tick
          default: break;
        }
      }
      m_nWaitTimeIndex = QUICK_WAIT;
      if (fUpdateNeeded) {
        if (!m_fIsUpdateThreadRunning) setStatus("Updating SecondaryIO FPGA...");
        size_t before = sections_.size();
        if (UpdateFPGAwithKey(info.hasKey ? &info.key : nullptr, ApoUSB::eSymphonyIOImageType_SecondaryFPGA)) {
          if (m_fLastUpdatePassed) {
            UpdateProgress();
            info.fpgaUpdateState = eFPGANeedsUpdate_No;
            m_nWaitTimeIndex = int(SYMIO_BOOT_DELAY_SECONDS);
          } else {
            FailedToUpdate("Secondary I/O FGPA");
          }
          updateIndex++;
        }
        if (sections_.size() > before) sections_.back().name = "SecondaryIO FPGA";
      } else {
        updateIndex++;
      }
    } break;
    case eUpdateSections_updateComplete:  // GUI:782-792
      setStatus("Update Complete!!");
      updateIndex++;
      UpdateProgress();
      m_nWaitTimeIndex = 0;
      m_fFirmwareUpdateNeedsToBeDisplayed = false;
      break;
    default: FailedToUpdate("Symphony I/O"); break;
  }
}

// GUI:802-925
void OriginalDelegate::CheckFirmwareUpdatedCorrectly() {
  switch (m_MainFPGANeedsUpdate) {
    case eFPGANeedsUpdate_Yes:
    case eFPGANeedsUpdate_Unknown: return;
  }
  for (int brd = 0; brd < kIOBoardInfo_Count; brd++) {
    if (m_IOBoardInfo[brd].fIsInstalled) {
      switch (m_IOBoardInfo[brd].fpgaUpdateState) {
        case eFPGANeedsUpdate_Yes:
        case eFPGANeedsUpdate_Unknown: return;
        default: break;
      }
    }
  }
  if (CheckingFirmwareUpdatedCorrectly_) return;
  if (m_fFirmwareUpdateNeedsToBeDisplayed) return;
  if (xmosSymNeedsUpdate || xmosHDNeedsUpdate || xmosStandaloneNeedsUpdate || xmosEthernetNeedsUpdate ||
      xmosUSBAudioNeedsUpdate)
    return;

  StopSymIOUpdateProcess();
  CheckingFirmwareUpdatedCorrectly_ = true;
  SymphonyIOUSB* USBDevice = new SymphonyIOUSB(GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem));
  detectedSymIO = false;
  if (USBDevice->init(0) && USBDevice->DeviceDetected()) {
    detectedSymIO = true;
    if (!CheckMainBoardFirmwareVersions(USBDevice)) {
      delete USBDevice;
      return;
    }
    if (!CheckIOBoardVersions(USBDevice)) {
      delete USBDevice;
      return;
    }
  } else {
    ApoUSB DFUDevice(GetLocationIdOfItemAtIndex(m_nIndexOfCurrentlySelectedItem));
    if (DFUDevice.init(0xffff, 0xfffe, 0)) detectedSymIO = true;
  }
  delete USBDevice;

  if (detectedSymIO) {
    bool fUpdateFailed = false;
    if (xmosSymNeedsUpdate) fUpdateFailed = true;
    if (m_MainFPGANeedsUpdate != eFPGANeedsUpdate_No) fUpdateFailed = true;
    for (int brd = 0; brd < kIOBoardInfo_Count; brd++)
      if (m_IOBoardInfo[brd].fIsInstalled && m_IOBoardInfo[brd].fpgaUpdateState != eFPGANeedsUpdate_No)
        fUpdateFailed = true;
    if (fUpdateFailed) {
      FailedToUpdate("Symphony I/O");
    } else {
      recordAlert("Would you like to continue updating other unit(s)?", "Firmware updated succesfully",
                  "Quit");
      finish(Outcome::Success);
      ExitProgram();  // ContinueUpdatingUnitsAlert, second button (GUI:1920-1929)
    }
  } else if (m_nAtteptsToFindDevice < 10) {
    m_nAtteptsToFindDevice++;
    CheckingFirmwareUpdatedCorrectly_ = false;
    scheduleTimer(3.0, false, [this] { CheckFirmwareUpdatedCorrectly(); });
  } else {
    FailedToUpdate("Symphony I/O");
  }
}

// GUI:928-946, answered "No and Quit" (FailedToUpdateAlert GUI:1907-1918)
void OriginalDelegate::FailedToUpdate(const std::string& msg) {
  StopSymIOUpdateProcess();
  failedMessage_ = "Failed to Update: " + msg;
  recordAlert(failedMessage_, "Would you like to try to update Symphony I/O again?", "No and Quit");
  finish(Outcome::Failed);
  ExitProgram();
}

// GUI:1695-1717
bool OriginalDelegate::AnyUpdatesNeeded() {
  bool any = false;
  if (xmosSymNeedsUpdate || xmosEthernetNeedsUpdate || xmosHDNeedsUpdate || xmosStandaloneNeedsUpdate ||
      xmosUSBAudioNeedsUpdate)
    any = true;
  if (eFPGANeedsUpdate_No != m_MainFPGANeedsUpdate) any = true;
  for (int brd = 0; brd < kIOBoardInfo_Count; brd++)
    if (m_IOBoardInfo[brd].fIsInstalled && eFPGANeedsUpdate_No != m_IOBoardInfo[brd].fpgaUpdateState)
      any = true;
  return any;
}

// GUI:1719-1753
void OriginalDelegate::Button1Pressed() {
  if (!AnyUpdatesNeeded()) {
    notExecuted_.push_back("GUI:1723-1726 GetAuthorization, KillDaemons.sh as root (Force)");
    recordAlert("Force Firmware Update?", "Are you sure you want to force all firmware to be updated?",
                "Update");
    ForceUpdateAlert(true);
  } else {
    finish(Outcome::Cancelled);
    ExitProgram();
  }
}

// GUI:1755-1773
void OriginalDelegate::Button2Pressed() {
  if (!AnyUpdatesNeeded()) {
    finish(Outcome::Cancelled);
    ExitProgram();
    return;  // the original falls through (01 section 13); the driver stops at the exit sheet
  }
  if (detectedSymIO == true) {
    UpdateProgress();
    setStatus("Starting Update...");
    StartSymIOUpdateProcess();
  }
}

// GUI:1839-1892
void OriginalDelegate::ForceUpdateAlert(bool firstButton) {
  if (!firstButton) return;
  xmosSymNeedsUpdate = true;
  xmosEthernetNeedsUpdate = true;
  xmosHDNeedsUpdate = true;
  xmosStandaloneNeedsUpdate = true;
  xmosUSBAudioNeedsUpdate = true;
  m_MainFPGANeedsUpdate = eFPGANeedsUpdate_Yes;
  for (int brd = 0; brd < kIOBoardInfo_Count; brd++) {
    if (m_IOBoardInfo[brd].fDoNotForce) {
      m_IOBoardInfo[brd].fpgaUpdateState = eFPGANeedsUpdate_No;
    } else if (m_IOBoardInfo[brd].fIsInstalled) {
      if (XMOSCanIdentifySPIFlashPageSize()) m_IOBoardInfo[brd].fpgaUpdateState = eFPGANeedsUpdate_Unknown;
      else m_IOBoardInfo[brd].fpgaUpdateState = eFPGANeedsUpdate_Yes;
    }
  }
  SetupProgressBar();
  UpdateProgress();
  setStatus("Starting Update...");
  StartSymIOUpdateProcess();
}

// GUI:2315-2326, answered "Quit" (RestartUnitAlert GUI:1894-1904)
void OriginalDelegate::AlertUserToRestartTheUnit() {
  recordAlert("Restart Symphony I/O(s)",
              "The Symphony I/O unit(s) need to be restarted in order to proceed. Press Continue when done",
              "Quit");
  StopSymIOUpdateProcess();  // not in the original; the driver ends the run at this alert
  finish(Outcome::RestartUnitAlert);
  ExitProgram();
}

// GUI:2275-2313
void OriginalDelegate::ExitProgram() {
  if (!dfuFunctions) return;
  delete static_cast<DFUClass*>(dfuFunctions);
  dfuFunctions = nullptr;
  if (m_fRequiresPlistUpdate)
    notExecuted_.push_back("GUI:2280-2292 GetUniqueID (C0 D0 x2) and preference-file rewrite for units "
                           "older than 1.0.38");
  SetIdentify(false, m_nIndexOfCurrentlySelectedItem);
  recordAlert("You must run SymphonyIO Software Installer now. If software is up to date, restart computer now.",
              "Your System will not function in its current state.", "OK");
  notExecuted_.push_back("GUI:2310-2312 RestoreDaemons.sh as root, FreeAuthorization");
  finished_ = true;
}

void OriginalDelegate::dump(std::ostream& out) const {
  char b[64];
  out << "outcome: " << toString(outcome_) << "\n";
  if (!failedMessage_.empty()) out << "failed message: " << failedMessage_ << "\n";
  out << "ticks of the update loop: " << ticks_ << ", progress shown: " << progressPercent_ << " %\n";
  out << "main-thread shim calls while a worker was in flight: " << mainCallsDuringWorker_ << "\n";
  out << "-- status line --\n";
  for (const StatusLine& s : status_) {
    std::snprintf(b, sizeof b, "%10.3f s  ", double(s.timeUs) / 1e6);
    out << b << s.text << "\n";
  }
  out << "-- sections run --\n";
  for (const Section& s : sections_) {
    std::snprintf(b, sizeof b, "%10.3f .. %10.3f s  ", double(s.startUs) / 1e6, double(s.endUs) / 1e6);
    out << b << s.name << "  key " << s.key << "  file " << s.file << (s.fpga ? "  flash type " : "  image id ")
        << s.idOrType << "  returned " << s.returnCode << (s.passed ? "  (passed)" : "  (FAILED)") << "\n";
  }
  out << "-- alerts --\n";
  for (const Alert& a : alerts_) {
    std::snprintf(b, sizeof b, "%10.3f s  ", double(a.timeUs) / 1e6);
    out << b << a.message << " / " << a.informative.substr(0, 60) << "  [" << a.answer << "]\n";
  }
  out << "-- window fields --\n";
  for (const auto& f : fields_) out << "  " << f.first << " = " << f.second << "\n";
  out << "-- steps of the original not executed by the driver --\n";
  for (const std::string& s : notExecuted_) out << "  " << s << "\n";
}

}  // namespace symref
