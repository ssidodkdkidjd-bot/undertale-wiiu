CC ?= cc
CFLAGS ?= -std=gnu99 -O2 -Wall -Wextra -Wno-unused-parameter
SRC = src/host/main.c src/common/datawin.c src/common/gmlvm.c src/common/startup.c src/common/scene.c src/common/png.c src/common/diag.c

gmlrun: $(SRC) src/common/*.h
	$(CC) $(CFLAGS) -o $@ $(SRC) -lm -lz

.PHONY: test clean
test: gmlrun build-tests/diag-input build-tests/gmlstr build-tests/gmlrand build-tests/gmlaudio
	./build-tests/diag-input
	./build-tests/gmlstr
	./build-tests/gmlrand
	./build-tests/gmlaudio
	python3 tests/gen_fixture.py tests/fixture.win
	sh tests/run_tests.sh
	python3 tests/test_probe.py
	python3 tests/test_check_layout.py
	python3 tests/test_room_layout.py

build-tests/diag-input: tests/test_diag_input.c $(filter-out src/host/main.c,$(SRC)) src/common/*.h
	mkdir -p build-tests
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^) -lm -lz

build-tests/gmlstr: tests/test_gmlstr.c src/common/gmlstr.h
	mkdir -p build-tests
	$(CC) $(CFLAGS) -o $@ tests/test_gmlstr.c

build-tests/gmlrand: tests/test_gmlrand.c src/common/gmlrand.h
	mkdir -p build-tests
	$(CC) $(CFLAGS) -o $@ tests/test_gmlrand.c

build-tests/gmlaudio: tests/test_gmlaudio.c src/common/gmlaudio.h
	mkdir -p build-tests
	$(CC) $(CFLAGS) -o $@ tests/test_gmlaudio.c

clean:
	rm -f gmlrun tests/fixture.win build-tests/diag-input build-tests/gmlaudio
