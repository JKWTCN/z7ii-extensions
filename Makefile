# SPDX-License-Identifier: MIT
# Z7II Extensions developer and CI workflow.
# On bare Windows PowerShell without GNU make, invoke `python -B tools/dev_cli.py <target>` directly.

.DEFAULT_GOAL := help

PYTHON            ?= $(shell command -v python3 2>/dev/null || command -v python 2>/dev/null || echo python3)
OUT_DIR           ?= build
BASELINE          ?= releases/latest
COV_BASE_REF      ?= 7465934
MIN_DIFF_LINE     ?= 85
BENCH_BASELINE    ?= 7465934
LLVM_BIN          ?=
FILTER            ?=
TEST_ARGS         ?=
SD_DRIVE          ?=
FORCE             ?= 0
READ_CHUNK_KIB    ?= 256
STACK_LIMIT_MAIN  ?= 2560
STACK_LIMIT_SLAVE ?= 6144

LLVM_ARGS   := $(if $(strip $(LLVM_BIN)),--llvm-bin "$(LLVM_BIN)")
FILTER_ARGS := $(if $(strip $(FILTER)),--filter "$(FILTER)")
FORCE_ARGS  := $(if $(filter 1 true TRUE yes YES,$(FORCE)),--force)
DEV_CLI     := $(PYTHON) -B tools/dev_cli.py $(LLVM_ARGS)

.PHONY: help all doctor modules package test coverage bench bench-quick budget stack guard-host compdb check deploy-sd clean

help: ## Show available targets and configurable options
	@$(PYTHON) -B -c 'import re, sys; print("Z7II Extensions targets:\n"); [print(f"  make {m.group(1):<12s} {m.group(2)}") for line in open(sys.argv[1], encoding="utf-8") if (m := re.match(r"^([a-zA-Z0-9_-]+):.*?##\s*(.+)$$", line))]' "$(firstword $(MAKEFILE_LIST))"
	@printf '\nConfigurable variables (override via VAR=value):\n'
	@printf '  OUT_DIR=%s  BASELINE=%s  READ_CHUNK_KIB=%s\n' "$(OUT_DIR)" "$(BASELINE)" "$(READ_CHUNK_KIB)"
	@printf '  COV_BASE_REF=%s  MIN_DIFF_LINE=%s  BENCH_BASELINE=%s\n' "$(COV_BASE_REF)" "$(MIN_DIFF_LINE)" "$(BENCH_BASELINE)"
	@printf '  LLVM_BIN=%s  FILTER=%s  TEST_ARGS=%s\n' "$(LLVM_BIN)" "$(FILTER)" "$(TEST_ARGS)"
	@printf '  STACK_LIMIT_MAIN=%s  STACK_LIMIT_SLAVE=%s\n' "$(STACK_LIMIT_MAIN)" "$(STACK_LIMIT_SLAVE)"
	@printf '  SD_DRIVE=%s  FORCE=%s\n' "$(SD_DRIVE)" "$(FORCE)"

all: package ## Build and package all four card modules (alias for package)

doctor: ## Verify Python 3.12+, LLVM >= 19 (#embed), and 32-bit host C toolchain
	$(DEV_CLI) doctor

modules: ## Build Z72APP.BIN and Z72SLV.BIN feature modules into $(OUT_DIR)/modules/
	$(DEV_CLI) modules --out-dir "$(OUT_DIR)"

package: ## Build modules, package 4 card BINs into $(OUT_DIR)/card-release/, verify SHA256SUMS
	$(DEV_CLI) package --out-dir "$(OUT_DIR)" --baseline "$(BASELINE)" --read-chunk-kib "$(READ_CHUNK_KIB)"

test: ## Run automated test suite (use FILTER=... and/or TEST_ARGS=...)
	$(DEV_CLI) test $(FILTER_ARGS) -- $(TEST_ARGS)

coverage: ## Run tests with LLVM/Python coverage and enforce PR diff line gate (MIN_DIFF_LINE=85)
	$(DEV_CLI) coverage --out-dir "$(OUT_DIR)" --base-ref "$(COV_BASE_REF)" --min-diff-line "$(MIN_DIFF_LINE)" $(FILTER_ARGS) -- $(TEST_ARGS)

bench: ## Run full baseline-vs-HEAD benchmark suite into $(OUT_DIR)/bench/
	$(DEV_CLI) bench --out-dir "$(OUT_DIR)" --baseline "$(BENCH_BASELINE)"

bench-quick: ## Run quick deterministic benchmark suite with regression gate into $(OUT_DIR)/bench/
	$(DEV_CLI) bench-quick --out-dir "$(OUT_DIR)" --baseline "$(BENCH_BASELINE)"

budget: ## Print size & RAM/BSS delta table vs $(BASELINE) and enforce hard memory limits
	$(DEV_CLI) budget --out-dir "$(OUT_DIR)" --baseline "$(BASELINE)" --read-chunk-kib "$(READ_CHUNK_KIB)"

stack: ## Run full ARM -fstack-usage audit for Main & Slave and enforce stack limits
	$(DEV_CLI) stack --limit-main "$(STACK_LIMIT_MAIN)" --limit-slave "$(STACK_LIMIT_SLAVE)"

guard-host: ## Verify flashed 1.70-r5.1 host files are untouched and build cleanly
	$(DEV_CLI) guard-host

compdb: ## Generate compile_commands.json for clangd / VS Code IDE navigation
	$(DEV_CLI) compdb --out-dir "$(OUT_DIR)" --read-chunk-kib "$(READ_CHUNK_KIB)"

check: ## Run full pre-PR gate (doctor + package + budget + stack + guard-host + test)
	$(DEV_CLI) check --out-dir "$(OUT_DIR)" --baseline "$(BASELINE)" --read-chunk-kib "$(READ_CHUNK_KIB)" --limit-main "$(STACK_LIMIT_MAIN)" --limit-slave "$(STACK_LIMIT_SLAVE)" $(FILTER_ARGS) -- $(TEST_ARGS)

deploy-sd: ## Safely deploy ONLY the 4 card BINs to SD_DRIVE with SHA-256 readback
	$(DEV_CLI) deploy-sd --out-dir "$(OUT_DIR)" --sd-drive "$(SD_DRIVE)" $(FORCE_ARGS)

clean: ## Remove $(OUT_DIR) and compile_commands.json
	$(DEV_CLI) clean --out-dir "$(OUT_DIR)"
