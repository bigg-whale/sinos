; stage1.asm: the SinOS boot sector. The very first code of OURS that runs.
;
; When the PC starts, the BIOS reads the FIRST 512 bytes of the disk
; (sector 0) into memory at address 0x7C00 and jumps there. That is all
; the help we get: 512 bytes, 16-bit "real mode", no kernel, no files.
;
; 512 bytes is far too small for a real loader, so this stage has ONE job:
; read the next few sectors of the disk (stage 2, the big loader) into
; memory right behind us, and jump to it.
;
; Real-world picture: the key under the doormat. It is tiny and it cannot
; do much, but it lets in the person who can do the real work.
;
; Built with: nasm -f bin -DSTAGE2_SECTORS=16   (a "flat binary": just the
; raw bytes, no ELF wrapper, because the BIOS knows nothing about ELF)

bits 16                     ; the CPU is in 16-bit real mode
org 0x7C00                  ; the BIOS puts us at this address

STAGE2_ADDR equ 0x7E00      ; right after our own 512 bytes (0x7C00 + 0x200)

start:
    ; The BIOS promises almost nothing about the registers, so set up our
    ; own. Segment registers = 0 means "addresses mean what they say".
    cli                     ; no interrupts while the stack is half set up
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00          ; the stack grows DOWN from just below our code
    sti
    cld                     ; string instructions count upwards
    jmp 0x0000:.fix_cs      ; some BIOSes start us as 07C0:0000; make cs = 0
.fix_cs:

    ; The one useful thing the BIOS gives us: dl = the number of the disk
    ; it booted from (0x80 = first hard disk). Keep it for the reads.
    mov [boot_drive], dl

    mov si, msg_hello
    call print

    ; Ask the BIOS to read stage 2. "int 0x13, ah = 0x42" means "read
    ; sectors, addressed by number" (LBA). The details of WHAT to read are
    ; in a small form called the Disk Address Packet, below.
    mov ah, 0x42
    mov dl, [boot_drive]
    mov si, packet
    int 0x13
    jc disk_error           ; the BIOS sets the carry flag when a read fails

    ; Hand over to stage 2, and pass the disk number along in dl.
    mov dl, [boot_drive]
    jmp 0x0000:STAGE2_ADDR

disk_error:
    mov si, msg_error
    call print
.hang:
    hlt
    jmp .hang

; print: show the text at ds:si (ending in a 0 byte) using the BIOS.
; "int 0x10, ah = 0x0E" = "type one character on the screen".
print:
    lodsb                   ; al = next character, si moves on
    test al, al
    jz .done
    mov ah, 0x0E
    mov bx, 0x0007          ; page 0, grey on black
    int 0x10
    jmp print
.done:
    ret

; ---- data ---------------------------------------------------------------
boot_drive db 0
msg_hello  db "SinOS boot: stage 1", 13, 10, 0
msg_error  db "Stage 1: disk read failed", 13, 10, 0

; The Disk Address Packet: the form we hand the BIOS for an LBA read.
align 4
packet:
    db 0x10                 ; this form is 16 bytes long
    db 0                    ; always 0
    dw STAGE2_SECTORS       ; how many sectors to read
    dw STAGE2_ADDR          ; where to put them: offset...
    dw 0x0000               ; ...and segment (0x0000:0x7E00)
    dq 1                    ; first sector to read: sector 1 (we are sector 0)

; ---- the boot signature -------------------------------------------------
; Fill with zeros up to byte 510, then the two magic bytes. The BIOS only
; boots a sector that ends in 0x55 0xAA. "times" fails the build if our
; code ever grows past 510 bytes.
times 510 - ($ - $$) db 0
dw 0xAA55                   ; stored low byte first: 0x55, then 0xAA
