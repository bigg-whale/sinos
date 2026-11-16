#!/usr/bin/env bash
# SinOS Milestone 0: one-time toolchain setup. Run inside WSL2 Ubuntu.
#
#   Part 1 (needs root):  sudo bash scripts/setup-toolchain.sh packages
#   Part 2 (normal user): bash scripts/setup-toolchain.sh cross
#
# Part 1 installs ready-made tools from Ubuntu's package store.
# Part 2 builds the i686-elf cross-compiler from source into ~/opt/cross.
set -euo pipefail

BINUTILS_VER=2.43.1
GCC_VER=14.2.0
TARGET=i686-elf
PREFIX="$HOME/opt/cross"
SRC="$HOME/src/sinos-toolchain"

packages() {
    export DEBIAN_FRONTEND=noninteractive
    apt-get update
    apt-get install -y \
        build-essential nasm qemu-system-x86 grub-pc-bin grub-common xorriso \
        gdb git make wget gnupg \
        dosfstools mtools \
        bison flex libgmp3-dev libmpc-dev libmpfr-dev libisl-dev texinfo
}

fetch() { # fetch <url>  -- download the file and its signature, then verify it
    local url="$1" file
    file="$(basename "$url")"
    [ -f "$file" ] || wget -q --show-progress "$url"
    [ -f "$file.sig" ] || wget -q "$url.sig"
    gpgv --keyring ./gnu-keyring.gpg "$file.sig" "$file"
}

# mkfs.fat, fsck.fat and mtools WITHOUT root: download the two Ubuntu
# packages and unpack them into ~/opt/fattools (the Makefile looks there
# too). This is how they were set up on Nov 16, 2026, because sudo needed
# a password. "packages" above installs the same tools the normal way.
fattools() {
    mkdir -p "$HOME/opt/fattools/debs"
    cd "$HOME/opt/fattools/debs"
    apt-get download dosfstools mtools
    for d in *.deb; do dpkg -x "$d" "$HOME/opt/fattools"; done
}

cross() {
    if [ -x "$PREFIX/bin/$TARGET-gcc" ]; then
        echo "Cross-compiler already installed:"
        "$PREFIX/bin/$TARGET-gcc" --version | head -1
        return
    fi
    mkdir -p "$SRC" "$PREFIX"
    cd "$SRC"
    export PATH="$PREFIX/bin:$PATH"

    [ -f gnu-keyring.gpg ] || wget -q https://ftp.gnu.org/gnu/gnu-keyring.gpg
    fetch "https://ftp.gnu.org/gnu/binutils/binutils-$BINUTILS_VER.tar.xz"
    fetch "https://ftp.gnu.org/gnu/gcc/gcc-$GCC_VER/gcc-$GCC_VER.tar.xz"
    [ -d "binutils-$BINUTILS_VER" ] || tar xf "binutils-$BINUTILS_VER.tar.xz"
    [ -d "gcc-$GCC_VER" ] || tar xf "gcc-$GCC_VER.tar.xz"

    # binutils = the assembler and linker for our target
    mkdir -p build-binutils && cd build-binutils
    "../binutils-$BINUTILS_VER/configure" --target="$TARGET" --prefix="$PREFIX" \
        --with-sysroot --disable-nls --disable-werror
    make -j"$(nproc)"
    make install
    cd ..

    # gcc = the C compiler itself, built with no OS and no C library underneath
    mkdir -p build-gcc && cd build-gcc
    "../gcc-$GCC_VER/configure" --target="$TARGET" --prefix="$PREFIX" \
        --disable-nls --enable-languages=c --without-headers
    make -j"$(nproc)" all-gcc
    make -j"$(nproc)" all-target-libgcc
    make install-gcc
    make install-target-libgcc
    cd ..

    "$PREFIX/bin/$TARGET-gcc" --version | head -1
}

case "${1:-}" in
    packages) packages ;;
    fattools) fattools ;;
    cross)    cross ;;
    *) echo "usage: $0 packages|fattools|cross" >&2; exit 2 ;;
esac
