.DEFAULT_GOAL := help
.PHONY: help clean

help:
	@printf '%s\n' 'Build with cmake --preset dev and cmake --build --preset dev.' \
		'Run make clean to remove build output, test logs, and Debian helper files.'

clean:
	cmake -E rm -rf -- build Testing debian/.debhelper
