# Apple ALAC decoder (Apache 2.0, https://github.com/macosforge/alac), decode side only.
idf_component_register(
    SRCS "alac_wrap.cpp"
         "src/ALACDecoder.cpp" "src/ALACBitUtilities.c" "src/EndianPortable.c"
         "src/ag_dec.c" "src/dp_dec.c" "src/matrix_dec.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE TARGET_RT_LITTLE_ENDIAN=1)
# Upstream code; do not fail the build on its warnings.
target_compile_options(${COMPONENT_LIB} PRIVATE -w -O2)
