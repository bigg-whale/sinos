#!/bin/bash
# gfx-shot.sh: take screenshots of SinOS to check the graphics by eye.
#
# Boots SinOS with no window, types "game" into the shell through the
# serial port, and asks QEMU (through its "monitor", QEMU's own control
# console, reached over a local network port) to save pictures of the
# screen:
#   build/shots/<name>-1-shell.png   text mode, before the game
#   build/shots/<name>-2-game.png    the game, just started
#   build/shots/<name>-3-later.png   the game, a few steps later (turned)
#   build/shots/<name>-4-back.png    text mode again, after quitting
# QEMU saves .ppm pictures; scripts/ppm2png.py turns them into .png.
#
# The argument is a .iso (GRUB path) or a .img (our own bootloader).
# Used by "make shots" and "make shots-own".

IMG="${1:-sinos.iso}"
case "$IMG" in
    *.img) BOOT=(-drive "format=raw,file=$IMG"); NAME=own ;;
    *)     BOOT=(-cdrom "$IMG" -boot d);          NAME=grub ;;
esac
BOOT+=(-drive "file=build/sinos-data.img,format=raw,if=ide,index=1,media=disk")
PORT=45454
OUT=build/shots
mkdir -p "$OUT"
rm -f "$OUT/$NAME"-*

shot() {   # shot NAME: tell QEMU to save the screen
    exec 3<>/dev/tcp/127.0.0.1/$PORT
    printf 'screendump %s/%s.ppm\n' "$OUT" "$1" >&3
    sleep 1
    exec 3>&-
}

{
    sleep 9
    shot "$NAME-1-shell"
    printf 'game\r'; sleep 0.5
    shot "$NAME-2-game"            # (the shot itself takes ~1 s)
    printf 's'; sleep 0.3          # turn down
    shot "$NAME-3-later"
    printf 'q'; sleep 2
    shot "$NAME-4-back"
    printf 'quit\n' > /dev/tcp/127.0.0.1/$PORT
} | timeout 40 qemu-system-i386 "${BOOT[@]}" -serial stdio -display none \
        -monitor tcp:127.0.0.1:$PORT,server,nowait

for f in "$OUT/$NAME"-*.ppm; do
    python3 scripts/ppm2png.py "$f" "${f%.ppm}.png" && rm -f "$f"
done
ls -1 "$OUT/$NAME"-*.png
exit 0
