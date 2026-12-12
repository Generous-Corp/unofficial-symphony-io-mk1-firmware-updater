// Stage 4: shared pieces of the side-by-side comparison.
//
// "Theirs" is Apogee's host code (five files compiled unchanged from
// og_source) driven by the stage-2 re-statement of the window logic, through
// ref/. "Ours" is the engine. Both run against simulated units built from the
// same UnitConfig. Nothing here opens a USB device.
//
// A difference between the two request traces is accepted only when a rule in
// compareTraces() matches it to a SPEC deviation number (D1 to D18) or to one
// of the differences listed below that the SPEC's section D does not number.
// Anything else is "unmatched": it is printed and fails the test.
//
//   X1  The original makes its whole set of version reads twice when a unit
//       is selected (GUI:1536-1557). SPEC B.2 has one pass and so has the
//       engine (DISCREPANCIES D-R2, D-E1). IN requests only.
//   X2  A unit found in update mode: the engine first restarts the bootloader
//       with SPEC B.7 (SET_CONFIGURATION, 40 F2, 40 F0), reads the versions
//       and enters update mode again, because the flash selection of a
//       bootloader session it did not see start is unknown. The original
//       sends nothing there. Engine addition 2 in reports/stage-engine.md;
//       DISCREPANCIES D-C1.
//   M4  Before leaving app mode, the engine records the unit's read-only unique
//       id with C0 D0. The original does not send this identity check.
#pragma once
#include <map>
#include <set>

#include "support.hpp"

namespace cmp {

using es::Rq;
using symfw::Bytes;

// ------------------------------------------------------------------- traces

struct Ev {
  Rq rq;
  uint32_t timeoutMs = 0;
  uint64_t startUs = 0, endUs = 0;
  symsim::Result result = symsim::Result::Ok;
  Bytes in;
};

inline std::vector<Ev> eventsOf(const symsim::Unit& u) {
  std::vector<Ev> out;
  out.reserve(u.trace().size());
  for (const symsim::TraceEntry& t : u.trace()) {
    Ev e;
    e.rq = es::fromTrace(t);
    e.timeoutMs = t.request.timeoutMs;
    e.startUs = t.startUs;
    e.endUs = t.endUs;
    e.result = t.reply.result;
    e.in = t.reply.data;
    out.push_back(std::move(e));
  }
  return out;
}

inline bool isUpd(const Ev& e) { return e.rq.vid == 0xFFFF; }
inline bool isApp(const Ev& e) { return e.rq.vid == 0x0C60; }
inline bool is(const Ev& e, uint8_t type, uint8_t req) { return e.rq.s[0] == type && e.rq.s[1] == req; }
// The read requests of SPEC B.2 rows 2 to 11.
inline bool isB2Read(const Ev& e) {
  return isApp(e) && e.rq.s[0] == 0xC0 && (e.rq.s[1] == 0xA0 || e.rq.s[1] == 0xA1 || e.rq.s[1] == 0xF2 || e.rq.s[1] == 0xF3);
}
inline bool isUniqueIdRead(const Ev& e) { return isApp(e) && is(e, 0xC0, 0xD0); }
inline bool isGetState(const Ev& e) { return isUpd(e) && e.rq == es::getState(); }
inline bool isDnload(const Ev& e) { return isUpd(e) && is(e, 0x21, 0x01); }
inline bool isSetConfig(const Ev& e) { return isUpd(e) && e.rq == es::setConfig(); }

struct Phase {
  int kind = 0;  // 0 app mode, 1 update mode, 2 neither (no device behind the request)
  size_t first = 0, end = 0;
};
inline std::vector<Phase> phasesOf(const std::vector<Ev>& t) {
  std::vector<Phase> out;
  for (size_t i = 0; i < t.size(); i++) {
    int k = isUpd(t[i]) ? 1 : isApp(t[i]) ? 0 : 2;
    if (out.empty() || out.back().kind != k) out.push_back({k, i, i});
    out.back().end = i + 1;
  }
  return out;
}

struct Diff {
  std::map<std::string, size_t> by;              // label -> requests (or host calls) attributed to it
  std::vector<std::string> unmatched;            // every difference no rule matched
  std::vector<std::pair<size_t, size_t>> same;   // (index in ours, index in theirs) of equal requests
  std::set<std::string> timeoutKinds;            // distinct "request: ours/theirs ms" on equal requests
  size_t longerIntervals = 0, shorterIntervals = 0;
  size_t hostCallIntervals = 0;  // after DETACH: shorter only by the port calls of D7
  size_t guiPacedIntervals = 0;  // paced by the original's window timers or the person; not compared
  std::vector<std::string> shorter;              // first few shorter intervals
  size_t replyDiffs = 0;
  size_t differences() const {
    size_t n = unmatched.size();
    for (const auto& kv : by) n += kv.second;
    return n;
  }
  bool clean() const { return unmatched.empty(); }
};

inline std::string line(const Ev& e) { return es::text(e.rq); }

namespace detail {

inline void note(Diff& d, const std::string& label, size_t n = 1) { d.by[label] += n; }
inline void bad(Diff& d, const std::string& why) {
  if (d.unmatched.size() < 200) d.unmatched.push_back(why);
}

inline void matched(Diff& d, const std::vector<Ev>& ours, size_t i, const std::vector<Ev>& theirs, size_t j) {
  d.same.push_back({i, j});
  const Ev& a = ours[i];
  const Ev& b = theirs[j];
  if (a.timeoutMs != b.timeoutMs) {
    // SPEC D16: explicit timeouts on every request. Only a longer or equal
    // timeout than the original's is a D16 difference; a shorter one is not.
    char t[96];
    std::snprintf(t, sizeof t, "%s: %u ms (original %u ms)", symfw::hexBytes(a.rq.s, 2).c_str(), a.timeoutMs, b.timeoutMs);
    d.timeoutKinds.insert(t);
    if (a.timeoutMs >= b.timeoutMs) note(d, "D16");
    else bad(d, "timeout shorter than the original's on " + line(a) + ": " + t);
  }
  if (a.result != b.result || a.in != b.in) {
    d.replyDiffs++;
    bad(d, "same request, different reply: " + line(a) + " ours " + symsim::toString(a.result) + " [" +
               symfw::hexBytes(a.in) + "] theirs " + symsim::toString(b.result) + " [" + symfw::hexBytes(b.in) + "]");
  }
}

// One bootloader session. Equal request for request, except GETSTATE (D6).
inline void updatePhase(Diff& d, const std::vector<Ev>& ours, Phase po, const std::vector<Ev>& theirs, Phase pt) {
  size_t i = po.first, j = pt.first;
  std::vector<size_t> getStates;
  while (i < po.end || j < pt.end) {
    if (i < po.end && j < pt.end && ours[i].rq == theirs[j].rq) {
      matched(d, ours, i, theirs, j);
      i++;
      j++;
    } else if (i < po.end && isGetState(ours[i])) {
      getStates.push_back(i);
      note(d, "D6");
      i++;
    } else {
      bad(d, "update mode, request " + std::to_string(i) + " of ours / " + std::to_string(j) + " of theirs: ours " +
                 (i < po.end ? line(ours[i]) : std::string("(none)")) + "  theirs " +
                 (j < pt.end ? line(theirs[j]) : std::string("(none)")));
      return;
    }
  }
  // D6 names exactly two places: after the first SET_CONFIGURATION (B.4 row
  // 4) and immediately before block 0 (B.4 row 11).
  bool download = false;
  size_t firstDnload = 0;
  for (size_t k = po.first; k < po.end; k++)
    if (isDnload(ours[k])) {
      download = true;
      firstDnload = k;
      break;
    }
  if (download) {
    bool ok = getStates.size() == 2 && getStates[0] == po.first + 1 && isSetConfig(ours[po.first]) &&
              getStates[1] + 1 == firstDnload;
    if (!ok) bad(d, "GETSTATE is not at B.4 rows 4 and 11 in the session starting at request " + std::to_string(po.first));
  } else if (!getStates.empty()) {
    bad(d, "GETSTATE in a session without a download, starting at request " + std::to_string(po.first));
  }
}

// SPEC A.3 item 3, written from the SPEC text: can this XMOS version report
// the module flash page size.
inline bool specCanReport(uint8_t major, uint8_t minor, uint8_t build) {
  if (major > 1) return true;
  if (major == 1) return minor == 6 ? build >= 0x43 : build > 6;
  return false;
}

// The engine's version reads in one stretch of app-mode requests must be
// exactly `passes` passes of SPEC B.2, each exactly the rows the SPEC gives
// for what the unit answered in that pass: rows 2 to 5 always and in that
// order; rows 6 and 7 for an installed board when A.3 item 3 says the unit
// can report; rows 8 to 11 for an installed board (board types 2 to 7, A.3
// item 5); row 12 last. No row twice, no row more, no row less. This is what
// bounds D14 (one pass after every section, B.8 V2) and D8: an engine that
// read a second time, or read a row the SPEC does not give, fails here even
// though each of its requests is a read.
inline void enginePasses(Diff& d, const std::vector<Ev>& ours, Phase po, size_t passes) {
  size_t found = 0;
  size_t k = po.first;
  auto key = [](const Ev& e) { return unsigned(e.rq.s[1]) << 8 | e.rq.s[4]; };
  while (k < po.end) {
    if (!isB2Read(ours[k]) && !is(ours[k], 0xC0, 0xA6)) {
      k++;
      continue;
    }
    size_t first = k;
    while (k < po.end && isB2Read(ours[k])) k++;
    bool closed = k < po.end && is(ours[k], 0xC0, 0xA6);
    size_t end = k;  // one past the last B.2 row 2..11 read
    if (closed) k++;
    found++;
    std::string at = "the pass of version reads starting at request " + std::to_string(first);
    if (!closed) bad(d, at + " does not end with the running-image-id read (B.2 row 12)");
    std::vector<unsigned> want = {0xA000, 0xA001, 0xA100, 0xA101};
    if (end - first < 4) {
      bad(d, at + " has fewer than the four reads of B.2 rows 2 to 5");
      continue;
    }
    bool head = true;
    for (size_t i = 0; i < 4; i++) head = head && key(ours[first + i]) == want[i];
    if (!head) {
      bad(d, at + " does not start with B.2 rows 2 to 5 in order");
      continue;
    }
    const Bytes& ver = ours[first].in;
    const Bytes& t0 = ours[first + 2].in;
    const Bytes& t1 = ours[first + 3].in;
    if (ver.size() != 3 || t0.size() != 1 || t1.size() != 1) {
      bad(d, at + ": a reply of B.2 rows 2 to 5 has the wrong length");
      continue;
    }
    bool can = specCanReport(ver[0], ver[1], ver[2]);
    bool inst[2] = {t0[0] >= 2 && t0[0] <= 7, t1[0] >= 2 && t1[0] <= 7};
    std::multiset<unsigned> expect, got;
    for (int i = 0; i < 2; i++) {
      if (inst[i] && can) expect.insert(unsigned(0xF2 + i) << 8);  // rows 6, 7
      if (inst[i]) {
        expect.insert(0xA000 | unsigned(5 + i));                    // rows 8, 9
        expect.insert(0xA000 | unsigned(2 + i));                    // rows 10, 11
      }
    }
    for (size_t i = first + 4; i < end; i++) got.insert(key(ours[i]));
    if (got != expect)
      bad(d, at + " has " + std::to_string(got.size()) + " reads after rows 2 to 5 where SPEC B.2 gives " + std::to_string(expect.size()) +
                 " for this unit, or not the same rows");
  }
  if (found != passes)
    bad(d, "the engine makes " + std::to_string(found) + " passes of version reads in the app-mode stretch starting at request " +
               std::to_string(po.first) + "; the SPEC gives " + std::to_string(passes));
}

// One stretch of app-mode requests. `selection`: this is the stretch in which
// the original selects the unit (its first app-mode stretch).
inline void appPhase(Diff& d, const std::vector<Ev>& ours, Phase po, const std::vector<Ev>& theirs, Phase pt, bool selection) {
  size_t n = po.end - po.first, m = pt.end - pt.first;
  // One pass when the unit is selected (B.2), one after every section (B.8 V2).
  enginePasses(d, ours, po, 1);
  if (n > 4000 || m > 4000) {
    bad(d, "app-mode stretch too long to align");
    return;
  }
  // Longest common subsequence.
  std::vector<std::vector<uint16_t>> L(n + 1, std::vector<uint16_t>(m + 1, 0));
  for (size_t i = n; i-- > 0;)
    for (size_t j = m; j-- > 0;)
      L[i][j] = ours[po.first + i].rq == theirs[pt.first + j].rq ? uint16_t(L[i + 1][j + 1] + 1)
                                                                  : std::max(L[i + 1][j], L[i][j + 1]);
  std::vector<size_t> onlyOurs, onlyTheirs;
  size_t i = 0, j = 0;
  while (i < n && j < m) {
    if (ours[po.first + i].rq == theirs[pt.first + j].rq && L[i][j] == L[i + 1][j + 1] + 1) {
      matched(d, ours, po.first + i, theirs, pt.first + j);
      i++;
      j++;
    } else if (L[i + 1][j] >= L[i][j + 1]) {
      onlyOurs.push_back(po.first + i++);
    } else {
      onlyTheirs.push_back(pt.first + j++);
    }
  }
  while (i < n) onlyOurs.push_back(po.first + i++);
  while (j < m) onlyTheirs.push_back(pt.first + j++);

  size_t oursReads = 0, theirsExtraReads = 0;
  for (size_t k = po.first; k < po.end; k++)
    if (isB2Read(ours[k])) oursReads++;
  for (size_t k : onlyTheirs) {
    const Ev& e = theirs[k];
    if (is(e, 0x40, 0xCD)) note(d, "D2");            // "disable daemon communication", GUI:1794-1799
    else if (is(e, 0xC0, 0xD0)) note(d, "D3");       // unique id reads at exit, GUI:2280-2292
    else if (is(e, 0x40, 0xF1)) note(d, "D5");       // repeated "enter update mode", S:229-244
    else if (isB2Read(e)) {
      if (selection) {
        theirsExtraReads++;
        note(d, "X1");
      } else {
        note(d, "D14");  // the original's own later reads (module re-evaluation, final comparison)
      }
    } else {
      bad(d, "app mode, only the original sends: " + line(e));
    }
  }
  for (size_t k : onlyOurs) {
    const Ev& e = ours[k];
    if (is(e, 0xC0, 0xA6)) {
      // D8 is one read, SPEC B.2 row 12: the last request of a pass of
      // version reads. Anywhere else, or twice in a row, it is not D8.
      bool afterRead = k > po.first && isB2Read(ours[k - 1]);
      bool endsPass = k + 1 >= po.end || !(isB2Read(ours[k + 1]) || is(ours[k + 1], 0xC0, 0xA6));
      if (afterRead && endsPass) note(d, "D8");
      else bad(d, "app mode, a running-image-id read that is not the last request of a pass of version reads: request " + std::to_string(k));
    }
    else if (isUniqueIdRead(e)) note(d, "M4");
    else if (isB2Read(e) && !selection) note(d, "D14");  // the read after every section, B.8 V2
    else bad(d, "app mode, only the engine sends: " + line(e));
  }
  // X1 is exactly one repeated pass: as many extra reads as the engine's pass has.
  if (selection && theirsExtraReads != 0 && theirsExtraReads != oursReads)
    bad(d, "selection: the original has " + std::to_string(theirsExtraReads) + " reads more than the engine's " +
               std::to_string(oursReads) + ", which is not one repeated pass");
}

}  // namespace detail

// `startedInUpdateMode`: the unit was in update mode when both programs started.
inline Diff compareTraces(const std::vector<Ev>& ours, const std::vector<Ev>& theirs, bool startedInUpdateMode) {
  Diff d;
  std::vector<Phase> po = phasesOf(ours), pt = phasesOf(theirs);
  size_t io = 0, it = 0;
  if (startedInUpdateMode) {
    // X2: [SET_CONFIGURATION, 40 F2, 40 F0] to FFFF:FFFE, then the B.2 reads
    // and B.3 "enter update mode" in app mode.
    bool ok = po.size() >= 2 && po[0].kind == 1 && po[0].end - po[0].first == 3 && ours[0].rq == es::setConfig() &&
              ours[1].rq == es::upd(0x40, 0xF2, 0, 0) && ours[2].rq == es::upd(0x40, 0xF0, 0, 0) && po[1].kind == 0;
    if (ok) {
      for (size_t k = po[1].first; k < po[1].end; k++) {
        const Ev& e = ours[k];
        bool last = k + 1 == po[1].end;
        bool known = isB2Read(e) || is(e, 0xC0, 0xA6) || isUniqueIdRead(e) || (is(e, 0x40, 0x33) && k == po[1].first) ||
                     (is(e, 0x40, 0xF1) && last);
        if (!known) {
          ok = false;
          detail::bad(d, "restart of a unit found in update mode: unexpected request " + line(e));
        }
      }
      if (!is(ours[po[1].end - 1], 0x40, 0xF1)) detail::bad(d, "restart of a unit found in update mode does not end with enter update mode");
      detail::enginePasses(d, ours, po[1], 1);
      detail::note(d, "X2", po[0].end - po[0].first + po[1].end - po[1].first);
      io = 2;
    } else {
      detail::bad(d, "the engine did not start with the B.7 restart on a unit found in update mode");
    }
  }
  bool selectionSeen = false;
  while (io < po.size() && it < pt.size()) {
    if (po[io].kind != pt[it].kind || po[io].kind == 2) {
      detail::bad(d, "the two traces fall out of step at request " + std::to_string(po[io].first) + " of ours (" +
                         line(ours[po[io].first]) + ") / " + std::to_string(pt[it].first) + " of theirs (" +
                         line(theirs[pt[it].first]) + ")");
      return d;
    }
    if (po[io].kind == 1) {
      detail::updatePhase(d, ours, po[io], theirs, pt[it]);
    } else {
      detail::appPhase(d, ours, po[io], theirs, pt[it], !selectionSeen && !startedInUpdateMode);
      selectionSeen = true;
    }
    io++;
    it++;
  }
  for (; io < po.size(); io++)
    detail::bad(d, "only the engine has the requests from " + std::to_string(po[io].first) + " on: " + line(ours[po[io].first]));
  for (; it < pt.size(); it++)
    detail::bad(d, "only the original has the requests from " + std::to_string(pt[it].first) + " on: " + line(theirs[pt[it].first]));

  // D15: the original's fixed sleeps are kept as minimums. For every pair of
  // consecutive requests that both programs send, the idle time before the
  // second (end of the first to start of the second, so the time other
  // requests take in between counts) is compared.
  //   - After DETACH the original makes three host port calls and sleeps 7 s
  //     (A:1347, A:1354, DFUF:201); the engine makes one (D7) and waits 7 s.
  //     Required: at least 7 s. The original's extra is the duration the shim
  //     gives its two further port calls.
  //   - After 40 F0 the original's next request is paced by its sleeps and by
  //     the window's one-second timer: sleep 4 (A:1238, XMOS only), sleep 5
  //     (GUI:361, XMOS only), then 12 timer ticks (GUI:492 and the like).
  //     Required of the engine: at least the sum of the sleeps, 21 s after an
  //     XMOS image and 12 s after an FPGA image.
  //   - Before "enter update mode" and before the identify request, when the
  //     request before it is also an app-mode request, the original's time is
  //     the person pressing a button and the window's timers. Not compared.
  //   - Everywhere else the engine must not be quicker than the original.
  bool xmosSession = true;  // the bootloader session the last update-mode request belongs to carried no 40 F4
  size_t sessionScan = 0;
  for (size_t k = 1; k < d.same.size(); k++) {
    size_t o0 = d.same[k - 1].first, o1 = d.same[k].first, t0 = d.same[k - 1].second, t1 = d.same[k].second;
    for (; sessionScan <= o0; sessionScan++) {
      if (isApp(ours[sessionScan])) xmosSession = true;
      if (isUpd(ours[sessionScan]) && is(ours[sessionScan], 0x40, 0xF4)) xmosSession = false;
    }
    uint64_t a = ours[o1].startUs - ours[o0].endUs;
    uint64_t b = theirs[t1].startUs - theirs[t0].endUs;
    const Ev& prev = ours[o0];
    const Ev& next = ours[o1];
    auto shorter = [&](const char* why) {
      d.shorterIntervals++;
      if (d.shorter.size() < 6) {
        char t[260];
        std::snprintf(t, sizeof t, "%.3f s where the original takes %.3f s (%s), before %s", double(a) / 1e6, double(b) / 1e6, why,
                      line(next).c_str());
        d.shorter.push_back(t);
      }
    };
    if (a > b + 1000) d.longerIntervals++;
    if (isUpd(prev) && is(prev, 0x21, 0x00)) {
      if (a < 7000000) shorter("less than the 7 s of DFUF:201");
      else if (a + 1000 < b) {
        d.hostCallIntervals++;
        if (b - a > 1000000) shorter("more than 1 s less than the original after DETACH");
      }
    } else if (isUpd(prev) && is(prev, 0x40, 0xF0)) {
      uint64_t need = xmosSession ? 21000000 : 12000000;
      if (a < need) shorter(xmosSession ? "less than the original's sleeps 4 + 5 + 12 s" : "less than the original's 12 s");
      if (a + 1000 < b) d.guiPacedIntervals++;
    } else if (isApp(prev) && isApp(next) && (is(next, 0x40, 0xF1) || is(next, 0x40, 0x33))) {
      // Also the identify-off at exit: the original sends it when the person answers its last alert.
      d.guiPacedIntervals++;
    } else if (a + 1000 < b) {
      shorter("quicker than the original");
    }
  }
  if (d.longerIntervals) detail::note(d, "D15", d.longerIntervals);
  return d;
}

// ------------------------------------------------------------------ units
//
// Synthetic "older" images. Each is registered with the unit so the simulated
// FPGA or XMOS reports the given version while it holds them.

inline Bytes oldModuleImage(symsim::UnitConfig& c, uint8_t version, uint32_t seed) {
  Bytes img = symsim::makeFpgaImage(341618, seed);
  c.registry.addFpga(img, symsim::FpgaKind::Module, version, "synthetic older module image");
  return img;
}
inline Bytes oldMainImage(symsim::UnitConfig& c, uint8_t version) {
  Bytes img = symsim::makeFpgaImage(594450, 0x4D00 + version);
  c.registry.addFpga(img, symsim::FpgaKind::Main, version, "synthetic older main FPGA image");
  return img;
}
// The four mode images replaced by synthetic ones of version 1.6.<build>; no Ethernet test image.
inline void oldXmos(symsim::UnitConfig& c, uint8_t build) {
  c.xmosImages.clear();
  for (uint32_t id = 1; id <= 4; id++) {
    Bytes img = symsim::makeXmosImage(id, 118000 + id * 1280, 0x51000 + uint32_t(build) * 16 + id);
    symsim::XmosImageInfo info;
    info.version[0] = 1;
    info.version[1] = 6;
    info.version[2] = build;
    info.name = "synthetic older mode image";
    c.registry.addXmos(img, info);
    c.xmosImages.push_back(img);
  }
}

struct Board {
  const char* key;            // SPEC A.3 item 5
  symsim::BoardType type;
  uint8_t rev;
  const char* normalFile;
  const char* safeFile;
  const char* tag;            // name used in flow names
};
// SPEC A.3 item 5 and section C: one board for each of the six module image
// keys, then the other board type of each of the two keys that are chosen by
// hardware revision (board types 2 and 3: revision 7 gives optionfpga_p2, any
// other revision optionfpga_p3). The first six keep their positions; tests
// refer to them by index.
inline const std::vector<Board>& boards() {
  static const std::vector<Board> b = {
      {"optionfpga_p2", symsim::BoardType::AnalogAES, 7, "optionfpga_p2.bin", "SafeFPGAoptionfpga_p2.bin", "optionfpga_p2"},
      {"optionfpga_p3", symsim::BoardType::Optical, 3, "optionfpga_p3.bin", "SafeFPGAoptionfpga_p3.bin", "optionfpga_p3"},
      {"ad16FPGA", symsim::BoardType::AD16, 1, "optionfpga_ad16.bin", "SafeFPGAoptionfpga_ad16.bin", "ad16FPGA"},
      {"da16FPGA", symsim::BoardType::DA16, 1, "optionfpga_da16.bin", "SafeFPGAoptionfpga_da16.bin", "da16FPGA"},
      {"adda16FPGA", symsim::BoardType::ADDA16, 1, "optionfpga_16x16.bin", "SafeFPGAoptionfpga_16x16.bin", "adda16FPGA"},
      {"optionfpga_analog_2x6", symsim::BoardType::TwoBySix, 1, "optionfpga_analog_2x6.bin", "SafeFPGAoptionfpga_analog_2x6.bin",
       "optionfpga_analog_2x6"},
      {"optionfpga_p3", symsim::BoardType::AnalogAES, 3, "optionfpga_p3.bin", "SafeFPGAoptionfpga_p3.bin", "analogaes_rev3_p3"},
      {"optionfpga_p2", symsim::BoardType::Optical, 7, "optionfpga_p2.bin", "SafeFPGAoptionfpga_p2.bin", "optical_rev7_p2"},
  };
  return b;
}

// A unit in Symphony mode, everything current, that needs exactly one module
// section: `slot` (0 or 1) holds `board` with an older image.
//   normal: the other slot is the stage-2 default board, current, 528-byte pages.
//   safe:   the other slot's flash reports 512-byte pages, so the Safe set
//           applies to the whole unit (SPEC A.3 item 4); that slot and the
//           main FPGA already hold their Safe images.
inline symsim::UnitConfig moduleUnit(const Board& board, int slot, bool safe) {
  symsim::UnitConfig c = es::currentUnit(1);
  int other = 1 - slot;
  if (safe) {
    c.mainFpga.image = es::file("SafeFPGAsymphonyiomainfpga.bin");
    c.slot[other].flash.image = es::file(other == 0 ? "SafeFPGAoptionfpga_p3.bin" : "SafeFPGAoptionfpga_ad16.bin");
    c.slot[other].flash.page512 = true;
  }
  c.slot[slot].type = board.type;
  c.slot[slot].hardwareRev = board.rev;
  c.slot[slot].flash.page512 = false;
  c.slot[slot].flash.image = oldModuleImage(c, 0x01, 0x0D00 + uint32_t(slot) * 64 + uint32_t(board.type) * 2 + (safe ? 1 : 0));
  return c;
}

// ------------------------------------------------------------------- flows

struct Flow {
  std::string name;
  std::string what;                  // one line for the report
  symsim::UnitConfig unit;
  bool force = false;
  std::vector<std::string> writes;   // files a clean run must write, in order
  // For each module file in `writes`, in order: the slot (1 or 2) whose flash
  // it must end in. Written here from the unit's configuration, not from a run.
  std::vector<int> moduleSlots;
  // Board type and hardware revision of each module written (SPEC A.3 item 5).
  std::vector<std::pair<int, int>> moduleBoards;
};

inline std::vector<std::string> xmosFiles(uint32_t running) {
  // SPEC A.5.
  const char* S = "SymphonyIOUpgrade.bin";
  const char* A = "SymphonyIOStandaloneUpgrade.bin";
  const char* H = "SymphonyIOHDUpgrade.bin";
  const char* U = "SymphonyIOUSBAudioUpgrade.bin";
  const char* E = "EthernetFunctionalTestUpgrade.bin";
  switch (running) {
    case 2: return {S, H, U, E, A};
    case 3: return {S, A, U, E, H};
    case 4: return {S, H, A, E, U};
    default: return {H, A, U, E, S};
  }
}

inline std::vector<Flow> allFlows() {
  std::vector<Flow> v;
  auto add = [&](const std::string& name, const std::string& what, const symsim::UnitConfig& unit, bool force,
                 std::vector<std::string> writes, std::vector<int> moduleSlots = {}) {
    Flow f;
    f.name = name;
    f.what = what;
    f.unit = unit;
    f.force = force;
    f.writes = std::move(writes);
    f.moduleSlots = std::move(moduleSlots);
    for (int slot : f.moduleSlots)
      f.moduleBoards.push_back({int(unit.slot[slot - 1].type), int(unit.slot[slot - 1].hardwareRev)});
    v.push_back(std::move(f));
  };
  auto plus = [](std::vector<std::string> a, std::initializer_list<const char*> b) {
    for (const char* s : b) a.push_back(s);
    return a;
  };
  const char* modeNames[5] = {"update", "symphony", "standalone", "hd", "usbaudio"};

  // One section.
  add("update-secondary", "owner's unit, plain Update: secondary module only (AD16 6 to F)", es::ownerUnit(), false,
      {"optionfpga_ad16.bin"}, {2});
  // Each module image in each slot, normal and Safe.
  for (int safe = 0; safe < 2; safe++)
    for (int slot = 0; slot < 2; slot++)
      for (const Board& b : boards())
        add(std::string("module-") + (safe ? "safe-" : "") + "slot" + std::to_string(slot + 1) + "-" + b.tag,
            std::string("plain Update: ") + (safe ? b.safeFile : b.normalFile) + " to slot " + std::to_string(slot + 1) + " (board type " +
                std::to_string(int(b.type)) + ", revision " + std::to_string(int(b.rev)) + ")" +
                (safe ? ", other slot reports 512-byte pages" : ""),
            moduleUnit(b, slot, safe != 0), false, {safe ? b.safeFile : b.normalFile}, {slot + 1});
  // Main FPGA, normal and Safe.
  {
    symsim::UnitConfig c = es::currentUnit(1);
    c.mainFpga.image = oldMainImage(c, 0x72);
    add("main-normal", "plain Update: main FPGA 72 to 73", c, false, {"symphonyiomainfpga.bin"});
  }
  {
    symsim::UnitConfig c = es::currentUnit(1);
    c.slot[0].flash.image = es::file("SafeFPGAoptionfpga_p3.bin");
    c.slot[1].flash.image = es::file("SafeFPGAoptionfpga_ad16.bin");
    c.slot[1].flash.page512 = true;
    add("main-safe", "plain Update: main FPGA 73 to Safe 74 (slot 2 reports 512-byte pages)", c, false,
        {"SafeFPGAsymphonyiomainfpga.bin"});
  }
  // Force from each running mode: five XMOS images in that mode's order, then the main FPGA.
  for (uint32_t id = 1; id <= 4; id++)
    add(std::string("force-") + modeNames[id], std::string("Force Updates, unit running its ") + symfw::modeName(id) + " image",
        es::currentUnit(id), true, plus(xmosFiles(id), {"symphonyiomainfpga.bin"}));
  // Force with the Safe family; the 512-byte-page module is not forced (GUI:1192-1224).
  {
    symsim::UnitConfig c = es::currentUnit(1);
    c.mainFpga.image = es::file("SafeFPGAsymphonyiomainfpga.bin");
    c.slot[0].flash.image = es::file("SafeFPGAoptionfpga_p3.bin");
    c.slot[1].flash.image = es::file("SafeFPGAoptionfpga_ad16.bin");
    c.slot[1].flash.page512 = true;
    add("force-safe", "Force Updates, Safe family (slot 2 reports 512-byte pages)", c, true,
        plus(xmosFiles(1), {"SafeFPGAsymphonyiomainfpga.bin"}));
  }
  // Plain Update of the five XMOS images only, from each running mode.
  for (uint32_t id = 1; id <= 4; id++) {
    symsim::UnitConfig c = es::currentUnit(id);
    oldXmos(c, 0x45);
    add(std::string("xmos-") + modeNames[id],
        std::string("plain Update: XMOS 1.6.45 to 1.6.48, unit running its ") + symfw::modeName(id) + " image", c, false,
        xmosFiles(id));
  }
  // A unit whose XMOS cannot report module flash page size (1.6.x below
  // build 0x43, SPEC A.3 items 3 and 7): XMOS images first, FPGA rows decided
  // from the read that follows. The original starts this without Update being
  // pressed (D10); the requests are the same.
  {
    symsim::UnitConfig c = es::currentUnit(1);
    oldXmos(c, 0x40);
    add("xmos-cannot-report", "plain Update: XMOS 1.6.40 (cannot report page size), FPGAs current", c, false, xmosFiles(1));
    symsim::UnitConfig o = es::ownerUnit();
    oldXmos(o, 0x40);
    add("xmos-cannot-report-module", "plain Update: XMOS 1.6.40 and the owner's secondary module (AD16 at 6)", o, false,
        plus(xmosFiles(1), {"optionfpga_ad16.bin"}), {2});
  }
  // Everything.
  add("everything", "plain Update: five XMOS images, main FPGA 72, Optical rev 7 at 32, 2x6 at 5",
      symref::makeFlow("everything").unit, false,
      plus(xmosFiles(1), {"symphonyiomainfpga.bin", "optionfpga_p2.bin", "optionfpga_analog_2x6.bin"}), {1, 2});
  // Unit found in update mode.
  add("update-mode-start", "unit found in update mode, images otherwise current", es::currentUnit(0), false, xmosFiles(0));
  {
    symsim::UnitConfig c = symref::makeFlow("everything").unit;
    c.bootSelector = 0;
    add("update-mode-start-everything", "unit found in update mode and needing everything", c, false,
        plus(xmosFiles(0), {"symphonyiomainfpga.bin", "optionfpga_p2.bin", "optionfpga_analog_2x6.bin"}), {1, 2});
  }
  return v;
}

// -------------------------------------------------------- a run of each side

struct Ours {
  std::unique_ptr<es::Rig> rig;
  symfw::FlowResult result;
  std::vector<std::string> wrote;   // files of the sections that ran, in order
};
inline Ours runOurs(const Flow& f, const std::string& tag) {
  Ours o;
  o.rig.reset(new es::Rig(f.unit, "cmp-" + tag + "-" + f.name));
  o.result = o.rig->eng().update(f.force);
  for (const symfw::SectionResult& s : o.result.sections)
    if (s.outcome != symfw::SectionResult::Outcome::Skipped) o.wrote.push_back(s.file);
  return o;
}
inline symref::FlowRun runTheirs(const Flow& f, bool interfaceObjectsPresent) {
  symref::FlowSpec spec;
  spec.name = f.name;
  spec.description = f.what;
  spec.unit = f.unit;
  spec.script.force = f.force;
  symref::ShimConfig shim;
  shim.interfaceObjects = interfaceObjectsPresent ? symref::InterfaceObjects::Present : symref::InterfaceObjects::Absent;
  return symref::runFlow(spec, shim);
}

// One line of the report table.
struct Row {
  std::string flow, what;
  size_t ours = 0, theirs = 0, theirsAbsent = 0;
  std::map<std::string, size_t> by;
  size_t unmatched = 0;
  bool flashesEqual = false, selectorEqual = false;
  uint32_t selector = 0, restore = 0;
  uint16_t pid = 0;
  std::string theirOutcome, theirAbsentOutcome;
  size_t sections = 0;
  bool deterministic = false;
  bool absentWroteNothing = false;
};
inline std::vector<Row>& rows() {
  static std::vector<Row> r;
  return r;
}

// One line of the "start image" table: the engine's startImage(id) against
// Apogee's DFUClass::SymphonyIOSetImage(id) (DFUF:416-480).
struct StartRow {
  uint32_t runningId = 0, id = 0;
  size_t ours = 0, theirs = 0, theirsAbsent = 0;
  std::map<std::string, size_t> by;
  size_t unmatched = 0;
  bool stateEqual = false;
  uint32_t selector = 0, restore = 0;
  uint16_t pid = 0;
  bool absentStayedInUpdateMode = false;
  bool deterministic = false;
};
inline std::vector<StartRow>& startRows() {
  static std::vector<StartRow> r;
  return r;
}

}  // namespace cmp
