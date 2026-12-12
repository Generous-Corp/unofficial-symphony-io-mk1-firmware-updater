#include "log.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <cctype>

namespace symfw {

const char* toString(Io io) {
  switch (io) {
    case Io::Ok: return "OK";
    case Io::Timeout: return "TIMEOUT";
    case Io::Stall: return "STALL";
    case Io::NoDevice: return "NO-DEVICE";
    case Io::NotResponding: return "NOT-RESPONDING";
    case Io::TransferError: return "TRANSFER-ERROR";
    case Io::NotOpen: return "NOT-OPEN";
    case Io::ExclusiveAccess: return "EXCLUSIVE-ACCESS";
    case Io::HostError: return "HOST-ERROR";
  }
  return "?";
}

std::string hexBytes(const uint8_t* p, size_t n) {
  if (n == 0) return "-";
  static const char* d = "0123456789ABCDEF";
  std::string s;
  s.reserve(n * 3);
  for (size_t i = 0; i < n; i++) {
    if (i) s.push_back(' ');
    s.push_back(d[p[i] >> 4]);
    s.push_back(d[p[i] & 15]);
  }
  return s;
}
std::string hexBytes(const Bytes& b) { return hexBytes(b.data(), b.size()); }
std::string setupBytes(const Setup& s) {
  uint8_t b[8] = {s.bmRequestType,      s.bRequest,          uint8_t(s.wValue & 0xFF), uint8_t(s.wValue >> 8),
                  uint8_t(s.wIndex & 0xFF), uint8_t(s.wIndex >> 8), uint8_t(s.wLength & 0xFF),
                  uint8_t(s.wLength >> 8)};
  return hexBytes(b, 8);
}
std::string hex8(uint8_t v) {
  char b[8];
  std::snprintf(b, sizeof b, "%02X", v);
  return b;
}
std::string hex16(uint16_t v) {
  char b[8];
  std::snprintf(b, sizeof b, "%04X", v);
  return b;
}
std::string hex32(uint32_t v) {
  char b[16];
  std::snprintf(b, sizeof b, "%08X", v);
  return b;
}

Log::~Log() {
  if (file_) {
    if (midLine_) std::fputc('\n', file_);
    std::fclose(file_);
  }
}

bool Log::open(const std::string& path) {
  if (file_) std::fclose(file_);
  file_ = std::fopen(path.c_str(), "w");
  path_ = path;
  seq_ = 0;
  midLine_ = false;
  if (!file_) return false;
  put("symfw-log 1", true);
  return true;
}

void Log::put(const std::string& s, bool newline) {
  if (!file_) return;
  std::fwrite(s.data(), 1, s.size(), file_);
  if (newline) std::fputc('\n', file_);
  std::fflush(file_);
  midLine_ = !newline;
  if (sink_) {
    pending_ += s;
    if (newline) {
      std::string line;
      line.swap(pending_);
      sink_(line);
    }
  }
}

void Log::header(const std::string& key, const std::string& value) {
  if (midLine_) put("", true);
  put("H " + key + ": " + value, true);
}

uint64_t Log::requestBegin(uint64_t tUs, uint16_t vid, uint16_t pid, const Setup& setup, const Bytes& out,
                           uint32_t noDataMs, uint32_t completionMs) {
  if (midLine_) put("", true);
  seq_++;
  std::ostringstream os;
  os << "R " << seq_ << " t=" << tUs << " " << hex16(vid) << ":" << hex16(pid) << " " << setupBytes(setup)
     << " out=" << hexBytes(out) << " to=" << noDataMs << "/" << completionMs << "ms ->";
  put(os.str(), false);
  return seq_;
}

void Log::requestEnd(const Transfer& reply) {
  std::ostringstream os;
  os << " " << toString(reply.io) << " n=" << reply.transferred << " in=" << hexBytes(reply.data)
     << " dur=" << reply.durationUs << "us";
  if (reply.native) os << " native=0x" << hex32(reply.native);
  put(os.str(), true);
}

void Log::line(char kind, uint64_t tUs, const std::string& text) {
  if (midLine_) put("", true);
  std::string clean = text;
  for (char& c : clean)
    if (c == '\n' || c == '\r') c = ' ';
  std::ostringstream os;
  os << kind << " t=" << tUs << " " << clean;
  put(os.str(), true);
}

// ------------------------------------------------------------------ parsing

size_t ParsedLog::count(char kind) const {
  size_t n = 0;
  for (const std::string& l : lines)
    if (l.size() > 1 && l[0] == kind && l[1] == ' ') n++;
  return n;
}

namespace {
bool parseHexList(const std::string& text, Bytes& out) {
  out.clear();
  if (text == "-") return true;
  std::istringstream is(text);
  std::string tok;
  while (is >> tok) {
    if (tok.size() != 2) return false;
    char* end = nullptr;
    unsigned long v = std::strtoul(tok.c_str(), &end, 16);
    if (*end) return false;
    out.push_back(uint8_t(v));
  }
  return true;
}
// Text between `key` and the next " <nextKey>" (or end of line).
bool field(const std::string& line, const std::string& key, const std::string& nextKey, std::string& out) {
  size_t a = line.find(key);
  if (a == std::string::npos) return false;
  a += key.size();
  size_t b = nextKey.empty() ? std::string::npos : line.find(nextKey, a);
  out = line.substr(a, b == std::string::npos ? std::string::npos : b - a);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return true;
}
}  // namespace

bool parseLog(const std::string& path, ParsedLog& out, std::string& error) {
  out = ParsedLog();
  std::ifstream f(path);
  if (!f) {
    error = "cannot open " + path;
    return false;
  }
  std::string line;
  bool first = true;
  while (std::getline(f, line)) {
    out.lines.push_back(line);
    if (first) {
      first = false;
      if (line != "symfw-log 1") {
        error = "not a symfw log";
        return false;
      }
      continue;
    }
    if (line.rfind("H ", 0) == 0) {
      size_t c = line.find(": ");
      if (c == std::string::npos) {
        error = "bad header line: " + line;
        return false;
      }
      out.header.push_back({line.substr(2, c - 2), line.substr(c + 2)});
    } else if (line.rfind("R ", 0) == 0) {
      LoggedRequest r;
      unsigned long long seq = 0, t = 0;
      unsigned vid = 0, pid = 0;
      int used = 0;
      if (std::sscanf(line.c_str(), "R %llu t=%llu %4x:%4x %n", &seq, &t, &vid, &pid, &used) < 4) {
        error = "bad request line: " + line;
        return false;
      }
      r.seq = seq;
      r.tUs = t;
      r.vid = uint16_t(vid);
      r.pid = uint16_t(pid);
      Bytes setup;
      std::string s, o, to;
      if (!field(line, std::string(line, 0, size_t(used)), " out=", s) || !parseHexList(s, setup) ||
          setup.size() != 8 || !field(line, " out=", " to=", o) || !parseHexList(o, r.out) ||
          !field(line, " to=", "ms ->", to) ||
          std::sscanf(to.c_str(), "%u/%u", &r.noDataMs, &r.completionMs) != 2) {
        error = "bad request line: " + line;
        return false;
      }
      r.setup.bmRequestType = setup[0];
      r.setup.bRequest = setup[1];
      r.setup.wValue = uint16_t(setup[2] | (setup[3] << 8));
      r.setup.wIndex = uint16_t(setup[4] | (setup[5] << 8));
      r.setup.wLength = uint16_t(setup[6] | (setup[7] << 8));
      std::string rest;
      if (field(line, "ms ->", "", rest) && !rest.empty()) {
        std::string res, n, in, dur;
        std::istringstream is(rest);
        is >> res;
        if (!field(rest, " n=", " in=", n) || !field(rest, " in=", " dur=", in) ||
            !field(rest, " dur=", "us", dur) || !parseHexList(in, r.in)) {
          error = "bad reply part: " + line;
          return false;
        }
        r.result = res;
        r.transferred = uint32_t(std::strtoul(n.c_str(), nullptr, 10));
        r.durationUs = std::strtoull(dur.c_str(), nullptr, 10);
        r.complete = true;
      }
      out.requests.push_back(r);
    }
  }
  return true;
}

namespace {

bool isHex8(const std::string& s) {
  if (s.size() != 8) return false;
  for (char c : s)
    if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  return true;
}

bool readLocation(const std::string& line, uint32_t& location) {
  const std::string marker = " at location ";
  size_t p = line.find(marker);
  if (p == std::string::npos) return false;
  p += marker.size();
  if (p + 8 > line.size() || !isHex8(line.substr(p, 8))) return false;
  if (p + 8 < line.size() && line[p + 8] != ' ') return false;
  location = uint32_t(std::strtoul(line.substr(p, 8).c_str(), nullptr, 16));
  return true;
}

bool oneByteRead(const LoggedRequest& r, uint8_t bm, uint8_t request, uint16_t index, uint8_t& value) {
  if (!r.complete || r.result != "OK" || r.vid != 0x0C60 || r.setup.bmRequestType != bm ||
      r.setup.bRequest != request || r.setup.wValue != 0 || r.setup.wIndex != index || r.setup.wLength != 1 ||
      r.transferred != 1 || r.in.size() != 1)
    return false;
  value = r.in[0];
  return true;
}

bool threeByteRead(const LoggedRequest& r, uint8_t request, uint16_t index, uint8_t& value) {
  if (!r.complete || r.result != "OK" || r.vid != 0x0C60 || r.setup.bmRequestType != 0xC0 ||
      r.setup.bRequest != request || r.setup.wValue != 0 || r.setup.wIndex != index || r.setup.wLength != 3 ||
      r.transferred != 3 || r.in.size() != 3 || r.in[1] != 0 || r.in[2] != 0)
    return false;
  value = r.in[0];
  return true;
}

}  // namespace

bool parseRecoveryLog(const std::string& path, RecoveryRecord& out, std::string& error) {
  // A log still being written, or one cut off without its final newline, is
  // never evidence for a recovery write.
  std::ifstream raw(path, std::ios::binary);
  if (!raw) {
    error = "cannot open " + path;
    return false;
  }
  raw.seekg(0, std::ios::end);
  std::streamoff size = raw.tellg();
  if (size <= 0) {
    error = "the recovery log is empty";
    return false;
  }
  raw.seekg(size - 1);
  char last = 0;
  raw.get(last);
  if (last != '\n') {
    error = "the recovery log is truncated (no final newline)";
    return false;
  }

  ParsedLog p;
  if (!parseLog(path, p, error)) return false;
  if (p.lines.empty() || p.lines.front() != "symfw-log 1") {
    error = "the recovery log has no valid symfw header";
    return false;
  }
  uint64_t previousTime = 0;
  uint64_t expectedSeq = 1;
  bool flowStart = false, flowStop = false, stop = false, verified = false;
  int selectedCount = 0, sectionCount = 0, sectionSlot = -1, typeCount = 0, block0Count = 0;
  uint32_t location = 0;
  int beforeSnapshotCount = 0;
  std::string beforeSnapshot;
  for (size_t lineIndex = 0; lineIndex < p.lines.size(); lineIndex++) {
    const std::string& line = p.lines[lineIndex];
    if (lineIndex == 0) continue;
    if (line.empty()) {
      error = "the recovery log contains an empty line";
      return false;
    }
    char kind = line[0];
    if (line.size() < 2 || line[1] != ' ' || std::string("HRAWNPSDE").find(kind) == std::string::npos) {
      error = "the recovery log contains an unknown or malformed line";
      return false;
    }
    if (kind == 'R') {
      if (expectedSeq > p.requests.size()) {
        error = "the recovery log contains a truncated or out-of-order request";
        return false;
      }
      const LoggedRequest& r = p.requests[expectedSeq - 1];
      if (!r.complete || r.seq != expectedSeq || r.tUs < previousTime) {
        error = "the recovery log contains a truncated or out-of-order request";
        return false;
      }
      previousTime = r.tUs;
      expectedSeq++;
    }
    if (line.rfind("S t=", 0) == 0) {
      if (line.find("flow start: flash") != std::string::npos) flowStart = true;
      if (line.find("flow end: flash stopped") != std::string::npos) flowStop = true;
      if (line.find("flow end: flash completed") != std::string::npos) verified = true;
      if (line.find("B.8 V2/V3:") != std::string::npos && line.find("verified") != std::string::npos) verified = true;
      if (line.find("unit selected:") != std::string::npos) {
        if (++selectedCount != 1 || !readLocation(line, location)) {
          error = "the recovery log has an invalid unit location";
          return false;
        }
      }
      if (line.find("section start:") != std::string::npos) {
        bool primary = line.find("to the primary module flash") != std::string::npos;
        bool secondary = line.find("to the secondary module flash") != std::string::npos;
        if (++sectionCount != 1 || primary == secondary) {
          error = "the recovery log does not identify exactly one module section";
          return false;
        }
        sectionSlot = primary ? 0 : 1;
      }
    }
    if (line.rfind("P t=", 0) == 0 && line.find("before entering update mode: ") != std::string::npos) {
      if (++beforeSnapshotCount != 1) {
        error = "the recovery log has more than one pre-write snapshot";
        return false;
      }
      const std::string marker = "before entering update mode: ";
      beforeSnapshot = line.substr(line.find(marker) + marker.size());
    }
    if (kind == 'E' && line.find("stop (") != std::string::npos) stop = true;
  }
  if (expectedSeq != p.requests.size() + 1 || !flowStart || !flowStop || !stop || verified || selectedCount != 1 ||
      sectionCount != 1 || beforeSnapshotCount != 1) {
    error = "the recovery log is not one complete, stopped, unverified flash run";
    return false;
  }
  if (p.requests.empty()) {
    error = "the recovery log has no requests";
    return false;
  }

  int imageType = -1;
  size_t typeIndex = p.requests.size(), blockIndex = p.requests.size();
  for (size_t i = 0; i < p.requests.size(); i++) {
    const LoggedRequest& r = p.requests[i];
    if (r.setup.bmRequestType == 0x40 && r.setup.bRequest == 0xF4 && r.vid == 0xFFFF && r.pid == 0xFFFE) {
      if (!r.complete || r.result != "OK" || r.setup.wLength != 0 || ++typeCount != 1) {
        error = "the recovery log has an invalid module image-type request";
        return false;
      }
      imageType = r.setup.wValue;
      typeIndex = i;
    }
    if (r.vid == 0xFFFF && r.pid == 0xFFFE && r.setup.bmRequestType == 0x21 && r.setup.bRequest == 1 &&
        r.setup.wValue == 0 && r.setup.wIndex == 0 && r.setup.wLength == 64 && r.out.size() == 64) {
      if (!r.complete || r.result != "OK" || r.transferred != 64 || ++block0Count != 1) {
        error = "the recovery log has an invalid block 0 request";
        return false;
      }
      blockIndex = i;
    }
  }
  if (sectionSlot < 0 || typeCount != 1 || block0Count != 1 || typeIndex >= blockIndex ||
      imageType != sectionSlot + 2) {
    error = "the recovery log does not contain block 0 for the named module slot";
    return false;
  }

  RecoveryRecord record;
  record.location = location;
  record.slot = sectionSlot;
  bool board = false, revision = false, status = false, version = false;
  for (size_t i = 0; i < typeIndex; i++) {
    const LoggedRequest& r = p.requests[i];
    uint8_t value = 0;
    if (oneByteRead(r, 0xC0, 0xA1, uint16_t(sectionSlot), value)) {
      if (board) { error = "the recovery log reads the board type more than once"; return false; }
      record.boardType = value; board = true;
    }
    if (oneByteRead(r, 0xC0, uint8_t(0xF2 + sectionSlot), 0, value)) {
      if (status) { error = "the recovery log reads flash status more than once"; return false; }
      record.flashStatus = value; status = true;
    }
    if (threeByteRead(r, 0xA0, uint16_t(5 + sectionSlot), value)) {
      if (revision) { error = "the recovery log reads hardware revision more than once"; return false; }
      record.hardwareRevision = value; revision = true;
    }
    if (threeByteRead(r, 0xA0, uint16_t(2 + sectionSlot), value)) {
      if (version) { error = "the recovery log reads module version more than once"; return false; }
      record.moduleVersion = value; version = true;
    }
  }
  if (!board || !revision || !status || !version) {
    error = "the recovery log does not contain all four recorded module values before block 0";
    return false;
  }
  std::string expected = "slot " + std::to_string(sectionSlot + 1) + ": board type " +
                         std::to_string(int(record.boardType)) + " rev " + hex8(record.hardwareRevision) +
                         " fpga " + hex8(record.moduleVersion) + " flash status " + hex8(record.flashStatus);
  if (beforeSnapshot.find(expected) == std::string::npos) {
    error = "the recovery log snapshot does not agree with its recorded requests";
    return false;
  }
  out = record;
  return true;
}

}  // namespace symfw
