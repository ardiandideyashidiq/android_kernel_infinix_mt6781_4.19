#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Optional overrides via environment variables
CLANG_DIR="${CLANG_DIR:-}"
DEFCONFIG="${DEFCONFIG:-infinix_x670_defconfig}"
OUT_DIR="${OUT_DIR:-out}"
JOBS="${JOBS:-$(nproc)}"
TARGETS="${TARGETS:-Image.gz dtbs}"

if [ -n "$CLANG_DIR" ]; then
    if [ -d "${CLANG_DIR}/bin" ]; then
        export PATH="${CLANG_DIR}/bin:$PATH"
    elif [ -d "$CLANG_DIR" ]; then
        export PATH="${CLANG_DIR}:$PATH"
    else
        echo "Error: CLANG_DIR does not exist: $CLANG_DIR" >&2
        exit 1
    fi
fi

# Verify required build tools are available
for tool in clang ld.lld llvm-ar llvm-nm llvm-objcopy llvm-objdump llvm-readelf llvm-strip make bc; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Error: required tool not found in PATH: $tool" >&2
        exit 1
    fi
done

export ARCH="${ARCH:-arm64}"
export SUBARCH="${SUBARCH:-arm64}"
export CC="${CC:-clang}"
export LD="${LD:-ld.lld}"
export AR="${AR:-llvm-ar}"
export NM="${NM:-llvm-nm}"
export OBJCOPY="${OBJCOPY:-llvm-objcopy}"
export OBJDUMP="${OBJDUMP:-llvm-objdump}"
export READELF="${READELF:-llvm-readelf}"
export STRIP="${STRIP:-llvm-strip}"
export CLANG_TRIPLE="${CLANG_TRIPLE:-aarch64-linux-gnu-}"
export CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
export LLVM="${LLVM:-1}"
export LLVM_IAS="${LLVM_IAS:-1}"

CLANG_VER="$("$CC" --version | head -n 1)"

echo "=========================================================="
echo " Building Kernel Linux 4.19"
echo " Source:    $SCRIPT_DIR"
echo " Output:    $OUT_DIR"
echo " Defconfig: $DEFCONFIG"
echo " Toolchain: $CLANG_VER"
echo " Jobs:      $JOBS"
echo "=========================================================="

cd "$SCRIPT_DIR"

MAKE_ARGS=(O="$OUT_DIR")

# Ensure defconfig is synced if requested or when no .config exists yet
if [ "${1:-}" = "defconfig" ] || [ ! -f "${OUT_DIR}/.config" ]; then
    if [ ! -f "arch/${ARCH}/configs/${DEFCONFIG}" ]; then
        echo "Error: defconfig not found: arch/${ARCH}/configs/${DEFCONFIG}" >&2
        exit 1
    fi
    make "${MAKE_ARGS[@]}" "$DEFCONFIG"
fi

# Always resolve default answers for any new Kconfig options
make "${MAKE_ARGS[@]}" olddefconfig

# Build Kernel targets
# shellcheck disable=SC2086
make "${MAKE_ARGS[@]}" -j"$JOBS" $TARGETS

echo "=========================================================="
echo " Build Completed Successfully!"
echo " Kernel: ${OUT_DIR}/arch/${ARCH}/boot/Image.gz"
echo " DTB:    ${OUT_DIR}/arch/${ARCH}/boot/dts/mediatek/mt6781.dtb"
echo "=========================================================="
