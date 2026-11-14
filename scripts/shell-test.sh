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

ISO="${1:-sinos.iso}"

{
    sleep 9
    for cmd in "help" "ls /" "ls /bin" "mem" \
               "run hello" "run hello" "ps" \
               "run crash" "run notes.txt" "run nope" "run ../bin/hello" \
               "echo bye   from   the shell" "uptime" "mem" "frobnicate"; do
        printf '%s\r' "$cmd"
        sleep 1
    done
    sleep 1
} | timeout 30 qemu-system-i386 -cdrom "$ISO" -serial stdio -display none
exit 0
