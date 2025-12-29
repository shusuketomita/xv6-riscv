FROM ubuntu:24.04

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential git make perl \
    gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu \
    qemu-system-riscv64 gdb-multiarch \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work