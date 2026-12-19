# puNES core. compat/ must come first: its headers replace the desktop ones.
file(GLOB_RECURSE PUNES_SRCS
    "src/*.c"
    "upstream/*.c"
    "upstream/*.cpp"
)

idf_component_register(
    SRCS ${PUNES_SRCS}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "compat" "src" "upstream" "upstream/core"
    LDFRAGMENTS "linker.lf"
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -O2
    # ESP-IDF turns these off. The tables of the hot files are in SRAM (linker.lf).
    -fjump-tables -ftree-switch-conversion
    -Wno-missing-field-initializers
    -Wno-format        # uint32_t is long here
)

# The CPU interpreter is about 30 % of the frame. -O3 makes the frame 1-12 % shorter
# for 17.5 KB more SRAM; the other files gain little from it (AGENTS.md section 11).
set_source_files_properties(upstream/core/cpu.c PROPERTIES COMPILE_OPTIONS "-O3")
