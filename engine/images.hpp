// The image table of SPEC section C and the checks made before any image is
// used (SPEC D13, E.1): sha256, size, structure. No image bytes live in this
// repository; files are read from a directory given by the caller.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "transport.hpp"

namespace symfw {

enum class ImageKind { Xmos, MainFpga, Module };

struct ImageSpec {
  const char* file;       // file name in Apogee's Resources folder
  uint32_t size;          // bytes
  const char* sha256;     // lower-case hex
  ImageKind kind;
  bool safe;              // FPGA only: the "SafeFPGA" family
  const char* key;        // UpdateVersionsList key without the Safe prefix
  uint32_t headerId;      // XMOS: header word 4 of the file
  uint32_t endId;         // XMOS: id given to 40 F3 (SPEC A.5); 0 for FPGA
  uint8_t version[3];     // XMOS: 1.6.48. FPGA: version[0] is the list value
  const char* label;      // status-line name (SPEC A.5)
};

// The 19 images, in the order of SPEC section C.
const std::vector<ImageSpec>& imageTable();
const ImageSpec* findImage(const std::string& file);
const ImageSpec* findImageBySha(const std::string& sha256hex);
// FPGA image for a list key ("main_fpga", "optionfpga_p3", "ad16FPGA", ...).
const ImageSpec* findFpgaImage(const std::string& key, bool safe);
// XMOS image by its header id (1 Symphony, 2 Standalone, 3 HD, 4 USB Audio, 6 Ethernet test).
const ImageSpec* findXmosImage(uint32_t headerId);

extern const char* const kVersionsListFile;    // "UpdateVersionsList.plist"
extern const char* const kVersionsListSha256;

std::string sha256Hex(const Bytes& bytes);

// Header word n of an XMOS upgrade image (bytes are stored bit-reversed).
uint32_t xmosHeaderWord(const Bytes& image, unsigned n);

// SPEC section C checks 1 to 3. Empty string = passes; otherwise what failed.
std::string checkImage(const ImageSpec& spec, const Bytes& bytes);

// Where the images are. Order: the explicit directory (--images), the
// SYMFW_IMAGES environment variable; nothing else is searched.
class ImageStore {
 public:
  explicit ImageStore(std::string directory) : dir_(std::move(directory)) {}
  const std::string& directory() const { return dir_; }

  // Reads and checks one image. Returns false and sets `error` (file name and
  // which check failed) if it must not be used. Verified bytes are cached.
  bool load(const ImageSpec& spec, const Bytes*& bytes, std::string& error);
  // Checks all 19 images and the version list. `failures` gets one line per
  // file that failed.
  bool verifyAll(std::vector<std::string>& failures);
  // The version list file: present with the right hash, and every target
  // version in it equals the table. Empty string = passes.
  std::string checkVersionsList();

 private:
  std::string dir_;
  std::map<std::string, Bytes> cache_;
};

bool readFile(const std::string& path, Bytes& out);
// Top-level <key>/<string> pairs of an XML property list (nested
// dictionaries are skipped). Enough for UpdateVersionsList.plist.
std::map<std::string, std::string> parsePlistStrings(const Bytes& xml);

}  // namespace symfw
