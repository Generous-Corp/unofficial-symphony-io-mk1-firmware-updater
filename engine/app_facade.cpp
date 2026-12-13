// C interface of the engine for the app. See app_facade.h.
#include "app_facade.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "engine.hpp"
#include "real_transport.hpp"
#ifdef SYMFW_FACADE_SIM
#include "sim_transport.hpp"
#endif

using namespace symfw;

struct symfw_session {
  symfw_callbacks cb{};
  std::string imagesDir;
  Log log;
  std::unique_ptr<ImageStore> images;
  std::unique_ptr<Transport> transport;
#ifdef SYMFW_FACADE_SIM
  std::unique_ptr<symsim::Unit> simUnit;
#endif
};

namespace {

// Every log line also goes to the app (its Log window).
void installSink(symfw_session* s) {
  s->log.setSink([s](const std::string& line) {
    if (s->cb.log_line) s->cb.log_line(s->cb.ctx, line.c_str());
  });
}

// ---------------------------------------------------------------- JSON
class Json {
 public:
  Json& raw(const std::string& s) {
    comma();
    out_ += s;
    return *this;
  }
  Json& key(const char* k) {
    comma();
    str(k);
    out_ += ':';
    pendingValue_ = true;
    return *this;
  }
  Json& value(const std::string& s) {
    comma();
    str(s);
    return *this;
  }
  Json& value(const char* s) { return value(std::string(s ? s : "")); }
  Json& value(bool b) {
    comma();
    out_ += b ? "true" : "false";
    return *this;
  }
  Json& value(int64_t n) {
    comma();
    out_ += std::to_string(n);
    return *this;
  }
  Json& value(uint32_t n) { return value(int64_t(n)); }
  Json& value(int n) { return value(int64_t(n)); }
  Json& value(uint8_t n) { return value(int64_t(n)); }
  Json& value(uint16_t n) { return value(int64_t(n)); }
  Json& begin(char c) {
    comma();
    out_ += c;
    first_ = true;
    return *this;
  }
  Json& end(char c) {
    out_ += c;
    first_ = false;
    pendingValue_ = false;
    return *this;
  }
  template <typename T>
  Json& field(const char* k, const T& v) {
    key(k);
    return value(v);
  }
  const std::string& text() const { return out_; }

 private:
  void comma() {
    if (pendingValue_) {
      pendingValue_ = false;
      return;
    }
    if (!first_ && !out_.empty()) out_ += ',';
    first_ = false;
  }
  void str(const std::string& s) {
    out_ += '"';
    for (unsigned char c : s) {
      switch (c) {
        case '"': out_ += "\\\""; break;
        case '\\': out_ += "\\\\"; break;
        case '\n': out_ += "\\n"; break;
        case '\r': out_ += "\\r"; break;
        case '\t': out_ += "\\t"; break;
        default:
          if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            out_ += b;
          } else {
            out_ += char(c);
          }
      }
    }
    out_ += '"';
  }
  std::string out_;
  bool first_ = true;
  bool pendingValue_ = false;
};

char* dup(const std::string& s) {
  char* p = static_cast<char*>(std::malloc(s.size() + 1));
  if (!p) return nullptr;
  std::memcpy(p, s.c_str(), s.size() + 1);
  return p;
}

void setError(char** error, const std::string& text) {
  if (error) *error = dup(text);
}

const char* markText(Mark m) {
  switch (m) {
    case Mark::No: return "no";
    case Mark::Yes: return "yes";
    case Mark::Unknown: return "unknown";
    case Mark::NotApplicable: return "notApplicable";
  }
  return "unknown";
}

const char* pageText(PageSize p) {
  switch (p) {
    case PageSize::P528: return "528";
    case PageSize::P512: return "512";
    case PageSize::Unknown: return "unknown";
  }
  return "unknown";
}

const char* targetText(Target t) {
  switch (t) {
    case Target::None: return "none";
    case Target::Xmos: return "xmos";
    case Target::MainFpga: return "main";
    case Target::Slot1: return "slot1";
    case Target::Slot2: return "slot2";
  }
  return "none";
}

const char* outcomeText(SectionResult::Outcome o) {
  switch (o) {
    case SectionResult::Outcome::Skipped: return "skipped";
    case SectionResult::Outcome::Verified: return "verified";
    case SectionResult::Outcome::SentUnconfirmable: return "sentUnconfirmable";
    case SectionResult::Outcome::Failed: return "failed";
  }
  return "failed";
}

void writeBytes(Json& j, const char* k, const uint8_t* p, size_t n) {
  j.key(k).begin('[');
  for (size_t i = 0; i < n; i++) j.value(p[i]);
  j.end(']');
}
void writeBools(Json& j, const char* k, const bool* p, size_t n) {
  j.key(k).begin('[');
  for (size_t i = 0; i < n; i++) j.value(p[i]);
  j.end(']');
}

void writeReads(Json& j, const char* k, const Reads& r) {
  j.key(k).begin('{');
  j.field("have", r.have).field("pid", r.pid);
  writeBytes(j, "xmos", r.xmos, 3);
  j.field("mainFpga", r.mainFpga);
  writeBytes(j, "boardType", r.boardType, 2);
  writeBools(j, "statusRead", r.statusRead, 2);
  writeBytes(j, "status", r.status, 2);
  writeBools(j, "revRead", r.revRead, 2);
  writeBytes(j, "hwRev", r.hwRev, 2);
  writeBools(j, "moduleRead", r.moduleRead, 2);
  writeBytes(j, "moduleFpga", r.moduleFpga, 2);
  j.field("imageIdRead", r.imageIdRead).field("imageId", r.imageId);
  j.field("text", r.have ? describe(r) : std::string());
  j.end('}');
}

void writeImage(Json& j, const char* k, const ImageSpec* image) {
  j.key(k);
  if (!image) {
    j.raw("null");
    return;
  }
  j.begin('{').field("file", image->file).field("safe", image->safe);
  writeBytes(j, "version", image->version, 3);
  j.end('}');
}

void writeDecision(Json& j, const char* k, const Decision& d) {
  j.key(k).begin('{');
  j.field("canReport", d.canReport).field("safe", d.safe).field("safeReason", d.safeReason);
  j.field("xmos", markText(d.xmos)).field("xmosReason", d.xmosReason);
  writeImage(j, "xmosImage", findXmosImage(1));
  writeImage(j, "mainImage", d.mainImage);
  j.field("main", markText(d.main)).field("mainReason", d.mainReason);
  j.key("module").begin('[');
  for (const ModuleDecision& m : d.module) {
    j.begin('{').field("installed", m.installed).field("pageSize", pageText(m.pageSize)).field("key", m.key);
    writeImage(j, "image", m.image);
    j.field("mark", markText(m.mark)).field("doNotForce", m.doNotForce).field("reason", m.reason);
    j.end('}');
  }
  j.end(']');
  j.end('}');
}

void writeSection(Json& j, const SectionResult& s) {
  j.begin('{').field("name", s.name).field("file", s.file).field("target", targetText(s.target));
  j.field("endId", s.endId).field("outcome", outcomeText(s.outcome)).field("note", s.note).end('}');
}

std::string resultJson(const char* flow, const FlowResult& r, const std::string& logPath) {
  Json j;
  j.begin('{');
  j.field("flow", flow).field("ok", r.ok).field("summary", r.summary).field("log", logPath);
  j.key("stop").begin('{').field("where", toString(r.stop.where)).field("what", r.stop.what);
  j.field("condition", r.stop.condition).field("next", r.stop.next).end('}');
  j.key("devices").begin('[');
  for (const DeviceInfo& d : r.devices) {
    j.begin('{').field("vid", d.vid).field("pid", d.pid).field("bcdDevice", d.bcdDevice).field("location", d.location);
    j.field("product", d.productName).field("registryError", d.registryError).end('}');
  }
  j.end(']');
  j.key("holders").begin('[');
  for (const HolderFinding& h : r.holders) j.begin('{').field("what", h.what).field("detail", h.detail).end('}');
  j.end(']');
  j.key("findings").begin('[');
  for (const std::string& f : r.findings) j.value(f);
  j.end(']');
  writeReads(j, "before", r.before);
  writeReads(j, "after", r.after);
  writeDecision(j, "decision", r.decision);
  Decision afterDecision = r.after.have ? decide(r.after) : Decision();
  j.field("haveAfterDecision", r.after.have);
  writeDecision(j, "afterDecision", afterDecision);
  j.key("sections").begin('[');
  for (const SectionResult& s : r.sections) writeSection(j, s);
  j.end(']');
  j.field("fullyVerified", r.fullyVerified);
  j.end('}');
  return j.text();
}

std::string failureJson(const char* flow, const std::string& what, const std::string& logPath) {
  FlowResult r;
  r.ok = false;
  r.stop.where = Where::Refusal;
  r.stop.what = what;
  r.stop.condition = "Nothing was sent to the unit.";
  r.stop.next = "Quit the updater and open it again.";
  return resultJson(flow, r, logPath);
}

void emit(symfw_session* s, const std::string& json) {
  if (s->cb.event) s->cb.event(s->cb.ctx, json.c_str());
}

EngineOptions makeOptions(symfw_session* s, unsigned location) {
  EngineOptions o;
  o.location = location;
  o.tellUser = [s](const std::string& m) {
    Json j;
    j.begin('{').field("event", "tell").field("text", m).end('}');
    emit(s, j.text());
  };
  o.status = [s](int percent, const std::string& text) {
    Json j;
    j.begin('{').field("event", "status").field("percent", percent).field("text", text).end('}');
    emit(s, j.text());
  };
  o.keepAwake = [s](bool on) -> std::string {
    if (!s->cb.keep_awake) return "the app supplied no way to keep the Mac awake";
    char reason[256] = {0};
    int rc = s->cb.keep_awake(s->cb.ctx, on ? 1 : 0, reason, sizeof reason);
    reason[sizeof reason - 1] = 0;
    if (rc == 0) return "";
    return reason[0] ? std::string(reason) : std::string("keep-awake request failed");
  };
  o.writeWindow = [s](bool inside) -> std::string {
    Json j;
    j.begin('{').field("event", "write-window").field("inside", inside).end('}');
    emit(s, j.text());
    return inside ? "the app refuses Quit and closing its window from here" : "the app allows Quit again";
  };
  o.sectionWrite = [s](const std::string& label, Target t, const std::string& file) {
    Json j;
    j.begin('{').field("event", "section-write").field("label", label).field("target", targetText(t));
    j.field("file", file).end('}');
    emit(s, j.text());
  };
  o.sectionDone = [s](const SectionResult& section, const Reads& now) {
    Json j;
    j.begin('{').field("event", "section-done").key("section");
    writeSection(j, section);
    writeReads(j, "reads", now);
    writeDecision(j, "decision", now.have ? decide(now) : Decision());
    j.end('}');
    emit(s, j.text());
  };
  o.downloadProgress = [s](uint32_t block, uint32_t blocks) {
    if (s->cb.download_progress) s->cb.download_progress(s->cb.ctx, block, blocks);
  };
  return o;
}

bool openSessionLog(symfw_session* s, const char* logPath, const char* transportName, char** error) {
  if (!logPath || !*logPath) {
    setError(error, "no log path");
    return false;
  }
  if (!s->log.open(logPath)) {
    setError(error, std::string("cannot create the log file ") + logPath);
    return false;
  }
  s->log.header("tool", kToolVersion);
  s->log.header("arguments", "(Symphony I/O MK1 Firmware Updater app)");
  char stamp[40];
  std::time_t now = std::time(nullptr);
  std::tm tmv;
  localtime_r(&now, &tmv);
  std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S %z", &tmv);
  s->log.header("started", stamp);
  s->log.header("transport", transportName);
  s->log.header("images", s->imagesDir);
  s->log.header("dry-run", "no");
  installSink(s);
  return true;
}

template <typename F>
char* guarded(symfw_session* s, const char* flow, F body) {
  std::string logPath = s ? s->log.path() : std::string();
  if (!s) return dup(failureJson(flow, "No engine session.", logPath));
  try {
    return dup(body());
  } catch (const std::exception& e) {
    s->log.line('E', 0, std::string("app facade: exception in ") + flow + ": " + e.what());
    return dup(failureJson(flow, std::string("The engine stopped with an internal error: ") + e.what() + ".", logPath));
  } catch (...) {
    s->log.line('E', 0, std::string("app facade: unknown exception in ") + flow);
    return dup(failureJson(flow, "The engine stopped with an internal error.", logPath));
  }
}

}  // namespace

extern "C" {

const char* symfw_engine_version(void) { return kToolVersion; }

int symfw_real_transport_linked(void) { return realTransportLinked() ? 1 : 0; }

symfw_session* symfw_session_new_real(const char* imagesDir, const char* logPath, symfw_callbacks callbacks,
                                      char** error) {
  try {
    std::unique_ptr<Transport> t = makeRealTransport();
    if (!t) {
      setError(error, "this build has no real transport");
      return nullptr;
    }
    std::unique_ptr<symfw_session> s(new symfw_session());
    s->cb = callbacks;
    s->imagesDir = imagesDir ? imagesDir : "";
    s->images.reset(new ImageStore(s->imagesDir));
    s->transport = std::move(t);
    if (!openSessionLog(s.get(), logPath, "real", error)) return nullptr;
    return s.release();
  } catch (...) {
    setError(error, "the engine session could not be created");
    return nullptr;
  }
}

#ifdef SYMFW_FACADE_SIM
symfw_session* symfw_session_new_sim(const char* simConfig, const char* imagesDir, const char* logPath,
                                     symfw_callbacks callbacks, char** error) {
  try {
    std::unique_ptr<symfw_session> s(new symfw_session());
    s->cb = callbacks;
    s->imagesDir = imagesDir ? imagesDir : "";
    s->images.reset(new ImageStore(s->imagesDir));
    SimSetup setup;
    std::string why;
    if (!parseSimConfig(simConfig ? simConfig : "", s->imagesDir, setup, why)) {
      setError(error, "sim config: " + why);
      return nullptr;
    }
    s->simUnit.reset(new symsim::Unit(setup.unit));
    for (const symsim::FaultRule& f : setup.faults) s->simUnit->addFault(f);
    s->transport.reset(new SimTransport(*s->simUnit, setup.host));
    if (!openSessionLog(s.get(), logPath, "sim", error)) return nullptr;
    return s.release();
  } catch (...) {
    setError(error, "the simulated session could not be created");
    return nullptr;
  }
}

char* symfw_sim_report(symfw_session* s) {
  if (!s || !s->simUnit) return nullptr;
  s->simUnit->advanceMs(15000);
  return dup(describeSimUnit(*s->simUnit));
}

int symfw_sim_add_fault(symfw_session* s, const char* rule) {
  if (!s || !s->simUnit || !rule) return 1;
  SimSetup setup;
  std::string why;
  if (!parseSimConfig(std::string("fault = ") + rule + "\n", s->imagesDir, setup, why) || setup.faults.size() != 1)
    return 1;
  s->simUnit->addFault(setup.faults[0]);
  return 0;
}
#endif

void symfw_session_free(symfw_session* s) {
  if (!s) return;
  s->log.setSink(nullptr);
  delete s;
}

const char* symfw_session_log_path(symfw_session* s) { return s ? s->log.path().c_str() : ""; }

void symfw_session_note(symfw_session* s, const char* text, int echo) {
  if (!s || !text) return;
  try {
    if (!echo) s->log.setSink(nullptr);
    s->log.line('N', s->transport->nowUs(), std::string("app: ") + text);
    if (!echo) installSink(s);
  } catch (...) {
    installSink(s);
  }
}

char* symfw_observe(symfw_session* s) {
  return guarded(s, "observe", [&]() {
    Engine engine(*s->transport, s->log, *s->images, makeOptions(s, 0));
    return resultJson("observe", engine.observe(), s->log.path());
  });
}

char* symfw_plan(symfw_session* s, unsigned location, int force) {
  return guarded(s, "plan", [&]() {
    Engine engine(*s->transport, s->log, *s->images, makeOptions(s, location));
    return resultJson("plan", engine.plan(force != 0), s->log.path());
  });
}

char* symfw_update(symfw_session* s, unsigned location, int force, symfw_update_flags flags) {
  return guarded(s, force ? "force-update" : "update", [&]() {
    // As `symfw update` refuses without --confirm-update: nothing is opened.
    if (!flags.confirm_update) {
      s->log.line('E', 0, "app: update refused: not confirmed by the user; nothing was sent");
      return failureJson(force ? "force-update" : "update", "The update was not confirmed.", s->log.path());
    }
    EngineOptions o = makeOptions(s, location);
    o.moduleWritesAccepted = flags.accept_one_way_write != 0;
    s->log.line('N', 0, std::string("app: ") + (force ? "Force Updates" : "Update") + " confirmed by the user; module writes " +
                            (o.moduleWritesAccepted ? "accepted as one-way" : "NOT accepted (a module write is refused)"));
    Engine engine(*s->transport, s->log, *s->images, o);
    return resultJson(force ? "force-update" : "update", engine.update(force != 0), s->log.path());
  });
}

char* symfw_verify_images(const char* imagesDir) {
  try {
    ImageStore store(imagesDir ? imagesDir : "");
    std::vector<std::string> failures;
    store.verifyAll(failures);
    std::string list = store.checkVersionsList();
    if (!list.empty()) failures.push_back(list);
    if (failures.empty()) return nullptr;
    std::string out;
    for (const std::string& f : failures) out += f + "\n";
    return dup(out);
  } catch (...) {
    return dup("the image check stopped with an internal error\n");
  }
}

void symfw_string_free(char* text) { std::free(text); }

}  // extern "C"
