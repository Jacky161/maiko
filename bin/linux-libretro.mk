# Common Options for Linux building as a libretro core

XFILES = $(OBJECTDIR)libretro.o

XFLAGS = -DLIBRETRO -fPIC

XLDFLAGS ?= -shared -fPIC -Wl,--no-undefined
