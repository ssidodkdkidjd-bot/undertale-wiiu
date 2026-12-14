CC ?= cc
CFLAGS ?= -std=gnu99 -O2 -Wall -Wextra -Wno-unused-parameter
SRC = src/host/main.c src/common/datawin.c src/common/gmlvm.c src/common/startup.c src/common/scene.c src/common/png.c src/common/diag.c

gmlrun: $(SRC) src/common/*.h
	$(CC) $(CFLAGS) -o $@ $(SRC) -lm -lz

.PHONY: test clean
test: gmlrun
	python3 tests/gen_fixture.py tests/fixture.win
	sh tests/run_tests.sh
	python3 tests/test_probe.py
	python3 tests/test_check_layout.py
	python3 tests/test_room_layout.py

clean:
	rm -f gmlrun tests/fixture.win
