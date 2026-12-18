DD      := vendor/dd-trace-cpp
DD_LIB  := $(shell find $(DD)/build -name 'libdd_trace_c.*' \( -name '*.dylib' -o -name '*.so' \) 2>/dev/null | head -1)
CC      ?= cc
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -pthread
INCLUDE := -I$(DD)/binding/c/include

all: lynx-c-demo

tracer:
	./scripts/build_tracer.sh

lynx-c-demo: src/main.c
	@test -n "$(DD_LIB)" || (echo "Run 'make tracer' first" && exit 1)
	$(CC) $(CFLAGS) $(INCLUDE) src/main.c -o $@ \
	  -L$(dir $(DD_LIB)) -ldd_trace_c -Wl,-rpath,$(abspath $(dir $(DD_LIB)))

run: lynx-c-demo
	./lynx-c-demo

clean:
	rm -f lynx-c-demo

.PHONY: all tracer run clean
