#!/bin/sh
# rosbuild.sh REACTOS_SOURCE_DIR: compiles every driver source the way the
# ReactOS build does (its SDK headers, -Wall -Werror), without building
# ReactOS itself: the DDK headers it generates (hpp) and bugcodes.h (windmc)
# are generated here first. Needs gcc, gcc-mingw-w64-i686.
set -e
R=$(cd "$1" && pwd)
D=$(cd "$(dirname "$0")/.." && pwd)
W=${W:-/tmp/udfwin-rosbuild}
G=$W/gen
mkdir -p $G/sdk/include/ddk $G/sdk/include/psdk $G/mc $W/obj
gcc -O1 -o $W/hpp "$R/sdk/tools/hpp/hpp.c"
(cd "$R/sdk/include/xdk"
 $W/hpp wdm.template.h $G/sdk/include/ddk/wdm.h >/dev/null
 $W/hpp ntddk.template.h $G/sdk/include/ddk/ntddk.h >/dev/null
 $W/hpp ntifs.template.h $G/sdk/include/ddk/ntifs.h >/dev/null
 $W/hpp devioctl.template.h $G/sdk/include/psdk/devioctl.h >/dev/null
 $W/hpp ntdef.template.h $G/sdk/include/psdk/ntdef.h >/dev/null
 $W/hpp winnt.template.h $G/sdk/include/psdk/winnt.h >/dev/null)
(cd $W && cp "$R/sdk/include/reactos/mc/bugcodes.mc" . && i686-w64-mingw32-windmc -A -h $G/mc -r . bugcodes.mc)
FL="-DDBG=1 -DUDF_KERNEL -DUSE_COMPILER_EXCEPTIONS -DWINVER=0x502 -D_M_IX86 -D_USE_32BIT_TIME_T
 -D_USE_PSEH3=1 -D_WIN32_IE=0x603 -D_WIN32_WINDOWS=0x502 -D_WIN32_WINNT=0x502 -D_X86_ -D__REACTOS__
 -D__i386__ -Di386 -I$D/src -I$R/sdk/include -I$G/sdk/include/ddk -I$G/sdk/include/psdk -I$G/mc
 -I$R/sdk/include/crt -I$R/sdk/include/ddk -I$R/sdk/include/ndk -I$R/sdk/include/psdk
 -I$R/sdk/include/reactos -I$R/sdk/include/reactos/libs -I$R/sdk/include/vcruntime
 -isystem $R/sdk/lib/pseh/include -fms-extensions -fno-strict-aliasing -fno-common
 -mlong-double-64 -nostdinc -Wold-style-declaration -march=pentium -Werror -Wall -Wpointer-arith
 -Wno-char-subscripts -Wno-multichar -Wno-unused-value -Wno-unused-const-variable
 -Wno-unused-local-typedefs -Wno-deprecated -Wno-unused-result -Wno-format -Wno-maybe-uninitialized
 -Wno-nonnull-compare -Wno-unknown-pragmas -Wno-unused-but-set-variable -O1 -std=gnu99"
rc=0
for f in "$D"/src/*.c; do
    if ! i686-w64-mingw32-gcc $FL -c "$f" -o $W/obj/$(basename "$f" .c).o; then
        echo "FAILED: $(basename "$f")"; rc=1
    fi
done
[ $rc = 0 ] && echo "All sources compile with ReactOS's headers and flags."
exit $rc
