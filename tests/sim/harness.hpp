// Minimal test harness. A test that runs no CHECK counts as failed, so a case
// cannot pass without exercising something.
#pragma once
#include <cstdio>
#include <string>
#include <vector>

namespace t {
struct Case {
  const char* name;
  void (*fn)();
};
inline std::vector<Case>& cases() {
  static std::vector<Case> c;
  return c;
}
struct Reg {
  Reg(const char* n, void (*f)()) { cases().push_back({n, f}); }
};
inline int& checks() {
  static int n = 0;
  return n;
}
inline int& failures() {
  static int n = 0;
  return n;
}
inline void fail(const char* file, int line, const std::string& what) {
  failures()++;
  std::printf("    FAIL %s:%d: %s\n", file, line, what.c_str());
}
inline int runAll(const char* filter) {
  int failed = 0, ran = 0;
  for (const Case& c : cases()) {
    if (filter && std::string(c.name).find(filter) == std::string::npos) continue;
    checks() = 0;
    failures() = 0;
    c.fn();
    ran++;
    bool bad = failures() > 0 || checks() == 0;
    if (checks() == 0) std::printf("    FAIL %s: no checks ran\n", c.name);
    std::printf("%s %s (%d checks)\n", bad ? "FAIL" : "ok  ", c.name, checks());
    if (bad) failed++;
  }
  std::printf("tests: %d, failed: %d\n", ran, failed);
  return failed ? 1 : 0;
}
}  // namespace t

#define TEST(name)                         \
  static void name();                      \
  static t::Reg reg_##name(#name, name);   \
  static void name()
#define CHECK(cond)                                         \
  do {                                                      \
    t::checks()++;                                          \
    if (!(cond)) t::fail(__FILE__, __LINE__, #cond);        \
  } while (0)
#define CHECK_EQ(a, b)                                                                   \
  do {                                                                                   \
    t::checks()++;                                                                       \
    long long va_ = (long long)(a), vb_ = (long long)(b);                                \
    if (va_ != vb_)                                                                      \
      t::fail(__FILE__, __LINE__,                                                        \
              std::string(#a " == " #b "  (got ") + std::to_string(va_) + ", expected " + \
                  std::to_string(vb_) + ")");                                            \
  } while (0)
