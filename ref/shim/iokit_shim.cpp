// IOKit / IOUSBLib surface for Apogee's host code, backed by the simulator.
//
// Everything Apogee's five files import from IOKit, from mach and from
// unistd's sleep family is DEFINED in this file with the SDK's own
// signatures and structure layouts (the SDK headers are used unchanged, so
// the function tables have exactly the offsets Apogee's compiled code uses).
// The executables are linked without IOKit.framework; `make test` checks
// that. CoreFoundation is the real one: its value types (CFNumber, CFString,
// CFDictionary, CFUUID, an inert CFRunLoopSource) are plain in-process data
// and touch no device.
//
// Nothing here opens, or can open, a real USB device.
#include "iokit_shim.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <cxxabi.h>
#include <dlfcn.h>
#include <mach/mach.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

namespace symref {
namespace {

using symsim::Unit;

enum class Kind { Iterator, DeviceService, InterfaceService };

struct IoObject {
  Kind kind = Kind::Iterator;
  // Iterator
  std::vector<std::pair<Kind, int>> items;
  size_t next = 0;
  // DeviceService / InterfaceService
  uint64_t generation = 0;
  int interfaceIndex = 0;  // InterfaceService: index into the parsed interfaces
};

struct InterfaceDesc {
  uint8_t number = 0, alt = 0, cls = 0, subcls = 0, protocol = 0, endpoints = 0;
};

struct DeviceObj;
struct InterfaceObj;

struct PluginObj {
  IOCFPlugInInterface* vtbl = nullptr;  // must be first
  uint32_t magic = 0x504C5547;
  int refs = 1;
  Kind serviceKind = Kind::DeviceService;
  uint64_t generation = 0;
  int interfaceIndex = 0;
};

struct DeviceObj {
  IOUSBDeviceInterface245* vtbl = nullptr;  // must be first
  uint32_t magic = 0x44455649;
  int refs = 1;
  bool open = false;
  uint64_t generation = 0;
  uint16_t vid = 0, pid = 0, bcd = 0;
  uint32_t location = 0;
  std::vector<uint8_t> deviceDesc, configDesc;
};

struct InterfaceObj {
  IOUSBInterfaceInterface* vtbl = nullptr;  // must be first
  uint32_t magic = 0x494E5446;
  int refs = 1;
  InterfaceDesc desc;
};

struct NotifyPort {
  CFRunLoopSourceRef source = nullptr;
};

struct Bus {
  Unit* unit = nullptr;
  ShimConfig cfg;
  std::vector<Call> calls;
  uint64_t sleptUs = 0;
  // enumeration generation: number of Enumerate events seen so far
  size_t eventsScanned = 0;
  uint64_t generation = 0;
  uint64_t configuredGeneration = ~0ull;  // generation in which SET_CONFIGURATION(non-zero) succeeded
  std::map<io_object_t, IoObject> objects;
  io_object_t nextHandle = 0x5000;
  std::set<PluginObj*> plugins;
  std::set<DeviceObj*> devices;
  std::set<InterfaceObj*> interfaces;
  std::set<NotifyPort*> ports;
  std::set<void*> entered;  // Apogee functions entered
};

Bus& bus() {
  static Bus* b = new Bus;  // never destroyed: Apogee statics may call in late
  return *b;
}

uint64_t nowUs() { return bus().unit ? bus().unit->nowUs() : 0; }

Call& record(const char* api, const std::string& detail, uint32_t result = 0) {
  Bus& b = bus();
  Call c;
  c.seq = b.calls.size() + 1;
  c.timeUs = nowUs();
  c.api = api;
  c.detail = detail;
  c.result = result;
  b.calls.push_back(std::move(c));
  return b.calls.back();
}

std::string hex(uint32_t v, int width = 0) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%0*X", width, v);
  return buf;
}

// The device on the bus right now, and which enumeration of it this is.
uint64_t currentGeneration() {
  Bus& b = bus();
  if (!b.unit) return 0;
  const auto& ev = b.unit->events();
  for (; b.eventsScanned < ev.size(); b.eventsScanned++)
    if (ev[b.eventsScanned].kind == symsim::Event::Kind::Enumerate) b.generation++;
  return b.generation;
}
bool devicePresent() { return bus().unit && bus().unit->identity().present; }
bool live(uint64_t generation) { return devicePresent() && currentGeneration() == generation; }

std::vector<InterfaceDesc> parseInterfaces(const std::vector<uint8_t>& cfg) {
  std::vector<InterfaceDesc> out;
  size_t i = 0;
  while (i + 2 <= cfg.size() && cfg[i] >= 2 && i + cfg[i] <= cfg.size()) {
    if (cfg[i + 1] == 4 && cfg[i] >= 9) {
      InterfaceDesc d;
      d.number = cfg[i + 2];
      d.alt = cfg[i + 3];
      d.endpoints = cfg[i + 4];
      d.cls = cfg[i + 5];
      d.subcls = cfg[i + 6];
      d.protocol = cfg[i + 7];
      out.push_back(d);
    }
    i += cfg[i];
  }
  return out;
}

io_object_t newObject(IoObject o) {
  Bus& b = bus();
  io_object_t h = b.nextHandle++;
  b.objects[h] = std::move(o);
  return h;
}

uint32_t mapResult(symsim::Result r) {
  switch (r) {
    case symsim::Result::Ok: return kIOReturnSuccess;
    case symsim::Result::Timeout: return uint32_t(kIOUSBTransactionTimeout);
    case symsim::Result::Stall: return uint32_t(kIOUSBPipeStalled);
    case symsim::Result::NoDevice: return uint32_t(kIOReturnNoDevice);
    case symsim::Result::NotResponding: return uint32_t(kIOReturnNotResponding);
    case symsim::Result::TransferError: return uint32_t(kIOReturnError);
  }
  return uint32_t(kIOReturnError);
}

bool dictNumber(CFDictionaryRef d, CFStringRef key, long long& out) {
  CFTypeRef v = CFDictionaryGetValue(d, key);
  if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return false;
  return CFNumberGetValue(CFNumberRef(v), kCFNumberLongLongType, &out);
}

// ------------------------------------------------------------ device object

DeviceObj* dev(void* self) {
  DeviceObj* d = static_cast<DeviceObj*>(self);
  if (!d || d->magic != 0x44455649) {
    std::fprintf(stdout, "iokit shim: call on something that is not a shim device object\n");
    std::abort();
  }
  return d;
}

IOReturn doRequest(DeviceObj* d, const char* api, uint8_t bm, uint8_t rq, uint16_t wValue,
                   uint16_t wIndex, uint16_t wLength, void* pData, UInt32* wLenDone,
                   uint32_t timeoutMs) {
  Bus& b = bus();
  if (wLenDone) *wLenDone = 0;
  std::string setup = hex(bm, 2) + " " + hex(rq, 2) + " wValue " + hex(wValue, 4) + " wIndex " +
                      hex(wIndex, 4) + " wLength " + std::to_string(wLength) + " timeout " +
                      std::to_string(timeoutMs) + " ms";
  if (!live(d->generation)) {
    record(api, setup + " -- stale handle, nothing sent", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  if (!d->open) {
    record(api, setup + " -- device not open, nothing sent", uint32_t(kIOReturnNotOpen));
    return kIOReturnNotOpen;
  }
  symsim::Request r;
  r.bmRequestType = bm;
  r.bRequest = rq;
  r.wValue = wValue;
  r.wIndex = wIndex;
  r.wLength = wLength;
  r.timeoutMs = timeoutMs;
  bool in = (bm & 0x80) != 0;
  if (!in && wLength && pData)
    r.data.assign(static_cast<const uint8_t*>(pData), static_cast<const uint8_t*>(pData) + wLength);
  uint64_t t0 = nowUs();
  symsim::Reply rp = b.unit->control(r);
  if (in && pData && !rp.data.empty())
    std::memcpy(pData, rp.data.data(), std::min<size_t>(rp.data.size(), wLength));
  if (wLenDone) *wLenDone = std::min<uint32_t>(rp.bytesTransferred, wLength);
  uint32_t code = mapResult(rp.result);
  Call& c = record(api, setup, code);
  c.timeUs = t0;
  c.isRequest = true;
  c.vid = d->vid;
  c.pid = d->pid;
  c.request = std::move(r);
  c.reply = std::move(rp);
  return IOReturn(code);
}

HRESULT dev_QueryInterface(void*, REFIID, LPVOID* ppv) {
  record("IOUSBDeviceInterface::QueryInterface", "not supported by the shim", uint32_t(E_NOINTERFACE));
  if (ppv) *ppv = nullptr;
  return E_NOINTERFACE;
}
ULONG dev_AddRef(void* self) {
  DeviceObj* d = dev(self);
  record("IOUSBDeviceInterface::AddRef", "");
  return ULONG(++d->refs);
}
ULONG dev_Release(void* self) {
  DeviceObj* d = dev(self);
  int left = --d->refs;
  record("IOUSBDeviceInterface::Release", "references left " + std::to_string(left));
  if (left == 0) {
    bus().devices.erase(d);
    d->magic = 0;
    delete d;
  }
  return ULONG(left);
}
IOReturn dev_USBDeviceOpen(void* self) {
  DeviceObj* d = dev(self);
  if (!live(d->generation)) {
    record("USBDeviceOpen", "stale handle", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  d->open = true;
  record("USBDeviceOpen", hex(d->vid, 4) + ":" + hex(d->pid, 4) + " at " + hex(d->location, 8));
  return kIOReturnSuccess;
}
IOReturn dev_USBDeviceOpenSeize(void* self) {
  DeviceObj* d = dev(self);
  if (!live(d->generation)) {
    record("USBDeviceOpenSeize", "stale handle", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  d->open = true;
  record("USBDeviceOpenSeize", hex(d->vid, 4) + ":" + hex(d->pid, 4));
  return kIOReturnSuccess;
}
IOReturn dev_USBDeviceClose(void* self) {
  DeviceObj* d = dev(self);
  bool wasOpen = d->open;
  d->open = false;
  uint32_t code = wasOpen ? uint32_t(kIOReturnSuccess) : uint32_t(kIOReturnNotOpen);
  record("USBDeviceClose", live(d->generation) ? "" : "stale handle", code);
  return IOReturn(code);
}
IOReturn dev_GetDeviceVendor(void* self, UInt16* out) {
  DeviceObj* d = dev(self);
  *out = d->vid;
  record("GetDeviceVendor", hex(d->vid, 4));
  return kIOReturnSuccess;
}
IOReturn dev_GetDeviceProduct(void* self, UInt16* out) {
  DeviceObj* d = dev(self);
  *out = d->pid;
  record("GetDeviceProduct", hex(d->pid, 4));
  return kIOReturnSuccess;
}
IOReturn dev_GetDeviceReleaseNumber(void* self, UInt16* out) {
  DeviceObj* d = dev(self);
  *out = d->bcd;
  record("GetDeviceReleaseNumber", hex(d->bcd, 4));
  return kIOReturnSuccess;
}
IOReturn dev_GetLocationID(void* self, UInt32* out) {
  DeviceObj* d = dev(self);
  *out = d->location;
  record("GetLocationID", hex(d->location, 8));
  return kIOReturnSuccess;
}
IOReturn dev_GetNumberOfConfigurations(void* self, UInt8* out) {
  DeviceObj* d = dev(self);
  *out = d->deviceDesc.size() >= 18 ? d->deviceDesc[17] : 0;
  record("GetNumberOfConfigurations", std::to_string(*out));
  return kIOReturnSuccess;
}
IOReturn dev_GetConfigurationDescriptorPtr(void* self, UInt8 index,
                                           IOUSBConfigurationDescriptorPtr* out) {
  DeviceObj* d = dev(self);
  if (index != 0 || d->configDesc.size() < 9) {
    record("GetConfigurationDescriptorPtr", "index " + std::to_string(index),
           uint32_t(kIOUSBConfigNotFound));
    return kIOUSBConfigNotFound;
  }
  // The host's cached copy: no bus request (SPEC B.1 row 3).
  *out = reinterpret_cast<IOUSBConfigurationDescriptorPtr>(d->configDesc.data());
  record("GetConfigurationDescriptorPtr",
         "index 0, cached, " + std::to_string(d->configDesc.size()) + " bytes");
  return kIOReturnSuccess;
}
IOReturn dev_GetConfiguration(void* self, UInt8* out) {
  DeviceObj* d = dev(self);
  UInt32 done = 0;
  uint8_t value = 0;
  IOReturn kr = doRequest(d, "GetConfiguration", 0x80, 8, 0, 0, 1, &value, &done,
                          bus().cfg.deviceRequestTimeoutMs);
  if (kr == kIOReturnSuccess) *out = value;
  return kr;
}
IOReturn dev_SetConfiguration(void* self, UInt8 value) {
  DeviceObj* d = dev(self);
  IOReturn kr = doRequest(d, "SetConfiguration", 0x00, 9, value, 0, 0, nullptr, nullptr,
                          bus().cfg.deviceRequestTimeoutMs);
  if (kr == kIOReturnSuccess) bus().configuredGeneration = value ? d->generation : ~0ull;
  return kr;
}
IOReturn dev_ResetDevice(void* self) {
  DeviceObj* d = dev(self);
  Bus& b = bus();
  if (!live(d->generation)) {
    if (b.cfg.staleHandle == StaleHandle::ActsOnPort && b.unit) {
      b.unit->hostBusReset();
      record("ResetDevice", "stale handle; shim mode ActsOnPort: one bus reset on the port");
      return kIOReturnSuccess;
    }
    record("ResetDevice", "stale handle, no bus effect", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  if (!d->open) {
    record("ResetDevice", "device not open", uint32_t(kIOReturnNotOpen));
    return kIOReturnNotOpen;
  }
  b.unit->hostBusReset();
  record("ResetDevice", "one bus reset on the port");
  return kIOReturnSuccess;
}
IOReturn dev_USBDeviceReEnumerate(void* self, UInt32 options) {
  DeviceObj* d = dev(self);
  Bus& b = bus();
  if (!live(d->generation)) {
    if (b.cfg.staleHandle == StaleHandle::ActsOnPort && b.unit) {
      b.unit->hostReEnumerate();
      record("USBDeviceReEnumerate",
             "stale handle; shim mode ActsOnPort: host re-enumerates the port if a device is visible");
      return kIOReturnSuccess;
    }
    record("USBDeviceReEnumerate", "stale handle, no bus effect", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  if (!d->open) {
    record("USBDeviceReEnumerate", "device not open", uint32_t(kIOReturnNotOpen));
    return kIOReturnNotOpen;
  }
  b.unit->hostReEnumerate();
  record("USBDeviceReEnumerate", "options " + hex(options) + ": host re-enumerates the port");
  return kIOReturnSuccess;
}
IOReturn dev_DeviceRequest(void* self, IOUSBDevRequest* r) {
  DeviceObj* d = dev(self);
  return doRequest(d, "DeviceRequest", r->bmRequestType, r->bRequest, r->wValue, r->wIndex,
                   r->wLength, r->pData, &r->wLenDone, bus().cfg.deviceRequestTimeoutMs);
}
IOReturn dev_DeviceRequestTO(void* self, IOUSBDevRequestTO* r) {
  DeviceObj* d = dev(self);
  uint32_t t = r->completionTimeout ? r->completionTimeout : r->noDataTimeout;
  return doRequest(d, "DeviceRequestTO", r->bmRequestType, r->bRequest, r->wValue, r->wIndex,
                   r->wLength, r->pData, &r->wLenDone, t);
}
IOReturn dev_CreateInterfaceIterator(void* self, IOUSBFindInterfaceRequest* req,
                                     io_iterator_t* iter) {
  DeviceObj* d = dev(self);
  Bus& b = bus();
  IoObject it;
  it.kind = Kind::Iterator;
  std::string what;
  if (!live(d->generation)) {
    *iter = 0;
    record("CreateInterfaceIterator", "stale handle", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  if (b.cfg.interfaceObjects == InterfaceObjects::Absent) {
    what = "shim mode Absent: empty iterator";
  } else if (b.configuredGeneration != d->generation) {
    what = "device not configured: empty iterator";
  } else {
    std::vector<InterfaceDesc> all = parseInterfaces(d->configDesc);
    int n = 0;
    for (size_t i = 0; i < all.size(); i++) {
      const InterfaceDesc& x = all[i];
      auto ok = [](UInt16 want, uint8_t have) { return want == kIOUSBFindInterfaceDontCare || want == have; };
      if (ok(req->bInterfaceClass, x.cls) && ok(req->bInterfaceSubClass, x.subcls) &&
          ok(req->bInterfaceProtocol, x.protocol) && ok(req->bAlternateSetting, x.alt)) {
        it.items.push_back({Kind::InterfaceService, int(i)});
        n++;
      }
    }
    what = std::to_string(n) + " interface object(s)";
  }
  it.generation = d->generation;
  *iter = newObject(std::move(it));
  record("CreateInterfaceIterator", what);
  return kIOReturnSuccess;
}

IOUSBDeviceInterface245* deviceVtbl() {
  static IOUSBDeviceInterface245 v;
  static bool init = false;
  if (!init) {
    std::memset(&v, 0, sizeof v);  // anything Apogee's flows do not call stays null
    v.QueryInterface = dev_QueryInterface;
    v.AddRef = dev_AddRef;
    v.Release = dev_Release;
    v.USBDeviceOpen = dev_USBDeviceOpen;
    v.USBDeviceOpenSeize = dev_USBDeviceOpenSeize;
    v.USBDeviceClose = dev_USBDeviceClose;
    v.GetDeviceVendor = dev_GetDeviceVendor;
    v.GetDeviceProduct = dev_GetDeviceProduct;
    v.GetDeviceReleaseNumber = dev_GetDeviceReleaseNumber;
    v.GetLocationID = dev_GetLocationID;
    v.GetNumberOfConfigurations = dev_GetNumberOfConfigurations;
    v.GetConfigurationDescriptorPtr = dev_GetConfigurationDescriptorPtr;
    v.GetConfiguration = dev_GetConfiguration;
    v.SetConfiguration = dev_SetConfiguration;
    v.ResetDevice = dev_ResetDevice;
    v.DeviceRequest = dev_DeviceRequest;
    v.DeviceRequestTO = dev_DeviceRequestTO;
    v.CreateInterfaceIterator = dev_CreateInterfaceIterator;
    v.USBDeviceReEnumerate = dev_USBDeviceReEnumerate;
    init = true;
  }
  return &v;
}

// --------------------------------------------------------- interface object

InterfaceObj* intf(void* self) {
  InterfaceObj* i = static_cast<InterfaceObj*>(self);
  if (!i || i->magic != 0x494E5446) {
    std::fprintf(stdout, "iokit shim: call on something that is not a shim interface object\n");
    std::abort();
  }
  return i;
}
HRESULT intf_QueryInterface(void*, REFIID, LPVOID* ppv) {
  record("IOUSBInterfaceInterface::QueryInterface", "not supported by the shim", uint32_t(E_NOINTERFACE));
  if (ppv) *ppv = nullptr;
  return E_NOINTERFACE;
}
ULONG intf_AddRef(void* self) {
  record("IOUSBInterfaceInterface::AddRef", "");
  return ULONG(++intf(self)->refs);
}
ULONG intf_Release(void* self) {
  InterfaceObj* i = intf(self);
  int left = --i->refs;
  record("IOUSBInterfaceInterface::Release", "references left " + std::to_string(left));
  if (left == 0) {
    bus().interfaces.erase(i);
    i->magic = 0;
    delete i;
  }
  return ULONG(left);
}
IOReturn intf_GetInterfaceClass(void* self, UInt8* out) {
  *out = intf(self)->desc.cls;
  record("GetInterfaceClass", hex(*out, 2));
  return kIOReturnSuccess;
}
IOReturn intf_GetInterfaceSubClass(void* self, UInt8* out) {
  *out = intf(self)->desc.subcls;
  record("GetInterfaceSubClass", hex(*out, 2));
  return kIOReturnSuccess;
}
IOUSBInterfaceInterface* interfaceVtbl() {
  static IOUSBInterfaceInterface v;
  static bool init = false;
  if (!init) {
    std::memset(&v, 0, sizeof v);  // SupportsDFU uses only the members set here
    v.QueryInterface = intf_QueryInterface;
    v.AddRef = intf_AddRef;
    v.Release = intf_Release;
    v.GetInterfaceClass = intf_GetInterfaceClass;
    v.GetInterfaceSubClass = intf_GetInterfaceSubClass;
    init = true;
  }
  return &v;
}

// ------------------------------------------------------------ plug-in object

PluginObj* plug(void* self) {
  PluginObj* p = static_cast<PluginObj*>(self);
  if (!p || p->magic != 0x504C5547) {
    std::fprintf(stdout, "iokit shim: call on something that is not a shim plug-in\n");
    std::abort();
  }
  return p;
}
ULONG plug_Release(void* self) {
  PluginObj* p = plug(self);
  int left = --p->refs;
  if (left == 0) {
    bus().plugins.erase(p);
    p->magic = 0;
    delete p;
  }
  return ULONG(left);
}
ULONG plug_AddRef(void* self) { return ULONG(++plug(self)->refs); }
HRESULT plug_QueryInterface(void* self, REFIID iid, LPVOID* ppv) {
  PluginObj* p = plug(self);
  Bus& b = bus();
  *ppv = nullptr;
  char idText[40];
  std::snprintf(idText, sizeof idText, "%02X%02X%02X%02X-...-%02X%02X", iid.byte0, iid.byte1, iid.byte2,
                iid.byte3, iid.byte14, iid.byte15);
  if (!b.unit || !live(p->generation)) {
    record("IOCFPlugInInterface::QueryInterface", std::string(idText) + " device gone",
           uint32_t(E_NOINTERFACE));
    return E_NOINTERFACE;
  }
  if (p->serviceKind == Kind::DeviceService) {
    symsim::Identity id = b.unit->identity();
    DeviceObj* d = new DeviceObj;
    d->vtbl = deviceVtbl();
    d->generation = p->generation;
    d->vid = id.vid;
    d->pid = id.pid;
    d->bcd = id.bcdDevice;
    d->location = id.location;
    d->deviceDesc = id.deviceDescriptor;
    d->configDesc = id.configDescriptor;
    b.devices.insert(d);
    *ppv = d;
    record("IOCFPlugInInterface::QueryInterface",
           std::string(idText) + " -> device interface for " + hex(d->vid, 4) + ":" + hex(d->pid, 4));
  } else {
    std::vector<InterfaceDesc> all = parseInterfaces(b.unit->identity().configDescriptor);
    if (p->interfaceIndex < 0 || size_t(p->interfaceIndex) >= all.size()) {
      record("IOCFPlugInInterface::QueryInterface", std::string(idText) + " no such interface",
             uint32_t(E_NOINTERFACE));
      return E_NOINTERFACE;
    }
    InterfaceObj* i = new InterfaceObj;
    i->vtbl = interfaceVtbl();
    i->desc = all[size_t(p->interfaceIndex)];
    b.interfaces.insert(i);
    *ppv = i;
    record("IOCFPlugInInterface::QueryInterface",
           std::string(idText) + " -> interface object, interface " + std::to_string(i->desc.number) +
               " alt " + std::to_string(i->desc.alt));
  }
  return S_OK;
}
IOCFPlugInInterface* pluginVtbl() {
  static IOCFPlugInInterface v;
  static bool init = false;
  if (!init) {
    std::memset(&v, 0, sizeof v);
    v.QueryInterface = plug_QueryInterface;
    v.AddRef = plug_AddRef;
    v.Release = plug_Release;
    v.version = 1;
    init = true;
  }
  return &v;
}

std::string cfToString(CFStringRef s) {
  char buf[256] = {0};
  if (s) CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8);
  return buf;
}

}  // namespace

// ------------------------------------------------------------- control API

void attach(Unit& unit, const ShimConfig& config) {
  Bus& b = bus();
  b.unit = &unit;
  b.cfg = config;
  b.eventsScanned = 0;
  b.generation = 0;
  b.configuredGeneration = ~0ull;
}
void detach() { bus().unit = nullptr; }
bool attached() { return bus().unit != nullptr; }
const std::vector<Call>& calls() { return bus().calls; }
void clearCalls() {
  bus().calls.clear();
  bus().sleptUs = 0;
}
std::vector<std::string> apisCalled() {
  std::set<std::string> s;
  for (const Call& c : bus().calls) s.insert(c.api);
  return std::vector<std::string>(s.begin(), s.end());
}
uint64_t sleptUs() { return bus().sleptUs; }
Live live() {
  Bus& b = bus();
  Live l;
  l.ioObjects = b.objects.size();
  l.plugins = b.plugins.size();
  l.deviceInterfaces = b.devices.size();
  l.interfaceInterfaces = b.interfaces.size();
  l.notificationPorts = b.ports.size();
  return l;
}

std::vector<std::string> apogeeFunctionsExecuted() {
  std::set<std::string> names;
  for (void* fn : bus().entered) {
    Dl_info info;
    if (!dladdr(fn, &info) || !info.dli_sname) {
      char buf[32];
      std::snprintf(buf, sizeof buf, "<no symbol %p>", fn);
      names.insert(buf);
      continue;
    }
    int status = 0;
    char* dm = abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status);
    std::string n = (status == 0 && dm) ? dm : info.dli_sname;
    std::free(dm);
    if (n.rfind("std::", 0) == 0 || n.find(" std::") != std::string::npos) continue;
    if (n.rfind("operator", 0) == 0) continue;
    names.insert(n);
  }
  return std::vector<std::string>(names.begin(), names.end());
}
void clearApogeeFunctionsExecuted() { bus().entered.clear(); }

const char* ioReturnName(uint32_t code) {
  switch (code) {
    case uint32_t(kIOReturnSuccess): return "OK";
    case uint32_t(kIOReturnNoDevice): return "kIOReturnNoDevice";
    case uint32_t(kIOReturnNotOpen): return "kIOReturnNotOpen";
    case uint32_t(kIOReturnNotResponding): return "kIOReturnNotResponding";
    case uint32_t(kIOReturnError): return "kIOReturnError";
    case uint32_t(kIOUSBTransactionTimeout): return "kIOUSBTransactionTimeout";
    case uint32_t(kIOUSBPipeStalled): return "kIOUSBPipeStalled";
    case uint32_t(kIOUSBConfigNotFound): return "kIOUSBConfigNotFound";
    case uint32_t(kIOReturnBadArgument): return "kIOReturnBadArgument";
    case uint32_t(E_NOINTERFACE): return "E_NOINTERFACE";
    default: return "error";
  }
}

static void appendHex(std::string& s, const std::vector<uint8_t>& d) {
  static const char* digits = "0123456789ABCDEF";
  if (d.empty()) {
    s += "-";
    return;
  }
  for (size_t i = 0; i < d.size(); i++) {
    if (i) s += ' ';
    s += digits[d[i] >> 4];
    s += digits[d[i] & 15];
  }
}

std::string requestLine(const Call& c) {
  const symsim::Request& r = c.request;
  char head[80];
  std::snprintf(head, sizeof head, "%04X:%04X  %02X %02X %02X %02X %02X %02X %02X %02X | ", c.vid, c.pid,
                r.bmRequestType, r.bRequest, r.wValue & 0xFF, r.wValue >> 8, r.wIndex & 0xFF,
                r.wIndex >> 8, r.wLength & 0xFF, r.wLength >> 8);
  std::string s = head;
  appendHex(s, (r.bmRequestType & 0x80) ? std::vector<uint8_t>() : r.data);
  s += " | ";
  s += ioReturnName(c.result);
  s += " " + std::to_string(c.reply.bytesTransferred) + " | ";
  appendHex(s, (r.bmRequestType & 0x80) ? c.reply.data : std::vector<uint8_t>());
  return s;
}

std::string callLine(const Call& c) {
  char head[64];
  std::snprintf(head, sizeof head, "%12.6f s  ", double(c.timeUs) / 1e6);
  std::string s = head;
  if (c.isRequest) {
    s += c.api + "  " + requestLine(c);
  } else {
    s += c.api;
    if (!c.detail.empty()) s += "  " + c.detail;
    if (c.result) s += std::string("  -> ") + ioReturnName(c.result) + " (0x" + hex(c.result, 8) + ")";
  }
  return s;
}

}  // namespace symref

// ===================================================================== IOKit
// The definitions below replace IOKit.framework for the executables in this
// directory. Signatures come from the SDK headers included above.

using namespace symref;

extern "C" {

void __cyg_profile_func_enter(void* fn, void* site) __attribute__((no_instrument_function));
void __cyg_profile_func_exit(void* fn, void* site) __attribute__((no_instrument_function));
void __cyg_profile_func_enter(void* fn, void*) { bus().entered.insert(fn); }
void __cyg_profile_func_exit(void*, void*) {}

kern_return_t IOMasterPort(mach_port_t, mach_port_t* mainPort) {
  *mainPort = 0x4D50;  // a number, not a port: nothing in this file gives it to the kernel
  record("IOMasterPort", "");
  return KERN_SUCCESS;
}

kern_return_t mach_port_deallocate(ipc_space_t, mach_port_name_t name) {
  record("mach_port_deallocate", "name " + hex(name));
  return KERN_SUCCESS;
}

CFMutableDictionaryRef IOServiceMatching(const char* name) {
  CFMutableDictionaryRef d = CFDictionaryCreateMutable(
      kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFStringRef s = CFStringCreateWithCString(kCFAllocatorDefault, name, kCFStringEncodingUTF8);
  CFDictionarySetValue(d, CFSTR(kIOProviderClassKey), s);
  CFRelease(s);
  record("IOServiceMatching", name);
  return d;
}

IONotificationPortRef IONotificationPortCreate(mach_port_t) {
  NotifyPort* p = new NotifyPort;
  CFRunLoopSourceContext ctx;
  std::memset(&ctx, 0, sizeof ctx);
  p->source = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &ctx);  // inert: never signalled
  bus().ports.insert(p);
  record("IONotificationPortCreate", "");
  return reinterpret_cast<IONotificationPortRef>(p);
}

CFRunLoopSourceRef IONotificationPortGetRunLoopSource(IONotificationPortRef notify) {
  record("IONotificationPortGetRunLoopSource", "inert source: notifications are never delivered");
  return reinterpret_cast<NotifyPort*>(notify)->source;
}

void IONotificationPortDestroy(IONotificationPortRef notify) {
  NotifyPort* p = reinterpret_cast<NotifyPort*>(notify);
  if (bus().ports.erase(p)) {
    CFRunLoopSourceInvalidate(p->source);
    CFRelease(p->source);
    delete p;
  }
  record("IONotificationPortDestroy", "");
}

kern_return_t IOServiceAddMatchingNotification(IONotificationPortRef, const io_name_t type,
                                               CFDictionaryRef matching, IOServiceMatchingCallback,
                                               void*, io_iterator_t* notification) {
  Bus& b = bus();
  long long vid = -1, pid = -1;
  bool hasVid = dictNumber(matching, CFSTR(kUSBVendorID), vid);
  bool hasPid = dictNumber(matching, CFSTR(kUSBProductID), pid);
  std::string cls = cfToString(CFStringRef(CFDictionaryGetValue(matching, CFSTR(kIOProviderClassKey))));
  IoObject it;
  it.kind = Kind::Iterator;
  std::string what = std::string(type) + " class " + cls + " idVendor " + hex(uint32_t(vid), 4) +
                     " idProduct " + hex(uint32_t(pid), 4);
  bool firstMatch = std::strcmp(type, kIOFirstMatchNotification) == 0 ||
                    std::strcmp(type, kIOMatchedNotification) == 0;
  if (firstMatch && cls == kIOUSBDeviceClassName && devicePresent()) {
    symsim::Identity id = b.unit->identity();
    if ((!hasVid || id.vid == uint16_t(vid)) && (!hasPid || id.pid == uint16_t(pid))) {
      it.items.push_back({Kind::DeviceService, 0});
      what += " -> 1 device";
    }
  }
  if (it.items.empty()) what += " -> none";
  it.generation = currentGeneration();
  *notification = newObject(std::move(it));
  CFRelease(matching);  // the real call consumes one reference
  record("IOServiceAddMatchingNotification", what);
  return KERN_SUCCESS;
}

io_object_t IOIteratorNext(io_iterator_t iterator) {
  Bus& b = bus();
  auto f = b.objects.find(iterator);
  if (f == b.objects.end() || f->second.kind != Kind::Iterator) {
    record("IOIteratorNext", "not an iterator: " + hex(iterator), uint32_t(kIOReturnBadArgument));
    return 0;
  }
  IoObject& it = f->second;
  if (it.next >= it.items.size()) {
    record("IOIteratorNext", "end");
    return 0;
  }
  std::pair<Kind, int> item = it.items[it.next++];
  IoObject o;
  o.kind = item.first;
  o.generation = it.generation;
  o.interfaceIndex = item.second;
  io_object_t h = newObject(std::move(o));
  record("IOIteratorNext", item.first == Kind::DeviceService ? "device service" : "interface service");
  return h;
}

kern_return_t IOObjectRelease(io_object_t object) {
  Bus& b = bus();
  if (!b.objects.erase(object)) {
    record("IOObjectRelease", "unknown object " + hex(object), uint32_t(kIOReturnBadArgument));
    return kIOReturnBadArgument;
  }
  record("IOObjectRelease", "");
  return KERN_SUCCESS;
}

CFTypeRef IORegistryEntryCreateCFProperty(io_registry_entry_t entry, CFStringRef key, CFAllocatorRef,
                                          IOOptionBits) {
  Bus& b = bus();
  std::string k = cfToString(key);
  auto f = b.objects.find(entry);
  if (f == b.objects.end() || f->second.kind != Kind::DeviceService || !b.unit ||
      !live(f->second.generation)) {
    record("IORegistryEntryCreateCFProperty", k + " -> none (entry gone)");
    return nullptr;
  }
  symsim::Identity id = b.unit->identity();
  if (k == "locationID") {
    SInt32 v = SInt32(id.location);
    record("IORegistryEntryCreateCFProperty", k + " -> " + hex(id.location, 8));
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &v);
  }
  if (k == "USB Product Name") {
    record("IORegistryEntryCreateCFProperty", k + " -> \"" + b.cfg.productName + "\"");
    return CFStringCreateWithCString(kCFAllocatorDefault, b.cfg.productName.c_str(),
                                     kCFStringEncodingUTF8);
  }
  if (k == "USB Serial Number" && !b.cfg.serialNumber.empty()) {
    record("IORegistryEntryCreateCFProperty", k + " -> \"" + b.cfg.serialNumber + "\"");
    return CFStringCreateWithCString(kCFAllocatorDefault, b.cfg.serialNumber.c_str(),
                                     kCFStringEncodingUTF8);
  }
  record("IORegistryEntryCreateCFProperty", k + " -> none");
  return nullptr;
}

kern_return_t IOCreatePlugInInterfaceForService(io_service_t service, CFUUIDRef pluginType, CFUUIDRef,
                                                IOCFPlugInInterface*** theInterface, SInt32* theScore) {
  Bus& b = bus();
  *theInterface = nullptr;
  if (theScore) *theScore = 0;
  auto f = b.objects.find(service);
  if (f == b.objects.end() || f->second.kind == Kind::Iterator) {
    record("IOCreatePlugInInterfaceForService", "not a service", uint32_t(kIOReturnBadArgument));
    return kIOReturnBadArgument;
  }
  const IoObject& o = f->second;
  bool wantDevice = CFEqual(pluginType, kIOUSBDeviceUserClientTypeID);
  bool wantInterface = CFEqual(pluginType, kIOUSBInterfaceUserClientTypeID);
  if ((o.kind == Kind::DeviceService && !wantDevice) ||
      (o.kind == Kind::InterfaceService && !wantInterface)) {
    record("IOCreatePlugInInterfaceForService", "plug-in type does not fit the service",
           uint32_t(kIOReturnNoResources));
    return kIOReturnNoResources;
  }
  if (!live(o.generation)) {
    record("IOCreatePlugInInterfaceForService", "service gone", uint32_t(kIOReturnNoDevice));
    return kIOReturnNoDevice;
  }
  PluginObj* p = new PluginObj;
  p->vtbl = pluginVtbl();
  p->serviceKind = o.kind;
  p->generation = o.generation;
  p->interfaceIndex = o.interfaceIndex;
  b.plugins.insert(p);
  *theInterface = reinterpret_cast<IOCFPlugInInterface**>(p);
  record("IOCreatePlugInInterfaceForService",
         o.kind == Kind::DeviceService ? "device user client" : "interface user client");
  return KERN_SUCCESS;
}

kern_return_t IODestroyPlugInInterface(IOCFPlugInInterface** interface) {
  record("IODestroyPlugInInterface", "");
  plug_Release(interface);
  return KERN_SUCCESS;
}

// Virtual time: the calling thread does not wait; the simulated unit's clock
// moves instead.
unsigned int sleep(unsigned int seconds) {
  Bus& b = bus();
  record("sleep", std::to_string(seconds) + " s");
  b.sleptUs += uint64_t(seconds) * 1000000;
  if (b.unit) b.unit->advanceUs(uint64_t(seconds) * 1000000);
  return 0;
}

int usleep(useconds_t us) {
  Bus& b = bus();
  record("usleep", std::to_string(us) + " us");
  b.sleptUs += us;
  if (b.unit) b.unit->advanceUs(us);
  return 0;
}

}  // extern "C"
