# c89trace — build & test

CC      ?= cc
CFLAGS  ?= -std=c89 -Wall -Wextra -pedantic

UNITY_DIR = vendor/Unity/src

.PHONY: test clean

test: test_trace
	./test_trace

test_trace: test_trace.c c89trace.c c89trace.h $(UNITY_DIR)/unity.c
	$(CC) $(CFLAGS) -o $@ test_trace.c c89trace.c $(UNITY_DIR)/unity.c -I. -I$(UNITY_DIR)

clean:
	rm -f test_trace
	rm -rf test_trace.dSYM
