// Stage 3 test runner. Nothing here, or in anything it links, can reach a
// USB device: build/engine-tests does not link IOKit (make engine-link-check).
#include <sys/stat.h>

#include <cstdio>
#include <exception>

#include "support.hpp"

int main(int argc, char** argv) {
  ::mkdir("build", 0755);
  ::mkdir("build/engine", 0755);
  ::mkdir(es::kTmp, 0755);
  // Apogee's code (run for the differential tests) prints to stderr.
  if (!std::freopen("build/engine/tmp/apogee-stderr.txt", "w", stderr)) return 2;
  if (es::imageDir().empty()) {
    std::printf("FAIL: Apogee's image folder was not found (set SYMFW_IMAGE_DIR)\n");
    return 1;
  }
  try {
    return t::runAll(argc > 1 ? argv[1] : nullptr);
  } catch (const std::exception& e) {
    std::printf("FAIL: %s\n", e.what());
    return 1;
  }
}
