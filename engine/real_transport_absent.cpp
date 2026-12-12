// Stand-in for engine/real_transport.cpp in binaries that must not be able to
// reach a USB device (all tests, build/symfw-nohw). No IOKit here.
#include "real_transport.hpp"

namespace symfw {

std::unique_ptr<Transport> makeRealTransport() { return nullptr; }
bool realTransportLinked() { return false; }
std::string hostKeepAwake(bool) { return ""; }

}  // namespace symfw
