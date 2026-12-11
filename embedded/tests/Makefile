# Unit tests for the uLC LIN stack (embedded/Src/open_lin_*), run on a PC, no hardware needed.
#   make -C embedded/tests        build and run the tests
#   make -C embedded/tests clean
#   make -C embedded/tests SANITIZE=1   with AddressSanitizer + UBSan
# The tests use the firmware configuration in Src/open_lin_cfg.h.
# Based on the open-LIN-c unit tests (https://github.com/open-LIN/open-LIN-c).

LIB_DIR   := ../Src
BUILD_DIR := build
CC        ?= gcc
CXX       ?= g++

WARN      := -Wall -Wextra -Werror
CFLAGS    += -std=c99 $(WARN) -I$(LIB_DIR)
# catch.hpp 1.x needs this on current glibc (SIGSTKSZ is no longer a constant)
CXXFLAGS  += -std=c++11 -Wall -DCATCH_CONFIG_NO_POSIX_SIGNALS -I$(LIB_DIR)

# make SANITIZE=1: AddressSanitizer + UndefinedBehaviorSanitizer, any finding fails the run
ifeq ($(SANITIZE),1)
SAN       := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -g
CFLAGS    += $(SAN)
CXXFLAGS  += $(SAN)
LDFLAGS   += $(SAN)
BUILD_DIR := build-sanitize
endif

LIB_SRC   := $(wildcard $(LIB_DIR)/open_lin_*.c)
SIM_SRC   := open_lin_frame_winOS.c ulc_stubs.c
TEST_SRC  := $(wildcard *.cpp)

OBJS := $(patsubst $(LIB_DIR)/%.c,$(BUILD_DIR)/%.o,$(LIB_SRC)) \
        $(patsubst %.c,$(BUILD_DIR)/%.o,$(SIM_SRC)) \
        $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(TEST_SRC))

.PHONY: test clean
test: $(BUILD_DIR)/open_lin_tests
	./$(BUILD_DIR)/open_lin_tests

$(BUILD_DIR)/open_lin_tests: $(OBJS)
	$(CXX) $^ $(LDFLAGS) -o $@

$(BUILD_DIR)/%.o: $(LIB_DIR)/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: %.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: %.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR):
	mkdir -p $@

clean:
	rm -rf build build-sanitize
