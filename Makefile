.DEFAULT_GOAL := help
.PHONY: help run appimage clean

ifeq ($(OS),Windows_NT)
UCRT64 ?= $(USERPROFILE)/PrintypoTools/ucrt64
export PATH := $(UCRT64)/bin;$(PATH)
endif

help:
	@printf '%s\n' 'Run make run to build and open the app.' \
		'Run make appimage to build the AppImage and archive in build/release/.' \
		'Build the app and tests with cmake --build --preset dev.' \
		'Run make clean to remove build output and test logs.'

run: build/dev/build.ninja
	cmake --build --preset dev --target run

build/dev/build.ninja:
	cmake --preset dev

appimage:
	cmake --preset release
	cmake --build --preset release
	tools/packaging/build-appimage.sh

clean:
	cmake -E rm -rf -- build Testing
