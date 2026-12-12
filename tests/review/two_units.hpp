// Two simulated units on one simulated Mac, for the wrong-target review tests.
// Each unit is the stage-1 simulator, reached through its own SimTransport;
// virtual time is kept equal on both. Nothing here reaches a USB device.
#pragma once
#include "support.hpp"

namespace wt {

class TwoUnits : public symfw::Transport {
 public:
  TwoUnits(symsim::Unit& a, symsim::Unit& b) : ua(a), ub(b), ta(a), tb(b) { sync(); }
  symsim::Unit& ua;
  symsim::Unit& ub;
  symfw::SimTransport ta, tb;
  symfw::SimTransport* cur = nullptr;
  static constexpr uint64_t kTagB = 1000000000ull;  // keeps the two units' enumeration ids apart

  void sync() {
    uint64_t m = std::max(ua.nowUs(), ub.nowUs());
    if (ua.nowUs() < m) ua.advanceUs(m - ua.nowUs());
    if (ub.nowUs() < m) ub.advanceUs(m - ub.nowUs());
  }
  const char* name() const override { return "two-units"; }
  uint64_t nowUs() override {
    sync();
    return ua.nowUs();
  }
  void sleepMs(uint32_t ms) override {
    sync();
    ua.advanceMs(ms);
    ub.advanceMs(ms);
  }
  std::vector<symfw::DeviceInfo> listDevices() override {
    sync();
    std::vector<symfw::DeviceInfo> v = ta.listDevices();
    for (symfw::DeviceInfo d : tb.listDevices()) {
      d.sessionId += kTagB;
      v.push_back(d);
    }
    return v;
  }
  std::vector<symfw::HolderFinding> holders() override { return {}; }
  symfw::Io open(const symfw::DeviceInfo& d) override {
    sync();
    if (d.sessionId >= kTagB) {
      symfw::DeviceInfo x = d;
      x.sessionId -= kTagB;
      symfw::Io io = tb.open(x);
      if (io == symfw::Io::Ok) cur = &tb;
      return io;
    }
    symfw::Io io = ta.open(d);
    if (io == symfw::Io::Ok) cur = &ta;
    return io;
  }
  void close() override {
    if (cur) cur->close();
    cur = nullptr;
  }
  bool isOpen() override { return cur && cur->isOpen(); }
  symfw::Io handleIdentity(uint16_t& vid, uint16_t& pid) override {
    sync();
    return cur ? cur->handleIdentity(vid, pid) : symfw::Io::NotOpen;
  }
  symfw::Transfer control(const symfw::Setup& s, const symfw::Bytes& out, uint32_t a, uint32_t b) override {
    sync();
    symfw::Transfer t;
    if (!cur) {
      t.io = symfw::Io::NotOpen;
      return t;
    }
    t = cur->control(s, out, a, b);
    sync();
    return t;
  }
  symfw::Transfer setConfiguration(uint8_t v) override {
    sync();
    symfw::Transfer t;
    if (!cur) {
      t.io = symfw::Io::NotOpen;
      return t;
    }
    t = cur->setConfiguration(v);
    sync();
    return t;
  }
  symfw::Io reEnumerate() override {
    sync();
    if (!cur) return symfw::Io::NotOpen;
    symfw::Io io = cur->reEnumerate();
    sync();
    return io;
  }
};

struct Touched {
  bool main, slot1, slot2, boot;
  bool any() const { return main || slot1 || slot2 || boot; }
};
inline Touched touched(const symsim::Unit& u, const symref::FlashSnapshot& before) {
  symref::FlashSnapshot now = symref::snapshot(u);
  const symsim::FlashId ids[3] = {symsim::FlashId::MainFpga, symsim::FlashId::Slot1Fpga, symsim::FlashId::Slot2Fpga};
  bool t[3];
  for (int i = 0; i < 3; i++) {
    const symsim::At45& f = u.fpgaFlash(ids[i]);
    t[i] = f.blockErases != 0 || f.pagePrograms != 0 || now.fpga[i] != before.fpga[i];
  }
  Touched w;
  w.main = t[0];
  w.slot1 = t[1];
  w.slot2 = t[2];
  w.boot = !std::equal(now.boot.begin(), now.boot.begin() + symsim::BootFlash::kBootPartitionSize, before.boot.begin());
  return w;
}

}  // namespace wt
