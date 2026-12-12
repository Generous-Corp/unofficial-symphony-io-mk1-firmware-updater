// Runs one of the original updater's flows (Apogee's compiled host code,
// driven as FirmwareUpdateGUIAppDelegate.mm drives it) against the simulated
// unit and writes the traces. It cannot reach a USB device: the executable is
// linked against ref/shim, not IOKit.
//
//   ref-driver list
//   ref-driver <flow> <present|absent> [--stale-acts-on-port] [--out <dir>]
#include <sys/stat.h>

#include <cstdio>
#include <cstring>
#include <exception>
#include <string>

#include "flows.hpp"

int main(int argc, char** argv) {
  using namespace symref;
  if (argc >= 2 && std::strcmp(argv[1], "list") == 0) {
    for (const std::string& n : flowNames()) std::printf("%-20s %s\n", n.c_str(), makeFlow(n).description.c_str());
    return 0;
  }
  if (argc < 3) {
    std::fprintf(stderr, "usage: ref-driver list | <flow> <present|absent> [--stale-acts-on-port] [--out <dir>]\n");
    return 2;
  }
  ShimConfig shim;
  std::string mode = argv[2], out = "build/ref/traces";
  if (mode == "present") shim.interfaceObjects = InterfaceObjects::Present;
  else if (mode == "absent") shim.interfaceObjects = InterfaceObjects::Absent;
  else {
    std::fprintf(stderr, "mode must be present or absent\n");
    return 2;
  }
  for (int i = 3; i < argc; i++) {
    if (std::strcmp(argv[i], "--stale-acts-on-port") == 0) shim.staleHandle = StaleHandle::ActsOnPort;
    else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) out = argv[++i];
    else {
      std::fprintf(stderr, "unknown argument %s\n", argv[i]);
      return 2;
    }
  }
  try {
    FlowRun r = runFlow(makeFlow(argv[1]), shim);
    std::fputs(r.summary.c_str(), stdout);
    ::mkdir("build", 0755);
    ::mkdir("build/ref", 0755);
    ::mkdir(out.c_str(), 0755);
    std::string stem = std::string(argv[1]) + "." + mode;
    if (!writeTraces(r, out, stem)) {
      std::fprintf(stderr, "could not write traces to %s\n", out.c_str());
      return 1;
    }
    std::printf("traces: %s/%s.{requests,calls,summary}\n", out.c_str(), stem.c_str());
    return 0;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
