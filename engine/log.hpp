// One plain-text log per run. Every line is flushed when it is written.
//
// Line kinds (first field):
//   H  header: tool version, arguments, transport, wall-clock start
//   R  one control request and its complete reply (SPEC R4). The part up to
//      "->" is written and flushed BEFORE the request is sent; the reply is
//      appended when the call returns, so a crash leaves the request visible.
//   A  a host call that is not a control request (open, close, re-enumerate)
//   W  a wait, with its reason
//   D  a decision, with its reason
//   S  a state change of the unit or of the flow
//   P  a snapshot of what the unit reports (before / after)
//   E  a stop: the three sentences of SPEC E.6
//   N  a note
//
// Request line:
//   R <seq> t=<us> <VVVV:PPPP> <8 setup bytes> out=<hex|-> to=<noData>/<completion>ms -> <result> n=<bytes> in=<hex|-> dur=<us>us
#pragma once
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "transport.hpp"

namespace symfw {

std::string hexBytes(const Bytes& bytes);           // "01 06 48", "-" if empty
std::string hexBytes(const uint8_t* p, size_t n);
std::string setupBytes(const Setup& s);             // the eight setup bytes, SPEC notation
std::string hex16(uint16_t v);                      // "0C60"
std::string hex32(uint32_t v);                      // "01130000"
std::string hex8(uint8_t v);                        // "0F"

class Log {
 public:
  Log() = default;
  ~Log();
  Log(const Log&) = delete;
  Log& operator=(const Log&) = delete;

  // Opens (truncates) the file. Returns false if it cannot be created.
  bool open(const std::string& path);
  const std::string& path() const { return path_; }
  bool isOpen() const { return file_ != nullptr; }

  void header(const std::string& key, const std::string& value);
  // Request, part one (before sending). Returns the sequence number.
  uint64_t requestBegin(uint64_t tUs, uint16_t vid, uint16_t pid, const Setup& setup, const Bytes& out,
                        uint32_t noDataMs, uint32_t completionMs);
  // Request, part two (after the call returned).
  void requestEnd(const Transfer& reply);
  void line(char kind, uint64_t tUs, const std::string& text);

  uint64_t requests() const { return seq_; }

  // Optional: receives every complete line as it is written to the file (the
  // app's live log). Called on the thread that writes the log. A request line
  // is passed once its reply part has been written. The file is unchanged.
  void setSink(std::function<void(const std::string&)> sink) { sink_ = std::move(sink); }

 private:
  void put(const std::string& s, bool newline);
  std::function<void(const std::string&)> sink_;
  std::string pending_;
  FILE* file_ = nullptr;
  std::string path_;
  uint64_t seq_ = 0;
  bool midLine_ = false;
};

// ---- reading a log back (used by the tests and by anyone auditing a run) ----
struct LoggedRequest {
  uint64_t seq = 0;
  uint64_t tUs = 0;
  uint16_t vid = 0, pid = 0;
  Setup setup;
  Bytes out;
  uint32_t noDataMs = 0, completionMs = 0;
  bool complete = false;  // the reply part is present
  std::string result;
  uint32_t transferred = 0;
  Bytes in;
  uint64_t durationUs = 0;
};
struct ParsedLog {
  std::vector<std::pair<std::string, std::string>> header;
  std::vector<LoggedRequest> requests;
  std::vector<std::string> lines;  // every line, as written
  size_t count(char kind) const;
};
bool parseLog(const std::string& path, ParsedLog& out, std::string& error);

// The four values captured by B.3 row 2 before a module download. This is
// accepted for recovery only when it can be reconstructed from a complete,
// stopped engine log that sent block 0 for the same slot and location.
struct RecoveryRecord {
  uint32_t location = 0;
  int slot = -1;
  uint8_t boardType = 0;
  uint8_t hardwareRevision = 0;
  uint8_t flashStatus = 0;
  uint8_t moduleVersion = 0;
};

bool parseRecoveryLog(const std::string& path, RecoveryRecord& out, std::string& error);

}  // namespace symfw
