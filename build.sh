#!/bin/sh
# Linux cross-build: needs gcc-mingw-w64-i686. Winamp is 32-bit, so the DLL must be too.
set -e
i686-w64-mingw32-gcc -shared -O2 -ffast-math -mstackrealign -Wall -Wextra -o vis_scope3d.dll vis_scope3d.c \
  -static-libgcc -s -Wl,--dynamicbase,--nxcompat -lopengl32 -lgdi32 -luser32
