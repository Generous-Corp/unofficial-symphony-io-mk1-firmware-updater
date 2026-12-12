// One line of the fault-injection table of the report.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace cmp {

struct FaultRow {
  std::string flow, what;
  size_t requests = 0;
  uint64_t cases = 0, perKind[7] = {0, 0, 0, 0, 0, 0, 0};
  uint64_t stopped = 0, completed = 0;
  uint64_t statedExact = 0, statedWorse = 0, statedNoFlashClaim = 0;
  uint64_t recoveryRun = 0, recoveryShared = 0, recoveryAudited = 0, recovered = 0;
  uint64_t rerunsTotal = 0, rerunsMax = 0;
  uint64_t recoveredOtherMode = 0, recoveredFpgaSameImage = 0;
  // The engine asked for the unit to be switched off and on and nobody did.
  uint64_t npCases = 0, npExact = 0, npWorse = 0, npRecovered = 0, npRerunsMax = 0;
  std::map<std::string, uint64_t> npByWhere;
  uint64_t failures = 0;
  std::map<std::string, uint64_t> byWhere;
};
inline std::vector<FaultRow>& faultRows() {
  static std::vector<FaultRow> r;
  return r;
}

}  // namespace cmp
