// What the negative tests observed, for the report.
#pragma once
#include <map>
#include <string>
#include <vector>

namespace cmp {

struct NegativeRow {
  std::string test, engine, original;
};
inline std::vector<NegativeRow>& negativeRows() {
  static std::vector<NegativeRow> r;
  return r;
}
inline std::map<std::string, std::string>& negativeFacts() {
  static std::map<std::string, std::string> f;
  return f;
}

}  // namespace cmp
