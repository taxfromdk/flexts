CC = gcc
CFLAGS = -Wall -Wextra -O2
LDFLAGS =

all: ringbuffer/ringbuffer.o demuxer/demuxer.o

ringbuffer/ringbuffer.o: ringbuffer/ringbuffer.c ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -c -o $@ $<

demuxer/demuxer.o: demuxer/demuxer.c demuxer/demuxer.h ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -c -o $@ $<

ringbuffer/test_ringbuffer: ringbuffer/test_ringbuffer.c ringbuffer/ringbuffer.c ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -o $@ ringbuffer/test_ringbuffer.c ringbuffer/ringbuffer.c $(LDFLAGS)

demuxer/test_demuxer: demuxer/test_demuxer.c demuxer/demuxer.c demuxer/demuxer.h \
                      ringbuffer/ringbuffer.c ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -o $@ demuxer/test_demuxer.c demuxer/demuxer.c ringbuffer/ringbuffer.c $(LDFLAGS)

test: ringbuffer/test_ringbuffer demuxer/test_demuxer
	./ringbuffer/test_ringbuffer
	./demuxer/test_demuxer

clean:
	rm -f ringbuffer/*.o ringbuffer/test_ringbuffer
	rm -f demuxer/*.o demuxer/test_demuxer

.PHONY: all test clean
