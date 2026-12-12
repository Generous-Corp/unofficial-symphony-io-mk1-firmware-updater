// The one place every request passes before it is sent (SPEC R1, R2, R3,
// E.2). The guard is a whitelist: a request that is not named in SPEC
// section B for the mode the open handle is in is refused, whatever the
// caller intended. It also keeps the facts about the current bootloader
// session that decide whether a DNLOAD may be sent at all.
#pragma once
#include <cstdint>
#include <string>

#include "images.hpp"
#include "transport.hpp"

namespace symfw {

enum class Target { None, Xmos, MainFpga, Slot1, Slot2 };
const char* toString(Target t);
// wValue of 40 F4 (A:1390-1407): 1 main FPGA, 2 primary module, 3 secondary
// module. 0 for the XMOS flash, for which the request is never sent.
uint8_t imageTypeOf(Target t);

constexpr uint16_t kVidApp = 0x0C60;
constexpr uint16_t kVidUpdate = 0xFFFF;
constexpr uint16_t kPidUpdate = 0xFFFE;
constexpr uint32_t kMinTimeoutMs = 5000;

struct BootloaderSession {
  // The engine saw this update-mode device appear during the run, as a new
  // enumeration, after it had told the unit to restart. That is taken as a
  // new bootloader run, whose image-type selection is the power-on default,
  // the XMOS flash (BL FlashCommandHandler.c:52). What the host observes is
  // the new enumeration, not the restart: a re-enumeration without a restart
  // looks the same (final review, wrong target, defect 3). In that case the
  // bus reset has cleared the bootloader's "DFU active" flag (BL
  // endpoint0.xc:184-207, dfu.xc:307-317) and B.4 row 4 (GETSTATE must answer
  // 00) gets no reply, so nothing is written; rows 4 and 11 are what prevents
  // the write, not this flag.
  bool witnessedFromStart = false;
  bool typeSent = false;       // a 40 F4 was sent in this session
  bool typeAcked = false;      // and the unit acknowledged it
  uint8_t typeValue = 0;
  bool detachSent = false;
  bool armed = false;          // GETSTATE answered 02 after DETACH (B.4 row 11)
  int64_t lastBlock = -1;      // highest DNLOAD block number sent
  bool zeroLengthSent = false;
  // What the engine is about to download.
  bool declared = false;
  Target target = Target::None;
  ImageKind kind = ImageKind::Xmos;
};

class Guard {
 public:
  void newBootloaderSession(bool witnessedFromStart);
  void declareDownload(Target target, ImageKind kind);
  void noteArmed() { s_.armed = true; }
  void setNotBefore(uint64_t us) { notBeforeUs_ = us; }
  uint64_t notBefore() const { return notBeforeUs_; }
  const BootloaderSession& session() const { return s_; }

  // Empty string: the request may be sent. Otherwise the reason it is refused.
  // handleVid/handlePid are what the open handle reports; expectVid/expectPid
  // are what the SPEC table names for this request.
  std::string check(uint16_t handleVid, uint16_t handlePid, uint16_t expectVid, uint16_t expectPid,
                    const Setup& setup, size_t outLength, uint32_t noDataMs, uint32_t completionMs,
                    uint64_t nowUs) const;
  // Records a request that was sent (whatever its result).
  void sent(uint16_t vid, const Setup& setup, Io result);

 private:
  std::string checkUpdateMode(const Setup& s, size_t outLength) const;
  std::string checkAppMode(const Setup& s, size_t outLength) const;
  BootloaderSession s_;
  uint64_t notBeforeUs_ = 0;
};

}  // namespace symfw
