; usermode.asm: the jump from ring 0 down into ring 3.
;
;   void enter_user_mode(uint32_t entry, uint32_t user_esp);
;
; There is no "go to ring 3" instruction. The only way down is to PRETEND
; we are returning from an interrupt that happened in ring 3.
;
; When a real interrupt cuts into a ring-3 program, the CPU pushes five
; things on the kernel stack:  ss, esp, eflags, cs, eip  (the program's).
; "iret" pops those five and resumes the program.
;
; So we push five values we made up ourselves and run iret. The CPU
; "resumes" a program that never ran before, at the address we chose, on
; the stack we chose, in ring 3 (because the cs we pushed is the ring-3
; code segment).
;
; Called with interrupts off. Never returns.

bits 32
section .text

global enter_user_mode
enter_user_mode:
    mov ecx, [esp + 4]      ; ecx = entry: where the program starts
    mov edx, [esp + 8]      ; edx = user_esp: top of the program's own stack

    mov ax, 0x23            ; user data segment (0x20) + ring 3
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    push dword 0x23         ; ss:     user data segment, for its stack
    push edx                ; esp:    the program's stack
    push dword 0x202        ; eflags: interrupts ON (bit 9). "I/O level" is
                            ;         0, so cli, sti, in and out are
                            ;         forbidden in ring 3
    push dword 0x1B         ; cs:     user code segment (0x18) + ring 3
    push ecx                ; eip:    first instruction of the program

    xor eax, eax            ; do not hand the program any leftover kernel
    xor ebx, ebx            ; values in the registers
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp

    iret                    ; "return" into ring 3
