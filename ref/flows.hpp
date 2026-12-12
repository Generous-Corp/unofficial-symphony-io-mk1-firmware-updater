// The update flows of Apogee's updater, run against the simulated unit:
// which unit, which button, which shim mode; and the record of the run.
#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "delegate.hpp"
#include "shim/iokit_shim.hpp"
#include "sim.hpp"

namespace symref {

// Where Apogee's Resources folder is (images and UpdateVersionsList.plist are
// read in place, never copied): $SYMFW_IMAGE_DIR, else the mounted 5.4c
// volume, else the source tree. Empty string if none exists.
std::string resourceDir();
// UpdateVersionsList.plist next to the images, else the copy in the source
// tree's FirmwareUpdateGUI folder.
std::string versionsListPath();
// Top-level string entries of the plist ([NSMutableDictionary initWithContentsOfFile:]).
std::map<std::string, std::string> loadUpdatesList(const std::string& path);
// A shipped file, by name. Empty if it cannot be read.
symsim::Bytes shippedFile(const std::string& name);

struct FlowSpec {
  std::string name;
  std::string description;
  symsim::UnitConfig unit;
  Script script;
  // Simulator fault rules armed before the delegate starts (stage 4: what
  // Apogee's code does when a request fails).
  std::vector<symsim::FaultRule> faults;
};

// Names: update-secondary, force-symphony, force-standalone, force-hd,
// force-usbaudio, everything, update-mode-start.
std::vector<std::string> flowNames();
// Throws std::runtime_error for an unknown name or a missing image file.
FlowSpec makeFlow(const std::string& name);

struct FlashSnapshot {
  symsim::Bytes boot;       // whole XMOS boot flash
  symsim::Bytes fpga[3];    // main, slot 1, slot 2: every page, 528 bytes each
};
FlashSnapshot snapshot(const symsim::Unit& unit);

struct FlowRun {
  FlowSpec spec;
  ShimConfig shim;
  std::unique_ptr<symsim::Unit> unit;
  FlashSnapshot before, after;
  Outcome outcome = Outcome::NotFinished;
  std::string failedMessage;
  std::vector<Section> sections;
  std::vector<Alert> alerts;
  std::vector<StatusLine> status;
  std::map<std::string, std::string> fields;
  std::vector<std::string> notExecuted;
  std::vector<Call> calls;  // every shim call of the run
  unsigned ticks = 0;
  unsigned mainThreadCallsDuringWorker = 0;
  int progressPercent = 0;
  std::string summary;      // OriginalDelegate::dump plus the unit's final identity
};

// Builds the unit, attaches the shim, runs the delegate from launch to exit.
FlowRun runFlow(const FlowSpec& spec, const ShimConfig& shim, unsigned maxTicks = 2000);

// Requests of a run that reached the simulated bus, in order.
std::vector<const Call*> requestsOf(const std::vector<Call>& calls, size_t first = 0, size_t end = size_t(-1));

// Writes <dir>/<stem>.requests, .calls and .summary. Returns false on I/O error.
bool writeTraces(const FlowRun& run, const std::string& dir, const std::string& stem);

}  // namespace symref
