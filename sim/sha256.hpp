// SHA-256 (FIPS 180-4), written for this repository. No third-party code.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace symsim {

using Sha256Digest = std::array<uint8_t, 32>;

Sha256Digest sha256(const uint8_t* data, size_t length);
std::string toHex(const Sha256Digest& digest);
// Parses 64 hex characters. Returns false if the text is not a digest.
bool fromHex(const std::string& text, Sha256Digest& out);

}  // namespace symsim
