; stage2.asm: the SinOS loader. Stage 1 (the 512-byte boot sector) read us
; from the disk to address 0x7E00 and jumped here.
;
; We do, with our own code, everything GRUB used to do for SinOS:
;   1. switch on the A20 line (so memory above 1 MiB really works)
;   2. ask the BIOS for the memory map (the "E820" call)
;   3. read the kernel file and the RAM disk (initrd) from the disk
;   4. switch the CPU from 16-bit real mode to 32-bit protected mode
;   5. unpack the kernel (it is an ELF file) to 1 MiB, where it expects
;      to live, and put the RAM disk right behind it
;   6. fill in the same "handover sheet" GRUB gives the kernel (the
;      Multiboot info: memory map + where the RAM disk is)
;   7. jump to the kernel
;
; Steps 1-3 MUST happen in real mode: they use BIOS services ("int 0x13",
; "int 0x15"), and the BIOS only works in real mode. Steps 5-7 are done
; in protected mode, where 32-bit addresses are easy.
;
; Real-world picture: a moving crew. They unlock the big gate (A20), draw
; a floor plan of the building (memory map), carry the furniture in from
; the truck (disk -> memory), put each piece in its room (ELF), leave the
; handover sheet on the table (Multiboot info) and then leave.
;
; Where on the disk the files are is decided by the Makefile, which
; passes the numbers in when it builds this file:
;   KERNEL_LBA, KERNEL_SECTORS   first sector and length of the kernel
;   INITRD_LBA, INITRD_SECTORS   first sector and length of the RAM disk
;   INITRD_BYTES                 the RAM disk's exact size in bytes
;   STAGE2_SECTORS               how many sectors this file is padded to

bits 16
org 0x7E00

; ---- where things go in memory ------------------------------------------
; Low memory (below 1 MiB) that we use as a workbench:
MBI         equ 0x5000      ; the Multiboot info sheet for the kernel
MOD_ENTRY   equ 0x5080      ; its one-line list of modules (the RAM disk)
MMAP        equ 0x5100      ; the memory map (up to MMAP_MAX entries)
MMAP_MAX    equ 32
DISK_BUF    equ 0x10000     ; the BIOS reads disk sectors to here first...
DISK_BUF_SEG equ 0x1000     ; ...(the same address as segment:offset 1000:0000)
CHUNK       equ 64          ; sectors per BIOS read (64 * 512 = 32 KiB)

; High memory, used as a parking area for the two files as read from disk:
KERNEL_TMP  equ 0x400000    ; 4 MiB: the kernel ELF file, still packed
INITRD_TMP  equ 0x800000    ; 8 MiB: the RAM disk, before it is moved

; Fail the BUILD (not the boot) if a file is too big for its parking area.
%if KERNEL_SECTORS * 512 > INITRD_TMP - KERNEL_TMP
%error "The kernel file is too big for the loader's 4 MiB parking area."
%endif
%if INITRD_BYTES > 0x400000
%error "The RAM disk is too big for the loader's 4 MiB parking area."
%endif

; =========================================================================
;  PART 1: real mode (16-bit, BIOS available)
; =========================================================================
stage2_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00          ; stack below the boot sector, growing down
    sti
    cld
    mov [boot_drive], dl    ; stage 1 passed the boot disk's number in dl

    mov si, msg_hello
    call print

    call enable_a20
    call build_info

    ; Read the kernel file from the disk to its parking area at 4 MiB.
    mov si, msg_kernel
    call print
    mov dword [cur_lba],  KERNEL_LBA
    mov dword [cur_left], KERNEL_SECTORS
    mov dword [cur_dest], KERNEL_TMP
    call load_file

    ; Read the RAM disk to its parking area at 8 MiB.
    mov si, msg_initrd
    call print
    mov dword [cur_lba],  INITRD_LBA
    mov dword [cur_left], INITRD_SECTORS
    mov dword [cur_dest], INITRD_TMP
    call load_file

    mov si, msg_pmode
    call print

    ; ---- the switch to protected mode -----------------------------------
    ; 1. Interrupts OFF. The BIOS's interrupt handlers are 16-bit code and
    ;    would crash in 32-bit mode. They stay off until the kernel has
    ;    set up its own interrupt table (Milestone 3).
    ; 2. Tell the CPU where our GDT is (the table of memory segments).
    ; 3. Set bit 0 ("PE", protection enable) of control register CR0.
    ; 4. A far jump. It loads cs with our 32-bit code segment (number
    ;    0x08 in the GDT), and from that instruction on the CPU decodes
    ;    everything as 32-bit code.
    cli
    lgdt [gdt_desc]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp dword 0x08:pm_start

; ---- print: show the 0-ended text at ds:si ------------------------------
; Each character goes to the screen (BIOS "int 0x10, ah = 0x0E") AND to
; the serial port, so the boot log also shows in the terminal.
print:
    pusha
.next:
    lodsb
    test al, al
    jz .done
    call putc
    jmp .next
.done:
    popa
    ret

; putc: one character (in al) to the screen and the serial port.
putc:
    pusha
    push ax
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    pop ax
    mov bl, al
    mov dx, 0x3FD           ; serial "line status" port
    mov cx, 0xFFFF          ; give up waiting after a while (no serial port?)
.wait:
    in al, dx
    test al, 0x20           ; bit 5 = "ready to send the next byte"
    jnz .send
    loop .wait
.send:
    mov al, bl
    mov dx, 0x3F8           ; serial data port (COM1)
    out dx, al
    popa
    ret

; fail: print the text at ds:si, then stop forever.
fail:
    call print
.hang:
    hlt
    jmp .hang

; ---- A20 ----------------------------------------------------------------
; The first PC (1981) had 20 address wires, A0..A19, so addresses wrapped
; round at 1 MiB: address 1 MiB + 5 landed on address 5. Some old programs
; relied on that. When later PCs got more wires, wire number 20 ("A20")
; was given an on/off switch, OFF at power-on, to keep those old programs
; working. While it is off, bit 20 of every address is forced to 0, so
; every odd megabyte is unreachable. Our kernel lives at 1 MiB, so the
; switch must be ON.
enable_a20:
    call check_a20
    jnz .on                 ; already on (QEMU's BIOS switches it on itself)

    mov ax, 0x2401          ; way 1: ask the BIOS to switch it on
    int 0x15
    call check_a20
    jnz .on

    in al, 0x92             ; way 2: "fast A20", bit 1 of port 0x92
    or al, 2
    and al, 0xFE            ; (bit 0 would reset the PC: keep it 0)
    out 0x92, al
    call check_a20
    jnz .on

    mov si, msg_a20_fail
    jmp fail
.on:
    mov si, msg_a20
    call print
    ret

; check_a20: is the A20 line on? Returns with the zero flag CLEAR if on.
; Trick: with A20 off, address FFFF:0510 (= 0x100500) wraps round to
; 0x000500. So write different bytes to both places and see whether the
; second write changed the first.
check_a20:
    push ds
    push es
    push ax
    push bx
    xor ax, ax
    mov ds, ax              ; ds:0500 = address 0x000500
    not ax
    mov es, ax              ; es:0510 = address 0x100500 (if A20 is on)
    mov bl, [ds:0x500]      ; remember both bytes, to put them back
    mov bh, [es:0x510]
    mov byte [ds:0x500], 0x00
    mov byte [es:0x510], 0xFF
    cmp byte [ds:0x500], 0xFF   ; equal = it wrapped = A20 is OFF
    mov [es:0x510], bh      ; (mov and pop do not change the flags)
    mov [ds:0x500], bl
    pop bx
    pop ax
    pop es
    pop ds
    ret

; ---- the Multiboot info sheet -------------------------------------------
; The kernel expects, in ebx, the address of a sheet laid out exactly as
; in include/multiboot.h. We build it at MBI. Byte positions on the sheet:
;    0 flags        which parts below are filled in
;    4 mem_lower    KiB of memory below 1 MiB
;    8 mem_upper    KiB of memory above 1 MiB
;   20 mods_count   how many modules      24 mods_addr  where their list is
;   44 mmap_length  bytes of memory map   48 mmap_addr  where the map is
;   64 boot_loader_name
build_info:
    ; Start from all zeros (the sheet, the module line and the map).
    mov di, MBI
    mov cx, (MMAP + MMAP_MAX * 24 - MBI) / 2
    xor ax, ax
    rep stosw

    ; Flags: bit 3 = modules, bit 6 = memory map, bit 9 = loader name.
    mov dword [MBI + 0], (1 << 3) | (1 << 6) | (1 << 9)

    ; mem_lower: "int 0x12" answers with the KiB of low memory in ax.
    int 0x12
    movzx eax, ax
    mov [MBI + 4], eax

    ; mem_upper: "int 0x15, ax = 0xE801" answers with
    ;   ax (or cx) = KiB between 1 MiB and 16 MiB
    ;   bx (or dx) = number of 64 KiB blocks above 16 MiB
    xor cx, cx
    xor dx, dx
    mov ax, 0xE801
    int 0x15
    jc .no_e801
    jcxz .use_ax_bx         ; some BIOSes answer in cx/dx, some in ax/bx
    mov ax, cx
    mov bx, dx
.use_ax_bx:
    movzx eax, ax
    movzx ebx, bx
    shl ebx, 6              ; 64 KiB blocks -> KiB
    add eax, ebx
    mov [MBI + 8], eax
    or dword [MBI + 0], 1 << 0      ; flag bit 0: the two sizes are valid
.no_e801:

    ; The memory map. "int 0x15, eax = 0xE820" hands out ONE region per
    ; call: "from this address, this many bytes, of this type (1 = free
    ; RAM)". ebx is the BIOS's bookmark: 0 on the first call, and the BIOS
    ; sets it back to 0 after the last region.
    ;
    ; A BIOS region is 20 bytes. A Multiboot map entry is the same 20
    ; bytes with a 4-byte "size" field in front. So we let the BIOS write
    ; each region straight into our map, 4 bytes in, and put size = 20 in
    ; front of it. No converting needed.
    xor ebx, ebx
    mov di, MMAP
    mov word [mmap_count], 0
.e820_next:
    mov dword [di], 20      ; the entry's size field
    mov eax, 0xE820
    mov edx, 0x534D4150     ; the letters "SMAP": a password for this call
    mov ecx, 20
    push di
    add di, 4               ; the BIOS writes to es:di
    int 0x15
    pop di
    jc .e820_done           ; carry = not supported, or past the end
    cmp eax, 0x534D4150     ; the BIOS must answer with "SMAP" too
    jne .e820_done
    mov eax, [di + 12]      ; length (low half)...
    or eax, [di + 16]       ; ...and high half: skip regions of length 0
    jz .e820_skip
    add di, 24              ; keep this entry, move to the next slot
    inc word [mmap_count]
    cmp word [mmap_count], MMAP_MAX
    jae .e820_done
.e820_skip:
    test ebx, ebx           ; bookmark back at 0 = that was the last one
    jnz .e820_next
.e820_done:
    cmp word [mmap_count], 0
    jne .have_map
    mov si, msg_no_map
    jmp fail
.have_map:
    sub di, MMAP            ; di = bytes of map we filled
    movzx edi, di
    mov [MBI + 44], edi             ; mmap_length
    mov dword [MBI + 48], MMAP      ; mmap_addr

    ; One module: the RAM disk. Its start and end are filled in later, in
    ; protected mode, once we know where it ends up.
    mov dword [MBI + 20], 1             ; mods_count
    mov dword [MBI + 24], MOD_ENTRY     ; mods_addr
    mov dword [MOD_ENTRY + 8], mod_name ; the module's name text
    mov dword [MBI + 64], loader_name   ; boot_loader_name

    mov si, msg_map
    call print
    ret

; ---- load_file: read sectors from the disk to memory above 1 MiB --------
; In:  cur_lba  = first sector, cur_left = how many sectors,
;      cur_dest = where in memory the bytes should go.
;
; Problem: the BIOS can only read to addresses below 1 MiB, but the files
; must go above it. So we go in two hops, a chunk at a time:
;   disk --(BIOS)--> DISK_BUF below 1 MiB --(our copy)--> cur_dest
; The copy needs 32-bit addresses in real mode; see "unreal" below.
load_file:
.next:
    mov eax, [cur_left]
    test eax, eax
    jz .done
    cmp eax, CHUNK
    jbe .count_ok
    mov eax, CHUNK
.count_ok:
    mov [cur_chunk], eax

    ; Fill in the form for the BIOS (the Disk Address Packet) and read.
    mov [dap_count], ax
    mov eax, [cur_lba]
    mov [dap_lba], eax
    mov ah, 0x42            ; "read sectors by number (LBA)"
    mov dl, [boot_drive]
    mov si, dap
    int 0x13
    jc .error

    ; Copy the chunk up to where it belongs.
    call unreal
    mov esi, DISK_BUF
    mov edi, [cur_dest]
    mov ecx, [cur_chunk]
    shl ecx, 9              ; sectors -> bytes (times 512)
    cld
    a32 rep movsb           ; "a32" = use the full 32-bit esi, edi, ecx
    mov [cur_dest], edi

    mov eax, [cur_chunk]
    add [cur_lba], eax
    sub [cur_left], eax

    mov al, '.'             ; one dot per chunk, so progress is visible
    call putc
    jmp .next
.done:
    mov si, msg_ok
    call print
    ret
.error:
    mov si, msg_disk_fail
    jmp fail

; ---- unreal mode --------------------------------------------------------
; In real mode a segment register can only reach 64 KiB. But the CPU
; keeps a hidden note of each segment's LIMIT, and that note is only
; rewritten in protected mode. So: hop into protected mode for a moment,
; load ds and es with a segment whose limit is 4 GiB, hop back out. Real
; mode then keeps the big limit, and "a32" instructions can reach all of
; memory, while the BIOS still works. This is called "unreal mode".
; We redo it before every copy, in case a BIOS call reset the note.
unreal:
    cli
    push ds
    push es
    lgdt [gdt_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax            ; protected mode on...
    jmp short .in_pm        ; (empties the CPU's queue of decoded code)
.in_pm:
    mov bx, 0x10            ; our flat data segment: reaches 4 GiB
    mov ds, bx
    mov es, bx
    and al, 0xFE
    mov cr0, eax            ; ...and off again
    jmp short .in_rm
.in_rm:
    pop es                  ; back to segment 0, but the 4 GiB limit stays
    pop ds
    sti
    ret

; ---- data ---------------------------------------------------------------
boot_drive  db 0
mmap_count  dw 0
cur_lba     dd 0
cur_left    dd 0
cur_dest    dd 0
cur_chunk   dd 0

; The Disk Address Packet: the form for a BIOS read "by sector number".
align 4
dap:
            db 0x10         ; the form is 16 bytes long
            db 0
dap_count   dw 0            ; how many sectors
            dw 0            ; read to offset 0...
            dw DISK_BUF_SEG ; ...of segment 0x1000 = address 0x10000
dap_lba     dq 0            ; first sector

; The GDT: the table of memory segments the CPU demands in protected
; mode (Milestone 3). Ours is the simplest possible: one code and one
; data segment, both "flat": starting at 0 and covering all 4 GiB.
; The kernel replaces it with its own table soon after it starts.
align 8
gdt:
    dq 0                        ; entry 0: must be empty
    dq 0x00CF9A000000FFFF       ; 0x08: 32-bit code, base 0, limit 4 GiB
    dq 0x00CF92000000FFFF       ; 0x10: 32-bit data, base 0, limit 4 GiB
gdt_end:
gdt_desc:
    dw gdt_end - gdt - 1        ; size of the table, minus one
    dd gdt                      ; where it is

loader_name   db "SinOS loader", 0
mod_name      db "/boot/initrd.tar", 0
              times 64 db 0     ; (the kernel reserves 64 bytes of name)

msg_hello     db "SinOS boot: stage 2", 13, 10, 0
msg_a20       db "  A20 line is on", 13, 10, 0
msg_a20_fail  db "Stage 2: cannot switch on the A20 line", 13, 10, 0
msg_map       db "  memory map read from the BIOS (E820)", 13, 10, 0
msg_no_map    db "Stage 2: the BIOS gave no memory map", 13, 10, 0
msg_kernel    db "  loading kernel ", 0
msg_initrd    db "  loading initrd ", 0
msg_ok        db " ok", 13, 10, 0
msg_disk_fail db 13, 10, "Stage 2: disk read failed", 13, 10, 0
msg_pmode     db "  entering protected mode, starting the kernel", 13, 10, 0
msg_bad_elf   db "Stage 2: the kernel file is not a valid 32-bit ELF", 13, 10, 0
msg_no_room   db "Stage 2: kernel or initrd does not fit below 4 MiB", 13, 10, 0

; =========================================================================
;  PART 2: protected mode (32-bit, no BIOS any more)
; =========================================================================
bits 32

ELF_MAGIC equ 0x464C457F        ; the bytes 7F 'E' 'L' 'F', read as a number

pm_start:
    ; cs is already our 32-bit code segment (the far jump did that). The
    ; other segment registers still hold real-mode values: point them all
    ; at the flat data segment.
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x7C00
    cld

    ; ---- unpack the kernel ELF (same idea as proc/elf.c, Milestone 8) ---
    ; The file is parked at KERNEL_TMP. Its header says where the list of
    ; "program headers" is; each LOAD line in that list says "copy
    ; filesz bytes from this place in the file to this address, and make
    ; the piece memsz bytes long" (the extra bytes are the .bss: zeros).
    mov ebx, KERNEL_TMP
    cmp dword [ebx], ELF_MAGIC
    jne bad_elf
    cmp byte [ebx + 4], 1           ; class 1 = 32-bit
    jne bad_elf
    cmp word [ebx + 42], 32         ; size of one program header
    jne bad_elf

    movzx ecx, word [ebx + 44]      ; e_phnum: how many program headers
    test ecx, ecx
    jz bad_elf
    mov edx, [ebx + 28]             ; e_phoff: where they start in the file
    add edx, ebx
    xor ebp, ebp                    ; ebp = highest address the kernel uses

.segment:
    cmp dword [edx], 1              ; p_type 1 = LOAD; skip anything else
    jne .next_segment

    ; Never trust the file: the piece must sit at or above 1 MiB and end
    ; below our parking area, or it would overwrite us or the file itself.
    mov edi, [edx + 12]             ; p_paddr: where the piece goes
    cmp edi, 0x100000
    jb no_room
    mov eax, edi
    add eax, [edx + 20]             ; + p_memsz = where it ends
    jc no_room
    cmp eax, KERNEL_TMP
    ja no_room
    mov eax, [edx + 16]             ; p_filesz must not exceed p_memsz
    cmp eax, [edx + 20]
    ja bad_elf

    push ecx
    mov esi, [edx + 4]              ; p_offset: where the bytes are in the file
    add esi, ebx
    mov ecx, [edx + 16]             ; p_filesz: bytes that come from the file
    rep movsb
    mov ecx, [edx + 20]             ; p_memsz - p_filesz: the rest...
    sub ecx, [edx + 16]
    xor eax, eax
    rep stosb                       ; ...is filled with zeros (.bss)
    pop ecx

    cmp edi, ebp                    ; edi is now the end of this piece
    jbe .next_segment
    mov ebp, edi
.next_segment:
    add edx, 32
    dec ecx
    jnz .segment

    test ebp, ebp                   ; no LOAD piece at all?
    jz bad_elf

    ; ---- move the RAM disk to right behind the kernel -------------------
    ; On the next 4 KiB border, just like GRUB places a module.
    add ebp, 0xFFF
    and ebp, 0xFFFFF000
    mov eax, ebp
    add eax, INITRD_BYTES
    cmp eax, KERNEL_TMP
    ja no_room
    mov [MOD_ENTRY + 0], ebp        ; mod_start
    mov [MOD_ENTRY + 4], eax        ; mod_end
    mov esi, INITRD_TMP
    mov edi, ebp
    mov ecx, INITRD_BYTES
    rep movsb

    ; ---- hand over to the kernel ----------------------------------------
    ; The Multiboot promise, which boot/boot.asm relies on:
    ;   eax = 0x2BADB002 ("a Multiboot loader started you")
    ;   ebx = address of the info sheet
    ; plus: 32-bit protected mode, flat segments, interrupts off, paging
    ; off, A20 on. All true by now.
    mov eax, 0x2BADB002
    mov ebx, MBI
    jmp dword [KERNEL_TMP + 24]     ; e_entry: the kernel's _start

bad_elf:
    mov esi, msg_bad_elf
    jmp pm_fail
no_room:
    mov esi, msg_no_room

; pm_fail: print the text at esi, then stop forever. No BIOS here, so we
; write to the screen memory at 0xB8000 ourselves (Milestone 1) and to
; the serial port.
pm_fail:
    mov edi, 0xB8000 + 160 * 12     ; row 12 of the screen
.next:
    lodsb
    test al, al
    jz .hang
    mov dx, 0x3F8
    out dx, al
    cmp al, 32                      ; skip "new line" bytes on the screen
    jb .next
    mov ah, 0x4F                    ; white on red
    stosw
    jmp .next
.hang:
    hlt
    jmp .hang

; Pad to the size the Makefile and stage 1 expect. The build fails here
; if the loader ever grows past STAGE2_SECTORS sectors.
times STAGE2_SECTORS * 512 - ($ - $$) db 0
