# Apple ALAC decoder (Apache 2.0, https://github.com/macosforge/alac), decode side only.
idf_component_register(
    SRCS "alac_wrap.cpp"
         "src/ALACDecoder.cpp" "src/ALACBitUtilities.c" "src/EndianPortable.c"
         "src/ag_dec.c" "src/dp_dec.c" "src/matrix_dec.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE TARGET_RT_LITTLE_ENDIAN=1)
# esp_audio_codec links its own copy of the same Apple code: prefix ours so the
# two never resolve to each other.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BitBufferAdvance=wa_BitBufferAdvance
    BitBufferByteAlign=wa_BitBufferByteAlign
    BitBufferGetPosition=wa_BitBufferGetPosition
    BitBufferInit=wa_BitBufferInit
    BitBufferPeek=wa_BitBufferPeek
    BitBufferPeekOne=wa_BitBufferPeekOne
    BitBufferRead=wa_BitBufferRead
    BitBufferReadOne=wa_BitBufferReadOne
    BitBufferReadSmall=wa_BitBufferReadSmall
    BitBufferReset=wa_BitBufferReset
    BitBufferRewind=wa_BitBufferRewind
    BitBufferUnpackBERSize=wa_BitBufferUnpackBERSize
    BitBufferWrite=wa_BitBufferWrite
    Swap16=wa_Swap16
    Swap16BtoN=wa_Swap16BtoN
    Swap16NtoB=wa_Swap16NtoB
    Swap24=wa_Swap24
    Swap32=wa_Swap32
    Swap32BtoN=wa_Swap32BtoN
    Swap32NtoB=wa_Swap32NtoB
    Swap64BtoN=wa_Swap64BtoN
    Swap64NtoB=wa_Swap64NtoB
    SwapFloat32BtoN=wa_SwapFloat32BtoN
    SwapFloat32NtoB=wa_SwapFloat32NtoB
    SwapFloat64BtoN=wa_SwapFloat64BtoN
    SwapFloat64NtoB=wa_SwapFloat64NtoB
    copyPredictorTo20=wa_copyPredictorTo20
    copyPredictorTo24=wa_copyPredictorTo24
    copyPredictorTo24Shift=wa_copyPredictorTo24Shift
    copyPredictorTo32=wa_copyPredictorTo32
    copyPredictorTo32Shift=wa_copyPredictorTo32Shift
    dyn_decomp=wa_dyn_decomp
    set_ag_params=wa_set_ag_params
    set_standard_ag_params=wa_set_standard_ag_params
    unmix16=wa_unmix16
    unmix20=wa_unmix20
    unmix24=wa_unmix24
    unmix32=wa_unmix32
    unpc_block=wa_unpc_block
    ALACDecoder=wa_ALACDecoder
)
# Upstream code; do not fail the build on its warnings.
target_compile_options(${COMPONENT_LIB} PRIVATE -w -O2)
