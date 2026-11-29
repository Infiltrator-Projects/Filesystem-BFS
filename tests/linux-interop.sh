#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Linux BFS is an independent TEST oracle only. No kernel driver is called
# by the production provider. Missing independent support fails the gate.
set -eu
cd "$(dirname "$0")/.."
make all build/qualify_bfs
mkdir -p build/interop
d="$(realpath build/interop)"
lib="$(realpath build/BFS.so)"
tool="$(realpath build/qualify_bfs)"
printf 'From the canonical Common V2 provider\n' > "$d/first"
printf 'Rewritten by independent Linux BFS\n' > "$d/second"
# Unaligned binary lengths cross sector boundaries; compare exact payload.
dd if=/dev/urandom of="$d/binary" bs=1 count=7319 status=none
dd if=/dev/urandom of="$d/return" bs=1 count=9321 status=none
truncate -s 2M "$d/native.img" "$d/foreign.img"
"$tool" "$lib" --image "$d/native.img" format
mkfs.bfs -N 64 "$d/foreign.img"

# Prefer the real host BFS driver. Otherwise use an independent Linux
# guestfish appliance with the Ubuntu 24.04 GA kernel.
mkdir -p "$d/mount"
direct=0
if sudo modprobe bfs && sudo mount -t bfs -o loop "$d/native.img" "$d/mount"; then
    sudo umount "$d/mount"
    direct=1
else
    sudo apt-get update
    sudo apt-get install -y --no-install-recommends guestfish supermin qemu-system-x86 linux-image-generic
fi
cleanup() { if mountpoint -q "$d/mount"; then sudo umount "$d/mount"; fi; }
trap cleanup EXIT HUP INT TERM
linux_seed() {
    img="$1"
    if [ "$direct" -eq 1 ]; then
        sudo mount -t bfs -o loop "$img" "$d/mount"
        sudo cp "$d/binary" "$d/mount/FROMLINUX"
        sudo umount "$d/mount"
    else
        sudo env LIBGUESTFS_BACKEND=direct guestfish --rw -a "$img" <<EOF
run
mount-vfs rw bfs /dev/sda /
upload "$d/binary" /FROMLINUX
sync
umount-all
EOF
    fi
}
linux_exchange() {
    img="$1"
    if [ "$direct" -eq 1 ]; then
        sudo mount -t bfs -o loop "$img" "$d/mount"
        sudo cp "$d/mount/FROMIFS" "$d/linux-read"
        sudo cp "$d/second" "$d/mount/FROMIFS"
        sudo cp "$d/binary" "$d/mount/FROMLINUX"
        sudo umount "$d/mount"
    else
        sudo env LIBGUESTFS_BACKEND=direct guestfish --rw -a "$img" <<EOF
run
mount-vfs rw bfs /dev/sda /
download /FROMIFS "$d/linux-read"
upload "$d/second" /FROMIFS
upload "$d/binary" /FROMLINUX
sync
umount-all
EOF
    fi
    cmp "$d/first" "$d/linux-read"
}
linux_verify() {
    img="$1"
    if [ "$direct" -eq 1 ]; then
        sudo mount -t bfs -o loop,ro "$img" "$d/mount"
        sudo cp "$d/mount/BACK" "$d/linux-back"
        sudo umount "$d/mount"
    else
        sudo env LIBGUESTFS_BACKEND=direct guestfish --ro -a "$img" <<EOF
run
mount-vfs ro bfs /dev/sda /
download /BACK "$d/linux-back"
umount-all
EOF
    fi
    cmp "$d/return" "$d/linux-back"
}
# Direction 1: foreign formatter and foreign writer -> provider.
linux_seed "$d/foreign.img"
"$tool" "$lib" --image "$d/foreign.img" get /FROMLINUX "$d/provider-read"
cmp "$d/binary" "$d/provider-read"
# Both origins: provider -> Linux -> provider -> Linux.
for img in "$d/native.img" "$d/foreign.img"; do
    "$tool" "$lib" --image "$img" put /FROMIFS "$d/first"
    linux_exchange "$img"
    "$tool" "$lib" --image "$img" get /FROMIFS "$d/provider-read"
    cmp "$d/second" "$d/provider-read"
    "$tool" "$lib" --image "$img" get /FROMLINUX "$d/provider-read"
    cmp "$d/binary" "$d/provider-read"
    "$tool" "$lib" --image "$img" put /BACK "$d/return"
    linux_verify "$img"
    "$tool" "$lib" --image "$img" check
done
echo 'PASS: bidirectional independent Linux BFS read/write exchange on both formatter origins'
