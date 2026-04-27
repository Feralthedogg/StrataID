CC ?= gcc
AR ?= ar

BUILD_DIR ?= build
TEST_DIR ?= $(BUILD_DIR)/tests
MKDIR_P ?= mkdir -p
UNAME_S := $(shell uname -s 2>/dev/null)
CC_VERSION := $(shell $(CC) --version 2>/dev/null)
CC_IS_CLANG := $(findstring clang,$(CC_VERSION))
CC_IS_GCC := $(findstring GCC,$(CC_VERSION))

BASE_CFLAGS := -O3 -DNDEBUG -std=c11 -D_POSIX_C_SOURCE=200809L \
  -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wstrict-prototypes -Wmissing-prototypes \
  -Wformat=2 -Wundef -Wpointer-arith -Wcast-qual -Wcast-align -Wwrite-strings \
  -Werror=implicit-function-declaration -Werror=incompatible-pointer-types -Werror=return-type \
  -Werror=vla \
  -Wdeprecated-declarations \
  -fomit-frame-pointer -ffunction-sections -fdata-sections \
  -fdiagnostics-show-option \
  -fno-diagnostics-color \
  -ffile-prefix-map=$(PWD)=.

GCC_CFLAGS := -fno-plt \
  -fdiagnostics-parseable-fixits \
  -fdiagnostics-show-caret \
  -fdiagnostics-show-line-numbers \
  -fdiagnostics-column-unit=byte

CLANG_CFLAGS := -fdiagnostics-parseable-fixits

ifeq ($(CC_IS_CLANG),)
  COMPILER_CFLAGS := $(GCC_CFLAGS)
else
  COMPILER_CFLAGS := $(CLANG_CFLAGS)
endif

CFLAGS ?= $(BASE_CFLAGS) $(COMPILER_CFLAGS)

ifeq ($(UNAME_S),Darwin)
  PLATFORM_CPPFLAGS := -D_DARWIN_C_SOURCE
else
  PLATFORM_CPPFLAGS :=
endif

CPPFLAGS ?= $(PLATFORM_CPPFLAGS) -Iinclude -Isrc/include
LDFLAGS ?=
LIBS ?=

EXEEXT =

ifeq ($(OS),Windows_NT)
  EXEEXT = .exe
  SHARED_LIB = $(BUILD_DIR)/strata_id.dll
  SHARED_CFLAGS =
  IMPLIB = $(BUILD_DIR)/libstrata_id.dll.a
  SHARED_LDFLAGS = -shared -Wl,--export-all-symbols -Wl,--out-implib,$(IMPLIB)
  DLL_BENCH_LIBS =
else
  SHARED_CFLAGS = -fPIC
  ifeq ($(UNAME_S),Darwin)
    SHARED_LIB = $(BUILD_DIR)/libstrata_id.dylib
    SHARED_LDFLAGS = -dynamiclib -Wl,-install_name,@rpath/libstrata_id.dylib
    DLL_BENCH_LIBS =
  else
    SHARED_LIB = $(BUILD_DIR)/libstrata_id.so
    SHARED_LDFLAGS = -shared
    DLL_BENCH_LIBS = -ldl
  endif
endif

STATIC_LIB = $(BUILD_DIR)/libstrata_id.a
TEST_BENCH = $(TEST_DIR)/bench$(EXEEXT)
TEST_VERIFY = $(TEST_DIR)/verify$(EXEEXT)
TEST_DLL_BENCH = $(TEST_DIR)/dll_bench$(EXEEXT)
TESTS = $(TEST_BENCH) $(TEST_VERIFY) $(TEST_DLL_BENCH)

SRC = \
  src/platform/strata_cpu.c \
  src/platform/strata_time.c \
  src/platform/strata_persist.c \
  src/util/strata_codec.c \
  src/util/strata_pack.c \
  src/util/strata_base32.c \
  src/core/strata_id.c \
  src/util/strata_alloc.c \
  src/core/strata_shared.c

OBJ = $(SRC:.c=.o)

all: $(SHARED_LIB) $(STATIC_LIB)

$(BUILD_DIR):
	$(MKDIR_P) $(BUILD_DIR)

$(TEST_DIR): | $(BUILD_DIR)
	$(MKDIR_P) $(TEST_DIR)

$(STATIC_LIB): $(OBJ) | $(BUILD_DIR)
	$(AR) rcs $@ $^

shared: $(SHARED_LIB)

$(SHARED_LIB): $(SRC) | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SHARED_CFLAGS) $(CPPFLAGS) -o $@ $^ $(LDFLAGS) $(LIBS) $(SHARED_LDFLAGS)

bench: $(TEST_BENCH)

verify: $(TEST_VERIFY)

dll_bench: $(TEST_DLL_BENCH)

test: $(TESTS)

$(TEST_BENCH): tests/bench.c $(STATIC_LIB) | $(TEST_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(STATIC_LIB) $(LDFLAGS) $(LIBS) -lpthread || \
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(STATIC_LIB) $(LDFLAGS) $(LIBS)

$(TEST_VERIFY): tests/verify.c $(STATIC_LIB) | $(TEST_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(STATIC_LIB) $(LDFLAGS) $(LIBS) -lpthread || \
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(STATIC_LIB) $(LDFLAGS) $(LIBS)

$(TEST_DLL_BENCH): tests/dll_bench.c $(SHARED_LIB) | $(TEST_DIR)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(LDFLAGS) $(LIBS) $(DLL_BENCH_LIBS)

clean:
	rm -f $(OBJ) $(STATIC_LIB) $(SHARED_LIB) $(IMPLIB) $(TESTS) \
	  libstrata_id.a libstrata_id.dll.a libstrata_id.so libstrata_id.dylib strata_id.dll \
	  bench bench.exe verify verify.exe dll_bench dll_bench.exe

.PHONY: all clean shared test bench verify dll_bench
