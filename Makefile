.DEFAULT_GOAL := help
.PHONY: help run appimage clean

help:
	@printf '%s\n' 'Run make run to build and open the app.' \
		'Run make appimage to build the AppImage and archive in build/release/.' \
		'Build the app and tests with cmake --build --preset dev.' \
		'Run make clean to remove build output and test logs.'

run: build/dev/build.ninja
	cmake --build --preset dev-app
	./build/dev/printypo

build/dev/build.ninja:
	cmake --preset dev

appimage:
	cmake --preset release
	cmake --build --preset release
	tools/packaging/build-appimage.sh

clean:
	cmake -E rm -rf -- build Testing
