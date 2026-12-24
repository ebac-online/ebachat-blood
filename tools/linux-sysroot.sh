#!/usr/bin/env bash
# The headers and libraries of Debian 12 the Linux client is linked against: from the image of tools/linux.Dockerfile to .blood/linux-sysroot.
set -euo pipefail
cd "$(dirname "$0")/.."
docker image inspect ebachat-linux > /dev/null 2>&1 || docker build -t ebachat-linux -f tools/linux.Dockerfile tools
rm -rf .blood/linux-sysroot.new; mkdir -p .blood/linux-sysroot.new
MSYS_NO_PATHCONV=1 docker run --rm ebachat-linux sh -c 'cd /; L=usr/lib/x86_64-linux-gnu; G=usr/lib/gcc/x86_64-linux-gnu/12
    tar -ch --ignore-failed-read --exclude="*/c++" --exclude="usr/include/linux/netfilter*" usr/include $L/glib-2.0/include $L/*.o $L/*.so $L/*.so.* $L/libc_nonshared.a $L/libdl.a $L/libpthread.a \
        $G/*.o $G/libgcc.a $G/libgcc_eh.a $G/libgcc_s.so $G/include lib/x86_64-linux-gnu/lib[cm].so.6 lib/x86_64-linux-gnu/libmvec.so.1 lib/x86_64-linux-gnu/libgcc_s.so.1 lib/x86_64-linux-gnu/ld-linux-x86-64.so.2 lib64/ld-linux-x86-64.so.2 \
        --exclude="*LLVM*" --exclude="*libclang*" --exclude="*icudata*" --exclude="*libvulkan_*" --exclude="*san.so*" 2>/dev/null || true' | tar -xf - -C .blood/linux-sysroot.new
mv .blood/linux-sysroot.new .blood/linux-sysroot
