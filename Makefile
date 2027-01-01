# SciQR Makefile
# Builds the zero-dependency ISO C17 QR Code Model 2 + PNG library (`libsciqr`)
# and native terminal CLI (`sciqr`), plus manages the Python/Flask environment.

CC      ?= cc
UNAME_S := $(shell uname -s)

WARN_FLAGS := -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
BASE_FLAGS := -std=c17 -I c/include $(WARN_FLAGS)
OPT_FLAGS  := -O3 -DNDEBUG
SAN_FLAGS  := -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined

ifeq ($(UNAME_S),Darwin)
  LIB_EXT := dylib
  SHLIB_FLAGS := -dynamiclib -install_name @rpath/libsciqr.dylib
  MATH_LIB := -lm
else
  LIB_EXT := so
  SHLIB_FLAGS := -shared
  MATH_LIB := -lm
endif

BUILD_DIR := build

CORE_SRCS := \
	c/src/qr_tables.c \
	c/src/qr_encode.c \
	c/src/png_writer.c \
	c/src/sha256.c

CORE_OBJS := $(patsubst c/src/%.c,$(BUILD_DIR)/%.o,$(CORE_SRCS))

SHARED_LIB := $(BUILD_DIR)/libsciqr.$(LIB_EXT)
CLI_BIN    := $(BUILD_DIR)/sciqr
TEST_BIN   := $(BUILD_DIR)/test_c_qr

.PHONY: all clean test test-sanitizers verify-macos wasm docker-build docker-run deploy-hf venv web sync-github help

all: $(SHARED_LIB) $(CLI_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: c/src/%.c c/include/sciqr.h | $(BUILD_DIR)
	$(CC) $(BASE_FLAGS) $(OPT_FLAGS) -fPIC -c $< -o $@

$(SHARED_LIB): $(CORE_OBJS)
	$(CC) $(SHLIB_FLAGS) $(CORE_OBJS) $(MATH_LIB) -o $@

$(CLI_BIN): c/src/sciqr_cli.c $(CORE_OBJS) c/include/sciqr.h
	$(CC) $(BASE_FLAGS) $(OPT_FLAGS) c/src/sciqr_cli.c $(CORE_OBJS) $(MATH_LIB) -o $@

$(TEST_BIN): tests/test_c_qr.c $(CORE_OBJS) c/include/sciqr.h
	$(CC) $(BASE_FLAGS) -O2 -g tests/test_c_qr.c $(CORE_OBJS) $(MATH_LIB) -o $@

test: $(TEST_BIN) $(CLI_BIN)
	./$(TEST_BIN)
	@if [ -x .venv/bin/pytest ]; then \
		.venv/bin/pytest tests/test_python_and_flask.py -v; \
	fi

test-sanitizers: | $(BUILD_DIR)
	$(CC) $(BASE_FLAGS) $(SAN_FLAGS) tests/test_c_qr.c $(CORE_SRCS) $(MATH_LIB) -o $(BUILD_DIR)/test_c_qr_san
	./$(BUILD_DIR)/test_c_qr_san
	$(CC) $(BASE_FLAGS) $(SAN_FLAGS) c/src/sciqr_cli.c $(CORE_SRCS) $(MATH_LIB) -o $(BUILD_DIR)/sciqr_san
	./$(BUILD_DIR)/sciqr_san --no-open --no-ascii -o $(BUILD_DIR)/san_smoke.png "https://example.org/sciqr-san" > /dev/null
	rm -f $(BUILD_DIR)/san_smoke.png

verify-macos: $(SHARED_LIB)
	swift tests/verify_qr_macos.swift

venv:
	uv sync --extra dev

web: $(SHARED_LIB)
	.venv/bin/python -m sciqr.web.app

sync-github:
	./scripts/sync_to_github.sh "$(MSG)"

wasm:
	mkdir -p web_wasm
	docker run --rm -v "$(CURDIR):/src" -w /src emscripten/emsdk \
		emcc -std=c17 -O3 -I c/include \
			c/src/qr_tables.c c/src/qr_encode.c c/src/png_writer.c c/src/sha256.c c/src/sciqr_wasm.c \
			-sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT='web,node' \
			-sEXPORTED_FUNCTIONS='["_sciqr_wasm_alloc","_sciqr_wasm_free","_sciqr_wasm_max_capacity","_sciqr_wasm_sha256_hex","_sciqr_wasm_encode","_sciqr_wasm_png_ptr","_sciqr_wasm_png_len","_sciqr_wasm_report_json","_sciqr_wasm_version"]' \
			-sEXPORTED_RUNTIME_METHODS='["UTF8ToString","HEAPU8"]' \
			-o web_wasm/sciqr_wasm.js

docker-build:
	docker build -t sciqr-hf:latest .

docker-run: docker-build
	docker run --rm -p 7860:7860 sciqr-hf:latest

deploy-hf:
	./scripts/deploy_hf_space.sh "$(SPACE_ID)"

clean:
	rm -rf $(BUILD_DIR)

help:
	@echo "SciQR targets:"
	@echo "  make all              Build libsciqr and native C CLI (build/sciqr)"
	@echo "  make test             Run C unit tests (and pytest if .venv exists)"
	@echo "  make test-sanitizers  Run ASan/UBSan on C library and CLI"
	@echo "  make verify-macos     Verify 160+ QR PNGs with Apple CoreImage oracle"
	@echo "  make venv             Create .venv via uv sync (flask, pillow, pytest)"
	@echo "  make web              Launch Flask web interface on http://127.0.0.1:5050"
	@echo "  make wasm             Compile C17 core to WebAssembly via Docker emsdk"
	@echo "  make docker-build     Build Hugging Face Spaces Docker image locally"
	@echo "  make docker-run       Run Docker Space image on http://127.0.0.1:7860"
	@echo "  make deploy-hf        Upload Docker Space to Hugging Face (requires hf auth login)"
	@echo "  make sync-github      Mirror to standalone clone and push (optional MSG=...)"
	@echo "  make clean            Remove build artifacts"
