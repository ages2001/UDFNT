# WINUDF in a ReactOS source tree: copy src/*.c and src/*.h together with this
# file into drivers/filesystems/winudf and add "add_subdirectory(winudf)" to
# drivers/filesystems/CMakeLists.txt.

list(APPEND SOURCE
    udfsup.c
    udfbuf.c
    udfvol.c
    udfino.c
    udfdir.c
    udfshim.c
    ufx.c
    udnclos.c
    udncrea.c
    udndctl.c
    udndisp.c
    udneas.c
    udnfast.c
    udnflsh.c
    udnfsct.c
    udnhost.c
    udninfo.c
    udninit.c
    udnio.c
    udnletr.c
    udnmisc.c
    udnread.c
    udnres.c
    udnseh.c
    udnseti.c
    udnshort.c
    udnstrc.c
    udnvol.c
    udnwrit.c)

add_library(winudf MODULE ${SOURCE})
set_module_type(winudf kernelmodedriver)
target_compile_definitions(winudf PRIVATE UDF_KERNEL)
add_importlibs(winudf ntoskrnl hal)
add_cd_file(TARGET winudf DESTINATION reactos/system32/drivers NO_CAB FOR all)
