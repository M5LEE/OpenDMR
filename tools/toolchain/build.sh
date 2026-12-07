#!/bin/bash
# The firmware's toolchain from the GNU sources: binutils 2.42, GCC 13.3.0 (C), newlib 4.2.0, target csky-elfabiv2,
# installed in $PREFIX (default ~/csky-gnu). Linux or WSL; about 45 minutes with 8 cores.
#
#   sudo apt install build-essential texinfo bison flex libgmp-dev libmpfr-dev libmpc-dev wget xz-utils
#   tools/toolchain/build.sh
#   cd src && make CROSS=~/csky-gnu/bin/csky-elfabiv2-      (or ~/csky-gnu/bin on the PATH, then make)
#
# The source archives are checked against the SHA-256 below. newlib is configured as the Xuantie toolchains have it
# (retargetable locking, printf with long long, C99 formats and long double, init / fini arrays); GCC's own C-SKY
# multilibs give the CK803 libraries (ck803/) the firmware links with -mcpu=ck803s (make check-cpu).
# PREFIX, WORK (the build folder, default ~/csky-build) and JOBS may be set in the environment.
set -euo pipefail

TARGET=csky-elfabiv2
PREFIX=${PREFIX:-$HOME/csky-gnu}
WORK=${WORK:-$HOME/csky-build}
JOBS=${JOBS:-$(nproc)}

BINUTILS=binutils-2.42
GCC=gcc-13.3.0
NEWLIB=newlib-4.2.0.20211231
SOURCES="
https://ftp.gnu.org/gnu/binutils/$BINUTILS.tar.xz f6e4d41fd5fc778b06b7891457b3620da5ecea1006c6a4a41ae998109f85a800
https://ftp.gnu.org/gnu/gcc/$GCC/$GCC.tar.xz 0845e9621c9543a13f484e94584a49ffc0129970e9914624235fc1d061a0c083
https://sourceware.org/pub/newlib/$NEWLIB.tar.gz c3a0e8b63bc3bef1aeee4ca3906b53b3b86c8d139867607369cb2915ffc54435
"

step() { echo "== $1 ($(date +%T))"; }

mkdir -p "$WORK/src" "$PREFIX"
cd "$WORK/src"
echo "$SOURCES" | while read -r url sha; do
    [ -n "$url" ] || continue
    file=${url##*/}
    [ -f "$file" ] || wget -q "$url"
    echo "$sha  $file" | sha256sum -c --quiet || { echo "$file: wrong SHA-256" >&2; exit 1; }
    [ -d "${file%.tar.*}" ] || tar xf "$file"
done
export PATH="$PREFIX/bin:$PATH"

# configure and build one component in its own folder: build NAME SOURCE MAKE-TARGETS INSTALL-TARGETS CONFIGURE-ARGS...
# configure by a relative path: assert() puts __FILE__ into newlib (mprec, dtoa, gethex), and the firmware then holds
# a relative ../src/... path instead of the build folder, the same wherever it is built
build() {
    local name=$1 src=$2 targets=$3 install=$4
    shift 4
    step "$name"
    rm -rf "$WORK/b-$name" && mkdir -p "$WORK/b-$name" && cd "$WORK/b-$name"
    "../src/$src/configure" --target=$TARGET --prefix="$PREFIX" --disable-nls "$@" > configure.log
    make -j"$JOBS" $targets > make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
    make $install > install.log 2>&1
}

GCC_ARGS=(--enable-languages=c --with-newlib --disable-shared --enable-static --disable-libssp --disable-threads
          --disable-libquadmath --with-pkgversion="OpenDMR GNU toolchain")

build binutils $BINUTILS "" install --disable-werror --disable-gdb --disable-sim
build gcc-stage1 $GCC all-gcc install-gcc --without-headers "${GCC_ARGS[@]}"
build newlib $NEWLIB "" install --enable-newlib-retargetable-locking --enable-newlib-io-long-long \
    --enable-newlib-io-c99-formats --enable-newlib-io-long-double --enable-initfini-array
build gcc $GCC "" install "${GCC_ARGS[@]}"

step "done"
"$PREFIX/bin/$TARGET-gcc" --version | head -1
echo "multilib for -mcpu=ck803s: $("$PREFIX/bin/$TARGET-gcc" -mcpu=ck803s -print-multi-directory)"
