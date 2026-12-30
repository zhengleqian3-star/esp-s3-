# ESP-IDF 5.5 Zero-Fork FatFs exFAT Wrapper Component (for Badge-5 LCD v2)
# Reuses $IDF_PATH/components/fatfs sources without modifying the installed SDK.
# Generates ffconf.h with FF_FS_EXFAT=1 when CONFIG_POCKET_TF_EXFAT=y so brand-new
# 64GB/128GB/256GB exFAT TF cards mount natively alongside FAT32.
idf_build_get_property(idf_root IDF_PATH)
idf_build_get_property(target IDF_TARGET)

set(upstream "${idf_root}/components/fatfs")
set(core "${CMAKE_CURRENT_BINARY_DIR}/generated-core")
file(MAKE_DIRECTORY "${core}")

foreach(name ff.c ff.h ffunicode.c diskio.h)
    configure_file("${upstream}/src/${name}" "${core}/${name}" COPYONLY)
endforeach()

file(READ "${upstream}/src/ffconf.h" config)
if(CONFIG_POCKET_TF_EXFAT)
    if(NOT CONFIG_FATFS_LFN_HEAP)
        message(FATAL_ERROR "CONFIG_POCKET_TF_EXFAT=y requires CONFIG_FATFS_LFN_HEAP=y")
    endif()
    string(REGEX REPLACE "#define FF_FS_EXFAT[ \t]+0" "#define FF_FS_EXFAT 1" config "${config}")
    if(NOT config MATCHES "#define FF_FS_EXFAT 1")
        message(FATAL_ERROR "Could not patch FF_FS_EXFAT in IDF FatFs ffconf.h")
    endif()
    # ESP-IDF 5.5 defines FF_USE_LABEL as CONFIG_FATFS_USE_LABEL, which is undefined when =n
    # and breaks ff.c's exFAT branch `if (FF_USE_LABEL && vol)`. Normalize safely to 0/1.
    string(REGEX REPLACE "#define FF_USE_LABEL[ \t]+CONFIG_FATFS_USE_LABEL"
           "#ifdef CONFIG_FATFS_USE_LABEL\n#define FF_USE_LABEL 1\n#else\n#define FF_USE_LABEL 0\n#endif"
           config "${config}")
endif()
file(WRITE "${core}/ffconf.h" "${config}")

set(srcs
    "${upstream}/diskio/diskio.c"
    "${upstream}/diskio/diskio_rawflash.c"
    "${upstream}/diskio/diskio_wl.c"
    "${core}/ff.c"
    "${core}/ffunicode.c"
)
set(include_dirs "${upstream}/diskio" "${core}")
set(requires "wear_levelling")
set(priv_requires "")

if(${target} STREQUAL "linux")
    list(APPEND srcs "${upstream}/port/linux/ffsystem.c")
else()
    list(APPEND srcs
        "${upstream}/port/freertos/ffsystem.c"
        "${upstream}/diskio/diskio_sdmmc.c"
        "${upstream}/vfs/vfs_fat.c"
        "${upstream}/vfs/vfs_fat_sdmmc.c"
        "${upstream}/vfs/vfs_fat_spiflash.c"
    )
    list(APPEND include_dirs "${upstream}/vfs")
    list(APPEND requires "sdmmc" "esp_driver_sdmmc" "esp_driver_sdspi")
    list(APPEND priv_requires "vfs" "esp_driver_gpio")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS ${include_dirs}
    REQUIRES ${requires}
    PRIV_REQUIRES ${priv_requires}
)
