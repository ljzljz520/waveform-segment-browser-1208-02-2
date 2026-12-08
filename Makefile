CC       = gcc
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra -Werror -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
LDLIBS   = -lpthread -lm

SRC = src/format.c src/stats.c src/parser.c src/tape.c src/app.c \
      src/util.c src/gen.c src/perf.c src/ui.c src/alarm.c src/alarmcli.c \
      src/selftest.c src/main.c
OBJ = $(SRC:src/%.c=build/%.o)

wavebrowse: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDLIBS)

build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -c -o $@ $<

build:
	mkdir -p build

test: wavebrowse
	./wavebrowse selftest

check: wavebrowse
	./wavebrowse selftest
	python3 scripts/tui_smoke.py
	./wavebrowse perf --rate 40000 --duration 5
	DURATION=5 RATE=40000 bash scripts/perf_tree.sh

clean:
	rm -rf build wavebrowse

.PHONY: test check clean
