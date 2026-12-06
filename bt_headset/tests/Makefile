# Host-side unit test for the platform-independent pairing logic.
#   make -C bt_headset/tests
CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined
SRC_DIR := ../source

all: run

test_headset_link_core: test_headset_link_core.c $(SRC_DIR)/headset_link_core.c $(SRC_DIR)/headset_link_core.h
	$(CC) $(CFLAGS) -I$(SRC_DIR) -o $@ test_headset_link_core.c $(SRC_DIR)/headset_link_core.c

run: test_headset_link_core
	./test_headset_link_core

clean:
	rm -f test_headset_link_core

.PHONY: all run clean
