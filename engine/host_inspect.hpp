// SPEC E.1 / D1: find software on this Mac that can hold the unit. Detection
// only: file existence and the process list. Nothing is stopped, unloaded,
// removed or changed (06 section 6.2).
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "transport.hpp"

namespace symfw {

// Pure: `processNames` is the list of running process names, `pathExists`
// answers for a file or directory path.
std::vector<HolderFinding> findHolders(const std::vector<std::string>& processNames,
                                       const std::function<bool(const std::string&)>& pathExists);

// Pure: the name to inspect for one process. proc_name() answers only for a
// process of the caller's own user, so a root process (the Maestro USB helper
// /usr/local/bin/MaestroVolumeProxy) comes back with an empty name; its
// executable path (proc_pidpath()) still answers, and its last component is
// used instead.
std::string processName(const std::string& procName, const std::string& executablePath);

struct UsbParentFact {
  std::string className;
  uint16_t vid = 0;
  uint16_t pid = 0;
  uint32_t location = 0;
  uint32_t speed = 0;
  uint64_t entryId = 0;
  bool hasVendorProduct = false;
  bool hostController = false;
};

// Pure registry policy. A root hub/controller has no USB vendor/product
// identity. Only a USB device parent with such an identity is external.
Tri classifyExternalHub(const std::vector<UsbParentFact>& parents);
std::string describeUsbParent(const UsbParentFact& parent);

}  // namespace symfw
