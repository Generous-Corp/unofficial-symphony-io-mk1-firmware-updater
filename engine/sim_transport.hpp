// Transport over the stage-1 simulator, and the text description of a
// simulated unit that `symfw --transport sim --sim-config <file>` reads.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "sim.hpp"
#include "transport.hpp"

namespace symfw {

// What the simulated Mac shows besides the unit.
struct SimHost {
  std::vector<HolderFinding> holders;
  Speed speed = Speed::High;
  Tri throughHub = Tri::No;
  std::string productName = "Symphony I/O";
  std::vector<DeviceInfo> extraDevices;  // listed, never openable
};

class SimTransport : public Transport {
 public:
  SimTransport(symsim::Unit& unit, SimHost host = SimHost());
  const char* name() const override { return "sim"; }
  uint64_t nowUs() override;
  void sleepMs(uint32_t ms) override;
  std::vector<DeviceInfo> listDevices() override;
  std::vector<HolderFinding> holders() override { return host_.holders; }
  Io open(const DeviceInfo& device) override;
  void close() override;
  bool isOpen() override { return open_; }
  Io handleIdentity(uint16_t& vid, uint16_t& pid) override;
  Transfer control(const Setup& setup, const Bytes& out, uint32_t noDataTimeoutMs,
                   uint32_t completionTimeoutMs) override;
  Transfer setConfiguration(uint8_t value) override;
  Io reEnumerate() override;

  SimHost& host() { return host_; }
  // Counters for tests: host calls that are not control requests.
  unsigned opens = 0, reEnumerations = 0;

 private:
  uint64_t generation();
  bool live();
  symsim::Unit& unit_;
  SimHost host_;
  bool open_ = false;
  uint64_t handleGeneration_ = 0;
  size_t eventsScanned_ = 0;
  uint64_t generation_ = 0;
};

// ---- text configuration -----------------------------------------------------
//
// One "key = value" per line; '#' starts a comment. Keys:
//   running = symphony | standalone | hd | usbaudio | update   (default symphony)
//   restore = 1..4                                              (default: the running image, 1 for update)
//   xmos = shipped | old:<maj>.<min>.<build hex> | none         (default shipped)
//   main = shipped | safe | blank | synthetic:<version hex>     (default shipped)
//   slot1, slot2 = none | <board>:<rev>:<image>
//       board: micpre8 analogaes optical ad16 da16 adda16 2x6
//       image: a file name of SPEC section C, blank, or synthetic:<version hex>
//   slot1.page512, slot2.page512 = 0 | 1
//   slot1.flash_present, slot2.flash_present, main.flash_present = 0 | 1
//   main.block_erase_us, slot1.block_erase_us, slot2.block_erase_us = <n>
//   location, update_location = <hex>
//   holder = <text>                       (repeatable: software that can hold the unit)
//   hub = yes | no | unknown;  speed = high | full | unknown
//   extra_device = <vid hex>:<pid hex>:<bcd hex>:<location hex>   (repeatable)
//   fault = [mode=app|update] [type=<hex>] [request=<hex>] [value=<n>] [index=<n>]
//           [nth=<n>] [count=<n>] action=fail|timeout|stall|vanish [executes=0|1]
//   assume.enter_status_completes = 0 | 1
//   assume.first_enumeration_clears_dfu = 0 | 1
//   timing.reenumerate_resets = <n>;  timing.reenumerate_reset_delay_ms = <n>
struct SimSetup {
  symsim::UnitConfig unit;
  SimHost host;
  std::vector<symsim::FaultRule> faults;
};
// `imageDir` is where Apogee's image files are read from (never copied).
bool parseSimConfig(const std::string& text, const std::string& imageDir, SimSetup& out, std::string& error);
// A plain-text description of the simulated unit's state, for --sim-report.
std::string describeSimUnit(const symsim::Unit& unit);

}  // namespace symfw
