# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# NEXUS-RT — Convenience Makefile
.DEFAULT_GOAL := help

PYTHON_BIN ?= python3
BUILD_DIR  ?= build_host
PORT       ?= 8095

.PHONY: help build test r5-fw stack-check lean rtl-sim web report

help:
	@echo "NEXUS-RT (Dynamic OpenAMP Topology + 200 MHz AXI-Lite Profiler on KV260)"
	@echo "  make build        Build host C++20 runtime, daemon, sweep CLI & Unity tests"
	@echo "  make test         Run 6/6 Unity v2.6.1 CTest suites"
	@echo "  make r5-fw        Build 4 Dual-R5F TCM ELFs (Bare-Metal & FreeRTOS V10.6.1)"
	@echo "  make stack-check  Run static -fstack-usage verification on R5F ELFs"
	@echo "  make lean         Build Lean 4 v4.16.0 formal proofs (0 sorry)"
	@echo "  make rtl-sim      Run Vivado xsim self-checking RTL assertions"
	@echo "  make web          Launch Coupled 3D Digital Twin Web Cockpit (:$(PORT))"
	@echo "  make report       Run theoretical vs. measured scaling evaluation & 220-DPI plots"

build:
	cmake -S . -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=Release
	cmake --build $(BUILD_DIR) -j8

test: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

r5-fw:
	powershell -ExecutionPolicy Bypass -File firmware/build_r5_fw.ps1

stack-check:
	$(PYTHON_BIN) tools/verify_r5_stack_budget.py

lean:
	cd formal/nexus_lean && lake build

rtl-sim:
	$(PYTHON_BIN) tools/run_rtl_assertions.py

web:
	$(PYTHON_BIN) web/nexus_web_server.py --port $(PORT)

report:
	$(PYTHON_BIN) analysis/evaluate_nexus.py
