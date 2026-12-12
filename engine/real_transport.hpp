// The real (IOUSBLib) transport. Two definitions exist:
//   engine/real_transport.cpp         the real one, linked into build/symfw
//   engine/real_transport_absent.cpp  returns nothing; linked into every test
//                                     binary and into build/symfw-nohw, which
//                                     therefore cannot reach a USB device.
#pragma once
#include <memory>
#include <string>

#include "transport.hpp"

namespace symfw {

// Null when the real transport is not linked in.
std::unique_ptr<Transport> makeRealTransport();
bool realTransportLinked();

// SPEC D17: keeps the Mac from idle sleep while a flow runs (a power
// assertion). Returns an empty string on success, otherwise the reason. The
// stand-in holds nothing and returns "" (the simulator's time is virtual).
// A closed lid or a forced sleep is not prevented by any assertion.
std::string hostKeepAwake(bool on);

}  // namespace symfw
