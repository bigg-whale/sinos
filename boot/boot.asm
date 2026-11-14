; boot.asm: the very first SinOS code that runs, straight after GRUB.
;
; GRUB has already switched the CPU into 32-bit protected mode and copied
; our kernel to 1 MiB. Our job here is tiny:
;   1. carry the Multiboot header, so GRUB recognises us as a kernel
;   2. set up a stack, because C cannot run without one
;   3. call kernel_main() in kernel.c
;   4. if kernel_main ever returns, halt the CPU forever

bits 32

; ---- Multiboot header -------------------------------------------------
; GRUB scans the first 8 KiB of the kernel file for these three numbers.
MB_MAGIC    equ 0x1BADB002              ; "I am a Multiboot kernel"
MB_ALIGN    equ 1 << 0                  ; load modules on 4 KiB boundaries
MB_MEMINFO  equ 1 << 1                  ; please give us a memory map
MB_FLAGS    equ MB_ALIGN | MB_MEMINFO
MB_CHECKSUM equ -(MB_MAGIC + MB_FLAGS)  ; magic + flags + checksum must = 0

section .multiboot
align 4
    dd MB_MAGIC
    dd MB_FLAGS
    dd MB_CHECKSUM

; ---- The stack --------------------------------------------------------
; 16 KiB of empty memory. On x86 the stack grows DOWNWARDS, so we point
; the stack pointer (esp) at the top end, not the bottom.
section .bss
align 16
stack_bottom:
    resb 16384
stack_top:

; ---- Entry point ------------------------------------------------------
; linker.ld names _start as the place execution begins.
section .text
global _start
extern kernel_main

_start:
    mov esp, stack_top      ; give C a stack to use

    ; GRUB left two notes for us in registers, and we must not lose them:
    ;   eax = the Multiboot magic number 0x2BADB002 ("a Multiboot-compliant
    ;         boot loader started you", so we know the next note is real)
    ;   ebx = the address of the Multiboot info structure (GRUB's report:
    ;         how much memory there is, and a map of it)
    ; C functions read their arguments from the stack. With the standard
    ; 32-bit C rules the FIRST argument must be pushed LAST, so we push
    ; the info pointer first, then the magic. kernel_main(magic, mbi) then
    ; sees exactly those two values as its arguments.
    push ebx
    push eax
    call kernel_main        ; hand over to our C code

    ; kernel_main should never return, but if it does, stop safely:
    cli                     ; ignore all interrupts
.hang:
    hlt                     ; sleep the CPU until an interrupt (none will come)
    jmp .hang               ; just in case something wakes it, sleep again
