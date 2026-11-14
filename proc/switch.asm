; switch.asm: the context switch. The heart of multitasking.
;
;   void switch_context(uint32_t *old_esp, uint32_t new_esp);
;
; Called from schedule() in task.c, always with interrupts switched off.
; It pauses the task that called it and continues another one.
;
; The trick: every task has its OWN stack. A paused task keeps everything
; it needs to continue on its own stack. So "which task is running" comes
; down to one thing: where the stack pointer (esp) points. Swap esp, and
; the CPU is suddenly in the middle of a different task.
;
; Which registers do we save here? Only four: ebx, esi, edi, ebp. The C
; rules (the "calling convention") say a function may freely destroy eax,
; ecx and edx, so the C compiler already assumes those are gone after any
; call. The other four must survive a call, so we keep them.
; (When a task is paused by the timer, ALL its registers were already
; saved on its stack by isr_common in isr.asm, before we ever get here.)

bits 32
section .text

global switch_context
switch_context:
    ; --- 1. Save the old task: push its four registers onto ITS stack ---
    push ebp
    push ebx
    push esi
    push edi

    ; The stack now looks like this (each slot is 4 bytes):
    ;   [esp+0]  edi   [esp+4] esi   [esp+8] ebx   [esp+12] ebp
    ;   [esp+16] return address (where schedule() continues later)
    ;   [esp+20] first argument:  old_esp (a pointer)
    ;   [esp+24] second argument: new_esp (a number)
    mov eax, [esp + 20]     ; eax = where to write the old task's esp
    mov edx, [esp + 24]     ; edx = the new task's saved esp

    ; --- 2. The switch itself: two instructions -------------------------
    mov [eax], esp          ; remember where the old task's stack is
    mov esp, edx            ; from here on we are on the NEW task's stack

    ; --- 3. Load the new task: pop what IT pushed when it was paused ----
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret                     ; "return" into the new task: this pops the
                            ; return address the NEW task saved, so we
                            ; continue wherever it was paused
