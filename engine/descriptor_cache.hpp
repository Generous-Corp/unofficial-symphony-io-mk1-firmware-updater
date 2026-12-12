// Which registry entries get their configuration descriptor read, and how
// often. Used by the real transport's listDevices(); kept free of IOKit so
// the policy itself is tested (tests/engine), although the transport that
// uses it is never executed in this stage.
//
// SPEC B.1 row 3 needs the descriptor of an update-mode device (FFFF:FFFE)
// and of nothing else. Reading it means creating an IOUSBLib device
// interface for the registry entry, so it is done once per enumeration of
// that device (one registry entry id) and never for a device in app mode:
// the registry is polled several times a second while the unit restarts,
// which is the window in which a just-started unit must not be probed.
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace symfw {

class DescriptorCache {
 public:
  using Bytes = std::vector<uint8_t>;

  // Only the update-mode ids.
  static bool wanted(uint16_t vid, uint16_t pid) { return vid == 0xFFFF && pid == 0xFFFE; }

  // Call once at the start of every listing.
  void beginListing() { seen_.clear(); }

  // Returns the stored descriptor for this registry entry, or nullptr when
  // the caller must read it (wanted, and not read yet for this entry).
  // `mustRead` is false for every entry that is not wanted and for every
  // entry already attempted, successful or not: one attempt per enumeration.
  const Bytes* lookup(uint16_t vid, uint16_t pid, uint64_t entryId, bool& mustRead) {
    mustRead = false;
    if (!wanted(vid, pid)) return nullptr;
    seen_.insert(entryId);
    auto it = store_.find(entryId);
    if (it != store_.end()) return &it->second;
    if (attempted_.count(entryId)) return nullptr;
    mustRead = true;
    return nullptr;
  }

  // Records a successful read. A failed read is deliberately not stored, so
  // the next listing retries it.
  const Bytes& store(uint64_t entryId, Bytes descriptor) {
    reads_++;
    attempted_.insert(entryId);
    return store_[entryId] = std::move(descriptor);
  }

  void failed(uint64_t entryId) { attempted_.insert(entryId); }

  // Call once at the end of every listing: entries that are gone are dropped.
  void endListing() {
    for (auto it = store_.begin(); it != store_.end();)
      it = seen_.count(it->first) ? std::next(it) : store_.erase(it);
    attempted_.clear();
  }

  size_t size() const { return store_.size(); }
  unsigned reads() const { return reads_; }

 private:
  std::map<uint64_t, Bytes> store_;
  std::set<uint64_t> seen_;
  std::set<uint64_t> attempted_;
  unsigned reads_ = 0;
};

}  // namespace symfw
