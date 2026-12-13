file(GLOB NOFRENDO_SRCS
    "*.c"
    "cpu/*.c"
    "libsnss/*.c"
    "mappers/*.c"
    "nes/*.c"
    "sndhrdw/*.c"
)

idf_component_register(
    SRCS ${NOFRENDO_SRCS}
    INCLUDE_DIRS "." "cpu" "libsnss" "mappers" "nes" "sndhrdw"
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-char-subscripts
    -Wno-attributes
    -Wno-unused-variable
    -Wno-unused-function
    -Wno-unused-but-set-variable
    -Wno-sign-compare
    -Wno-pointer-sign
    -Wno-implicit-fallthrough
    -Wno-maybe-uninitialized
    -Wno-strict-aliasing
    -Wno-format
    -Wno-format-overflow
    -Wno-format-truncation
    -Wno-misleading-indentation
    -Wno-stringop-truncation
    -Wno-stringop-overflow
    -Wno-array-bounds
    -Wno-parentheses
    -Wno-switch
)
