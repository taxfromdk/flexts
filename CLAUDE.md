General

This is a C project

We will use a Makefile structure with make, clean and test targets.

# Ringbuffer

In ringbuffer/ is implemented a ringbuffer that can be used to feed data and pull data from. It will be initialized with a size, and it can be queried for a pointer and size so larger chunks can be fed into it.

It will have test functions that will test its functionality. It will test its speed to see how fast it can be fed data/video.ts through it.


# demuxer

In demuxer an mpegts demuxer is implemented. It is built on the ringbuffer and can be fed data. It will find sync in the mpegts and have a callback with each ts packet. 

A test will be made where it will test its stability and functionality. 

For the etst of the packet callback only the first 1000 will be run.




