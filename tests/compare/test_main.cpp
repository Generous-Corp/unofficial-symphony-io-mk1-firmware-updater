// Stage 4 test runner: side-by-side comparison with Apogee's code, negative
// tests, determinism and exhaustive fault injection. Nothing here, or in
// anything it links, can reach a USB device: build/compare-tests does not
// link IOKit (make compare-link-check).
#include <sys/stat.h>

#include <cstdio>
#include <exception>

#include "common.hpp"
#include "report.hpp"

namespace cmp {
void registerCompareTests();
}

int main(int argc, char** argv) {
  ::mkdir("build", 0755);
  ::mkdir("build/engine", 0755);
  ::mkdir(es::kTmp, 0755);
  ::mkdir("build/compare", 0755);
  // Apogee's code prints to stderr.
  if (!std::freopen("build/compare/apogee-stderr.txt", "w", stderr)) return 2;
  if (es::imageDir().empty()) {
    std::printf("FAIL: Apogee's image folder was not found (set SYMFW_IMAGE_DIR)\n");
    return 1;
  }
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  try {
    cmp::registerCompareTests();
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int rc = t::runAll(filter);
    // The report is written only by a complete run.
    if (!filter) rc |= cmp::writeReport("build/compare/COMPARISON.md", rc == 0, t::cases().size()) ? 0 : 1;
    return rc;
  } catch (const std::exception& e) {
    std::printf("FAIL: %s\n", e.what());
    return 1;
  }
}
