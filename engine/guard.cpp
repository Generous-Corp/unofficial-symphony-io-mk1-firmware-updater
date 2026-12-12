#include "guard.hpp"

#include "log.hpp"

namespace symfw {

const char* toString(Target t) {
  switch (t) {
    case Target::None: return "none";
    case Target::Xmos: return "XMOS flash";
    case Target::MainFpga: return "main FPGA flash";
    case Target::Slot1: return "primary module flash";
    case Target::Slot2: return "secondary module flash";
  }
  return "?";
}
uint8_t imageTypeOf(Target t) {
  switch (t) {
    case Target::MainFpga: return 1;
    case Target::Slot1: return 2;
    case Target::Slot2: return 3;
    default: return 0;
  }
}

void Guard::newBootloaderSession(bool witnessedFromStart) {
  s_ = BootloaderSession();
  s_.witnessedFromStart = witnessedFromStart;
}

void Guard::declareDownload(Target target, ImageKind kind) {
  s_.declared = true;
  s_.target = target;
  s_.kind = kind;
}

std::string Guard::check(uint16_t handleVid, uint16_t handlePid, uint16_t expectVid, uint16_t expectPid,
                         const Setup& s, size_t outLength, uint32_t noDataMs, uint32_t completionMs,
                         uint64_t nowUs) const {
  // R1: the handle must be the device the table names.
  if (handleVid != expectVid || handlePid != expectPid)
    return "the open device is " + hex16(handleVid) + ":" + hex16(handlePid) + ", the request is for " +
           hex16(expectVid) + ":" + hex16(expectPid);
  // R2: explicit timeouts, never below 5000 ms.
  if (noDataMs < kMinTimeoutMs || completionMs < kMinTimeoutMs) return "a timeout below 5000 ms";
  // R2: nothing within 12 s of the unit appearing after a restart.
  if (nowUs < notBeforeUs_) return "the unit appeared less than 12 s ago";
  if (!(s.bmRequestType & 0x80) && outLength != s.wLength) return "data length does not equal wLength";
  if ((s.bmRequestType & 0x80) && outLength != 0) return "an IN request with OUT data";
  if (handleVid == kVidUpdate && handlePid == kPidUpdate) return checkUpdateMode(s, outLength);
  if (handleVid == kVidApp) return checkAppMode(s, outLength);
  return "not a Symphony I/O";
}

std::string Guard::checkAppMode(const Setup& s, size_t) const {
  if (s.bmRequestType == 0xC0) {
    // SPEC B.2 rows 2 to 12 (0xA0 reads with wLength 3: DISCREPANCIES D-R1).
    if (s.wValue != 0) return "app-mode read with wValue not 0";
    switch (s.bRequest) {
      case 0xA0:
        if (s.wIndex == 0 && s.wLength == 3) return "";
        if ((s.wIndex == 1 || s.wIndex == 2 || s.wIndex == 3 || s.wIndex == 5 || s.wIndex == 6) && s.wLength == 3)
          return "";
        break;
      case 0xA1:
        if (s.wIndex <= 1 && s.wLength == 1) return "";
        break;
      case 0xF2:
      case 0xF3:
      case 0xA6:
        if (s.wIndex == 0 && s.wLength == 1) return "";
        break;
      case 0xD0:  // Apogee's read-only unique-id words, used for restart identity
        if ((s.wIndex == 4 || s.wIndex == 5) && s.wLength == 4) return "";
        break;
    }
    return "an app-mode read that is not in SPEC B.2";
  }
  if (s.bmRequestType == 0x40) {
    if (s.bRequest == 0x33 && s.wValue == 0 && s.wIndex == 0 && s.wLength == 1) return "";  // identify
    if (s.bRequest == 0xF1 && s.wValue == 0 && s.wIndex == 0 && s.wLength == 0) return "";  // enter update mode
    return "an app-mode write that is not in SPEC B.2 or B.3 (0xA6 and 0xCD writes are never sent)";
  }
  return "a request type that is never sent in app mode";
}

std::string Guard::checkUpdateMode(const Setup& s, size_t) const {
  if (s.wIndex != 0) return "update-mode request with wIndex not 0";
  switch (s.bmRequestType) {
    case 0x00:  // standard, device
      if (s.bRequest == 9 && s.wValue == 1 && s.wLength == 0) return "";  // SET_CONFIGURATION(1)
      return "a standard request other than SET_CONFIGURATION(1)";
    case 0x40:  // vendor, device, OUT
      if (s.wLength != 0) return "an update-mode vendor request with data";
      switch (s.bRequest) {
        case 0xF1: return "0xF1 is never sent to FFFF:FFFE (there it erases the selected flash)";
        case 0xF0:
        case 0xF2:
        case 0xF5:
          if (s.wValue == 0) return "";
          return "update-mode vendor request with wValue not 0";
        case 0xF3:
          if (s.wValue >= 1 && s.wValue <= 4) return "";
          return "restore id outside 1 to 4";
        case 0xF4:
          if (s_.typeSent) return "a second image-type request in one bootloader session";
          if (s_.detachSent) return "an image-type request after DETACH";
          if (!s_.declared || imageTypeOf(s_.target) == 0) return "an image-type request with no FPGA target declared";
          if (s.wValue != imageTypeOf(s_.target)) return "an image-type request for another flash than the declared target";
          return "";
      }
      return "an update-mode vendor request that is not in SPEC B.4, B.6 or B.7";
    case 0x21:  // class, interface, OUT
      if (s.bRequest == 0) {  // DETACH
        if (s_.detachSent) return "a second DETACH in one bootloader session";
        if (s.wValue != 0 || s.wLength != 0) return "DETACH with wValue or wLength not 0";
        return "";
      }
      if (s.bRequest == 1) {  // DNLOAD
        if (!s_.armed) return "DNLOAD before the bootloader answered dfuIDLE";
        if (!s_.declared) return "DNLOAD with no target declared";
        uint8_t type = imageTypeOf(s_.target);
        if (type == 0) {
          if (s_.target != Target::Xmos || s_.kind != ImageKind::Xmos) return "DNLOAD with no valid target";
          if (s_.typeSent) return "DNLOAD of an XMOS image in a session where an image type was selected";
          if (!s_.witnessedFromStart)
            return "DNLOAD of an XMOS image in a bootloader session this run did not see start "
                   "(its flash selection is not known)";
        } else {
          if (!s_.typeSent || !s_.typeAcked || s_.typeValue != type)
            return "DNLOAD to an FPGA flash without a confirmed image-type selection for it";
          ImageKind need = type == 1 ? ImageKind::MainFpga : ImageKind::Module;
          if (s_.kind != need) return "the image kind does not belong on the selected flash";
        }
        if (s_.zeroLengthSent) return "DNLOAD after the zero-length block";
        if (s.wLength > 64) return "DNLOAD longer than 64 bytes";
        if (s_.lastBlock < 0 && s.wValue != 0) return "the first DNLOAD block is not block 0";
        if (int64_t(s.wValue) <= s_.lastBlock) return "a DNLOAD block number that was already sent";
        return "";
      }
      return "a class request never sent (CLRSTATUS, ABORT and SET_INTERFACE are not used)";
    case 0xA1:  // class, interface, IN
      if (s.wValue != 0) return "class read with wValue not 0";
      if (s.bRequest == 3 && s.wLength == 6) return "";  // GETSTATUS
      if (s.bRequest == 5 && s.wLength == 1) return "";  // GETSTATE
      return "a class read never sent (UPLOAD is not used)";
  }
  if ((s.bmRequestType & 0x60) == 0x40 && (s.bmRequestType & 0x80))
    return "an IN vendor request is never sent to FFFF:FFFE (the bootloader ignores the direction bit)";
  return "a request type that is never sent in update mode";
}

void Guard::sent(uint16_t vid, const Setup& s, Io result) {
  if (vid != kVidUpdate) return;
  if (s.bmRequestType == 0x40 && s.bRequest == 0xF4) {
    s_.typeSent = true;
    s_.typeValue = uint8_t(s.wValue);
    s_.typeAcked = result == Io::Ok;
  } else if (s.bmRequestType == 0x21 && s.bRequest == 0) {
    s_.detachSent = true;
  } else if (s.bmRequestType == 0x21 && s.bRequest == 1) {
    s_.lastBlock = s.wValue;
    if (s.wLength == 0) s_.zeroLengthSent = true;
  }
}

}  // namespace symfw
