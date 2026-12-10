# Copyright (c) 2026 Voxion Labs & Rudranarayan Jena. All rights reserved.
# Licensed under the Voxion Labs Master Proprietary License (VL-MPL) v2.1; see LICENSE.

SHELL           := /bin/sh
.DEFAULT_GOAL   := help

BUILD_DIR       ?= build
SAN_DIR         ?= build-san
BUILD_TYPE      ?= RelWithDebInfo
GENERATOR       ?= Ninja
CMAKE           ?= cmake
CTEST           ?= ctest
PYTHON          ?= python3
JOBS            ?= 4

BRANCH          ?= main
REMOTE          ?= origin
MSG             ?=

EXPECTED_LICENSE_SHA256 := 966efe0cdf81e0de6492436036d30991e2b1a99f65ba036aa2bcf0e803f82307

.PHONY: help configure build test asan tsan py-install py-test \
        format lint zero-js license-check check clean \
        status diff stage unstage commit amend rebase sync push ship

help:
	@echo "Kshar Build, Verification & Git Workflow Targets"
	@echo ""
	@echo "Build & Test:"
	@echo "  make configure          Configure CMake C++20 tree (BUILD_TYPE=$(BUILD_TYPE))"
	@echo "  make build              Compile native C++20 targets"
	@echo "  make test               Run CTest native suite"
	@echo "  make asan               Configure, build, and test with ASan + UBSan"
	@echo "  make tsan               Configure, build, and test with TSan"
	@echo "  make py-install         Build and install editable Python + nanobind package"
	@echo "  make py-test            Run pytest suite"
	@echo ""
	@echo "Policy & Hygiene:"
	@echo "  make zero-js            Fail if any JS/TS/Node/Rust artifacts exist"
	@echo "  make license-check      Verify VL-MPL v2.1 LICENSE SHA-256 integrity"
	@echo "  make format             Run clang-format and ruff format checks"
	@echo "  make lint               Run ruff and mypy strict checks"
	@echo "  make check              Run full policy, license, and available test gates"
	@echo "  make clean              Remove build directories and Python caches"
	@echo ""
	@echo "Git Workflow:"
	@echo "  make status             Show short git status and recent log"
	@echo "  make diff               Show staged and unstaged diffstat"
	@echo "  make stage              Stage all workspace changes (git add -A)"
	@echo "  make unstage            Unstage all pending index entries"
	@echo "  make commit MSG=\"...\"   Commit staged changes with an explicit message"
	@echo "  make amend              Amend the last commit without changing message"
	@echo "  make sync               Fetch $(REMOTE) and rebase onto $(REMOTE)/$(BRANCH)"
	@echo "  make rebase             Alias for sync"
	@echo "  make push               Push current HEAD to $(REMOTE)/$(BRANCH)"
	@echo "  make ship MSG=\"...\"     Run checks, stage, commit, rebase, and push"

configure:
	$(CMAKE) -S . -B $(BUILD_DIR) -G $(GENERATOR) \
		-DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
		-DKSHAR_WERROR=ON \
		-DKSHAR_BUILD_TESTS=ON \
		-DKSHAR_BUILD_EXAMPLES=ON

build: configure
	$(CMAKE) --build $(BUILD_DIR) --parallel $(JOBS)

test: build
	$(CTEST) --test-dir $(BUILD_DIR) --output-on-failure --parallel $(JOBS)

asan:
	$(CMAKE) -S . -B $(SAN_DIR)-asan -G $(GENERATOR) \
		-DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DKSHAR_WERROR=ON \
		-DKSHAR_BUILD_TESTS=ON \
		-DKSHAR_ENABLE_ASAN=ON \
		-DKSHAR_ENABLE_UBSAN=ON
	$(CMAKE) --build $(SAN_DIR)-asan --parallel $(JOBS)
	$(CTEST) --test-dir $(SAN_DIR)-asan --output-on-failure --parallel $(JOBS)

tsan:
	$(CMAKE) -S . -B $(SAN_DIR)-tsan -G $(GENERATOR) \
		-DCMAKE_BUILD_TYPE=RelWithDebInfo \
		-DKSHAR_WERROR=ON \
		-DKSHAR_BUILD_TESTS=ON \
		-DKSHAR_ENABLE_TSAN=ON
	$(CMAKE) --build $(SAN_DIR)-tsan --parallel $(JOBS)
	$(CTEST) --test-dir $(SAN_DIR)-tsan --output-on-failure --parallel $(JOBS)

py-install:
	$(PYTHON) -m pip install --no-build-isolation -e .

py-test:
	$(PYTHON) -m pytest tests/python tests/integration -v --strict-markers

zero-js:
	@$(PYTHON) -c "import pathlib, subprocess, sys; \
	bad_ext = {'.js', '.jsx', '.ts', '.tsx', '.mjs', '.cjs', '.rs'}; \
	bad_names = {'package.json', 'package-lock.json', 'yarn.lock', 'pnpm-lock.yaml', 'bun.lockb', 'Cargo.toml', 'Cargo.lock'}; \
	files = subprocess.check_output(['git', 'ls-files', '--cached', '--others', '--exclude-standard'], text=True).splitlines(); \
	hits = [f for f in files if 'node_modules' in pathlib.Path(f).parts or pathlib.Path(f).name in bad_names or pathlib.Path(f).suffix.lower() in bad_ext]; \
	sys.exit(('POLICY FAIL: forbidden artifacts: ' + ', '.join(hits)) if hits else 0)"
	@echo "[ok] zero-js / zero-rust policy verified"

license-check:
	@$(PYTHON) -c "import hashlib, pathlib, sys; \
	actual = hashlib.sha256(pathlib.Path('LICENSE').read_bytes().replace(b'\r\n', b'\n')).hexdigest(); \
	expected = '$(EXPECTED_LICENSE_SHA256)'; \
	sys.exit(0 if actual == expected else f'LICENSE MISMATCH: {actual} != {expected}')"
	@echo "[ok] LICENSE (VL-MPL v2.1) integrity verified"

format:
	@ruff format --check kshar tests examples scripts plugins

lint:
	@ruff check kshar tests examples scripts plugins
	@mypy --strict kshar

check: license-check zero-js
	@if [ -s scripts/check_all.py ]; then $(PYTHON) scripts/check_all.py; fi
	@echo "[ok] repository policy and available checks passed"

clean:
	rm -rf $(BUILD_DIR) $(SAN_DIR)-asan $(SAN_DIR)-tsan dist wheelhouse .pytest_cache .mypy_cache .ruff_cache
	find . -type d -name "__pycache__" -prune -exec rm -rf {} +

status:
	@git status -sb
	@echo "--- recent commits ---"
	@git log -n 5 --oneline

diff:
	@git diff --stat
	@git diff --cached --stat

stage:
	git add -A
	@git status -sb

unstage:
	git reset HEAD

commit:
	@if [ -z "$(MSG)" ]; then \
		echo "ERROR: MSG is required. Usage: make commit MSG=\"scope: summary\"" >&2; \
		exit 2; \
	fi
	@if git diff --cached --quiet; then \
		echo "Nothing staged to commit. Run 'make stage' first." >&2; \
		exit 1; \
	fi
	git commit -m "$(MSG)"

amend:
	git commit --amend --no-edit

sync:
	git fetch $(REMOTE) $(BRANCH)
	git rebase $(REMOTE)/$(BRANCH)

rebase: sync

push:
	git push $(REMOTE) HEAD:$(BRANCH)

ship: check stage commit sync push
	@echo "[ok] checks passed, committed, rebased onto $(REMOTE)/$(BRANCH), and pushed"
