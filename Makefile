CC ?= gcc
BASE ?= -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Iinclude -g -MMD
MODE ?= asan
ifeq ($(MODE),asan)
SAN := -fsanitize=address,undefined -fno-omit-frame-pointer
else ifeq ($(MODE),tsan)
SAN := -fsanitize=thread
else
SAN :=
endif
CFLAGS := $(BASE) $(SAN)
LDFLAGS := $(SAN)

SRCS := $(wildcard src/*.c)
OBJS := $(SRCS:src/%.c=build/$(MODE)/%.o)
TESTS := $(patsubst tests/test_%.c,build/$(MODE)/test_%,$(wildcard tests/test_*.c))

all: $(TESTS)

build/$(MODE):
	mkdir -p build/$(MODE)

build/$(MODE)/%.o: src/%.c | build/$(MODE)
	$(CC) $(CFLAGS) -c $< -o $@

build/$(MODE)/test_%: tests/test_%.c $(OBJS) | build/$(MODE)
	$(CC) $(CFLAGS) $< $(OBJS) $(LDFLAGS) -lpthread -o $@

run: all
	@fail=0; for t in $(TESTS); do echo "== $$t"; ./$$t; rc=$$?; echo "exit=$$rc"; if [ $$rc -ne 0 ]; then fail=1; fi; done; \
	if [ $$fail -ne 0 ]; then echo "make run: TESTS FAILED"; exit 1; fi; \
	echo "make run: all $(words $(TESTS)) test binaries passed"

# refwalk 判据 5 的 -O2 时延基准（不带 sanitizer，对应服务端运行形态）
build/bench:
	mkdir -p $@

build/bench/refwalk_bench: tests/refwalk_bench.c src/refwalk.c include/refwalk.h | build/bench
	$(CC) -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Iinclude -O2 \
		tests/refwalk_bench.c src/refwalk.c -o $@

bench-refwalk: build/bench/refwalk_bench
	./build/bench/refwalk_bench

clean:
	rm -rf build

-include $(wildcard build/*/*.d)

.PHONY: all run clean bench-refwalk
