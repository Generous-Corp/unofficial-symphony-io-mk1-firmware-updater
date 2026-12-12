// Control side of the IOKit / IOUSBLib shim.
//
// ref/shim/iokit_shim.cpp DEFINES the IOKit entry points that Apogee's host
// code calls (IOServiceMatching, IOIteratorNext, IOCreatePlugInInterfaceForService,
// the IOUSBDeviceInterface245 function table, sleep, usleep, ...). The
// executables built from it do not link IOKit.framework at all, so Apogee's
// code cannot reach a real USB device: every call lands here and is routed
// to the stage-1 simulator (sim/).
//
// This header is the part our own code uses: attach a simulated unit, choose
// the shim mode, read back the record of every call.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "sim.hpp"

namespace symref {

// Does the host publish interface objects for a configured device?
//   Present: the behaviour Apogee's updater was written for (old macOS).
//   Absent:  measured on current macOS for the update-mode device
//            (SPEC D4, 06 section 4.2, hardware 2026-12-11): the iterator
//            CreateInterfaceIterator returns is empty.
enum class InterfaceObjects { Present, Absent };

// What a call on a device handle does once that device has left the bus or
// re-enumerated (the handle is "stale").
//   NoDevice:   returns kIOReturnNoDevice, nothing reaches the port.
//   ActsOnPort: ResetDevice / USBDeviceReEnumerate still act on the port the
//               device is attached to (a bus reset / a re-enumeration);
//               requests still return kIOReturnNoDevice.
// Which of the two old macOS did is not known (SPEC D7, G.0-2); both are
// offered so a test can show the flows do not depend on it.
enum class StaleHandle { NoDevice, ActsOnPort };

struct ShimConfig {
  InterfaceObjects interfaceObjects = InterfaceObjects::Present;
  StaleHandle staleHandle = StaleHandle::NoDevice;
  // Timeout applied to DeviceRequest (the call without explicit timeouts).
  // SPEC D16 / 06.verify: the legacy default was 5000 ms.
  uint32_t deviceRequestTimeoutMs = 5000;
  // Registry properties. The simulator has no string descriptors; the name
  // is only compared for the legacy product ids 0x06/0x08/0x09, which the
  // simulator never enumerates with.
  std::string productName = "Symphony I/O";
  std::string serialNumber;  // empty: the "USB Serial Number" property is absent
};

struct Call {
  uint64_t seq = 0;
  uint64_t timeUs = 0;       // virtual time when the call started
  std::string api;           // name of the shimmed entry point
  std::string detail;        // arguments / what the shim did
  uint32_t result = 0;       // IOReturn / kern_return_t / HRESULT, 0 where the API returns none
  // Set when the call became one control transfer on the simulated bus.
  bool isRequest = false;
  uint16_t vid = 0, pid = 0;
  symsim::Request request;
  symsim::Reply reply;
};

// Routes every shimmed call to `unit` from now on. One unit at a time.
void attach(symsim::Unit& unit, const ShimConfig& config);
void detach();
bool attached();

const std::vector<Call>& calls();
void clearCalls();
// Distinct shimmed entry points called since the last clearCalls(), sorted.
std::vector<std::string> apisCalled();
// Virtual time consumed by sleep()/usleep() since the last clearCalls().
uint64_t sleptUs();
// io_object_t handles, plug-ins, device and interface objects still alive.
// Apogee's code leaks some (02.verify: skipped registry entries, one
// matching dictionary per detectDeviceLocationIDs); this is for the report.
struct Live {
  size_t ioObjects = 0, plugins = 0, deviceInterfaces = 0, interfaceInterfaces = 0,
         notificationPorts = 0;
};
Live live();

// Functions of Apogee's objects that were entered (recorded through
// -finstrument-functions; the sources themselves are unchanged). Demangled,
// sorted, std:: and compiler-generated helpers left out.
std::vector<std::string> apogeeFunctionsExecuted();
void clearApogeeFunctionsExecuted();

// One request per line, SPEC notation: "VID:PID  bm rq vl vh il ih ll lh | OUT data | result n | IN data".
std::string requestLine(const Call& call);
// One line for any call, with virtual time.
std::string callLine(const Call& call);

const char* ioReturnName(uint32_t code);

}  // namespace symref
