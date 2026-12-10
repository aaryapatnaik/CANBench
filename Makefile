CC = gcc
CPPFLAGS += -Iinclude
CFLAGS = -O2 -std=gnu11 -Wall -Wextra -Wpedantic
LDLIBS = -lm

PROGRAMS := capture capture_mutex capture_ringbuff read_log replay traffic_gen
BINS := $(addprefix bin/,$(PROGRAMS))

.PHONY: all clean
all: $(BINS)

bin/capture_mutex bin/capture_ringbuff: THREAD_FLAGS := -pthread

bin/%: src/%.c Makefile | bin
	$(CC) $(CPPFLAGS) $(CFLAGS) $(THREAD_FLAGS) -MMD -MP -MF $@.d -MT $@ $< $(LDFLAGS) $(LDLIBS) -o $@

bin:
	mkdir -p $@

clean:
	$(RM) $(BINS) $(addsuffix .d,$(BINS))

-include $(addsuffix .d,$(BINS))
