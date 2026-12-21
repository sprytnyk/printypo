.DEFAULT_GOAL := help
.PHONY: help run docs screens appimage clean

ifeq ($(OS),Windows_NT)
UCRT64 ?= $(USERPROFILE)/PrintypoTools/ucrt64
export PATH := $(UCRT64)/bin;$(PATH)
endif

help:
	@printf '%s\n' 'Run make run to build and open the app.' \
		'Run make docs to preview the website at http://127.0.0.1:8000/.' \
		'Run make screens to refresh the dark and light screenshots.' \
		'Run make appimage to build the AppImage and archive in build/release/.' \
		'Build the app and tests with cmake --build --preset dev.' \
		'Run make clean to remove build output and test logs.'

run: build/dev/build.ninja
	cmake --build --preset dev --target run

docs:
	python3 -I -m http.server -b 127.0.0.1 -d docs

screens: build/dev/build.ninja
	cmake --build --preset dev --target screens

build/dev/build.ninja:
	cmake --preset dev

appimage:
	cmake --preset release
	cmake --build --preset release
	tools/packaging/build-appimage.sh

clean:
	cmake -E rm -rf -- build Testing
