# EWLR Makefile
# Usage:
#   make          → build benchmark
#   make run      → build and run
#   make clean    → remove binary

CC      = gcc
CFLAGS  = -O2 -Wall -Wextra
LIBS    = -lm -lpthread
TARGET  = benchmark
SRCS    = ewlr.c benchmark.c

all: $(TARGET)

$(TARGET): $(SRCS) ewlr.h
	$(CC) $(CFLAGS) -o $(TARGET) $(SRCS) $(LIBS)

run: all
	./$(TARGET)

clean:
	rm -f $(TARGET)
