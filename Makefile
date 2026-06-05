CC = gcc
CFLAGS = -Wall -Wextra -O2
LDFLAGS =

SRCS_RB = ringbuffer/ringbuffer.c
SRCS_DMX = demuxer/demuxer.c $(SRCS_RB)
SRCS_PES = pes_classifier/pes_classifier.c
SRCS_IDX = indexer/indexer.c $(SRCS_DMX) $(SRCS_PES)

all: ringbuffer/ringbuffer.o demuxer/demuxer.o pes_classifier/pes_classifier.o indexer/indexer.o

ringbuffer/ringbuffer.o: ringbuffer/ringbuffer.c ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -c -o $@ $<

demuxer/demuxer.o: demuxer/demuxer.c demuxer/demuxer.h ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -c -o $@ $<

pes_classifier/pes_classifier.o: pes_classifier/pes_classifier.c pes_classifier/pes_classifier.h
	$(CC) $(CFLAGS) -c -o $@ $<

indexer/indexer.o: indexer/indexer.c indexer/indexer.h demuxer/demuxer.h pes_classifier/pes_classifier.h
	$(CC) $(CFLAGS) -c -o $@ $<

ringbuffer/test_ringbuffer: ringbuffer/test_ringbuffer.c $(SRCS_RB) ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -o $@ ringbuffer/test_ringbuffer.c $(SRCS_RB) $(LDFLAGS)

demuxer/test_demuxer: demuxer/test_demuxer.c $(SRCS_DMX) demuxer/demuxer.h ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -o $@ demuxer/test_demuxer.c $(SRCS_DMX) $(LDFLAGS)

indexer/test_indexer: indexer/test_indexer.c $(SRCS_IDX) indexer/indexer.h demuxer/demuxer.h \
                      pes_classifier/pes_classifier.h ringbuffer/ringbuffer.h
	$(CC) $(CFLAGS) -o $@ indexer/test_indexer.c $(SRCS_IDX) $(LDFLAGS)

PYTHON_INC = $(shell python3 -c "import pybind11; print(pybind11.get_include())")
PYTHON_FLAGS = $(shell python3-config --includes)
PYTHON_EXT = $(shell python3-config --extension-suffix)

OBJS_IDX = ringbuffer/ringbuffer_pic.o demuxer/demuxer_pic.o \
           pes_classifier/pes_classifier_pic.o indexer/indexer_pic.o

%_pic.o: %.c
	$(CC) $(CFLAGS) -fPIC -c -o $@ $<

python/flexts$(PYTHON_EXT): python/flexts.cpp $(OBJS_IDX)
	g++ -O2 -shared -fPIC -std=c++17 \
		-I$(PYTHON_INC) $(PYTHON_FLAGS) \
		-o $@ python/flexts.cpp $(OBJS_IDX)

python: python/flexts$(PYTHON_EXT)

test: ringbuffer/test_ringbuffer demuxer/test_demuxer indexer/test_indexer
	./ringbuffer/test_ringbuffer
	./demuxer/test_demuxer
	./indexer/test_indexer

clean:
	rm -f ringbuffer/*.o ringbuffer/test_ringbuffer
	rm -f demuxer/*.o demuxer/test_demuxer
	rm -f pes_classifier/*.o
	rm -f indexer/*.o indexer/test_indexer
	rm -f python/flexts*.so
	rm -f ringbuffer/*_pic.o demuxer/*_pic.o pes_classifier/*_pic.o indexer/*_pic.o

.PHONY: all test clean python
