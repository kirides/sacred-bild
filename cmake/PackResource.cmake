# Gzips one text file that gear.rc embeds (src/gear/resource.cpp inflates it): cmake -DIN=<file> -DOUT=<file> -P cmake/PackResource.cmake
file(ARCHIVE_CREATE OUTPUT "${OUT}" PATHS "${IN}" FORMAT raw COMPRESSION GZip COMPRESSION_LEVEL 9)
