#!/bin/bash
# The same toolchain as build.sh, for Windows (x86_64): built on Linux / WSL with mingw-w64 (a Canadian cross). The
# compiler and binutils are Windows programs, linked statically (no DLLs); the target libraries (libgcc, newlib) are
# copied from the Linux toolchain build.sh made, so both give the same firmware.
#
#   sudo apt install mingw-w64 (and build.sh's packages); tools/toolchain/build.sh first, then
#   tools/toolchain/build-windows.sh            -> $OUT (default ~/csky-gnu-win64) and $OUT.zip
#
# On Windows the folder goes to toolchain/csky-gnu-win64 in the repository (README "Building").
set -euo pipefail

TARGET=csky-elfabiv2
HOST=x86_64-w64-mingw32
LINUX=${LINUX:-$HOME/csky-gnu}             # build.sh's toolchain: the target libraries, the target compiler
OUT=${OUT:-$HOME/csky-gnu-win64}
WORK=${WORK:-$HOME/csky-build-win}
SOURCES=${SOURCES:-$HOME/csky-build/src}   # build.sh's checked archives
JOBS=${JOBS:-$(nproc)}
BINUTILS=binutils-2.42
GCC=gcc-13.3.0

step() { echo "== $1 ($(date +%T))"; }

[ -x "$LINUX/bin/$TARGET-gcc" ] || { echo "$LINUX/bin/$TARGET-gcc: run build.sh first" >&2; exit 1; }
command -v $HOST-gcc > /dev/null || { echo "$HOST-gcc: sudo apt install mingw-w64" >&2; exit 1; }
for f in $BINUTILS.tar.xz $GCC.tar.xz; do
    [ -f "$SOURCES/$f" ] || { echo "$SOURCES/$f: run build.sh first" >&2; exit 1; }
done

rm -rf "$WORK" "$OUT" && mkdir -p "$WORK" "$OUT"
cd "$WORK"
tar xf "$SOURCES/$BINUTILS.tar.xz"
tar xf "$SOURCES/$GCC.tar.xz"
step "gcc's host libraries (gmp, mpfr, mpc, isl: their checksums checked by the script)"
(cd $GCC && ./contrib/download_prerequisites > /dev/null)
export PATH="$LINUX/bin:$PATH"
# --static, not -static: libtool drops -static for the binutils programs (they then need libwinpthread-1.dll) but
# passes --static on to gcc
STATIC=(LDFLAGS="--static -static-libgcc -static-libstdc++")

# build NAME SOURCE MAKE-TARGETS INSTALL-TARGETS CONFIGURE-ARGS...
build() {
    local name=$1 src=$2 targets=$3 install=$4
    shift 4
    step "$name"
    mkdir -p "$WORK/b-$name" && cd "$WORK/b-$name"
    "$WORK/$src/configure" --build=x86_64-pc-linux-gnu --host=$HOST --target=$TARGET --prefix="$OUT" --disable-nls \
        "$@" > configure.log
    make -j"$JOBS" $targets > make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
    make $install > install.log 2>&1
}

build binutils $BINUTILS "" install --disable-werror --disable-gdb --disable-sim --disable-gprofng "${STATIC[@]}"
build gcc $GCC all-gcc install-gcc --enable-languages=c --with-newlib --disable-shared --enable-static \
    --disable-libssp --disable-threads --disable-libquadmath --with-pkgversion="OpenDMR GNU toolchain" "${STATIC[@]}"

step "the target libraries from $LINUX"
cp -r "$LINUX/lib/gcc/$TARGET/13.3.0/." "$OUT/lib/gcc/$TARGET/13.3.0/"
mkdir -p "$OUT/$TARGET"
cp -r "$LINUX/$TARGET/include" "$LINUX/$TARGET/lib" "$OUT/$TARGET/"
rm -rf "$OUT/share/info" "$OUT/share/man"

step "done"
cd "$(dirname "$OUT")" && rm -f "$OUT.zip" && zip -qr "$OUT.zip" "$(basename "$OUT")"
ls -l "$OUT/bin/$TARGET-gcc.exe" "$OUT.zip"
