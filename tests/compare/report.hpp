// Writes build/compare/COMPARISON.md from what the tests of this run
// measured. Every number in the tables comes from a test's own counters in
// this process; nothing is typed in by hand.
#pragma once
#include <cinttypes>
#include <fstream>

#include "common.hpp"
#include "faults.hpp"
#include "negative.hpp"

namespace cmp {

inline std::string cell(const std::string& s) {
  std::string o;
  for (char c : s) o += c == '|' ? '/' : c == '\n' ? ' ' : c;
  return o;
}

inline bool writeReport(const std::string& path, bool allPassed, size_t testsRun) {
  std::ofstream out(path);
  if (!out) return false;
  out << "# Comparison of the engine with Apogee's code, and fault injection\n\n";
  out << "Written by `build/compare-tests` (`make test`, then `make comparison-report` copies it to `reports/`). "
         "Every number below was measured by the tests of that run: "
      << testsRun << " tests. " << (allPassed ? "All passed." : "**THERE ARE FAILURES; see the test output.**")
      << "\n\n";
  out << "Both sides run against the simulator of `sim/`; no USB device is involved. \"Original\" is Apogee's host code compiled "
         "unchanged from the source tree and run through `ref/`.\n\n";

  // ------------------------------------------------------------ comparison
  out << "## 1. Side by side: every flow\n\n";
  out << "Request counts are requests that reached the simulated unit. \"Absent\" is the original run with no interface object "
         "for the update-mode device, as on current macOS (SPEC D4). The D columns count requests (D7: host port calls; D15, D16: "
         "equal requests whose wait or timeout is longer in the engine) attributed to that SPEC deviation. X1 and X2 are "
         "differences that SPEC section D does not number; see the notes under the table. \"Unmatched\" is every difference "
         "no rule accounts for; any such difference fails the test.\n\n";
  const char* labels[] = {"D2", "D3", "D5", "D6", "D7", "D8", "D14", "D15", "D16", "X1", "X2"};
  out << "| Flow | Sections | Engine | Original | Original, absent |";
  for (const char* l : labels) out << " " << l << " |";
  out << " Unmatched | Flashes | Selector / restore id | Product id | Original | Original, absent | Two runs identical |\n";
  out << "|---|---:|---:|---:|---:|";
  for (size_t i = 0; i < sizeof labels / sizeof labels[0]; i++) out << "---:|";
  out << "---:|---|---|---|---|---|---|\n";
  size_t totalOurs = 0, totalTheirs = 0, totalUnmatched = 0, flashEqual = 0, deterministic = 0, absentClean = 0;
  std::map<std::string, size_t> totals;
  for (const Row& r : rows()) {
    out << "| `" << r.flow << "` " << cell(r.what) << " | " << r.sections << " | " << r.ours << " | " << r.theirs << " | " << r.theirsAbsent
        << " |";
    for (const char* l : labels) {
      auto it = r.by.find(l);
      size_t n = it == r.by.end() ? 0 : it->second;
      totals[l] += n;
      out << " " << n << " |";
    }
    char ids[64];
    std::snprintf(ids, sizeof ids, "%u / %u", r.selector, r.restore);
    char pid[16];
    std::snprintf(pid, sizeof pid, "%04X", r.pid);
    out << " " << r.unmatched << " | " << (r.flashesEqual ? "identical" : "**DIFFERENT**") << " | "
        << (r.selectorEqual ? std::string("equal (") + ids + ")" : std::string("**DIFFERENT**")) << " | " << pid << " | "
        << r.theirOutcome << " | " << r.theirAbsentOutcome << (r.absentWroteNothing ? ", wrote nothing" : ", **WROTE**") << " | "
        << (r.deterministic ? "yes" : "**NO**") << " |\n";
    totalOurs += r.ours;
    totalTheirs += r.theirs;
    totalUnmatched += r.unmatched;
    flashEqual += r.flashesEqual && r.selectorEqual ? 1 : 0;
    deterministic += r.deterministic ? 1 : 0;
    absentClean += r.absentWroteNothing ? 1 : 0;
  }
  out << "| **" << rows().size() << " flows** | | " << totalOurs << " | " << totalTheirs << " | |";
  for (const char* l : labels) out << " " << totals[l] << " |";
  out << " " << totalUnmatched << " | " << flashEqual << " of " << rows().size() << " identical | | | | " << absentClean << " of "
      << rows().size() << " wrote nothing | " << deterministic << " of " << rows().size() << " |\n\n";

  out << "What the labels mean in these traces:\n\n"
         "- **D2** the original's `40 CD` to the first unit found; the engine does not send it.\n"
         "- **D3** the original's `C0 D0` reads at exit; not sent.\n"
         "- **D5** repeated \"enter update mode\"; 0 in every flow because the first one succeeds on the simulated unit.\n"
         "- **D6** the engine's two GETSTATE requests per section (SPEC B.4 rows 4 and 11); the test requires exactly two per section, at those rows.\n"
         "- **D7** host port calls: the original makes five per section (USBDeviceReEnumerate, ResetDevice and USBDeviceReEnumerate after DETACH; "
         "ResetDevice and USBDeviceReEnumerate after the end sequence), the engine one. The number is the original's calls minus the engine's; "
         "the test requires exactly five and one per section.\n"
         "- **D8** the engine's `C0 A6` read of the running image id.\n"
         "- **D14** version reads the engine makes after every section, and the original's single read pass at the end. The "
         "engine's side is counted exactly: in every stretch of app-mode requests it must make one pass of SPEC B.2 and no "
         "more, with exactly the rows the SPEC gives for what the unit answered (no row twice, none left out). The original's "
         "side is whatever Apogee's code sends; each of its requests must be a B.2 read, their number is not bounded.\n"
         "- **D15** waits between two equal requests that are longer in the engine. A shorter wait fails the test.\n"
         "- **D16** equal requests whose timeout is longer in the engine. A shorter timeout fails the test.\n"
         "- **X1** (not in SPEC section D) the original reads its whole set of versions twice when a unit is selected (GUI:1536-1557); "
         "SPEC B.2 and the engine make one pass. IN requests only. DISCREPANCIES D-R2, D-E1.\n"
         "- **X2** (not in SPEC section D) a unit found in update mode: the engine first restarts the bootloader with SPEC B.7 and enters "
         "update mode again; the original sends nothing there. DISCREPANCIES D-C1.\n\n";

  // ------------------------------------------------------------ start image
  out << "### Start image\n\n";
  out << "The engine's `start image <id>` (SPEC B.7, B.9) against `DFUClass::SymphonyIOSetImage(id)` (DFU_functions.cpp:416-480), which "
         "the shipped window never calls and which is run directly through `ref/`. Both traces are first held against what the source "
         "and SPEC B.9 give; the four requests to the update-mode device (SET_CONFIGURATION, `40 F3 <id>`, `40 F2`, `40 F0`) and "
         "\"enter update mode\" must be the same on both sides. **X3** (not in SPEC section D): the engine's identify request and "
         "version reads before \"enter update mode\", which SPEC B.3 row 2 requires and SetImage does not make. \"Absent\": with no "
         "interface object the original sends nothing after SET_CONFIGURATION, returns 0 and leaves the unit in update mode.\n\n";
  out << "| Running image | Image started | Engine | Original | Original, absent | X3 | D8 | D14 | D15 | D16 | Unmatched | Flashes, selector, "
         "restore id, product id | Selector / restore id | Product id | Original, absent | Two runs identical |\n";
  out << "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---|---|---|\n";
  size_t startEqual = 0, startUnmatched = 0;
  for (const StartRow& r : startRows()) {
    auto n = [&](const char* l) {
      auto it = r.by.find(l);
      return it == r.by.end() ? size_t(0) : it->second;
    };
    char pid[16];
    std::snprintf(pid, sizeof pid, "%04X", r.pid);
    out << "| " << r.runningId << " | " << r.id << " | " << r.ours << " | " << r.theirs << " | " << r.theirsAbsent << " | " << n("X3") << " | "
        << n("D8") << " | " << n("D14") << " | " << n("D15") << " | " << n("D16") << " | " << r.unmatched << " | "
        << (r.stateEqual ? "identical" : "**DIFFERENT**") << " | " << r.selector << " / " << r.restore << " | " << pid << " | "
        << (r.absentStayedInUpdateMode ? "returned 0, unit left in update mode" : "**unexpected**") << " | "
        << (r.deterministic ? "yes" : "**NO**") << " |\n";
    startEqual += r.stateEqual ? 1 : 0;
    startUnmatched += r.unmatched;
  }
  out << "| **" << startRows().size() << " pairs** | | | | | | | | | | " << startUnmatched << " | " << startEqual << " of " << startRows().size()
      << " identical | | | | |\n\n";

  // ------------------------------------------------------------- negatives
  out << "## 2. Negative tests\n\n";
  out << "| Situation | Engine | Original, same situation |\n|---|---|---|\n";
  for (const NegativeRow& n : negativeRows()) out << "| " << cell(n.test) << " | " << cell(n.engine) << " | " << cell(n.original) << " |\n";
  out << "\n";

  // ---------------------------------------------------------------- faults
  out << "## 3. Fault injection: every request of every engine flow\n\n";
  out << "One case is one flow run in which one request fails in one way. Cases = requests of the clean run x 7 kinds: the four "
         "required (error, timeout, stall, unit loses power; the request never reaches the unit) and three more in which the unit "
         "executes the request and only the answer is lost (error, timeout, power loss afterwards). No index is skipped or sampled.\n\n"
         "\"Stopped\": the engine stopped with its three sentences. \"Completed\": the failed request is one the SPEC says to survive and "
         "the unit ended exactly as in the clean run. \"Stated exactly\": the sentence about the unit matched the simulator's flashes and "
         "mode. \"Stated worse case\": the engine said \"erased or incomplete\" while the flash in fact held a whole image; accepted only "
         "where the host cannot know: the failed request is block 0 or its status request (did the erase run?); or every block "
         "that carries data had been sent and only 0xFF or the closing requests were missing; or the same image was being "
         "rewritten (Force), the simulator had in fact erased part of that flash in this section, the erased part had been "
         "written back and the flash held again exactly what it held before the section. None of the three applies before "
         "block 0 has been sent: there nothing can have been erased, and \"erased or incomplete\" said of an untouched flash "
         "fails the test (`faults_worse_case_rule`, `faults_reject_erased_stated_before_block_0`). Any other such case fails "
         "the test. Where the sentence names completed work it also says whether the unit acknowledged the request to restart "
         "(40 F0); that clause is held against the simulator's record of that request. \"Recovery runs\": recoveries carried out in full, by doing what the "
         "engine's third sentence says (switch the unit off and on where told to, Force Updates where told to, the recorded module "
         "values where told to) and running again, up to five runs. One is carried out per condition and worker process; a condition is: "
         "the section of the flow, the kind of stop, the recovery sentence, the mode, and for every flash and every XMOS image whether it "
         "is as at the start of the section, as after the clean run, or neither. The other stopped cases are in a condition already "
         "tried and take its result; one in 400 of them is carried out anyway and must agree. So the exact partial content of a flash "
         "(how many blocks had been written) is NOT tried case by case in this run; `make test-faults-exact` (SYMFW_FAULT_RECOVERY=state) does that, with one recovery "
         "for every distinct flash content, and takes several times as long (reports/stage-compare.md has the result of that run). \"Recovered\": the unit ended as "
         "after a clean run: every FPGA flash byte-identical or loading the same shipped image, every XMOS image of the clean run present "
         "with the same bytes and startable, factory image intact, app mode. This is NOT always the clean run's exact state, in two "
         "ways, both counted in the second table below: (1) an Update or Force run that writes XMOS images ends in the mode the unit was "
         "in when that run started, so a recovery that starts from another mode ends in that other mode (boot selector, restore id and "
         "product id must then agree with each other); every other flow must end in exactly the clean run's mode, selector and restore "
         "id. (2) A recovery may rewrite an FPGA flash that the clean run never touched, or rewrite one over other remains; the bytes "
         "after the end of the image then differ from the clean run's, and the flash is accepted when the simulator loads the same "
         "shipped image from it. Both numbers are known for the recoveries carried out; a case that shares a condition takes the "
         "numbers of the recovery it shares.\n\n"
         "\"Nobody there\": wherever the engine asks, during the faulted run, for the unit to be switched off and on (SPEC B.8 V1), the "
         "case is also run with nobody doing it. Those are counted separately from the cases above. Each must stop, its sentence must "
         "say what the run had written and that the unit is not on the bus (both checked against the simulator), and its own recovery "
         "is carried out in full, without sharing.\n\n";
  out << "| Flow | Requests | Cases | Stopped | Completed | Stated exactly | Stated worse case | Recovery runs | Sharing a condition already tried | "
         "of those run again | Recovered | Most runs needed | Failed checks |\n";
  out << "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";
  FaultRow sum;
  for (const FaultRow& f : faultRows()) {
    out << "| `" << f.flow << "` " << cell(f.what) << " | " << f.requests << " | " << f.cases << " | " << f.stopped << " | " << f.completed
        << " | " << f.statedExact + f.statedNoFlashClaim << " | " << f.statedWorse << " | " << f.recoveryRun << " | " << f.recoveryShared << " | "
        << f.recoveryAudited << " | " << f.recovered << " | " << f.rerunsMax << " | " << f.failures << " |\n";
    sum.requests += f.requests;
    sum.cases += f.cases;
    sum.stopped += f.stopped;
    sum.completed += f.completed;
    sum.statedExact += f.statedExact + f.statedNoFlashClaim;
    sum.statedWorse += f.statedWorse;
    sum.recoveryRun += f.recoveryRun;
    sum.recoveryShared += f.recoveryShared;
    sum.recoveryAudited += f.recoveryAudited;
    sum.recovered += f.recovered;
    sum.rerunsMax = std::max(sum.rerunsMax, f.rerunsMax);
    sum.failures += f.failures;
    for (int k = 0; k < 7; k++) sum.perKind[k] += f.perKind[k];
    for (const auto& kv : f.byWhere) sum.byWhere[kv.first] += kv.second;
  }
  out << "| **" << faultRows().size() << " flows** | " << sum.requests << " | **" << sum.cases << "** | " << sum.stopped << " | " << sum.completed
      << " | " << sum.statedExact << " | " << sum.statedWorse << " | " << sum.recoveryRun << " | " << sum.recoveryShared << " | "
      << sum.recoveryAudited << " | " << sum.recovered << " | " << sum.rerunsMax << " | " << sum.failures << " |\n\n";
  out << "| Flow | Recovered in another mode than the clean run | Recovered with an FPGA flash not byte-identical (same image loads) | "
         "Nobody there: cases | stopped as not-returned | stated exactly | stated worse case | recovered | most runs needed |\n";
  out << "|---|---:|---:|---:|---:|---:|---:|---:|---:|\n";
  for (const FaultRow& f : faultRows()) {
    auto nr = f.npByWhere.find("not-returned");
    out << "| `" << f.flow << "` | " << f.recoveredOtherMode << " | " << f.recoveredFpgaSameImage << " | " << f.npCases << " | "
        << (nr == f.npByWhere.end() ? 0 : nr->second) << " | " << f.npExact << " | " << f.npWorse << " | " << f.npRecovered << " | "
        << f.npRerunsMax << " |\n";
    sum.recoveredOtherMode += f.recoveredOtherMode;
    sum.recoveredFpgaSameImage += f.recoveredFpgaSameImage;
    sum.npCases += f.npCases;
    sum.npExact += f.npExact;
    sum.npWorse += f.npWorse;
    sum.npRecovered += f.npRecovered;
    sum.npRerunsMax = std::max(sum.npRerunsMax, f.npRerunsMax);
    for (const auto& kv : f.npByWhere) sum.npByWhere[kv.first] += kv.second;
  }
  {
    auto nr = sum.npByWhere.find("not-returned");
    out << "| **" << faultRows().size() << " flows** | " << sum.recoveredOtherMode << " | " << sum.recoveredFpgaSameImage << " | "
        << sum.npCases << " | " << (nr == sum.npByWhere.end() ? 0 : nr->second) << " | " << sum.npExact << " | " << sum.npWorse << " | "
        << sum.npRecovered << " | " << sum.npRerunsMax << " |\n\n";
  }
  out << "**Total number of fault-injection cases run: " << sum.cases + sum.npCases << "** = " << sum.cases
      << " (one request failing in one way, a person at the unit";
  const char* kinds[7] = {"error", "timeout", "stall", "power loss", "error after execution", "timeout after execution",
                          "power loss after execution"};
  out << ": ";
  for (int k = 0; k < 7; k++) out << (k ? ", " : "") << kinds[k] << " " << sum.perKind[k];
  out << ") + " << sum.npCases << " (the same failure with nobody switching the unit back on when asked).\n\n";
  out << "Where the stopped cases stopped (the engine's own classification; \"nobody there\" cases in the second column):\n\n"
         "| Stop | Cases | Nobody there |\n|---|---:|---:|\n";
  std::map<std::string, std::pair<uint64_t, uint64_t>> where;
  for (const auto& kv : sum.byWhere) where[kv.first].first += kv.second;
  for (const auto& kv : sum.npByWhere) where[kv.first].second += kv.second;
  for (const auto& kv : where) out << "| " << kv.first << " | " << kv.second.first << " | " << kv.second.second << " |\n";
  out << "\n";
  bool sawUpdateReturn = where.count("returned-in-update-mode") != 0, sawMismatch = where.count("verify-mismatch") != 0;
  out << "Stops of the engine that are " << (sawUpdateReturn || sawMismatch ? "only partly" : "not") << " in this table: "
      << "`returned-in-update-mode` (" << (sawUpdateReturn ? "reached" : "no case") << ") and `verify-mismatch` ("
      << (sawMismatch ? "reached" : "no case") << "). `not-returned` is reached only with nobody at the unit, and `reset-not-taken` "
         "only after a written image. None of the " << sum.cases + sum.npCases << " cases, each one failed request, left a unit that "
         "came back in update mode or came back reporting something else than was written. Those stops, and `reset-not-taken` after "
         "SPEC B.7 alone, are produced by unit conditions instead (an image that does not start, a unit that answers another version, "
         "a unit that acknowledges `40 F0` and does not restart), and their sentences are held against the simulator's flashes and "
         "mode in the four tests `stops_*` (tests/compare/test_stops.cpp).\n\n";
  return bool(out);
}

}  // namespace cmp
