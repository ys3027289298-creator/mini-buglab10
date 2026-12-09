CC ?= gcc
BASE ?= -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Iinclude -g -MMD
MODE ?= asan
ifeq ($(MODE),asan)
SAN := -fsanitize=address,undefined -fno-omit-frame-pointer
OPT :=
else ifeq ($(MODE),tsan)
SAN := -fsanitize=thread
OPT :=
else
# plain：无插桩优化构建，30ns 延迟闸门在该构建下强制
SAN :=
OPT := -O2
endif
CFLAGS := $(BASE) $(OPT) $(SAN)
LDFLAGS := $(SAN)

SRCS := $(wildcard src/*.c)
OBJS := $(SRCS:src/%.c=build/$(MODE)/%.o)
TESTS := $(patsubst tests/test_%.c,build/$(MODE)/test_%,$(wildcard tests/test_*.c))

all: $(TESTS)

build/$(MODE):
	mkdir -p build/$(MODE)

build/tools:
	mkdir -p build/tools

build/$(MODE)/%.o: src/%.c | build/$(MODE)
	$(CC) $(CFLAGS) -c $< -o $@

build/$(MODE)/test_%: tests/test_%.c $(OBJS) | build/$(MODE)
	$(CC) $(CFLAGS) $< $(OBJS) $(LDFLAGS) -lpthread -o $@

run: all
	@for t in $(TESTS); do echo "== $$t"; ./$$t; echo "exit=$$?"; done

# 验收：逐个运行全部 test_*，任一返回非零即失败（CHECK 测试以退出码计数）。
#   make run                 默认 ASan+UBSan（-O0，延迟闸门自动 report-only）
#   make MODE=plain accept   -O2 无插桩，30ns 闸门与全部规模/随机验收强制
accept: $(TESTS)
	@fail=0; for t in $(TESTS); do echo "== $$t"; ./$$t || fail=1; done; \
	if [ $$fail -ne 0 ]; then echo "ACCEPT: FAILURES PRESENT ($(MODE))"; exit 1; fi; \
	echo "ACCEPT: all $(words $(TESTS)) test binaries passed (MODE=$(MODE))"

# 服务端参考进程（含 HTTP API 与前端托管）
FM_SERVER := build/fmserver
$(FM_SERVER): tools/fmserver.c $(SRCS) include/fiemap.h include/fmstore.h include/fmdb.h include/fmapi.h include/fmhttp.h | build/tools
	$(CC) -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Iinclude -O2 \
		tools/fmserver.c $(SRCS) -lpthread -o $@

fmserver: $(FM_SERVER)
	./$(FM_SERVER)

# 真实 SQLite 区间表演证（需要 libsqlite3 开发头/库）
SQLITE_DEMO := build/tools/fm_sqlite_demo
$(SQLITE_DEMO): tools/fm_sqlite_demo.c src/fiemap.c src/fmdb.c include/fiemap.h include/fmdb.h | build/tools
	$(CC) -D_POSIX_C_SOURCE=200809L -std=c11 -Wall -Wextra -Iinclude -O2 \
		tools/fm_sqlite_demo.c src/fiemap.c src/fmdb.c -lsqlite3 -lpthread -o $@

sqlite-demo: $(SQLITE_DEMO)
	./$(SQLITE_DEMO) build/fm_interval.db

clean:
	rm -rf build

-include $(wildcard build/*/*.d)

# 这些 .o 同时是模式规则产物；GNU make 4.3 会在全新构建的 make run
# 结束后把它们当中间文件删掉（不影响已链接的测试二进制，但会让增量
# 构建失效）。声明 .PRECIOUS 保留对象，配合 -MMD 依赖跟踪增量编译。
.PRECIOUS: $(OBJS)

.PHONY: all run accept fmserver sqlite-demo clean
