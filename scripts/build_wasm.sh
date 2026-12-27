#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WASI_VER="24"
WASI_FULL="24.0"

if [[ -z "${WASI_SDK_PATH:-}" ]]; then
  OS="$(uname -s)"
  ARCH="$(uname -m)"
  if [[ "$OS" == "Darwin" && "$ARCH" == "arm64" ]]; then
    PLATFORM="arm64-macos"
  elif [[ "$OS" == "Darwin" && "$ARCH" == "x86_64" ]]; then
    PLATFORM="x86_64-macos"
  elif [[ "$OS" == "Linux" && "$ARCH" == "x86_64" ]]; then
    PLATFORM="x86_64-linux"
  elif [[ "$OS" == "Linux" && "$ARCH" == "aarch64" ]]; then
    PLATFORM="arm64-linux"
  else
    echo "Unsupported host for automatic wasi-sdk download: ${OS}/${ARCH}. Set WASI_SDK_PATH manually." >&2
    exit 1
  fi
  WASI_SDK_PATH="/tmp/wasi-sdk-${WASI_FULL}-${PLATFORM}"
  if [[ ! -x "${WASI_SDK_PATH}/bin/clang++" ]]; then
    TARBALL="/tmp/wasi-sdk-${WASI_FULL}-${PLATFORM}.tar.gz"
    URL="https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-${WASI_VER}/wasi-sdk-${WASI_FULL}-${PLATFORM}.tar.gz"
    echo "[build_wasm] Downloading ${URL} ..."
    curl -fsSL "$URL" -o "$TARBALL"
    rm -rf "$WASI_SDK_PATH"
    tar -xzf "$TARBALL" -C /tmp
    rm -f "$TARBALL"
  fi
fi

CXX="${WASI_SDK_PATH}/bin/clang++"
if [[ ! -x "$CXX" ]]; then
  echo "wasi-sdk clang++ not found at ${CXX}" >&2
  exit 1
fi

OUT_WASM="${ROOT_DIR}/extension/cherry_engine.wasm"

SRCS=(
  "${ROOT_DIR}/src/core/auth.cpp"
  "${ROOT_DIR}/src/core/json.cpp"
  "${ROOT_DIR}/src/core/sha256.cpp"
  "${ROOT_DIR}/src/html/html_byline.cpp"
  "${ROOT_DIR}/src/html/html_cherry_css_math.cpp"
  "${ROOT_DIR}/src/html/html_cherry_dom_blocks.cpp"
  "${ROOT_DIR}/src/html/html_cherry_dom_extract.cpp"
  "${ROOT_DIR}/src/html/html_cherry_dom_parse.cpp"
  "${ROOT_DIR}/src/html/html_cherry_sanitize.cpp"
  "${ROOT_DIR}/src/html/html_code.cpp"
  "${ROOT_DIR}/src/html/html_entities.cpp"
  "${ROOT_DIR}/src/html/html_features.cpp"
  "${ROOT_DIR}/src/html/html_json_ld.cpp"
  "${ROOT_DIR}/src/html/html_markdown.cpp"
  "${ROOT_DIR}/src/html/html_markdown_ast.cpp"
  "${ROOT_DIR}/src/html/html_markdown_inline.cpp"
  "${ROOT_DIR}/src/html/html_media_links.cpp"
  "${ROOT_DIR}/src/html/html_parser.cpp"
  "${ROOT_DIR}/src/html/html_renderer.cpp"
  "${ROOT_DIR}/src/html/html_scan_utils.cpp"
  "${ROOT_DIR}/src/html/html_snapshot.cpp"
  "${ROOT_DIR}/src/html/html_table.cpp"
  "${ROOT_DIR}/src/html/html_topology.cpp"
  "${ROOT_DIR}/src/html/html_trace.cpp"
  "${ROOT_DIR}/src/model/embedded_weights.cpp"
  "${ROOT_DIR}/src/model/math_cherry_v6_runtime.cpp"
  "${ROOT_DIR}/src/model/runtime_ops.cpp"
  "${ROOT_DIR}/src/model/sxm_format.cpp"
  "${ROOT_DIR}/src/engine/article_cherry_v6_features.cpp"
  "${ROOT_DIR}/src/engine/article_engine.cpp"
  "${ROOT_DIR}/src/engine/article_engine_cherry_v6.cpp"
  "${ROOT_DIR}/src/wasm/cherry_wasm_api.cpp"
)

echo "[build_wasm] Compiling ${#SRCS[@]} C++20 sources -> ${OUT_WASM} ..."
"$CXX" \
  --target=wasm32-wasi \
  -mexec-model=reactor \
  -std=c++20 \
  -O3 \
  -DNDEBUG \
  -flto \
  -fno-exceptions \
  -fno-rtti \
  -I"${ROOT_DIR}/include" \
  -I"${ROOT_DIR}/src/html" \
  "${SRCS[@]}" \
  -Wl,--export=_initialize \
  -Wl,--export=cherry_alloc \
  -Wl,--export=cherry_free \
  -Wl,--export=cherry_init \
  -Wl,--export=cherry_weight_bytes \
  -Wl,--export=cherry_analyze \
  -Wl,--export=cherry_output_ptr \
  -Wl,--export=cherry_output_len \
  -Wl,--export=cherry_clear_output \
  -Wl,--strip-all \
  -o "$OUT_WASM"

ls -lh "$OUT_WASM"
