/*
 * elf.c: the program loader. "run hello" ends up here.
 *
 * Real-world picture: a flat-pack furniture kit. The instruction sheet
 * says "board A goes at the bottom, board B on the left". The loader
 * reads the sheet and assembles the furniture, but it does not trust the
 * sheet blindly: a sheet that says "put board A inside the neighbour's
 * flat" is refused.
 *
 * An ELF file (Executable and Linkable Format, used by Linux; Windows'
 * .exe uses a similar format called PE) looks like this:
 *
 *   +--------------------+  byte 0
 *   | ELF header (52 B)  |  "\x7F" "ELF", 32-bit?, x86?, where to start
 *   +--------------------+  (entry), where the program headers are
 *   | program headers    |  one 32-byte line per piece ("segment"):
 *   | (32 B each)        |    LOAD: file bytes offset..offset+filesz
 *   +--------------------+          go to virtual address vaddr; the
 *   | code bytes         |          piece is memsz bytes long in memory
 *   | data bytes         |          (the extra memsz - filesz bytes are
 *   | ...                |          zeros: that is the .bss); flags say
 *   +--------------------+          readable / writable / runnable
 *
 * Loading, step by step:
 *   1. Read the whole file from the VFS into a heap buffer.
 *   2. Check the ELF header (magic, 32-bit, little-endian, x86, executable).
 *   3. Make a fresh address space: paging_new_dir().
 *   4. For every LOAD segment: check it, take fresh frames, map them at
 *      vaddr in the NEW address space, copy the file bytes in, leave the
 *      rest zero.
 *   5. Map a stack (4 pages just below 3 GiB) in the new address space.
 *   6. Create a ring-3 task that starts at the entry address on that
 *      stack. The scheduler switches to its address space when it runs.
 *
 * Why so many checks? The file is INPUT FROM OUTSIDE the kernel, just like
 * the tar headers in Milestone 7 and system call pointers in Milestone 6.
 * Every number in it (offsets, sizes, addresses) could be wrong or
 * hostile. A segment that said "copy 4 GiB" or "load me at the kernel's
 * address" must be refused, not obeyed.
 */

#include <stdint.h>
#include "elf.h"
#include "vfs.h"
#include "heap.h"
#include "pmm.h"
#include "paging.h"
#include "task.h"
#include "io.h"
#include "string.h"
#include "kprintf.h"

/* Biggest program file we accept. Plenty for our small programs. */
#define ELF_MAX_FILE (256u * 1024u)

/* The program's stack: USER_STACK_PAGES pages ending at USER_STACK_TOP.
 * The page below them stays unmapped (a guard), so a stack that grows
 * too far causes a page fault instead of overwriting the program. */
#define USER_STACK_TOP   PROCESS_USER_END
#define USER_STACK_PAGES 4
#define USER_STACK_LOW   (USER_STACK_TOP - USER_STACK_PAGES * 4096u)

/* Where program segments may go: from 1 GiB up to the stack's guard page. */
#define LOAD_LOW  PROCESS_USER_START
#define LOAD_HIGH (USER_STACK_LOW - 4096u)

#define MAX_PHDRS 16

/* ---- The two structures from the ELF specification (32-bit) ---------- */

struct elf_header {
    uint8_t  ident[16];   /* 0x7F 'E' 'L' 'F', class, byte order, version */
    uint16_t type;        /* 2 = executable file */
    uint16_t machine;     /* 3 = Intel x86 */
    uint32_t version;     /* 1 */
    uint32_t entry;       /* virtual address of the first instruction */
    uint32_t phoff;       /* where the program headers start in the file */
    uint32_t shoff;       /* section headers (for linkers; we ignore them) */
    uint32_t flags;
    uint16_t ehsize;      /* size of this header */
    uint16_t phentsize;   /* size of one program header */
    uint16_t phnum;       /* how many program headers */
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
} __attribute__((packed));

struct elf_phdr {
    uint32_t type;        /* 1 = LOAD: "put this piece in memory" */
    uint32_t offset;      /* where the piece's bytes start in the file */
    uint32_t vaddr;       /* where they go in memory */
    uint32_t paddr;       /* (physical address, unused) */
    uint32_t filesz;      /* how many bytes come from the file */
    uint32_t memsz;       /* how big the piece is in memory (>= filesz) */
    uint32_t flags;       /* PF_X, PF_W, PF_R */
    uint32_t align;
} __attribute__((packed));

#define ET_EXEC  2
#define EM_386   3
#define PT_LOAD  1
#define PF_W     0x2

/* ---- Step 1: read the whole file ------------------------------------ */

/* Returns a heap buffer with the file (caller kfree's it) and its size in
 * *size_out, or 0 with a printed reason. */
static uint8_t *read_file(const char *path, uint32_t *size_out)
{
    struct vfs_stat st;
    if (vfs_stat(path, &st) != 0) {
        kprintf("run: %s: no such file\n", path);
        return 0;
    }
    if (st.is_dir) {
        kprintf("run: %s: is a folder\n", path);
        return 0;
    }
    if (st.size < sizeof(struct elf_header) || st.size > ELF_MAX_FILE) {
        kprintf("run: %s: wrong size for a program (%u bytes)\n", path, st.size);
        return 0;
    }

    uint8_t *buf = kmalloc(st.size);
    if (!buf) {
        kprintf("run: out of memory\n");
        return 0;
    }

    int fd = vfs_open(path);
    uint32_t total = 0;
    if (fd >= 0) {
        int n;
        while (total < st.size &&
               (n = vfs_read(fd, buf + total, st.size - total)) > 0)
            total += (uint32_t)n;
        vfs_close(fd);
    }
    if (total != st.size) {
        kprintf("run: %s: could not read the file\n", path);
        kfree(buf);
        return 0;
    }

    *size_out = total;
    return buf;
}

/* ---- Step 2: check the header --------------------------------------- */

static int header_ok(const struct elf_header *h, uint32_t size)
{
    if (h->ident[0] != 0x7F || h->ident[1] != 'E' ||
        h->ident[2] != 'L'  || h->ident[3] != 'F')
        return 0;                               /* not an ELF file at all */
    if (h->ident[4] != 1)    return 0;          /* 1 = 32-bit */
    if (h->ident[5] != 1)    return 0;          /* 1 = little-endian (x86) */
    if (h->ident[6] != 1)    return 0;          /* ELF version 1 */
    if (h->type != ET_EXEC)  return 0;          /* a runnable program */
    if (h->machine != EM_386) return 0;         /* for x86 */
    if (h->phentsize != sizeof(struct elf_phdr)) return 0;
    if (h->phnum == 0 || h->phnum > MAX_PHDRS)   return 0;

    /* The program header table must lie inside the file. Written so that
     * nothing can overflow: phnum * 32 is at most 512. */
    uint32_t table_bytes = (uint32_t)h->phnum * sizeof(struct elf_phdr);
    if (h->phoff > size || table_bytes > size - h->phoff)
        return 0;
    return 1;
}

/* ---- Step 4: one LOAD segment --------------------------------------- */

/*
 * Map and fill one segment in the address space dir. Returns 0 or -1.
 * All numbers have been read from the (untrusted) file, so check first.
 */
static int load_segment(uint32_t dir, const uint8_t *file, uint32_t size,
                        const struct elf_phdr *ph)
{
    if (ph->memsz == 0)
        return 0;                               /* nothing to load */
    if (ph->filesz > ph->memsz)
        return -1;
    /* The file bytes must lie inside the file (no overflow possible). */
    if (ph->filesz > size || ph->offset > size - ph->filesz)
        return -1;
    /* The piece must lie inside the program's own part of memory. */
    if (ph->vaddr < LOAD_LOW || ph->vaddr >= LOAD_HIGH ||
        ph->memsz > LOAD_HIGH - ph->vaddr)
        return -1;

    uint32_t flags = PAGE_USER;
    if (ph->flags & PF_W)
        flags |= PAGE_WRITE;    /* code stays read-only for the program */

    uint32_t start = ph->vaddr;
    uint32_t end   = ph->vaddr + ph->memsz;        /* cannot overflow: checked */
    uint32_t fend  = ph->vaddr + ph->filesz;       /* end of the file bytes */

    for (uint32_t page = start & 0xFFFFF000u; page < end; page += 4096) {
        uint32_t frame = paging_get_phys_in(dir, page) & 0xFFFFF000u;

        if (frame == 0) {
            /* A fresh frame. We fill it through its PHYSICAL address,
             * which only works inside the identity-mapped first 16 MiB
             * (the same KNOWN LIMITATION as in paging.c). */
            frame = pmm_alloc_frame();
            if (frame == 0)
                return -1;
            if (frame >= PAGING_IDENTITY_BYTES) {
                pmm_free_frame(frame);
                return -1;
            }
            /* Wipe it: the program must not see what was in this frame
             * before, and the .bss part must start as zeros. */
            memset((void *)frame, 0, 4096);
            if (paging_map_in(dir, page, frame, flags) != 0) {
                pmm_free_frame(frame);
                return -1;
            }
        } else if (flags & PAGE_WRITE) {
            /* Two segments share this page and the new one is writable:
             * make the page writable. Same frame, new flags. */
            if (paging_map_in(dir, page, frame, flags) != 0)
                return -1;
        }

        /* Copy the part of the file bytes that falls on this page. */
        uint32_t from = page > start ? page : start;
        uint32_t to   = page + 4096 < fend ? page + 4096 : fend;
        if (from < to)
            memcpy((void *)(frame + (from - page)),
                   file + ph->offset + (from - start), to - from);
    }
    return 0;
}

/* ---- Putting it all together ---------------------------------------- */

/* "/bin/hello" -> "hello" */
static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

int elf_spawn(const char *path)
{
    if (!path)
        return -1;

    /*
     * The frame allocator, the VFS's open-file table and the heap are
     * shared by every task and do not lock themselves. Loading a small
     * program takes far less than one 10 ms tick, so we simply keep the
     * timer from switching tasks while we work.
     */
    uint32_t irq = irq_save();

    int result = -1;
    uint32_t dir = 0;
    uint32_t size = 0;
    uint8_t *file = read_file(path, &size);
    if (!file)
        goto out;

    struct elf_header h;
    memcpy(&h, file, sizeof h);
    if (!header_ok(&h, size)) {
        kprintf("run: %s: not a SinOS program (bad ELF header)\n", path);
        goto out;
    }

    dir = paging_new_dir();
    if (!dir) {
        kprintf("run: out of memory for a new address space\n");
        goto out;
    }

    /* Load every LOAD segment, and check that the entry point is inside
     * one of them (otherwise the program would start in empty space). */
    int loaded = 0, entry_ok = 0;
    for (uint32_t i = 0; i < h.phnum; i++) {
        struct elf_phdr ph;
        memcpy(&ph, file + h.phoff + i * sizeof ph, sizeof ph);
        if (ph.type != PT_LOAD)
            continue;
        if (load_segment(dir, file, size, &ph) != 0) {
            kprintf("run: %s: segment %u is bad or memory ran out\n", path, i);
            goto out;
        }
        if (ph.memsz > 0) {
            loaded++;
            if (h.entry >= ph.vaddr && h.entry - ph.vaddr < ph.memsz)
                entry_ok = 1;
        }
    }
    if (loaded == 0 || !entry_ok) {
        kprintf("run: %s: no code to run at the entry point %x\n", path, h.entry);
        goto out;
    }

    /* Step 5: the stack, USER_STACK_PAGES fresh zeroed pages. */
    for (uint32_t page = USER_STACK_LOW; page < USER_STACK_TOP; page += 4096) {
        uint32_t frame = pmm_alloc_frame();
        if (frame == 0 || frame >= PAGING_IDENTITY_BYTES) {
            if (frame)
                pmm_free_frame(frame);
            kprintf("run: out of memory for the stack\n");
            goto out;
        }
        memset((void *)frame, 0, 4096);
        if (paging_map_in(dir, page, frame, PAGE_USER | PAGE_WRITE) != 0) {
            pmm_free_frame(frame);
            kprintf("run: out of memory for the stack\n");
            goto out;
        }
    }

    /* Step 6: the task. From here on the address space belongs to the
     * task, and task_reap() frees it when the program has ended. */
    struct task *t = task_create_process(base_name(path), h.entry,
                                         USER_STACK_TOP, dir);
    if (!t) {
        kprintf("run: could not create the task\n");
        goto out;
    }
    dir = 0;
    result = (int)t->id;

out:
    if (dir)
        paging_free_dir(dir);   /* undo a half-built address space */
    if (file)
        kfree(file);
    irq_restore(irq);
    return result;
}
