CC = clang

WARNFLAGS = -Wall -Wextra -Wcast-qual -Wconversion -Wsign-conversion \
            -Wshadow -Wpointer-arith -Wformat=2 -Wundef \
            -Wold-style-definition -Wmissing-prototypes -Wstrict-prototypes \
            -Wvla -Wdouble-promotion

TIDY_CHECKS = clang-analyzer-*,bugprone-*,cert-*,cppcoreguidelines-owning-memory,cppcoreguidelines-no-malloc

INCLUDES = -Iinclude -I$(ZLIB_DIR) -I$(MICROTAR_DIR)/src

DEBUG_CFLAGS     = $(WARNFLAGS) -g -O0 -pthread $(INCLUDES)
SANITIZE_CFLAGS  = $(WARNFLAGS) -g -O1 -pthread -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer $(INCLUDES)
RELEASE_CFLAGS   = $(WARNFLAGS) -O2 -pthread -DNDEBUG $(INCLUDES)

LDFLAGS =
LDLIBS = $(ZLIB_DIR)/libz.a -lcrypto

TARGET    = focis
BUILD_DIR = build
DEBUG_DIR    = $(BUILD_DIR)/debug
SANITIZE_DIR = $(BUILD_DIR)/sanitize
RELEASE_DIR  = $(BUILD_DIR)/release

MICROTAR_VER = 0.1.0
MICROTAR_DIR = third_party/microtar-$(MICROTAR_VER)

CRITERION_VER   = 2.4.3
CRITERION_DIR   = third_party/criterion-$(CRITERION_VER)
CRITERION_BUILD  = $(CRITERION_DIR)/build
CRITERION_INC   = -I$(CRITERION_DIR)/include
CRITERION_LIB   = -L$(CRITERION_DIR)/lib -lcriterion
CRITERION_RPATH = -Wl,-rpath,'$$ORIGIN/../../../$(CRITERION_DIR)/lib'
CRITERION_TARGET = $(CRITERION_DIR)/lib/libcriterion.so

ZLIB_VER = 1.3.2
ZLIB_DIR = third_party/zlib-$(ZLIB_VER)
ZLIB_LIB = $(ZLIB_DIR)/libz.a

SRCS = src/main.c src/archive.c src/unpack.c src/util.c src/walk.c src/idx.c src/epoch.c src/tree.c src/hash.c src/index.c $(MICROTAR_DIR)/src/microtar.c

DEBUG_OBJS    = $(SRCS:%.c=$(DEBUG_DIR)/%.o)
SANITIZE_OBJS = $(SRCS:%.c=$(SANITIZE_DIR)/%.o)
RELEASE_OBJS  = $(SRCS:%.c=$(RELEASE_DIR)/%.o)

LIB_SRCS = src/archive.c src/unpack.c src/util.c src/walk.c src/idx.c src/epoch.c src/tree.c src/hash.c src/index.c $(MICROTAR_DIR)/src/microtar.c
LIB_SANITIZE_OBJS = $(LIB_SRCS:%.c=$(SANITIZE_DIR)/%.o)

TEST_SRCS = $(wildcard tests/unit/*.c)
TEST_BINS = $(TEST_SRCS:tests/unit/%.c=$(SANITIZE_DIR)/tests/%)

TEST_FIXTURE_DIR ?= $(CURDIR)/tests/unit/parent
TEST_CFLAGS  = $(SANITIZE_CFLAGS) $(CRITERION_INC) \
               -DTEST_FIXTURE_DIR='"$(TEST_FIXTURE_DIR)"'
TEST_LDFLAGS = $(CRITERION_LIB) $(CRITERION_RPATH) $(LDLIBS)

TSAN_DIR    = $(BUILD_DIR)/tsan
TSAN_CFLAGS = $(WARNFLAGS) -g -O1 -pthread -fsanitize=thread -fno-omit-frame-pointer $(INCLUDES)

# The concurrent tree needs only these sources (no zlib/OpenSSL/microtar).
STRESS_SRCS = tests/stress/tree-stress.c src/idx.c src/epoch.c src/tree.c
STRESS_ARGS ?= 8 5

.PHONY: all debug sanitize release test test-unit stress tidy analyze clean compile_commands.json

all: debug release

submodules:
	git submodule update --init --recursive

debug: submodules $(DEBUG_DIR)/$(TARGET)

sanitize: submodules $(SANITIZE_DIR)/$(TARGET)

release: submodules $(RELEASE_DIR)/$(TARGET)

tidy: compile_commands.json
	clang-tidy -p . --checks='$(TIDY_CHECKS)' $(SRCS)

analyze:
	@mkdir -p $(BUILD_DIR)/analyze
	scan-build -o $(BUILD_DIR)/analyze $(MAKE) clean debug

$(DEBUG_DIR)/$(TARGET): $(DEBUG_OBJS) $(LDLIBS)
	@mkdir -p $(dir $@)
	$(CC) $(DEBUG_CFLAGS) $(LDFLAGS) $(DEBUG_OBJS) -o $@ $(LDLIBS)

$(SANITIZE_DIR)/$(TARGET): $(SANITIZE_OBJS) $(LDLIBS)
	@mkdir -p $(dir $@)
	$(CC) $(SANITIZE_CFLAGS) $(LDFLAGS) $(SANITIZE_OBJS) -o $@ $(LDLIBS)

$(RELEASE_DIR)/$(TARGET): $(RELEASE_OBJS) $(LDLIBS)
	@mkdir -p $(dir $@)
	$(CC) $(RELEASE_CFLAGS) $(LDFLAGS) $(RELEASE_OBJS) -o $@ $(LDLIBS)
	strip $@

$(SANITIZE_DIR)/tests/%: tests/unit/%.c $(LIB_SANITIZE_OBJS) $(CRITERION_TARGET)
	@mkdir -p $(dir $@)
	$(CC) $(TEST_CFLAGS) $< $(LIB_SANITIZE_OBJS) -o $@ $(TEST_LDFLAGS)

$(ZLIB_LIB):
	cd $(ZLIB_DIR) && ./configure --static
	$(MAKE) -C $(ZLIB_DIR) libz.a

$(CRITERION_TARGET):
	rm -rf $(CRITERION_BUILD)
	meson setup $(CRITERION_BUILD) $(CRITERION_DIR) --buildtype=debugoptimized --libdir=lib -Dc_std=gnu11
	meson compile -C $(CRITERION_BUILD)
	DESTDIR=$(CURDIR)/$(CRITERION_DIR)/_stage meson install -C $(CRITERION_BUILD)
	@mkdir -p $(CRITERION_DIR)/lib $(CRITERION_DIR)/include
	cp -a $(CRITERION_DIR)/_stage/usr/local/lib/libcriterion.* $(CRITERION_DIR)/lib/
	cp -a $(CRITERION_DIR)/_stage/usr/local/include/criterion $(CRITERION_DIR)/include/

test: submodules $(TEST_BINS)
	@for t in $(TEST_BINS); do \
		echo "==> $$t"; \
		$$t || exit 1; \
	done

# Same as `test` but never touches the submodules.
test-unit: $(TEST_BINS)
	@for t in $(TEST_BINS); do \
		echo "==> $$t"; \
		$$t || exit 1; \
	done

$(SANITIZE_DIR)/stress/tree-stress: $(STRESS_SRCS) $(wildcard include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(SANITIZE_CFLAGS) $(STRESS_SRCS) -o $@

$(TSAN_DIR)/stress/tree-stress: $(STRESS_SRCS) $(wildcard include/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(TSAN_CFLAGS) $(STRESS_SRCS) -o $@

stress: $(SANITIZE_DIR)/stress/tree-stress $(TSAN_DIR)/stress/tree-stress
	$(SANITIZE_DIR)/stress/tree-stress $(STRESS_ARGS)
	$(TSAN_DIR)/stress/tree-stress $(STRESS_ARGS)

$(DEBUG_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(DEBUG_CFLAGS) -c $< -o $@

$(SANITIZE_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(SANITIZE_CFLAGS) -c $< -o $@

$(RELEASE_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(RELEASE_CFLAGS) -c $< -o $@

compile_commands.json:
	bear -- $(MAKE) clean debug test

clean:
	rm -rf $(BUILD_DIR) .cache compile_commands.json

distclean:
	$(MAKE) -C $(ZLIB_DIR) distclean 2>/dev/null || true
	rm -f $(ZLIB_LIB)
	rm -rf $(CRITERION_BUILD) $(CRITERION_DIR)/lib $(CRITERION_DIR)/include/criterion $(CRITERION_DIR)/_stage
