#!/bin/bash
set -xue

make fs.img    # ユーザープログラムを変更したらこれだけでよい

QEMU=qemu-system-riscv64
KERNEL=kernel/kernel
FSIMG=fs.img

$QEMU \
  -machine virt \
  -bios none \
  -kernel $KERNEL \
  -m 128M \
  -smp 3 \
  -nographic \
  -global virtio-mmio.force-legacy=false \
  -drive file=$FSIMG,if=none,format=raw,id=x0 \
  -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0 \
  -nographic \
  -S \
  -gdb tcp::12345
