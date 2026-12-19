# 7z decoder from the LZMA SDK 25.00 (C/ in refs/puNES-master/src/extra/7z2500), with one change
# in 7zDec.c (README.txt).
# All files here are in the public domain (see README.txt). Used by main/emu/rom_archive.cpp.
idf_component_register(
    SRCS
        "src/7zArcIn.c" "src/7zBuf.c" "src/7zCrc.c" "src/7zCrcOpt.c" "src/7zDec.c" "src/7zStream.c"
        "src/Bcj2.c" "src/Bra.c" "src/Bra86.c" "src/BraIA64.c" "src/CpuArch.c" "src/Delta.c"
        "src/Lzma2Dec.c" "src/LzmaDec.c" "src/Ppmd7.c" "src/Ppmd7Dec.c"
    INCLUDE_DIRS "src"
)

# One CRC table (1 KiB of internal RAM) instead of 12. Only used while a ROM is loaded.
target_compile_definitions(${COMPONENT_LIB} PUBLIC Z7_PPMD_SUPPORT Z7_EXTRACT_ONLY Z7_CRC_NUM_TABLES=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-implicit-fallthrough)
