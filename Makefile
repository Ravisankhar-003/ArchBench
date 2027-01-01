CC      ?= gcc
CFLAGS  := -std=c11 -Wall -Wextra -Wpedantic
OPT     ?= -O2
LDFLAGS := -lm

ifeq ($(OS),Windows_NT)
  EXE := .exe
  MKDIR = if not exist build mkdir build
else
  EXE :=
  MKDIR = mkdir -p build
endif

.PHONY: all test bench quick clean

all: build/archbench$(EXE)

build/archbench$(EXE): src/archbench.c src/stats.h src/timer.h
	$(MKDIR)
	$(CC) $(CFLAGS) $(OPT) -DOPT_LEVEL_STR=\"$(OPT)\" src/archbench.c -o $@ $(LDFLAGS)

build/test_stats$(EXE): tests/test_stats.c src/stats.h src/timer.h
	$(MKDIR)
	$(CC) $(CFLAGS) -O1 tests/test_stats.c -o $@ $(LDFLAGS)

test: build/test_stats$(EXE)
	./build/test_stats$(EXE)

bench:
	python scripts/run_suite.py --clean

quick:
	python scripts/run_suite.py --quick --clean

clean:
ifeq ($(OS),Windows_NT)
	if exist build rmdir /s /q build
else
	rm -rf build
endif
