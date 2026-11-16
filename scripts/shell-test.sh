#!/bin/bash
# shell-test.sh: an automatic test of the SinOS shell.
#
# Boots SinOS in QEMU with no window and "types" commands into the shell
# through the serial port (the shell reads both the keyboard and the
# serial port). Everything SinOS prints comes back on the serial port and
# is shown here. Used by "make shelltest".
#
# The first sleep waits for GRUB (3 s) and the boot demos to finish, so
# the shell is ready to read.
#
# The argument is either a .iso (booted as a CD, the default) or a .img
# (a raw disk image from our own bootloader, booted as a hard disk).

IMG="${1:-sinos.iso}"
case "$IMG" in
    *.img) BOOT=(-drive "format=raw,file=$IMG") ;;
    *)     BOOT=(-cdrom "$IMG" -boot d) ;;   # -boot d: start from the CD, not the data disk
esac
# The data disk (FAT16) is always the second hard disk: primary slave.
BOOT+=(-drive "file=build/sinos-data.img,format=raw,if=ide,index=1,media=disk")

{
    sleep 9
    for cmd in "help" "ls /" "ls /bin" "mem" \
               "run hello" "run hello" "ps" \
               "run crash" "run notes.txt" "run nope" "run ../bin/hello" \
               "echo bye   from   the shell" "uptime" "mem" "frobnicate" \
               "ls /" "ls /disk" "ls /disk/docs" "cat /disk/sin.txt" \
               "cat /disk/hello.txt" "cat /disk/docs/note.txt" \
               "write /disk/sin.txt hello from   sinos" "cat /disk/sin.txt" \
               "append /disk/sin.txt second line" "cat /disk/sin.txt" \
               "write /disk/tmp.txt bye" "ls /disk" "rm /disk/tmp.txt" \
               "rm /disk/tmp.txt" "rm /disk/delme.txt" "ls /disk" \
               "write /readme.txt nope" "write /disk/waytoolongname.txt x" \
               "cat /disk/docs" "write /disk/nodir/a.txt x" "ls /disk/docs" \
               "echo 1 2 3 4 5 6 7 8  9 10 11" "cat /bin/hello" \
               "write /disk/long.txt a b c d e f g  h i j" "cat /disk/long.txt" \
               "rm /disk/long.txt" "game" "q" "ps"; do
        printf '%s\r' "$cmd"
        sleep 1
    done
    sleep 1
} | timeout 80 qemu-system-i386 "${BOOT[@]}" -serial stdio -display none
exit 0
