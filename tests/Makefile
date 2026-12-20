# Host tests for v0.9.0 (no hardware). `make -C tests` runs everything with ASan/UBSan:
#   host_tests    update header + trial logic, the band bus protocol (simulated multi-node bus), pack manifests
#   settings_sim  settings.c unmodified on a simulated 2-bank flash: swaps, rollback, log wrap, power cut, ECC recovery
#   xcheck        files signed/packed by the Python tools pass the C parsers; tampered ones are refused
#   fuzz          (make fuzz) libFuzzer on every parser that reads outside bytes; needs clang + libclang-rt
SRC = ../src
SAN = -fsanitize=address,undefined -fno-sanitize-recover=all
CFLAGS = -O1 -g -Wall -Wextra $(SAN) -I$(SRC)
MC = $(SRC)/monocypher.c $(SRC)/monocypher-ed25519.c
YT = $(SRC)/ytext.c $(SRC)/fontaa.c $(SRC)/font8x16.c
# xcheck runs against a throwaway key made here, so the suite needs no real signing key
TK = build/testkey
FW = ../build/yuna_voice.bin

all: host_tests settings_sim xcheck psync_sim accent_test lines_test
	./lines_test
	./psync_sim > build/psync_sim.log; tail -1 build/psync_sim.log
	./accent_test
	./host_tests
	./settings_sim
	./xcheck_suite.sh
host_tests: host_tests.c $(SRC)/yupd.c $(SRC)/ybus.c $(SRC)/ypack.c $(SRC)/yupd.h $(SRC)/ybus.h $(SRC)/ypack.h
	$(CC) $(CFLAGS) host_tests.c $(SRC)/yupd.c $(SRC)/ybus.c $(SRC)/ypack.c $(MC) -Wno-error -o $@
# settings.c compiled unchanged except one cast (a 32-bit address of a RAM buffer; the host is 64-bit)
build/settings.c: $(SRC)/settings.c | build ; sed 's/(uint32_t)&r)/(uintptr_t)\&r)/' $< > $@
settings_sim: settings_sim.c build/settings.c mock/board.h $(SRC)/yupd.c $(YT)
	$(CC) -Imock $(CFLAGS) -Wno-int-to-pointer-cast settings_sim.c build/settings.c $(SRC)/yupd.c $(YT) $(MC) -lm -o $@
$(TK)/ykey.h: | build ; rm -rf $(TK) && python3 ../tools/yuna_sign.py keygen $(TK) >/dev/null
xcheck: xcheck.c $(SRC)/yupd.c $(SRC)/ypack.c $(TK)/ykey.h
	$(CC) -I$(TK) $(CFLAGS) xcheck.c $(SRC)/yupd.c $(SRC)/ypack.c $(MC) -o $@
fuzz: fuzz.c $(SRC)/ybus.c $(SRC)/ypack.c $(SRC)/yupd.c
	clang -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all -I$(SRC) fuzz.c $(SRC)/ybus.c $(SRC)/ypack.c $(SRC)/yupd.c $(YT) $(MC) -lm -o $@
	mkdir -p build/corpus && ./fuzz build/corpus -max_total_time=60 -max_len=4096
# v0.9.3 PERF sync (src/psync.c unmodified) against simulated clocks: 8 tempos x 1/2/4/24 PPQN x jitter, tempo changes
psync_sim: psync_sim.c $(SRC)/psync.c $(SRC)/psync.h | build
	$(CC) $(CFLAGS) psync_sim.c $(SRC)/psync.c -lm -o $@
# v0.9.3 gate accent: face_accent copied byte-for-byte out of face.c
build/accent.c: $(SRC)/face.c | build ; sed -n '/^void face_accent(uint8_t\* buf, float amt) {/,/^}/p' $< > $@
accent_test: accent_test.c build/accent.c
	$(CC) $(CFLAGS) accent_test.c -o $@
# line numbering: src/lines.c compiled as is; every mix of bad and missing LINE files
lines_test: lines_test.c $(SRC)/lines.c $(SRC)/lines.h $(SRC)/ypack.c $(SRC)/ybus.c $(YT)
	$(CC) $(CFLAGS) -Wno-unused-variable lines_test.c $(SRC)/lines.c $(SRC)/ypack.c $(SRC)/ybus.c $(YT) -lm -o $@
build: ; mkdir -p build
clean: ; rm -rf host_tests settings_sim xcheck psync_sim accent_test lines_test fuzz build
.PHONY: all clean
