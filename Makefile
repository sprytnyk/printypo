.DEFAULT_GOAL := help
.PHONY: help run clean

help:
	@printf '%s\n' 'Run make run to build and open the app.' \
		'Build the app and tests with cmake --build --preset dev.' \
		'Run make clean to remove build output, test logs, and Debian helper files.'

run: build/dev/build.ninja
	cmake --build --preset dev-app
	./build/dev/printypo

build/dev/build.ninja:
	cmake --preset dev

clean:
	cmake -E rm -rf -- build Testing debian/.debhelper
