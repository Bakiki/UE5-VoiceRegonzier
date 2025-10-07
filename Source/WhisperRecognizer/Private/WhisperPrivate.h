#pragma once

#include "HAL/Platform.h"
#include "HAL/UnrealMemory.h"

// ----- GGML aligned allocator (64B) -----
// NICHT global malloc/free überschreiben – nur ggml-spezifische Makros setzen.
#ifndef GGML_MEM_ALIGN
#define GGML_MEM_ALIGN 64
#endif

#define GGML_MALLOC(sz)              FMemory::Malloc((sz), GGML_MEM_ALIGN)
#define GGML_ALIGNED_MALLOC(sz)      FMemory::Malloc((sz), GGML_MEM_ALIGN)
#define GGML_FREE(ptr)               FMemory::Free((ptr))
#define GGML_REALLOC(ptr,sz)         FMemory::Realloc((ptr),(sz), GGML_MEM_ALIGN)
#define GGML_MEMSET(dst,ch,count)    FMemory::Memset((dst),(ch),(count))
#define GGML_MEMCPY(dst,src,count)   FMemory::Memcpy((dst),(src),(count))

// ----- Endianness -----
#if !PLATFORM_LITTLE_ENDIAN
#   define GGML_BIG_ENDIAN
#endif

// ----- SIMD: NICHT künstlich __AVX__/__AVX2__/__AVX512* erzwingen -----
// MSVC/Clang bekommen die korrekten Flags über Build-Settings von UE.

// ----- ThirdParty-Includes -----
THIRD_PARTY_INCLUDES_START

#include "whisper.h"
#include "whisper.cpp"

extern "C" {
    #include "ggml.h"
    #include "ggml.c"
    #include "ggml-alloc.c"
    #include "ggml-quants.c"
    #include "ggml-backend.c"
}

THIRD_PARTY_INCLUDES_END
