// Transport over IOUSBLib, device level only.
//
// COMPILED, NEVER EXECUTED in this stage: nothing in `make test` constructs
// this class (the tests link engine/real_transport_absent.cpp instead, and
// the test binaries do not link IOKit at all). It has not been run against
// any device.
//
// SPEC R6: every request goes to the default control pipe of the device
// handle. No interface object is created, opened or claimed, and there is no
// SET_INTERFACE. Every request has explicit timeouts (R2, D16). The device is
// opened with USBDeviceOpen, never USBDeviceOpenSeize (06 section 6.2 item 3).
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <set>
#include <thread>

#include "descriptor_cache.hpp"
#include "host_inspect.hpp"
#include "real_transport.hpp"

namespace symfw {

namespace {

using DeviceInterface = IOUSBDeviceInterface320;

bool numberProperty(io_service_t service, CFStringRef key, uint32_t& out) {
  CFTypeRef v = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
  if (!v) return false;
  bool ok = false;
  if (CFGetTypeID(v) == CFNumberGetTypeID()) {
    SInt64 n = 0;
    ok = CFNumberGetValue(CFNumberRef(v), kCFNumberSInt64Type, &n);
    out = uint32_t(n);
  }
  CFRelease(v);
  return ok;
}

std::string stringProperty(io_service_t service, CFStringRef key) {
  std::string out;
  CFTypeRef v = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);
  if (!v) return out;
  if (CFGetTypeID(v) == CFStringGetTypeID()) {
    char buf[256] = {0};
    if (CFStringGetCString(CFStringRef(v), buf, sizeof buf, kCFStringEncodingUTF8)) out = buf;
  }
  CFRelease(v);
  return out;
}

// A device interface for a registry entry. Creating it sends no request.
DeviceInterface** deviceInterface(io_service_t service) {
  IOCFPlugInInterface** plugin = nullptr;
  SInt32 score = 0;
  if (IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID, &plugin,
                                        &score) != kIOReturnSuccess || !plugin)
    return nullptr;
  DeviceInterface** dev = nullptr;
  (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID320), reinterpret_cast<LPVOID*>(&dev));
  (*plugin)->Release(plugin);
  return dev;
}

std::string serviceClass(io_service_t service) {
  io_name_t name = {0};
  return IOObjectGetClass(service, name) == KERN_SUCCESS ? std::string(name) : std::string();
}

std::vector<UsbParentFact> usbParents(io_service_t service) {
  std::vector<UsbParentFact> out;
  io_registry_entry_t cur = service;
  IOObjectRetain(cur);
  for (int depth = 0; depth < 32; depth++) {
    io_registry_entry_t parent = IO_OBJECT_NULL;
    kern_return_t kr = IORegistryEntryGetParentEntry(cur, kIOServicePlane, &parent);
    IOObjectRelease(cur);
    cur = IO_OBJECT_NULL;
    if (kr != KERN_SUCCESS || parent == IO_OBJECT_NULL) break;
    bool usb = IOObjectConformsTo(parent, "IOUSBHostDevice") || IOObjectConformsTo(parent, kIOUSBDeviceClassName);
    if (usb) {
      UsbParentFact f;
      f.className = serviceClass(parent);
      uint32_t pvid = 0, ppid = 0;
      f.hasVendorProduct = numberProperty(parent, CFSTR(kUSBVendorID), pvid) &&
                           numberProperty(parent, CFSTR(kUSBProductID), ppid);
      f.vid = uint16_t(pvid);
      f.pid = uint16_t(ppid);
      numberProperty(parent, CFSTR(kUSBDevicePropertyLocationID), f.location);
      numberProperty(parent, CFSTR(kUSBDevicePropertySpeed), f.speed);
      IORegistryEntryGetRegistryEntryID(parent, &f.entryId);
      f.hostController = IOObjectConformsTo(parent, "IOUSBHostController") ||
                         IOObjectConformsTo(parent, "AppleUSBXHCI");
      out.push_back(std::move(f));
    }
    cur = parent;
  }
  if (cur != IO_OBJECT_NULL) IOObjectRelease(cur);
  return out;
}

Io mapResult(IOReturn kr) {
  switch (kr) {
    case kIOReturnSuccess: return Io::Ok;
    case kIOUSBTransactionTimeout:
    case kIOReturnTimeout: return Io::Timeout;
    case kIOUSBPipeStalled: return Io::Stall;
    case kIOReturnNoDevice:
    case kIOReturnNotAttached: return Io::NoDevice;
    case kIOReturnNotResponding: return Io::NotResponding;
    case kIOReturnExclusiveAccess: return Io::ExclusiveAccess;
    case kIOReturnNotOpen: return Io::NotOpen;
    default: return Io::TransferError;
  }
}

class RealTransport : public Transport {
 public:
  ~RealTransport() override { close(); }
  const char* name() const override { return "real"; }

  uint64_t nowUs() override {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count());
  }
  void sleepMs(uint32_t ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

  std::vector<DeviceInfo> listDevices() override {
    std::vector<DeviceInfo> out;
    cache_.beginListing();
    std::vector<io_service_t> services;
    std::set<uint64_t> entries;
    std::set<io_service_t> unidentified;
    auto addMatching = [&](const char* className) {
      io_iterator_t it = IO_OBJECT_NULL;
      CFMutableDictionaryRef matching = IOServiceMatching(className);
      if (!matching || IOServiceGetMatchingServices(kIOMainPortDefault, matching, &it) != KERN_SUCCESS) return;
      for (io_service_t s; (s = IOIteratorNext(it)) != IO_OBJECT_NULL;) {
        uint64_t id = 0;
        kern_return_t kr = IORegistryEntryGetRegistryEntryID(s, &id);
        if (kr == KERN_SUCCESS) {
          if (!entries.insert(id).second) {
            IOObjectRelease(s);
            continue;
          }
        } else if (!unidentified.insert(s).second) {
          IOObjectRelease(s);
          continue;
        }
        services.push_back(s);
      }
      IOObjectRelease(it);
    };
    addMatching(kIOUSBDeviceClassName);
    addMatching("IOUSBHostDevice");
    for (io_service_t s : services) {
      uint32_t vid = 0, pid = 0, bcd = 0, loc = 0, speed = 0;
      if (!numberProperty(s, CFSTR(kUSBVendorID), vid) || !numberProperty(s, CFSTR(kUSBProductID), pid)) continue;
      // Only Apogee (0C60) and the update-mode ids (FFFF:FFFE) are looked at.
      if (!(vid == 0x0C60 || (vid == 0xFFFF && pid == 0xFFFE))) continue;
      DeviceInfo d;
      d.vid = uint16_t(vid);
      d.pid = uint16_t(pid);
      if (numberProperty(s, CFSTR(kUSBDeviceReleaseNumber), bcd)) d.bcdDevice = uint16_t(bcd);
      if (numberProperty(s, CFSTR(kUSBDevicePropertyLocationID), loc)) d.location = loc;
      uint64_t entry = 0;
      kern_return_t entryKr = IORegistryEntryGetRegistryEntryID(s, &entry);
      d.sessionId = entry;
      d.registryClass = serviceClass(s);
      if (entryKr != KERN_SUCCESS) {
        char b[80];
        std::snprintf(b, sizeof b, "IORegistryEntryGetRegistryEntryID returned 0x%08X", unsigned(entryKr));
        d.registryError = b;
      }
      d.productName = stringProperty(s, CFSTR(kUSBProductString));
      if (numberProperty(s, CFSTR(kUSBDevicePropertySpeed), speed))
        d.speed = speed == 0 ? Speed::Low : speed == 1 ? Speed::Full : speed == 2 ? Speed::High : Speed::Super;
      std::vector<UsbParentFact> parents = usbParents(s);
      d.throughHub = classifyExternalHub(parents);
      for (const UsbParentFact& p : parents) d.usbParents.push_back(describeUsbParent(p));
      // Configuration descriptor (SPEC B.1 row 3): only for an update-mode
      // device, and read once per enumeration of it (descriptor_cache.hpp).
      // No device interface is created for a device in app mode, and none on
      // the later polls of the same registry entry. GetConfigurationDescriptorPtr
      // is documented as returning the host's cached copy; whether it stays
      // off the bus on current macOS has not been measured.
      bool mustRead = false;
      const Bytes* cached = cache_.lookup(d.vid, d.pid, entry, mustRead);
      if (mustRead) {
        Bytes bytes;
        bool descriptorOk = false;
        if (DeviceInterface** dev = deviceInterface(s)) {
          IOUSBConfigurationDescriptorPtr cfg = nullptr;
          IOReturn cfgKr = (*dev)->GetConfigurationDescriptorPtr(dev, 0, &cfg);
          if (cfgKr == kIOReturnSuccess && cfg) {
            uint16_t total = USBToHostWord(cfg->wTotalLength);
            const uint8_t* p = reinterpret_cast<const uint8_t*>(cfg);
            uint8_t length = p[0];
            if (total >= 9 && total <= 512 && length >= 9 && length <= total && p[1] == 2) {
              bytes.assign(p, p + total);
              descriptorOk = true;
            } else {
              d.registryError = "invalid configuration descriptor length";
            }
          } else {
            char b[112];
            std::snprintf(b, sizeof b, "GetConfigurationDescriptorPtr returned 0x%08X (%s)", unsigned(cfgKr),
                          nativeErrorName(uint32_t(cfgKr)));
            d.registryError = b;
          }
          (*dev)->Release(dev);
        } else {
          d.registryError = "IOCreatePlugInInterfaceForService failed";
        }
        if (descriptorOk) cached = &cache_.store(entry, std::move(bytes));
        else cache_.failed(entry);
      }
      if (cached) d.configDescriptor = *cached;
      out.push_back(d);
    }
    for (io_service_t s : services) IOObjectRelease(s);
    cache_.endListing();
    return out;
  }

  std::vector<HolderFinding> holders() override {
    std::vector<std::string> names;
    int bytes = proc_listallpids(nullptr, 0);
    if (bytes > 0) {
      std::vector<pid_t> pids(size_t(bytes) / sizeof(pid_t) + 64);
      int n = proc_listallpids(pids.data(), int(pids.size() * sizeof(pid_t)));
      for (int i = 0; i < n; i++) {
        if (pids[size_t(i)] == getpid()) continue;
        char name[2 * MAXCOMLEN + 1] = {0};
        char path[PROC_PIDPATHINFO_MAXSIZE] = {0};
        if (proc_name(pids[size_t(i)], name, sizeof name) <= 0) name[0] = 0;
        if (proc_pidpath(pids[size_t(i)], path, sizeof path) <= 0) path[0] = 0;
        std::string n = processName(name, path);
        if (!n.empty()) names.push_back(n);
      }
    }
    return findHolders(names, [](const std::string& path) {
      struct stat st;
      return ::stat(path.c_str(), &st) == 0;
    });
  }

  Io open(const DeviceInfo& device) override {
    close();
    io_service_t s = IOServiceGetMatchingService(kIOMainPortDefault, IORegistryEntryIDMatching(device.sessionId));
    if (s == IO_OBJECT_NULL) return Io::NoDevice;
    uint32_t vid = 0, pid = 0, loc = 0;
    bool same = numberProperty(s, CFSTR(kUSBVendorID), vid) && numberProperty(s, CFSTR(kUSBProductID), pid) &&
                numberProperty(s, CFSTR(kUSBDevicePropertyLocationID), loc) && vid == device.vid &&
                pid == device.pid && loc == device.location;
    DeviceInterface** dev = same ? deviceInterface(s) : nullptr;
    IOObjectRelease(s);
    if (!same) return Io::NoDevice;
    if (!dev) return Io::HostError;
    IOReturn kr = (*dev)->USBDeviceOpen(dev);  // never USBDeviceOpenSeize
    if (kr != kIOReturnSuccess) {
      (*dev)->Release(dev);
      return kr == kIOReturnExclusiveAccess ? Io::ExclusiveAccess : mapResult(kr) == Io::NoDevice ? Io::NoDevice : Io::HostError;
    }
    dev_ = dev;
    return Io::Ok;
  }

  void close() override {
    if (!dev_) return;
    IOReturn kr = (*dev_)->USBDeviceClose(dev_);
    if (kr != kIOReturnSuccess)
      std::fprintf(stderr, "USBDeviceClose returned 0x%08X (%s)\n", unsigned(kr), nativeErrorName(uint32_t(kr)));
    (*dev_)->Release(dev_);
    dev_ = nullptr;
  }

  bool isOpen() override { return dev_ != nullptr; }

  Io handleIdentity(uint16_t& vid, uint16_t& pid) override {
    if (!dev_) return Io::NotOpen;
    UInt16 v = 0, p = 0;
    IOReturn a = (*dev_)->GetDeviceVendor(dev_, &v);
    IOReturn b = (*dev_)->GetDeviceProduct(dev_, &p);
    if (a != kIOReturnSuccess) return mapResult(a) == Io::Ok ? Io::HostError : mapResult(a);
    if (b != kIOReturnSuccess) return mapResult(b) == Io::Ok ? Io::HostError : mapResult(b);
    vid = v;
    pid = p;
    return Io::Ok;
  }

  Transfer control(const Setup& setup, const Bytes& out, uint32_t noDataTimeoutMs,
                   uint32_t completionTimeoutMs) override {
    Transfer t;
    if (!dev_) {
      t.io = Io::NotOpen;
      return t;
    }
    Bytes buffer;
    bool in = (setup.bmRequestType & 0x80) != 0;
    if (in) buffer.assign(setup.wLength, 0);
    else buffer = out;
    IOUSBDevRequestTO rq;
    rq.bmRequestType = setup.bmRequestType;
    rq.bRequest = setup.bRequest;
    rq.wValue = setup.wValue;
    rq.wIndex = setup.wIndex;
    rq.wLength = setup.wLength;
    rq.pData = buffer.empty() ? nullptr : buffer.data();
    rq.wLenDone = 0;
    rq.noDataTimeout = noDataTimeoutMs;
    rq.completionTimeout = completionTimeoutMs;
    uint64_t start = nowUs();
    IOReturn kr = (*dev_)->DeviceRequestTO(dev_, &rq);
    t.durationUs = nowUs() - start;
    t.native = uint32_t(kr);
    t.io = mapResult(kr);
    t.transferred = rq.wLenDone;
    if (in && kr == kIOReturnSuccess) {
      buffer.resize(std::min<size_t>(buffer.size(), rq.wLenDone));
      t.data = buffer;
    }
    return t;
  }

  Transfer setConfiguration(uint8_t value) override {
    Transfer t;
    if (!dev_) {
      t.io = Io::NotOpen;
      return t;
    }
    uint64_t start = nowUs();
    IOReturn kr = (*dev_)->SetConfiguration(dev_, value);
    t.durationUs = nowUs() - start;
    t.native = uint32_t(kr);
    t.io = mapResult(kr);
    return t;
  }

  Io reEnumerate() override {
    if (!dev_) return Io::NotOpen;
    IOReturn kr = (*dev_)->USBDeviceReEnumerate(dev_, 0);
    return mapResult(kr);
  }

 private:
  DeviceInterface** dev_ = nullptr;
  DescriptorCache cache_;
};

}  // namespace

std::unique_ptr<Transport> makeRealTransport() { return std::unique_ptr<Transport>(new RealTransport()); }
bool realTransportLinked() { return true; }

// SPEC D17. COMPILED, NEVER EXECUTED in this stage, like the rest of this
// file. PreventUserIdleSystemSleep keeps the Mac from idle sleep while the
// display may still sleep; it does not prevent a forced sleep (lid closed,
// Apple menu > Sleep, battery exhausted).
std::string hostKeepAwake(bool on) {
  static IOPMAssertionID assertion = kIOPMNullAssertionID;
  if (on) {
    if (assertion != kIOPMNullAssertionID) return "";
    IOReturn kr = IOPMAssertionCreateWithName(kIOPMAssertionTypePreventUserIdleSystemSleep, kIOPMAssertionLevelOn,
                                              CFSTR("Symphony I/O firmware update in progress"), &assertion);
    if (kr != kIOReturnSuccess) {
      assertion = kIOPMNullAssertionID;
      char b[64];
      std::snprintf(b, sizeof b, "IOPMAssertionCreateWithName returned 0x%08X", unsigned(kr));
      return b;
    }
    return "";
  }
  if (assertion == kIOPMNullAssertionID) return "";
  IOReturn kr = IOPMAssertionRelease(assertion);
  if (kr != kIOReturnSuccess) {
    char b[64];
    std::snprintf(b, sizeof b, "IOPMAssertionRelease returned 0x%08X (%s)", unsigned(kr),
                  nativeErrorName(uint32_t(kr)));
    return b;
  }
  assertion = kIOPMNullAssertionID;
  return "";
}

}  // namespace symfw
