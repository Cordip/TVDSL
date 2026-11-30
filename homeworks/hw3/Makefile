CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
PYTHON ?= python3

HW1 = ../hw1
HW2 = ../hw2
INCLUDES = -Iinclude -I$(HW2)/include -I$(HW2)/src -I$(HW1)/include -I$(HW1)/src
LIB_SRC = src/analysis.c src/print.c $(wildcard $(HW2)/src/*/*.c $(HW1)/src/*/*.c)
LIB_HDR = $(wildcard include/*.h src/*.h $(HW2)/include/*.h $(HW2)/src/*/*.h $(HW1)/include/*.h $(HW1)/src/*/*.h)
SANITIZE = -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g -O1

.PHONY: all test check clean
all: hw3

hw3: src/main.c $(LIB_SRC) $(LIB_HDR)
	$(CC) $(INCLUDES) $(CPPFLAGS) $(CFLAGS) src/main.c $(LIB_SRC) -o $@

build/unit: tests/unit.c $(LIB_SRC) $(LIB_HDR)
	@mkdir -p build
	$(CC) $(INCLUDES) $(CPPFLAGS) $(CFLAGS) tests/unit.c $(LIB_SRC) -o $@

build/check/hw3: src/main.c $(LIB_SRC) $(LIB_HDR)
	@mkdir -p build/check
	$(CC) $(INCLUDES) $(CPPFLAGS) $(CFLAGS) $(SANITIZE) src/main.c $(LIB_SRC) -o $@

build/check/unit: tests/unit.c $(LIB_SRC) $(LIB_HDR)
	@mkdir -p build/check
	$(CC) $(INCLUDES) $(CPPFLAGS) $(CFLAGS) $(SANITIZE) tests/unit.c $(LIB_SRC) -o $@

test: hw3 build/unit
	./build/unit
	$(PYTHON) -B tests/run.py ./hw3 $(HW2)/tests/examples

check: build/check/hw3 build/check/unit
	./build/check/unit
	$(PYTHON) -B tests/run.py ./build/check/hw3 $(HW2)/tests/examples

clean:
	rm -rf hw3 build
