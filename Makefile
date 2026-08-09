# ZelgionDB — Makefile (cross-platform, clang)
#
# Build:  make
# Run:    make run
# Test:   make test
# Clean:  make clean

CC      = clang
CFLAGS  = -std=c11 -O2 -Wall -Wextra -Wpedantic -D_CRT_SECURE_NO_WARNINGS
LDFLAGS =

# Windows vs Unix linking.
ifeq ($(OS),Windows_NT)
    LDFLAGS += ws2_32.lib
    EXE = zelgiondb.exe
else
    LDFLAGS += -lpthread
    EXE = zelgiondb
endif

# Source files.
SRCS = src/sds.c src/dict.c src/resp.c src/db.c src/commands.c \
       src/net/server.c src/queue/queue.c src/pubsub/pubsub.c \
       src/http/http.c src/persist/aof.c src/main.c

OBJS = $(SRCS:.c=.o)

# Default target.
all: $(EXE)

$(EXE): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

# Run the server.
run: $(EXE)
	./$(EXE) --dashboard dashboard

# Quick build + run with debug output.
debug: CFLAGS = -std=c11 -g -O0 -Wall -Wextra -D_CRT_SECURE_NO_WARNINGS
debug: $(EXE)
	./$(EXE) --dashboard dashboard

# Tests.
test: $(EXE)
	@echo "Running tests..."
	@clang -std=c11 -O2 -Wall -Isrc tests/test_sds.c src/sds.c -o tests/test_sds && tests/test_sds
	@clang -std=c11 -O2 -Wall -Isrc tests/test_dict.c src/dict.c src/sds.c -o tests/test_dict && tests/test_dict
	@clang -std=c11 -O2 -Wall -Isrc tests/test_resp.c src/resp.c src/sds.c -o tests/test_resp && tests/test_resp

# Clean.
clean:
	rm -f $(OBJS) $(EXE) tests/test_sds tests/test_dict tests/test_resp

.PHONY: all run debug test clean
