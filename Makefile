.DEFAULT_GOAL := help

BUILD_DIR ?= build
BUILD_TYPE ?= Release
CMAKE ?= cmake
JOBS ?= $(shell nproc 2>/dev/null || echo 1)
PREFIX ?= $(HOME)/.local

.PHONY: help configure build run test clean install uninstall

help:
	@printf '%s\n' \
	  'Reqsend project commands:' \
	  '  make build      Configure and build the application and tests' \
	  '  make run        Build and launch Reqsend' \
	  '  make test       Build and run the test suite' \
	  '  make install    Install under PREFIX (default: ~/.local)' \
	  '  make uninstall  Remove files installed by this build' \
	  '  make clean      Remove generated build files'

configure:
	$(CMAKE) -S . -B $(BUILD_DIR) -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: configure
	$(CMAKE) --build $(BUILD_DIR) --parallel $(JOBS)

run: build
	./$(BUILD_DIR)/reqsend

test: build
	QT_QPA_PLATFORM=offscreen ctest --test-dir $(BUILD_DIR) --output-on-failure --no-tests=error

install: build
	$(CMAKE) --install $(BUILD_DIR) --prefix $(PREFIX)

uninstall:
	@if test -f $(BUILD_DIR)/install_manifest.txt; then \
	  xargs -r rm -f < $(BUILD_DIR)/install_manifest.txt; \
	else \
	  echo 'No install manifest found. Run make install first.'; \
	fi

clean:
	rm -rf $(BUILD_DIR)
