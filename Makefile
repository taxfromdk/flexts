CC = gcc
CFLAGS = -Wall -Wextra -O2
LDFLAGS =

all: ringbuffer/ringbuffer.o

ringbuffer/ringbuffer.o: ringbuffer/ringbuffer.c ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -c -o $@ $<

ringbuffer/test_ringbuffer: ringbuffer/test_ringbuffer.c ringbuffer/ringbuffer.c ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -o $@ ringbuffer/test_ringbuffer.c ringbuffer/ringbuffer.c $(LDFLAGS)

test: ringbuffer/test_ringbuffer
	./ringbuffer/test_ringbuffer

clean:
	rm -f ringbuffer/*.o ringbuffer/test_ringbuffer

.PHONY: all test clean
