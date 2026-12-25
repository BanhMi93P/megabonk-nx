#pragma once
#include <deko3d.h>
#include <stdint.h>
#include <string.h>

static inline uint32_t fgAlignUp(uint32_t v, uint32_t align)
{
    return (v + align - 1u) & ~(align - 1u);
}

static inline bool fgLoadEmbeddedShader(
    DkMemBlock codeMem,
    uint32_t codeMemSize,
    uint32_t* ioOffset,
    const void* dkshData,
    size_t dkshSize,
    DkShader* outShader)
{
    if (!codeMem || !ioOffset || !dkshData || dkshSize < 64 || !outShader)
        return false;

    uint32_t offset = fgAlignUp(*ioOffset, DK_SHADER_CODE_ALIGNMENT);
    if (offset + dkshSize > codeMemSize - DK_SHADER_CODE_UNUSABLE_SIZE)
        return false;

    uint8_t* dst = (uint8_t*)dkMemBlockGetCpuAddr(codeMem) + offset;
    memcpy(dst, dkshData, dkshSize);

    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, codeMem, offset);
    dkShaderInitialize(outShader, &maker);

    *ioOffset = fgAlignUp(offset + (uint32_t)dkshSize, DK_SHADER_CODE_ALIGNMENT);
    return dkShaderIsValid(outShader);
}
