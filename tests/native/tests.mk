# tests.mk - native memory test build rules
#
# Build and run the C test harness that verifies memory management
# in Koskari's native types. Intended for use inside the container
# or directly; invoke with make -f tests.mk <target>.
#
# Invoke from the top level using:
#   make test-native
#   make test-asan
#   make test-valgrind


# Python configuration
PYTHON ?= python3
PYTHON_CONFIG ?= $(PYTHON)-config

# Compiler: CC from the environment when set (make test-native CC=...
# passes it into the container); clang otherwise. The harness compiles
# every koskari/lib source, evaluator included, so CC must support
# musttail (clang, or GCC 15+); the container ships only clang.
ifeq ($(origin CC),default)
CC := clang
endif

# Test and library sources discovered via globs (stay in sync with tree)
LIB_DIR := ../../koskari/lib
TEST_SRCS := $(wildcard test_*.c)
LIB_SRCS := $(wildcard $(LIB_DIR)/*.c)

# Everything a library object textually includes: the headers and the
# opcode tables beside the sources, and the fragments one directory
# down (dynchain/, eval/, func/, matcher/, opcode/, transform/), which
# setup.py lists as depends for the same reason. Coarse on purpose: an
# edit to any of them rebuilds every object.
LIB_DEPS := $(wildcard $(LIB_DIR)/*.h) $(wildcard $(LIB_DIR)/*.incl) \
            $(wildcard $(LIB_DIR)/*/*.c)

# Build output directory (empty = current dir; set e.g. BUILD_DIR=/build in container)
BUILD_DIR ?=
OBJDIR := $(or $(BUILD_DIR),.)
VPATH := . $(LIB_DIR)

# All sources
SRCS := $(TEST_SRCS) $(LIB_SRCS)

# Object files (under OBJDIR when BUILD_DIR is set)
TEST_OBJS := $(addprefix $(OBJDIR)/, $(notdir $(TEST_SRCS:.c=.o)))
LIB_OBJS := $(addprefix $(OBJDIR)/, $(notdir $(LIB_SRCS:.c=.o)))
OBJS := $(TEST_OBJS) $(LIB_OBJS)

# Output binary
TARGET := $(OBJDIR)/test_harness

# Compiler flags
PYTHON_CFLAGS := $(shell $(PYTHON_CONFIG) --cflags 2>/dev/null || echo "-I/usr/include/python3")
PYTHON_LDFLAGS := $(shell $(PYTHON_CONFIG) --ldflags --embed 2>/dev/null || $(PYTHON_CONFIG) --ldflags 2>/dev/null)

CFLAGS := -std=c99 -Wall -Werror -g
CFLAGS += $(PYTHON_CFLAGS)
CFLAGS += -I$(LIB_DIR)

# Optional tracing flags (e.g. make KOS_TRACE_FREELIST=1)
ifneq ($(KOS_TRACE_FREELIST),)
CFLAGS += -DKOS_TRACE_FREELIST=$(KOS_TRACE_FREELIST)
endif
ifneq ($(KOS_TRACE_EVENTS),)
CFLAGS += -DKOS_TRACE_EVENTS=$(KOS_TRACE_EVENTS)
endif
ifneq ($(KOS_TRACE_TIMING),)
CFLAGS += -DKOS_TRACE_TIMING=$(KOS_TRACE_TIMING)
endif
ifneq ($(KOS_TRACE_EVAL_SYNC),)
CFLAGS += -DKOS_TRACE_EVAL_SYNC=$(KOS_TRACE_EVAL_SYNC)
endif
# Disable every object freelist so freed memory reaches the allocator
# and ASan or Valgrind can see a read of a freed node
ifneq ($(KOS_NOFREELIST),)
CFLAGS += -DKOS_NOFREELIST=1
endif
# Build without read-only code protection
ifneq ($(KOS_NO_PROTECT),)
CFLAGS += -DKOS_NO_PROTECT=1
endif
ifneq ($(VERBOSE_DEBUG),)
CFLAGS += -DVERBOSE_DEBUG=$(VERBOSE_DEBUG)
endif

LDFLAGS := $(PYTHON_LDFLAGS)

# ASan flags (used by test-asan target)
ASAN_CFLAGS := -fsanitize=address -fno-omit-frame-pointer
ASAN_LDFLAGS := -fsanitize=address

# Python's cflags on aarch64 carry -mbranch-protection=standard, which
# marks the harness as BTI. The static ASan runtime's interceptor
# trampolines (clang 18) have no BTI landing pad, so on a CPU that
# enforces BTI the first malloc reached through the PLT raises SIGILL.
# The ASan harness is built without branch protection there. x86_64
# clang rejects the flag.
ifneq ($(filter aarch64 arm64,$(shell uname -m)),)
ASAN_CFLAGS += -mbranch-protection=none
endif

# ASan options
# Note: detect_leaks=0 because Python's allocator causes false positives.
# We're testing for use-after-free, double-free, buffer overflows - not leaks.
# Leak detection in C extensions embedded in Python is unreliable.
ASAN_OPTIONS := detect_leaks=0:print_stats=1

# Valgrind options
# Note: We only fail on actual errors, not leaks, because Python's allocator
# and internal structures cause many false positive leak reports.
VALGRIND := valgrind
VALGRIND_OPTS := --leak-check=full \
                 --show-leak-kinds=definite,indirect,possible \
                 --errors-for-leak-kinds=none \
                 --track-origins=yes \
                 --error-exitcode=1 \
                 --num-callers=64 \
                 --suppressions=valgrind-python.supp

##@ Build Targets

.PHONY: all build clean help normal asan valgrind

.DEFAULT_GOAL := help

help:  ## Display this help
	@awk 'BEGIN {FS = ":.*##"; printf "\nUsage:\n  make \033[36m<target>\033[0m\n"} /^[a-zA-Z0-9_-]+:.*?##/ { printf "  \033[36m%-20s\033[0m %s\n", $$1, $$2 } /^##@/ { printf "\n\033[1m%s\033[0m\n", substr($$0, 5) } ' $(MAKEFILE_LIST)

build: $(TARGET)  ## Build the test harness

normal: test  ## Run tests normally (default for container)
asan: test-asan  ## Run tests with AddressSanitizer
valgrind: test-valgrind  ## Run tests under Valgrind
all: normal asan valgrind  ## Run all test modes


# Full Python unit test suite under sanitizers. Driven by tox using
# the [testenv:asan] / [testenv:valgrind] definitions in setup.cfg
# (single source of truth shared with host-side runs); the tox workdir
# stays in the container, off the /src mount.

.PHONY: suite-asan suite-valgrind

suite-asan:  ## Run the FULL unit test suite with an ASan-instrumented extension
	@mkdir -p /build/tox
	@case "$$($(CC) --version 2>/dev/null | head -n1)" in \
	   *clang*) ASAN_RT=$$($(CC) -print-file-name=libclang_rt.asan.so) ;; \
	   *) ASAN_RT=$$($(CC) -print-file-name=libasan.so.8) ;; \
	 esac; \
	 if [ ! -e "$$ASAN_RT" ]; then \
	   echo "error: ASan runtime for $(CC) not found in container"; \
	   exit 1; \
	 fi; \
	 cd /src && \
	 CC=$(CC) \
	 KOS_ASAN=1 \
	 LD_PRELOAD="$$ASAN_RT" \
	 ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
	 tox --workdir /build/tox -re asan

suite-valgrind:  ## Run the FULL unit test suite under Valgrind (slow)
	@mkdir -p /build/tox
	@cd /src && CC=$(CC) tox --workdir /build/tox -re valgrind

$(OBJDIR):
	mkdir -p $@

$(TARGET): $(TEST_OBJS) $(LIB_OBJS) | $(OBJDIR)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

# Test source compilation
$(OBJDIR)/%.o: %.c test_harness.h $(LIB_DEPS) | $(OBJDIR)
	$(CC) $(CFLAGS) -c -o $@ $<

# Library source compilation (from lib directory): one object per
# top-level source, rebuilt when the source or anything it includes
# changes
$(OBJDIR)/%.o: $(LIB_DIR)/%.c $(LIB_DEPS) | $(OBJDIR)
	$(CC) $(CFLAGS) -c -o $@ $<


clean:  ## Remove build artifacts
	rm -f $(TARGET) $(TEST_OBJS) $(LIB_OBJS)
	rm -f $(TARGET)-asan

##@ Test Targets

.PHONY: test test-asan test-valgrind

test: $(TARGET)  ## Run tests normally
	@echo "Running native memory tests..."
	@echo ""
	$(TARGET)

# ASan build - compile all sources with sanitizer flags
$(TARGET)-asan: CFLAGS += $(ASAN_CFLAGS)
$(TARGET)-asan: LDFLAGS += $(ASAN_LDFLAGS)
$(TARGET)-asan: $(TEST_SRCS) $(LIB_SRCS) test_harness.h $(LIB_DEPS) | $(OBJDIR)
	$(CC) $(CFLAGS) -o $@ $(TEST_SRCS) $(LIB_SRCS) $(LDFLAGS)

test-asan: $(TARGET)-asan  ## Run tests with AddressSanitizer
	@echo "Running native memory tests with AddressSanitizer..."
	@echo ""
	ASAN_OPTIONS=$(ASAN_OPTIONS) $(TARGET)-asan

test-valgrind: $(TARGET)  ## Run tests under Valgrind
	@echo "Running native memory tests under Valgrind..."
	@echo ""
	@if [ ! -f valgrind-python.supp ]; then \
		echo "Warning: valgrind-python.supp not found, expect false positives"; \
	fi
	PYTHONMALLOC=malloc $(VALGRIND) $(VALGRIND_OPTS) $(TARGET)

##@ Development

.PHONY: rebuild check-python

rebuild: clean build  ## Clean and rebuild

check-python:  ## Show Python configuration being used
	@echo "Python: $(PYTHON)"
	@echo "Python config: $(PYTHON_CONFIG)"
	@echo "CFLAGS: $(CFLAGS)"
	@echo "LDFLAGS: $(LDFLAGS)"


# The end.
