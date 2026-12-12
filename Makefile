# Symphony I/O mk1 firmware updater.
#
# `make test` builds and runs every test in the repository from a clean
# checkout and exits non-zero on any failure. Nothing here opens a USB device.
#
# One `make test` at a time per checkout: the tests write fixed file names
# under build/, and two runs at once make each other fail (final reviews).
# `make test` therefore runs its stages under /usr/bin/lockf on
# build/.make-test.lock and refuses to start while another `make test` of this
# checkout holds it. The lock is a kernel file lock: it ends with the process
# that holds it, so a run that was killed leaves nothing to clear. The
# single-stage targets (test-engine and so on) take no lock.
#
# Stage 1 (sim/): the simulated unit and its tests.
# Stage 2 (ref/): Apogee's own host code, compiled unchanged from og_source by
#   path and linked against ref/shim instead of IOKit, run against the
#   simulator. See ref/README.md.
# Stage 3 (engine/): our engine and the command-line tool symfw. The real USB
#   transport (engine/real_transport.cpp) is compiled and linked into
#   build/symfw only; nothing in `make test` runs build/symfw. The tests use
#   build/engine-tests and build/symfw-nohw, which do not link IOKit.
# Stage 4 (tests/compare): the engine against Apogee's code, negative tests,
#   fault injection.
# Review (tests/review): the tests the final reviews added, which failed
#   against the engine as reviewed, and the tests added with the corrections
#   (reports/fixes-after-review.md).

CXX      ?= clang++
CC       ?= clang
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Wpedantic -O2
BUILD    := build

SIM_SRC  := sim/sha256.cpp sim/images.cpp sim/at45.cpp sim/bootflash.cpp sim/sim.cpp
SIM_HDR  := $(wildcard sim/*.hpp)
SIM_OBJ  := $(patsubst sim/%.cpp,$(BUILD)/sim/%.o,$(SIM_SRC))

# ---- stage 2: Apogee's host code (read in place, never copied) ----
OG       ?= /Users/danielraffel/Code/symphony-maestro/og_source
APO      := $(OG)/symphonymk1/ext/SymphonyIO
# The five files FirmwareUpdateGUI.xcodeproj compiles besides its .mm files
# (project.pbxproj: ApoUSB.cpp, SymphonyIOUSB.cpp, XMOSUSB.cpp,
# DFU_functions.cpp, IOReturnPrintUtil.c).
APO_CPP  := $(APO)/generic/USB/ApoUSB.cpp $(APO)/generic/USB/SymphonyIOUSB.cpp \
            $(APO)/generic/USB/XMOSUSB.cpp $(APO)/Software/Tools/DFU/DFU_functions.cpp
APO_C    := $(APO)/generic/IOReturnPrintUtil.c
APO_INC  := -I$(APO)/generic -I$(APO)/generic/USB -I$(APO)/Software/Tools/DFU
# Release configuration of the project defines TARGET_IS_FIRMWAREUPDATER.
# -w: Apogee's warnings are not ours to fix. -finstrument-functions records
# which of Apogee's functions run (ref/shim); it does not change the source.
APO_FLAGS := -O0 -g -w -DTARGET_IS_FIRMWAREUPDATER -finstrument-functions
APO_OBJ  := $(BUILD)/ref/apogee/ApoUSB.o $(BUILD)/ref/apogee/SymphonyIOUSB.o \
            $(BUILD)/ref/apogee/XMOSUSB.o $(BUILD)/ref/apogee/DFU_functions.o \
            $(BUILD)/ref/apogee/IOReturnPrintUtil.o

REF_SRC  := ref/shim/iokit_shim.cpp ref/delegate.cpp ref/flows.cpp
REF_HDR  := ref/shim/iokit_shim.hpp ref/delegate.hpp ref/flows.hpp
REF_OBJ  := $(BUILD)/ref/iokit_shim.o $(BUILD)/ref/delegate.o $(BUILD)/ref/flows.o
# Apogee's headers are needed by the delegate re-statement; -isystem keeps
# their warnings out of ours.
REF_INC  := -Isim -Iref -isystem $(APO)/generic -isystem $(APO)/generic/USB \
            -isystem $(APO)/Software/Tools/DFU -isystem $(APO)/Software/Tools/FirmwareUpdateGUI \
            -isystem $(APO)/generic/Products/SymphonyIO
# CoreFoundation only. IOKit is deliberately absent: ref/shim defines it.
REF_LIBS := -framework CoreFoundation

# ---- stage 3: the engine ----
ENG_SRC  := engine/log.cpp engine/images.cpp engine/decide.cpp engine/guard.cpp engine/engine.cpp \
            engine/sim_transport.cpp engine/host_inspect.cpp
ENG_HDR  := $(wildcard engine/*.hpp)
ENG_OBJ  := $(patsubst engine/%.cpp,$(BUILD)/engine/%.o,$(ENG_SRC))
ENG_TEST_SRC := $(wildcard tests/engine/*.cpp)
ENG_TEST_HDR := $(wildcard tests/engine/*.hpp)

# ---- stage 4: comparison with Apogee's code, negative tests, fault injection ----
CMP_TEST_SRC := $(wildcard tests/compare/*.cpp)
CMP_TEST_HDR := $(wildcard tests/compare/*.hpp)
CMP_TEST_OBJ := $(patsubst tests/compare/%.cpp,$(BUILD)/compare/%.o,$(CMP_TEST_SRC))

.PHONY: all test test-sim test-ref test-engine test-compare test-faults-exact ref-link-check engine-link-check compare-link-check ref-traces comparison-report clean
all: $(BUILD)/sim-tests $(BUILD)/ref-tests $(BUILD)/ref-driver $(BUILD)/engine-tests $(BUILD)/symfw $(BUILD)/symfw-nohw $(BUILD)/compare-tests

$(BUILD)/sim/%.o: sim/%.cpp $(SIM_HDR)
	@mkdir -p $(BUILD)/sim
	$(CXX) $(CXXFLAGS) -Isim -c $< -o $@

$(BUILD)/sim-tests: tests/sim/test_sim.cpp tests/sim/harness.hpp $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) -Isim -Itests/sim tests/sim/test_sim.cpp $(SIM_OBJ) -o $@

test-sim: $(BUILD)/sim-tests
	$(BUILD)/sim-tests

$(BUILD)/ref/apogee/ApoUSB.o: $(APO)/generic/USB/ApoUSB.cpp
	@mkdir -p $(BUILD)/ref/apogee
	$(CXX) -std=gnu++17 $(APO_FLAGS) $(APO_INC) -c $< -o $@
$(BUILD)/ref/apogee/SymphonyIOUSB.o: $(APO)/generic/USB/SymphonyIOUSB.cpp
	@mkdir -p $(BUILD)/ref/apogee
	$(CXX) -std=gnu++17 $(APO_FLAGS) $(APO_INC) -c $< -o $@
$(BUILD)/ref/apogee/XMOSUSB.o: $(APO)/generic/USB/XMOSUSB.cpp
	@mkdir -p $(BUILD)/ref/apogee
	$(CXX) -std=gnu++17 $(APO_FLAGS) $(APO_INC) -c $< -o $@
$(BUILD)/ref/apogee/DFU_functions.o: $(APO)/Software/Tools/DFU/DFU_functions.cpp
	@mkdir -p $(BUILD)/ref/apogee
	$(CXX) -std=gnu++17 $(APO_FLAGS) $(APO_INC) -c $< -o $@
$(BUILD)/ref/apogee/IOReturnPrintUtil.o: $(APO)/generic/IOReturnPrintUtil.c
	@mkdir -p $(BUILD)/ref/apogee
	$(CC) -std=gnu99 $(APO_FLAGS) $(APO_INC) -c $< -o $@

$(BUILD)/ref/iokit_shim.o: ref/shim/iokit_shim.cpp $(REF_HDR) $(SIM_HDR)
	@mkdir -p $(BUILD)/ref
	$(CXX) $(CXXFLAGS) $(REF_INC) -c $< -o $@
$(BUILD)/ref/%.o: ref/%.cpp $(REF_HDR) $(SIM_HDR)
	@mkdir -p $(BUILD)/ref
	$(CXX) $(CXXFLAGS) $(REF_INC) -c $< -o $@

$(BUILD)/ref-tests: tests/ref/test_ref.cpp tests/sim/harness.hpp $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) $(REF_INC) -Itests/sim tests/ref/test_ref.cpp $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ) $(REF_LIBS) -o $@

$(BUILD)/ref-driver: ref/ref_driver.cpp $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) $(REF_INC) ref/ref_driver.cpp $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ) $(REF_LIBS) -o $@

# Fails if either stage-2 executable could reach the real IOKit: it must not
# be linked against IOKit.framework and must import no IOKit, sleep or
# mach-port symbol that Apogee's objects use (all are defined by ref/shim).
ref-link-check: $(BUILD)/ref-tests $(BUILD)/ref-driver
	@for b in $(BUILD)/ref-tests $(BUILD)/ref-driver; do \
	  if otool -L $$b | grep -q 'IOKit'; then echo "FAIL: $$b links IOKit"; exit 1; fi; \
	  if nm -u $$b | grep -E '^_(IO[A-Z]|sleep$$|usleep$$|mach_port_deallocate$$)'; then \
	    echo "FAIL: $$b imports the symbols above from the system"; exit 1; fi; \
	  for o in $(APO_OBJ); do nm -u $$o; done | grep -E '^_(IO[A-Z]|sleep$$|usleep$$|mach_port_deallocate$$)' | sort -u > $(BUILD)/ref/apogee-imports.txt; \
	  for s in `cat $(BUILD)/ref/apogee-imports.txt`; do \
	    if ! nm -U $$b | grep -q " [TS] $$s$$"; then echo "FAIL: $$b does not define $$s"; exit 1; fi; \
	  done; \
	done; echo "ok   ref-link-check (no IOKit; `wc -l < $(BUILD)/ref/apogee-imports.txt | tr -d ' '` system entry points used by Apogee's objects are defined by ref/shim)"

test-ref: ref-link-check
	@mkdir -p $(BUILD)/ref/traces
	$(BUILD)/ref-tests

# The same traces the tests write, through the command-line driver.
ref-traces: $(BUILD)/ref-driver
	@mkdir -p $(BUILD)/ref/traces
	@for f in `$(BUILD)/ref-driver list | cut -d' ' -f1`; do for m in present absent; do \
	  $(BUILD)/ref-driver $$f $$m > /dev/null 2>> $(BUILD)/ref/apogee-stderr.log || exit 1; done; done

$(BUILD)/engine/%.o: engine/%.cpp $(ENG_HDR) $(SIM_HDR)
	@mkdir -p $(BUILD)/engine
	$(CXX) $(CXXFLAGS) -Isim -Iengine -c $< -o $@

# The tool with the real transport. Built to prove it compiles and links;
# never run by any target in this Makefile.
$(BUILD)/symfw: $(BUILD)/engine/symfw.o $(BUILD)/engine/real_transport.o $(ENG_OBJ) $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) $^ -framework IOKit -framework CoreFoundation -o $@
# The same tool without the real transport and without IOKit: what the tests run.
$(BUILD)/symfw-nohw: $(BUILD)/engine/symfw.o $(BUILD)/engine/real_transport_absent.o $(ENG_OBJ) $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD)/engine-tests: $(ENG_TEST_SRC) $(ENG_TEST_HDR) tests/sim/harness.hpp $(ENG_OBJ) $(BUILD)/engine/real_transport_absent.o \
                       $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) $(REF_INC) -Iengine -Itests/sim -Itests/engine $(ENG_TEST_SRC) $(ENG_OBJ) \
	  $(BUILD)/engine/real_transport_absent.o $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ) $(REF_LIBS) -o $@

# Fails if a binary the tests run could reach a real USB device.
engine-link-check: $(BUILD)/engine-tests $(BUILD)/symfw-nohw $(BUILD)/symfw
	@for b in $(BUILD)/engine-tests $(BUILD)/symfw-nohw; do \
	  if otool -L $$b | grep -q 'IOKit'; then echo "FAIL: $$b links IOKit"; exit 1; fi; \
	  if nm -u $$b | grep -E '^_IO[A-Z]'; then echo "FAIL: $$b imports the IOKit symbols above"; exit 1; fi; \
	done; \
	if ! otool -L $(BUILD)/symfw | grep -q 'IOKit'; then echo "FAIL: build/symfw does not link IOKit (real transport missing)"; exit 1; fi; \
	echo "ok   engine-link-check (engine-tests and symfw-nohw cannot reach IOKit; symfw links the real transport and is not run)"

test-engine: engine-link-check
	@mkdir -p $(BUILD)/engine/tmp
	$(BUILD)/engine-tests

# Stage 4. One object per source file so the files compile in parallel under
# `make -j`; the binary links the engine, the simulator, ref/ and Apogee's
# objects, and no IOKit.
$(BUILD)/compare/%.o: tests/compare/%.cpp $(CMP_TEST_HDR) $(ENG_TEST_HDR) tests/sim/harness.hpp $(ENG_HDR) $(REF_HDR) $(SIM_HDR)
	@mkdir -p $(BUILD)/compare
	$(CXX) $(CXXFLAGS) $(REF_INC) -Iengine -Itests/sim -Itests/engine -Itests/compare -c $< -o $@

$(BUILD)/compare-tests: $(CMP_TEST_OBJ) $(ENG_OBJ) $(BUILD)/engine/real_transport_absent.o $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ)
	$(CXX) $(CXXFLAGS) $(CMP_TEST_OBJ) $(ENG_OBJ) $(BUILD)/engine/real_transport_absent.o $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ) \
	  $(REF_LIBS) -o $@

compare-link-check: $(BUILD)/compare-tests
	@if otool -L $(BUILD)/compare-tests | grep -q 'IOKit'; then echo "FAIL: build/compare-tests links IOKit"; exit 1; fi; \
	if nm -u $(BUILD)/compare-tests | grep -E '^_IO[A-Z]'; then echo "FAIL: build/compare-tests imports the IOKit symbols above"; exit 1; fi; \
	echo "ok   compare-link-check (compare-tests cannot reach IOKit)"

# SYMFW_FAULT_JOBS sets how many processes the fault-injection tests use
# (default: half the processors, at most 8).
test-compare: compare-link-check
	@mkdir -p $(BUILD)/compare $(BUILD)/engine/tmp
	$(BUILD)/compare-tests

# Copies the table the last complete `make test-compare` produced into reports/.
comparison-report:
	cp $(BUILD)/compare/COMPARISON.md reports/COMPARISON.md

# Fault injection again, with a full recovery carried out for every distinct
# flash content a fault can leave (SYMFW_FAULT_RECOVERY=state) instead of one
# per condition. Not part of `make test`: it takes several times as long.
test-faults-exact: compare-link-check
	@mkdir -p $(BUILD)/compare $(BUILD)/engine/tmp
	SYMFW_FAULT_RECOVERY=state $(BUILD)/compare-tests faults_

# Final review (reports/review-wrong-target.md): tests that demonstrate the
# defects that review found (they failed against the engine as reviewed), and
# tests/review/test_review_fixes.cpp, added with the corrections. They run
# last so the four stages above are still run and reported first.
REV_TEST_SRC := tests/review/test_wrong_target.cpp tests/review/test_review_fixes.cpp
$(BUILD)/review-tests: $(REV_TEST_SRC) tests/review/two_units.hpp $(ENG_TEST_HDR) tests/sim/harness.hpp $(ENG_OBJ) \
                       $(BUILD)/engine/real_transport_absent.o $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ) $(BUILD)/symfw-nohw
	$(CXX) $(CXXFLAGS) $(REF_INC) -Iengine -Itests/sim -Itests/engine -Itests/review $(REV_TEST_SRC) $(ENG_OBJ) \
	  $(BUILD)/engine/real_transport_absent.o $(REF_OBJ) $(APO_OBJ) $(SIM_OBJ) $(REF_LIBS) -o $@

.PHONY: test-review review-link-check
review-link-check: $(BUILD)/review-tests
	@if otool -L $(BUILD)/review-tests | grep -q 'IOKit'; then echo "FAIL: build/review-tests links IOKit"; exit 1; fi; \
	if nm -u $(BUILD)/review-tests | grep -E '^_IO[A-Z]'; then echo "FAIL: build/review-tests imports the IOKit symbols above"; exit 1; fi; \
	echo "ok   review-link-check (review-tests cannot reach IOKit)"

test-review: review-link-check
	@mkdir -p $(BUILD)/review $(BUILD)/engine/tmp
	$(BUILD)/review-tests

.PHONY: test-stages
test-stages: test-sim test-ref test-engine test-compare test-review

# 75 is lockf's status when the lock is held by another process.
test:
	@mkdir -p $(BUILD)
	@/usr/bin/lockf -t 0 $(BUILD)/.make-test.lock $(MAKE) --no-print-directory test-stages; status=$$?; \
	if [ $$status -eq 75 ]; then \
	  echo "FAIL: another make test is running in this checkout; two at once make each other fail. Nothing was run."; \
	elif [ $$status -ne 0 ]; then echo "make test: FAILED"; else echo "make test: all stages passed"; fi; \
	exit $$status

clean:
	rm -f $(BUILD)/review-tests $(BUILD)/review/*.log $(BUILD)/review/*.txt $(BUILD)/review/*.cfg
	rm -f $(BUILD)/compare/*.o $(BUILD)/compare-tests $(BUILD)/compare/COMPARISON.md $(BUILD)/compare/*.txt
	rm -f $(BUILD)/engine/tmp/cmp-*.log
	rm -f $(BUILD)/engine/*.o $(BUILD)/engine-tests $(BUILD)/symfw $(BUILD)/symfw-nohw
	rm -f $(BUILD)/engine/tmp/*.log $(BUILD)/engine/tmp/*.cfg $(BUILD)/engine/tmp/*.txt
	rm -f $(BUILD)/engine/tmp/image-links/*.bin $(BUILD)/engine/tmp/image-links/*.plist
	rm -f $(BUILD)/engine/tmp/*-links/*.bin $(BUILD)/engine/tmp/*-links/*.plist
	rm -f $(BUILD)/sim/*.o $(BUILD)/sim-tests
	rm -f $(BUILD)/ref/apogee/*.o $(BUILD)/ref/*.o $(BUILD)/ref-tests $(BUILD)/ref-driver
	rm -f $(BUILD)/ref/traces/*.requests $(BUILD)/ref/traces/*.calls $(BUILD)/ref/traces/*.summary
	rm -f $(BUILD)/ref/apogee-imports.txt $(BUILD)/ref/apogee-functions-executed.txt \
	      $(BUILD)/ref/iokit-calls-shimmed.txt $(BUILD)/ref/apogee-stderr.log
