CXX ?= g++
CXXFLAGS ?= -O3 -std=c++17 -Wall -Wextra -flto=auto
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS := $(shell sdl2-config --libs)
SRC := src/cpu.cpp src/nds.cpp src/video.cpp src/main.cpp
BUILD = $(CXX) $(CXXFLAGS) $(SDL_CFLAGS) $(SRC) -o bananads $(SDL_LIBS)

bananads: $(SRC) src/cpu.h src/nds.h
	$(BUILD)

test: bananads
	sh tests/run.sh

clean:
	rm -f bananads
