// The engine's only way to reach a unit.
//
// Two implementations exist: SimTransport (engine/sim_transport.*), which
// drives the stage-1 simulator, and RealTransport (engine/real_transport.cpp),
// which uses IOUSBLib at device level. Every flow in engine/engine.cpp is
// written against this interface and nothing else.
//
// SPEC R6: all requests go to the default control pipe of the device. There
// is deliberately no interface object, no pipe, and no SET_INTERFACE here.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace symfw {

using Bytes = std::vector<uint8_t>;

enum class Io {
  Ok,
  Timeout,        // no completion inside the request's timeout
  Stall,          // the endpoint stalled
  NoDevice,       // the device is not on the bus (or the handle is stale)
  NotResponding,  // the device does not answer (kIOReturnNotResponding)
  TransferError,  // any other transfer failure
  NotOpen,        // no handle is open
  ExclusiveAccess,// another program has the device open exclusively
  HostError,      // a host API call failed (open, registry)
};
const char* toString(Io io);

struct Setup {
  uint8_t bmRequestType = 0;
  uint8_t bRequest = 0;
  uint16_t wValue = 0;
  uint16_t wIndex = 0;
  uint16_t wLength = 0;
};

struct Transfer {
  Io io = Io::Ok;
  Bytes data;                // IN data stage
  uint32_t transferred = 0;  // bytes of the data stage that completed
  uint64_t durationUs = 0;
  uint32_t native = 0;       // IOReturn of the real transport, 0 otherwise
};

enum class Speed { Unknown, Low, Full, High, Super };
enum class Tri { Unknown, No, Yes };

// What the host's registry shows for one device. Reading it sends nothing.
struct DeviceInfo {
  uint16_t vid = 0, pid = 0, bcdDevice = 0;
  uint32_t location = 0;
  // Unique for one enumeration of a device: it changes when the device
  // leaves the bus and returns, also at the same location.
  uint64_t sessionId = 0;
  std::string productName;
  Bytes configDescriptor;    // cached by the host at enumeration; may be empty
  Speed speed = Speed::Unknown;
  Tri throughHub = Tri::Unknown;
  // Registry facts captured by the real transport for observe --verbose.
  std::string registryClass;
  std::vector<std::string> usbParents;
  std::string registryError;
};

// Kept numeric so tests and the simulator do not need IOKit headers. These
// names cover the native results returned by the IOUSBLib calls used here.
inline const char* nativeErrorName(uint32_t code) {
  switch (code) {
    case 0x00000000: return "kIOReturnSuccess";
    case 0xE00002BC: return "kIOReturnError";
    case 0xE00002BE: return "kIOReturnNoResources";
    case 0xE00002C0: return "kIOReturnNoDevice";
    case 0xE00002C5: return "kIOReturnExclusiveAccess";
    case 0xE00002CD: return "kIOReturnNotOpen";
    case 0xE00002D6: return "kIOReturnTimeout";
    case 0xE00002D9: return "kIOReturnNotAttached";
    case 0xE00002E7: return "kIOReturnUnderrun";
    case 0xE00002E8: return "kIOReturnOverrun";
    case 0xE00002ED: return "kIOReturnNotResponding";
    case 0xE000404F: return "kIOUSBPipeStalled";
    case 0xE0004051: return "kIOUSBTransactionTimeout";
    case 0xE0004052: return "kIOUSBPortWasSuspended";
    case 0xE0004056: return "kIOUSBConfigNotFound";
    case 0xE0004057: return "kIOUSBEndpointNotFound";
    case 0xE000405D: return "kIOUSBNotEnoughPowerErr";
    case 0xE000405F: return "kIOUSBNoAsyncPortErr";
    case 0xE0004060: return "kIOUSBTooManyPipesErr";
    case 0xE0004061: return "kIOUSBUnknownPipeErr";
    default: return "unknown IOReturn";
  }
}

// Something on this Mac that can hold the unit (SPEC E.1). Reported, never
// stopped, unloaded or changed.
struct HolderFinding {
  std::string what;    // e.g. "launchd job com.usbApogeeDaemon"
  std::string detail;  // where it was found
};

class Transport {
 public:
  virtual ~Transport() = default;
  virtual const char* name() const = 0;

  // Monotonic time and waiting. The simulator's are virtual.
  virtual uint64_t nowUs() = 0;
  virtual void sleepMs(uint32_t ms) = 0;

  // Registry only: no request is sent to any device.
  virtual std::vector<DeviceInfo> listDevices() = 0;
  // Host inspection only (processes, launchd jobs, audio plug-ins).
  virtual std::vector<HolderFinding> holders() = 0;

  // Opens the device of exactly this enumeration (location, ids and session
  // must still match). Not seized. One handle at a time.
  virtual Io open(const DeviceInfo& device) = 0;
  virtual void close() = 0;
  virtual bool isOpen() = 0;
  // Vendor and product id as the open handle reports them. No bus request.
  virtual Io handleIdentity(uint16_t& vid, uint16_t& pid) = 0;

  // One control transfer on the default pipe of the open device, with both
  // timeouts explicit (SPEC R2, D16).
  virtual Transfer control(const Setup& setup, const Bytes& out, uint32_t noDataTimeoutMs,
                           uint32_t completionTimeoutMs) = 0;
  // SET_CONFIGURATION through the device API (SPEC B.4 rows 2 and 9).
  virtual Transfer setConfiguration(uint8_t value) = 0;
  // USBDeviceReEnumerate on the open device, once (SPEC B.4 row 7).
  virtual Io reEnumerate() = 0;
};

}  // namespace symfw
