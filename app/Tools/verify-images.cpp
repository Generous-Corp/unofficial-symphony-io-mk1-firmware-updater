// Build-time check of the firmware images copied into the app (not shipped in the bundle).
//
//   verify-images --list          print the 19 file names of the engine's table (SPEC C)
//   verify-images <dir>           check every image and UpdateVersionsList.plist in <dir>
//                                 against that table (sha256, size, structure); exit 1 on any failure
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "images.hpp"

int main(int argc, char** argv) {
  if (argc == 2 && std::strcmp(argv[1], "--list") == 0) {
    for (const symfw::ImageSpec& s : symfw::imageTable()) std::printf("%s\n", s.file);
    std::printf("%s\n", symfw::kVersionsListFile);
    return 0;
  }
  if (argc != 2) {
    std::fprintf(stderr, "usage: verify-images --list | <dir>\n");
    return 2;
  }
  symfw::ImageStore store(argv[1]);
  std::vector<std::string> failures;
  store.verifyAll(failures);
  std::string list = store.checkVersionsList();
  if (!list.empty()) failures.push_back(list);
  for (const std::string& f : failures) std::fprintf(stderr, "image check failed: %s\n", f.c_str());
  if (!failures.empty()) return 1;
  std::printf("verified %zu images and %s against the engine's sha256 table\n", symfw::imageTable().size(),
              symfw::kVersionsListFile);
  return 0;
}
