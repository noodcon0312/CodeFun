CC      ?= cc
CFLAGS  ?= -std=c11 -O3 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
SRC      = src/util.c src/lexer.c src/parser.c src/check.c src/borrow.c src/resource.c src/codegen.c src/main.c
HDR      = src/codefun.h
DEFS     = -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE
RT       = $(CURDIR)/runtime
EXE      =

ifeq ($(OS),Windows_NT)
CC       = gcc
DEFS     = -D__USE_MINGW_ANSI_STDIO=1
RT       = $(shell cygpath -m "$(CURDIR)")/runtime
EXE      = .exe
endif

all: codefun$(EXE)

codefun$(EXE): $(SRC) $(HDR)
	$(CC) $(CFLAGS) $(DEFS) -DCODEFUN_RT_DIR='"$(RT)"' -o $@ $(SRC)

test: codefun$(EXE)
	sh tests/run_tests.sh
	sh tests/security.sh
	sh tests/regress/run.sh

examples: codefun$(EXE)
	@for f in examples/ok/*.fun; do echo "=== $$f"; ./codefun run $$f --leak-check --allow=fs_write,fs_read || exit 1; done
	@echo "=== examples/ffi/calls_c.fun"; ./codefun run examples/ffi/calls_c.fun --allow=ffi || exit 1
	@for f in examples/bad/*.fun; do echo "=== $$f"; ./codefun check $$f 2>&1 | tail -n 30; done

clean:
	rm -f codefun codefun.exe codefun_demo_*
	rm -rf out

.PHONY: all test examples clean
