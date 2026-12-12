// A C++ re-statement of FirmwareUpdateGUIAppDelegate.mm, the part of
// Apogee's updater that cannot be compiled here (it is the Cocoa window).
//
// GUI = og_source/symphonymk1/ext/SymphonyIO/Software/Tools/FirmwareUpdateGUI/
//       FirmwareUpdateGUIAppDelegate.mm
//
// Every method below carries the line range of the Objective-C method it
// restates. The methods call Apogee's own compiled classes (SymphonyIOUSB,
// ApoUSB, DFUClass) exactly where the delegate does. What is NOT Apogee's
// code is this file and delegate.cpp: a misreading here would be mine, not
// theirs. Timers, alerts and the worker thread are replaced as described at
// the top of delegate.cpp.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "sim.hpp"

namespace symref {

// The person at the keyboard.
struct Script {
  bool launchOk = true;        // "OK" on the launch alert (GUI:1822-1832)
  bool force = false;          // press "Force Updates" and confirm when everything is up to date
  bool pressUpdate = true;     // press "Update" when the app says "Press Update to Proceed."
  uint32_t reactionMs = 1000;  // time between the buttons appearing and the press
};

enum class Outcome {
  NotFinished,
  UpToDateNothingPressed,  // "All Firmware Up to Date." and the script does not force
  Success,                 // alert "Firmware updated succesfully" (GUI:903-904)
  Failed,                  // alert "Failed to Update: ..." (GUI:928-947)
  RestartUnitAlert,        // alert "Restart Symphony I/O(s)" (GUI:2315-2326)
  NotFound,                // alert "Could not find a Symphony I/O connected." (GUI:1656)
  Cancelled,
  Stuck,                   // the update loop was still running when the tick budget ran out
};
const char* toString(Outcome o);

struct Section {
  std::string name;        // "HD", "Main FPGA", ...
  std::string key;         // plist key handed to the worker
  std::string file;        // file name the key resolves to
  bool fpga = false;
  int idOrType = 0;        // XMOS: id given to EndDFU; FPGA: flash type
  uint32_t location = 0;   // location id handed to the worker
  int returnCode = -1;     // what SymphonyIODFU / SymphonyIODFUFPGA returned
  bool passed = false;     // what doneUpdating recorded
  uint64_t startUs = 0, endUs = 0;
  size_t firstCall = 0, endCall = 0;  // range in symref::calls()
};

struct Alert {
  uint64_t timeUs = 0;
  std::string message, informative, answer;
};

struct StatusLine {
  uint64_t timeUs = 0;
  std::string text;
};

class OriginalDelegate {
 public:
  OriginalDelegate(symsim::Unit& unit, std::string resourceDir,
                   std::map<std::string, std::string> updatesList, Script script);

  // applicationDidFinishLaunching, then the run loop until the app exits or
  // `maxTicks` calls of UpdateSymIO have been made.
  Outcome run(unsigned maxTicks = 2000);

  Outcome outcome() const { return outcome_; }
  const std::vector<Section>& sections() const { return sections_; }
  const std::vector<Alert>& alerts() const { return alerts_; }
  const std::vector<StatusLine>& status() const { return status_; }
  const std::map<std::string, std::string>& fields() const { return fields_; }
  std::string failedMessage() const { return failedMessage_; }
  unsigned ticks() const { return ticks_; }
  int progressPercent() const { return progressPercent_; }
  // Calls the main thread made to the shim while a worker was in flight;
  // the synchronous-worker replacement is only exact when this is 0.
  unsigned mainThreadCallsDuringWorker() const { return mainCallsDuringWorker_; }
  // Things the original does that this driver deliberately leaves out.
  const std::vector<std::string>& notExecuted() const { return notExecuted_; }
  void dump(std::ostream& out) const;

 private:
  // ---- the Objective-C methods, same names ----
  void applicationDidFinishLaunching();                 // GUI:2192-2269
  void CallBeginUpdateAlert();                          // GUI:1822-1832
  void BeginUpdate(bool firstButton);                   // GUI:1786-1820
  void DetectSymIO();                                   // GUI:1680-1683
  void UpdateDeviceList();                              // GUI:1469-1495
  void SelectDeviceAtIndex(uint32_t nIndex);            // GUI:1498-1668
  void SetIdentify(bool fOn, uint32_t nIndex);          // GUI:1670-1678
  uint32_t GetLocationIdOfItemAtIndex(uint32_t nIndex); // GUI:1460-1466
  bool CheckMainBoardFirmwareVersions(void* usbDevice); // GUI:1348-1458
  bool CheckIOBoardVersions(void* usbDevice);           // GUI:979-1294
  bool XMOSCanIdentifySPIFlashPageSize();               // GUI:1320-1344
  bool MustUseOlderFPGAImages();                        // GUI:949-974
  void setMustUpdateXMOSBeforeCheckingIOVersions(bool); // GUI:1296-1306
  void DisplayVersionsToBeUpdated();                    // GUI:58-134
  void SetupProgressBar();                              // GUI:136-173
  void UpdateProgress();                                // GUI:175-181
  void SetUpdateOrderWithAIM(int eAIM);                 // GUI:212-266
  void StartSymIOUpdateProcess();                       // GUI:185-198
  void StopSymIOUpdateProcess();                        // GUI:200-209
  bool UpdateXMOSwithKey(const std::string& key, int imageID);          // GUI:269-298
  void UpdateXMOSThread(const std::string& key, int imageID, uint32_t location);  // GUI:343-366
  bool UpdateFPGAwithKey(const std::string* key, int flashType);        // GUI:369-401
  void UpdateFPGAThread(const std::string& key, int flashType, uint32_t location);  // GUI:403-425
  void updateLocationId();                              // GUI:301-341
  void refreshFPGAVersionsToLoad();                     // GUI:427-445
  void UpdateSymIO();                                   // GUI:447-800
  void CheckFirmwareUpdatedCorrectly();                 // GUI:802-925
  void FailedToUpdate(const std::string& msg);          // GUI:928-946
  bool AnyUpdatesNeeded();                              // GUI:1695-1717
  void Button1Pressed();                                // GUI:1719-1753
  void Button2Pressed();                                // GUI:1755-1773
  void ForceUpdateAlert(bool firstButton);              // GUI:1839-1892
  void AlertUserToRestartTheUnit();                     // GUI:2315-2326
  void ExitProgram();                                   // GUI:2275-2313
  void doneUpdating(bool fResult);                      // GUI:1999-2004

  // ---- replacements for Cocoa ----
  typedef std::function<void()> Fn;
  int scheduleTimer(double seconds, bool repeats, Fn fn);  // NSTimer scheduledTimerWithTimeInterval
  void invalidateTimer(int id);
  void runLoop(unsigned maxTicks);
  void setStatus(const std::string& text);              // displayTextOutlet setStringValue
  void setField(const char* outlet, const std::string& text);
  void showButtons(const std::string& b1, const std::string& b2);
  void recordAlert(const std::string& message, const std::string& informative, const std::string& answer);
  void startWorker(Fn body);                            // NSThread detachNewThreadSelector
  std::string pathForResource(const std::string& name) const;  // NSBundle pathForResource:ofType:@"bin"
  std::string listValue(const std::string& key) const;         // [updatesList objectForKey:]
  void finish(Outcome o);

  struct IOBoardInfo {  // FirmwareUpdateGUIAppDelegate.h:50-64
    bool fIsInstalled = false;
    int fpgaUpdateState = 2;  // eFPGANeedsUpdate_Unknown
    bool fVersionIsKnown = false;
    bool hasKey = false;
    std::string key, versionKey;
    bool fDoNotForce = false;
    int spiFlashPageSize = 0;  // eIOModuleSPIFlashPageSize_Unknown
    int boardType = 0;
  };

  symsim::Unit& unit_;
  std::string resourceDir_;
  std::map<std::string, std::string> updatesList_;
  Script script_;

  // ---- instance variables, FirmwareUpdateGUIAppDelegate.h:68-155 ----
  bool m_fFirmwareUpdateNeedsToBeDisplayed = false;
  bool detectedSymIO = false;
  bool CheckingFirmwareUpdatedCorrectly_ = false;
  int m_MainFPGANeedsUpdate = 0;
  bool mustUpdateXMOSBeforeCheckingIOVersions = false;
  bool xmosEthernetNeedsUpdate = false, xmosHDNeedsUpdate = false, xmosSymNeedsUpdate = false,
       xmosStandaloneNeedsUpdate = false, xmosUSBAudioNeedsUpdate = false;
  int m_nAtteptsToFindDevice = 0;
  int updateIndex = 0;
  int m_nWaitTimeIndex = 0;
  int updateOrderArray[100] = {0};
  int m_nNumberUpdateSections = 0;
  unsigned char xmosNewVersion[3] = {0, 0, 0};
  unsigned char mainFPGANewVersion = 0;
  IOBoardInfo m_IOBoardInfo[2];
  unsigned char xmosCurrentVer[3] = {0, 0, 0};
  void* dfuFunctions = nullptr;  // DFUClass*
  bool haveUpdateLoopTimer_ = false;
  int m_pNSTimerUpdateLoop = 0;
  bool m_fUpdateVerificationRequired = false;
  bool m_fIsUpdateThreadRunning = false;
  bool m_fLastUpdatePassed = false;
  bool m_fRequiresPlistUpdate = false;
  uint32_t m_aLocationIDs[20] = {0};
  uint32_t m_nNumberOfDevices = 0;
  uint32_t m_nIndexOfCurrentlySelectedItem = 0;

  // ---- window state ----
  std::vector<std::string> popupItems_;
  std::map<std::string, std::string> fields_;
  std::string button1_, button2_;
  bool buttonsShown_ = false;
  int progressPercent_ = 0;

  // ---- run loop ----
  struct Timer {
    int id = 0;
    uint64_t at = 0, order = 0, intervalUs = 0;
    Fn fn;
  };
  std::vector<Timer> timers_;
  int nextTimerId_ = 1;
  uint64_t timerOrder_ = 0;
  uint64_t logicalUs_ = 0;       // main-thread time
  bool workerInFlight_ = false;  // a worker's synchronous body has run, its end lies ahead
  bool pendingWorkerResult_ = false;
  bool pressScheduled_ = false;
  bool finished_ = false;
  unsigned ticks_ = 0;
  unsigned mainCallsDuringWorker_ = 0;

  Outcome outcome_ = Outcome::NotFinished;
  std::string failedMessage_;
  std::vector<Section> sections_;
  std::vector<Alert> alerts_;
  std::vector<StatusLine> status_;
  std::vector<std::string> notExecuted_;
};

// NSScanner scanHexInt: on a string such as "1.6.48" or "F".
bool scanHexInt(const std::string& s, size_t& location, unsigned& value);

}  // namespace symref
