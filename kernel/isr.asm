; isr.asm: the first few instructions that run when an interrupt fires.
;
; "ISR" = interrupt service routine = the handler for one interrupt.
;
; The CPU jumps here in the MIDDLE of whatever code was running. That code
; had values in the registers, and a normal C function would overwrite
; them. So each handler starts with a small "stub" that:
;   1. saves every register on the stack
;   2. calls one ordinary C function, isr_handler() in idt.c
;   3. restores every register
;   4. runs iret, which resumes the interrupted code
;
; Before any of this runs, the CPU itself has already pushed onto the stack:
;   eflags, cs, eip   (eip = the address it was at: "where the spoon is")
; and, for SOME exceptions only, an extra "error code" with more detail.

bits 32

extern isr_handler

; ---- Three stub patterns ----------------------------------------------
; Most exceptions push no error code. For those we push a fake 0, so the
; stack looks the same shape for every interrupt and C can read it the
; same way each time.

%macro ISR_NOERR 1          ; exceptions WITHOUT a CPU error code
global isr%1
isr%1:
    push dword 0            ; fake error code
    push dword %1           ; which interrupt number this is
    jmp isr_common
%endmacro

%macro ISR_ERR 1            ; exceptions WITH a CPU error code
global isr%1
isr%1:
                            ; (the CPU already pushed the error code)
    push dword %1           ; which interrupt number this is
    jmp isr_common
%endmacro

; Hardware interrupts (IRQs) come from chips, not from a CPU mistake, so
; the CPU never pushes an error code for them. Same shape as ISR_NOERR,
; but it takes two numbers: the IRQ line (0-15, only there to make the
; list below easy for humans to read) and the interrupt number the CPU
; sees (32-47), which is what actually gets used.
%macro IRQ 2                ; hardware interrupt: IRQ line, vector number
global isr%2
isr%2:
    push dword 0            ; fake error code
    push dword %2           ; which interrupt number this is (32-47)
    jmp isr_common
%endmacro

; ---- Stamp out the 32 exception stubs -------------------------------------------
; Intel decides which exceptions carry an error code: 8, 10-14, 17, 21,
; 29 and 30. Everything else does not.
section .text

ISR_NOERR 0                 ; divide error
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6                 ; invalid opcode
ISR_NOERR 7
ISR_ERR   8                 ; double fault
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13                ; general protection fault
ISR_ERR   14                ; page fault
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; ---- Stamp out the 16 hardware interrupt stubs ------------------------
; After the PIC is remapped (see pic.c), IRQ 0 arrives as interrupt 32,
; IRQ 1 as 33, and so on up to IRQ 15 as 47.
IRQ  0, 32                  ; timer
IRQ  1, 33                  ; keyboard
IRQ  2, 34                  ; cascade (the slave PIC is wired in here)
IRQ  3, 35
IRQ  4, 36
IRQ  5, 37
IRQ  6, 38
IRQ  7, 39
IRQ  8, 40
IRQ  9, 41
IRQ 10, 42
IRQ 11, 43
IRQ 12, 44
IRQ 13, 45
IRQ 14, 46
IRQ 15, 47

; ---- The system call stub ---------------------------------------------
; Interrupt 0x80 (128) is not an error and not hardware: a ring-3 program
; runs "int 0x80" ON PURPOSE to ask the kernel for something. Same shape
; as the others, so the C side sees the program's registers (eax = which
; system call, ebx/ecx/edx = its arguments).
global isr128
isr128:
    push dword 0            ; fake error code
    push dword 128          ; interrupt number
    jmp isr_common

; ---- The shared part --------------------------------------------------
; Every stub jumps here. The order of the pushes below must match
; "struct registers" in include/idt.h exactly, in reverse.
isr_common:
    pusha                   ; save eax, ecx, edx, ebx, esp, ebp, esi, edi
    push ds                 ; save the data segment registers
    push es
    push fs
    push gs

    mov ax, 0x10            ; make sure we use the kernel data segment
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    cld                     ; C code expects the "direction flag" cleared

    push esp                ; argument for C: where the saved registers are
    call isr_handler
    add esp, 4              ; throw the argument away

    pop gs                  ; put everything back, in reverse order
    pop fs
    pop es
    pop ds
    popa
    add esp, 8              ; throw away the interrupt number + error code
    iret                    ; resume the interrupted code

; ---- A list of all 48 stub addresses ----------------------------------
; idt.c loops over this list instead of naming isr0 ... isr47 one by one.
; Entries 0-31 are the exceptions, 32-47 the hardware interrupts.
section .rodata
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 48
    dd isr%+i
%assign i i+1
%endrep
