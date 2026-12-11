

include_directories(./)
include_directories(./core)
include_directories(./drivers)
include_directories(./graphics)
include_directories(./utils)
include_directories(./kernel/scheduler/freertos/core)
include_directories(./kernel/scheduler/freertos/port)
include_directories(./third_party/freertos/include)

include_directories(./filesystem)
include_directories(./filesystem/fatfs)
#include_directories(./filesystem/littlefs) 



#include_directories(./KLib/lvgl)

#include_directories(${CMAKE_SOURCE_DIR}/Libs/src/micropython-master/)
#include_directories(${CMAKE_SOURCE_DIR}/Libs/src/micropython-master/ports/eoslib)
#include_directories(${CMAKE_SOURCE_DIR}/Libs/src/micropython-master/ports/eoslib/build)
include_directories(${CMAKE_SOURCE_DIR}/Libs/src/libtommath-0.39/)
include_directories(${CMAKE_SOURCE_DIR}/Libs/src/khicas/)
include_directories(./applications/user/khicas)
include_directories(${CMAKE_SOURCE_DIR}/Libs/src/gmp/include/)


aux_source_directory(./core                                          SYS_SRCS)
aux_source_directory(./drivers                                       SYS_SRCS)
aux_source_directory(./graphics                                      SYS_SRCS)
aux_source_directory(./utils                                         SYS_SRCS)
aux_source_directory(./kernel/scheduler/freertos/core                SYS_SRCS)
aux_source_directory(./kernel/scheduler/freertos/port                SYS_SRCS)
aux_source_directory(./kernel/scheduler/freertos/memory              SYS_SRCS)
aux_source_directory(./filesystem                                    SYS_SRCS)
aux_source_directory(./filesystem/fatfs                              SYS_SRCS)
#aux_source_directory(./filesystem/littlefs                          SYS_SRCS)
aux_source_directory(./crush                                         SYS_SRCS)

# 添加getentropy.c文件到编译源文件
list(APPEND SYS_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/core/getentropy.c)

#add_subdirectory(gb)
#add_subdirectory(KLib)
add_subdirectory(KLib/tjpgdec)
#add_subdirectory(emu48)
add_subdirectory(applications/user/khicas)

add_executable(sys.elf ${SYS_SRCS})

set(LINKER_SCRIPT 
${CMAKE_SOURCE_DIR}/Script/sys_ld.script
)
set(LINKER_FLAGS "SHELL:-T${LINKER_SCRIPT} -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/sys.map -Wl,--wrap=malloc -Wl,--wrap=free -Wl,--gc-sections")
# OP-037: --gc-sections enabled in LINKER_FLAGS above (with -ffunction-sections/-fdata-sections)
target_link_options(sys.elf PRIVATE ${LINKER_FLAGS}) 

 
#target_compile_options(gb PRIVATE -mtune=arm926ej-s -mcpu=arm926ej-s -mlittle-endian -mfloat-abi=soft -mthumb -Ofast)
#target_compile_options(emu48 PRIVATE -mtune=arm926ej-s -mcpu=arm926ej-s -mlittle-endian -mfloat-abi=soft -mthumb -Os)
#target_compile_options(lvgl PRIVATE -mtune=arm926ej-s -mcpu=arm926ej-s -mlittle-endian -mfloat-abi=soft -mthumb -Os)
target_compile_options(tjpgd PRIVATE -mtune=arm926ej-s -mcpu=arm926ej-s -mlittle-endian -mfloat-abi=soft -mthumb-interwork -mthumb -Os)


#-mthumb
target_compile_options(sys.elf PRIVATE -mtune=arm926ej-s -mcpu=arm926ej-s -mlittle-endian -mfloat-abi=soft -marm
-Os -pipe 
-DHP39
-ffunction-sections -fdata-sections
#-fcommon -fno-strict-aliasing -fomit-frame-pointer
#-fpermissive  -fdata-sections
$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>
) 
# OP-041: pin the source and execution charsets explicitly instead of relying on
# toolchain defaults. Every firmware source is UTF-8 (gate: Script/check_encoding.py),
# but the LCD font renderer indexes glyphs by GBK, so the execution charset stays
# GBK: graphics/UI_Chinese.h literals must keep emitting GBK bytes. The pair must be
# changed together (UTF-8 input without GBK output, or the reverse, garbles the UI).
target_compile_options(sys.elf PRIVATE -finput-charset=UTF-8 -fexec-charset=GBK)


#set_property(TARGET lvgl PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
#set_property(TARGET gb PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)

target_link_libraries(sys.elf -lm -lc -lgcc -lstdc++ -nostartfiles
tjpgd
#gb 
#emu48
#lvgl
${CMAKE_SOURCE_DIR}/Libs/libkcasgui.libcpp
#${CMAKE_SOURCE_DIR}/Libs/libmpy.libc
${CMAKE_SOURCE_DIR}/Libs/libcas.libcpp
#${CMAKE_SOURCE_DIR}/Libs/libgiac1.4.9.libcpp
#${CMAKE_SOURCE_DIR}/Libs/libgiac1.2.0.libcpp
${CMAKE_SOURCE_DIR}/Libs/libtommath.libcpp
${CMAKE_SOURCE_DIR}/Libs/libgmp.libcpp   
khicas_lib
)

# OP-038: build time in UTC ISO 8601. When SOURCE_DATE_EPOCH is defined the
# stamp is pinned so repeated builds produce byte-identical binaries.
FILE (WRITE ${CMAKE_BINARY_DIR}/timestamp.cmake "IF(DEFINED ENV{SOURCE_DATE_EPOCH})\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "  SET(TIMEZ \"Reproducible build (SOURCE_DATE_EPOCH=\$ENV{SOURCE_DATE_EPOCH})\")\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "ELSE()\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "  STRING(TIMESTAMP TIMEZ UTC)\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "ENDIF()\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "FILE(WRITE timestamp.h \"#ifndef TIMESTAMP_H\\n\")\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "FILE(APPEND timestamp.h \"#define TIMESTAMP_H\\n\\n\")\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "FILE(APPEND timestamp.h \"#define _TIMEZ_ \\\"\${TIMEZ}\\\"\\n\\n\")\n")
FILE (APPEND ${CMAKE_BINARY_DIR}/timestamp.cmake "FILE(APPEND timestamp.h \"#endif // TIMESTAMP_H\\n\")\n")

ADD_CUSTOM_TARGET (
    timestamp
    COMMAND ${CMAKE_COMMAND} -P ${CMAKE_BINARY_DIR}/timestamp.cmake
    ADD_DEPENDENCIES ${CMAKE_BINARY_DIR}/timestamp.cmake)

include_directories(${CMAKE_CURRENT_BINARY_DIR})
add_dependencies(sys.elf timestamp)

add_custom_command(TARGET sys.elf  POST_BUILD
    COMMAND arm-none-eabi-size ${CMAKE_CURRENT_BINARY_DIR}/sys.elf 
    )

add_custom_target(
  ExistOS.sys ALL
  COMMAND ${CMAKE_OBJCOPY} -I elf32-little -O binary -R .note -R .comment -S ${CMAKE_CURRENT_BINARY_DIR}/sys.elf ${CMAKE_CURRENT_BINARY_DIR}/ExistOS.sys 
  COMMAND ${CMAKE_NM} -n ${CMAKE_CURRENT_BINARY_DIR}/sys.elf > ${CMAKE_CURRENT_BINARY_DIR}/sys_symtab.txt 
  COMMAND ${CMAKE_SOURCE_DIR}/tools/sysigner ${CMAKE_CURRENT_BINARY_DIR}/sys_symtab.txt ${CMAKE_CURRENT_BINARY_DIR}/ExistOS.sys 
  DEPENDS sys.elf 
  )

  add_custom_target(
    edb_flash_sys 
    COMMAND ${CMAKE_SOURCE_DIR}/tools/edb -r -s -f ${CMAKE_CURRENT_BINARY_DIR}/ExistOS.sys 1984
    DEPENDS ExistOS.sys
    )

add_dependencies(edb_flash_sys timestamp)
