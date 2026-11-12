# Milestone 0 — Setup (Nov 12–13, 2026)

## What we did

We didn't write any OS code yet. We built the workshop.

- **WSL2 + Ubuntu 26.04**: a Linux computer running inside Windows, like an app. OS-dev tools are made for Linux.
- **Linux user `sin`**: the everyday user inside Ubuntu. No password.
- **Ready-made tools** (installed from Ubuntu's package store): NASM 3.01, QEMU 10.2.1, GRUB 2.14 tools, xorriso, GDB 17.1, make, git.
- **Cross-compiler** `i686-elf-gcc` 14.2.0 + binutils 2.43.1, built from source into `~/opt/cross` inside Ubuntu. It took one long compile.
- **Project**: this folder, a git repo, a `Makefile`, and `scripts/setup-toolchain.sh` (the exact install recipe, so it can be repeated).

## Why a cross-compiler

Ubuntu's normal `gcc` assumes Linux is underneath the program and quietly adds Linux's code. SinOS has nothing underneath it. The cross-compiler makes code that assumes nothing exists.

Real-world picture: a normal compiler is a chef who assumes the restaurant already has a kitchen. A cross-compiler is a chef packing for a campsite: bring everything, assume nothing.

## How we know it works

- `make` prints every tool's version and ends with `Toolchain OK.`
- A three-line C file compiled into "ELF 32-bit, Intel i386" — the right kind of machine code for SinOS.
- `make qemu-test` starts an empty virtual PC. With no disk it should say "No bootable device".

## My own words

- A compiler turns the code I write into the numbers the CPU understands.
- Ubuntu's normal compiler makes code that asks Linux for help. Inside SinOS there is no Linux to help, so that code would break. The cross-compiler makes code that asks nobody.
- QEMU is like a second PC. It said "No bootable device" because it had no disk.
- Where the disk comes from: we make it ourselves. In Milestone 1 `make` packs GRUB + our kernel into one file, `sinos.iso`, and QEMU uses that file as its disk.
