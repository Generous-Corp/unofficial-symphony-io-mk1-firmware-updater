#include "host_inspect.hpp"

#include <cctype>
#include <cstdio>

namespace symfw {

namespace {
std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
}  // namespace

std::vector<HolderFinding> findHolders(const std::vector<std::string>& processNames,
                                       const std::function<bool(const std::string&)>& pathExists) {
  std::vector<HolderFinding> out;
  // launchd job files (GUI/KillDaemons.sh:3-4, 17-19).
  static const char* const jobs[][2] = {
      {"com.usbApogeeDaemon", "/Library/LaunchDaemons/com.usbApogeeDaemon.plist"},
      {"com.SymphonyIOUSBDaemon", "/Library/LaunchDaemons/com.SymphonyIOUSBDaemon.plist"},
      {"com.symphonyDaemon", "/Library/LaunchDaemons/com.symphonyDaemon.plist"},
      {"com.ApogeePopup", "/Library/LaunchAgents/com.ApogeePopup.plist"},
  };
  for (const auto& j : jobs)
    if (pathExists(j[1])) out.push_back({std::string("Apogee launchd job ") + j[0], j[1]});
  // Apogee's audio plug-in (maestrolink/Resources/com.SymphonyIOUSBDaemon.plist:6).
  static const char* const plugin = "/Library/Audio/Plug-Ins/HAL/Apogee/Symphony Systems";
  if (pathExists(plugin)) out.push_back({"Apogee audio plug-in", plugin});
  // Processes (GUI/KillDaemons.sh:3, matched case-insensitively at :23).
  static const char* const apogee[] = {"usbapogeedaemon", "symphonyiousbdaemon", "symphonydaemon", "apogeepopup"};
  for (const std::string& p : processNames) {
    std::string l = lower(p);
    bool hit = false;
    for (const char* a : apogee)
      if (l == a) {
        out.push_back({"running Apogee process " + p, "process list"});
        hit = true;
      }
    // Maestro (Apogee's, or this project's app and helper). How the helper
    // holds the unit is SPEC G.0-5; by name is all that can be said here.
    // Not this project's ThunderBridge DriverKit driver: it serves the unit's
    // PCIe card over Thunderbolt and never opens the USB device the updater
    // writes through, and it cannot be quit (it is a system extension).
    if (!hit && l.find("maestro") != std::string::npos && l != "com.danielraffel.maestro.thunderbridge")
      out.push_back({"running process " + p + " (Maestro: quit it first)", "process list"});
  }
  return out;
}

std::string processName(const std::string& procName, const std::string& executablePath) {
  if (!procName.empty()) return procName;
  size_t slash = executablePath.find_last_of('/');
  return slash == std::string::npos ? executablePath : executablePath.substr(slash + 1);
}

Tri classifyExternalHub(const std::vector<UsbParentFact>& parents) {
  for (const UsbParentFact& p : parents)
    if (p.hasVendorProduct && !p.hostController) return Tri::Yes;
  return parents.empty() ? Tri::Unknown : Tri::No;
}

std::string describeUsbParent(const UsbParentFact& p) {
  char b[192];
  std::snprintf(b, sizeof b, "class=%s vid=%04X pid=%04X location=%08X speed=%u entry=0x%llX",
                p.className.empty() ? "?" : p.className.c_str(), p.vid, p.pid, p.location, p.speed,
                static_cast<unsigned long long>(p.entryId));
  return b;
}

}  // namespace symfw
