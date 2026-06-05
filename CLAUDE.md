General

This is a C project

We will use a Makefile structure with make, clean and test targets.

# Ringbuffer

In ringbuffer/ is implemented a ringbuffer that can be used to feed data and pull data from. It will be initialized with a size, and it can be queried for a pointer and size so larger chunks can be fed into it.

It will have test functions that will test its functionality. It will test its speed to see how fast it can be fed data/video.ts through it.


# demuxer

In demuxer an mpegts demuxer is implemented. It is built on the ringbuffer and can be fed data. It will find sync in the mpegts. 

All callbacks are registered in the constructor

On each ts packet a callback will be called with the PID;
When a new PID is encountered a callback will notify about it. It is only returned once.
If demuxer_stream_cb returns 1 the demuxer will create a ringbuffer to accumulate the data of that ringbuffer. 
If accumulated pid data has been collected to assemble a full PES packet a callback will hand over the data PID a,d PTS. If stream starts mid PES packet data will be discarded.

A test will be made where it will test its stability and functionality. We will use the fuill file.


# PES classifyer

pes_classifier will taste pes payload to figure out what kind of data it contains. One or more nalu units, type and if its video is it I frame or deltaframes.


# indexer

In indexer an index will be built for a mpegtsfile, based on demuxer. It will walk through the mpegts file and build an index of where each PES packet start and end in the video.ts file as well as the PTS. PES packets will be indexed sequentially starting form zero in a list for each PID. It will also hold information about the PES payload provided by the PES classifier.


An indexer can serialize and deserialize its contents in a file .index . 

The file will start with a fixed size index of each possible PID. Each entry will have a byte offset to where that index 0 is located in the file. Each PES entry will be fixed size, so If you need PES packet nmber X you can get it from scratch by only reading the index of the index file, compute the index offset to read start and end in the index. And then finally fetch that single range needed for a demuxer to demux the needed PES packet. 

This structure is allow for an user to get a PES payload using minimal data transfer. 


I want a test that will return the last I complete frame (Containing I frame VPS/SPS/PPS) in PID 0x42 and decode it using ffmpeg to a jpg


# python

A python folder will be made. Inside a pybind11 wrapper will be made around the indexer. 


A python script will be made that loads the index and renders random complete I frames from the video PID 0x42. It will stop after 100 images

We must support random frames, so it is needed to find the previous full frame and decode 



# fuse

A fuse filesystem will be created that will mount an index and a ts file. It will present a folder with PIDS 0x43 and 0x43 and for each image in there present a [0 prepended frame index]_[PTS].jpg . Jpegs will be lazily generated if opened
