:CC := cc
CSTD := -std=c23
CFLAGS := $(CSTD) -Wall -Wextra -Wpedantic -O2 -D_POSIX_C_SOURCE=200809L
LDFLAGS :=
LDLIBS :=

SRC_DIR := src
BUILD_DIR := build

COMMON_SRCS := \
	$(SRC_DIR)/common.c \
	$(SRC_DIR)/json.c \
	$(SRC_DIR)/config.c \
	$(SRC_DIR)/state.c

PACKAGES_SRCS := \
	$(COMMON_SRCS) \
	$(SRC_DIR)/fetch.c \
	$(SRC_DIR)/repo.c \
	$(SRC_DIR)/archive.c \
	$(SRC_DIR)/install.c \
	$(SRC_DIR)/setup.c \
	$(SRC_DIR)/main.c

PKGBUILD_SRCS := \
	$(COMMON_SRCS) \
	$(SRC_DIR)/archive.c \
	$(SRC_DIR)/pkgbuild.c

PACKAGES_OBJS := $(PACKAGES_SRCS:$(SRC_DIR)/%.c=$(BUILD_DIR)/%.o)
PKGBUILD_OBJS := $(PKGBUILD_SRCS:$(SRC_DIR)/%.c=$(BUILD_DIR)/%.o)

BIN := packages
PKGBUILD_BIN := pkgbuild

.PHONY: all clean

all: $(BIN)

packages.package: $(BIN) $(PKGBUILD_BIN)
	mkdir pack
	cp $(BIN) pack/
	cp $(PKGBUILD_BIN) pack/
	cp info.json pack/
	./$(PKGBUILD_BIN) dir pack --name packages
	rm -rf pack
	

$(BIN): $(PACKAGES_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(PKGBUILD_BIN): $(PKGBUILD_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

clean:
	rm -rf $(BUILD_DIR) $(BIN) $(PKGBUILD_BIN)
