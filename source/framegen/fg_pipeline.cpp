#include "fg_pipeline.h"
#include "fg_shader_util.h"

#include "fg_p1_extract_dksh.h"
#include "fg_p2_pyramid_dksh.h"
#include "fg_p3_flow_l3_dksh.h"
#include "fg_p3_flow_refine_dksh.h"
#include "fg_p4_filter_dksh.h"
#include "fg_p5_warp_dksh.h"

#include <stdio.h>
#include <string.h>

namespace
{
constexpr uint32_t MaxImgDescs = 40;
constexpr uint32_t MaxSampDescs = 2;
constexpr uint32_t NumTimestamps = 6;

// Image descriptor slot layout
constexpr uint32_t DescFrameA_Tex = 0;
constexpr uint32_t DescFrameB_Tex = 1;
constexpr uint32_t DescFrameOut_Img = 2;
constexpr uint32_t DescPyrTexBase = 3;   // 2 * 4 = 8 slots (3..10)
constexpr uint32_t DescPyrImgBase = 11;  // 2 * 4 = 8 slots (11..18)
constexpr uint32_t DescFlowTexBase = 19; // 5 slots (19..23)
constexpr uint32_t DescFlowImgBase = 24; // 5 slots (24..28)
constexpr uint32_t DescHudTexBase = 29;  // 2 slots (29..30)
constexpr uint32_t DescHudImgBase = 31;  // 2 slots (31..32)

constexpr uint32_t SampLinear = 0;
constexpr uint32_t SampNearest = 1;

// UBO slot layout (each aligned to DK_UNIFORM_BUF_ALIGNMENT = 256)
constexpr uint32_t UboStride = 256;
constexpr uint32_t UboSlotExtractA = 0;
constexpr uint32_t UboSlotExtractB = 1;
constexpr uint32_t UboSlotPyramid = 2;
constexpr uint32_t UboSlotFlowL3 = 3;
constexpr uint32_t UboSlotFlowL2 = 4;
constexpr uint32_t UboSlotFlowL1 = 5;
constexpr uint32_t UboSlotFlowL0 = 6;
constexpr uint32_t UboSlotFilter = 7;
constexpr uint32_t UboSlotWarp = 8;
constexpr uint32_t NumUboSlots = 9;

struct alignas(16) UboExtract
{
    float crop_x, crop_y, crop_w, crop_h;
    float inv_l0_w, inv_l0_h, pad0, pad1;
};

struct alignas(16) UboPyramid
{
    int32_t l0_w, l0_h;
    int32_t l1_w, l1_h;
    int32_t l2_w, l2_h;
    int32_t l3_w, l3_h;
    float inv_l0_w, inv_l0_h;
    float pad0, pad1;
};

struct alignas(16) UboFlow
{
    int32_t w, h;
    float inv_w, inv_h;
    float zero_bias;
    int32_t do_subpixel;
    float pad0, pad1;
};

struct alignas(16) UboFilter
{
    int32_t l0_w, l0_h;
    float inv_l0_w, inv_l0_h;
    float hud_sensitivity;
    uint32_t previous_hud_valid;
    float pad1, pad2;
};

struct alignas(16) UboWarp
{
    float cropA_x, cropA_y, cropA_w, cropA_h;
    float cropB_x, cropB_y, cropB_w, cropB_h;
    int32_t dst_w, dst_h;
    float inv_dst_w, inv_dst_h;
    float blend_t;
    float hud_strength;
    uint32_t dst_is_bgra;
    uint32_t viz_mode;
    uint32_t preserve_bright_edges;
    uint32_t padding[3];
};

inline uint32_t divCeil(uint32_t a, uint32_t b)
{
    return (a + b - 1u) / b;
}

inline uint64_t alignUp64(uint64_t v, uint64_t a)
{
    return (v + a - 1ull) & ~(a - 1ull);
}
} // namespace

bool FgPipeline::init(DkDevice device, uint32_t dstW, uint32_t dstH, bool performance)
{
    if (!device)
        return false;
    m_device = device;
    m_performance = performance;

    // 1. Code memory for the 6 embedded compute shaders
    m_codeMemSize = 128 * 1024;
    DkMemBlockMaker codeMaker;
    dkMemBlockMakerDefaults(&codeMaker, m_device, m_codeMemSize);
    codeMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    m_codeMem = dkMemBlockCreate(&codeMaker);
    if (!m_codeMem)
        return false;

    uint32_t codeOff = 0;
    if (!fgLoadEmbeddedShader(m_codeMem, m_codeMemSize, &codeOff, fg_p1_extract_dksh, fg_p1_extract_dksh_size, &m_shExtract) ||
        !fgLoadEmbeddedShader(m_codeMem, m_codeMemSize, &codeOff, fg_p2_pyramid_dksh, fg_p2_pyramid_dksh_size, &m_shPyramid) ||
        !fgLoadEmbeddedShader(m_codeMem, m_codeMemSize, &codeOff, fg_p3_flow_l3_dksh, fg_p3_flow_l3_dksh_size, &m_shFlowL3) ||
        !fgLoadEmbeddedShader(m_codeMem, m_codeMemSize, &codeOff, fg_p3_flow_refine_dksh, fg_p3_flow_refine_dksh_size, &m_shFlowRefine) ||
        !fgLoadEmbeddedShader(m_codeMem, m_codeMemSize, &codeOff, fg_p4_filter_dksh, fg_p4_filter_dksh_size, &m_shFilter) ||
        !fgLoadEmbeddedShader(m_codeMem, m_codeMemSize, &codeOff, fg_p5_warp_dksh, fg_p5_warp_dksh_size, &m_shWarp))
    {
        destroy();
        return false;
    }

    // 2. Data memory (descriptors + UBOs)
    m_dataMemSize = 64 * 1024;
    DkMemBlockMaker dataMaker;
    dkMemBlockMakerDefaults(&dataMaker, m_device, m_dataMemSize);
    dataMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_ZeroFillInit;
    m_dataMem = dkMemBlockCreate(&dataMaker);
    if (!m_dataMem)
    {
        destroy();
        return false;
    }

    uint8_t* dataCpu = (uint8_t*)dkMemBlockGetCpuAddr(m_dataMem);
    DkGpuAddr dataGpu = dkMemBlockGetGpuAddr(m_dataMem);
    uint32_t off = 0;

    m_imgDescs = (DkImageDescriptor*)(dataCpu + off);
    m_imgDescsGpu = dataGpu + off;
    off += fgAlignUp(MaxImgDescs * sizeof(DkImageDescriptor), DK_SAMPLER_DESCRIPTOR_ALIGNMENT);

    m_sampDescs = (DkSamplerDescriptor*)(dataCpu + off);
    m_sampDescsGpu = dataGpu + off;
    off += fgAlignUp(MaxSampDescs * sizeof(DkSamplerDescriptor), DK_UNIFORM_BUF_ALIGNMENT);

    m_uboCpuBase = dataCpu + off;
    m_uboGpuBase = dataGpu + off;

    DkSampler sampLin;
    dkSamplerDefaults(&sampLin);
    sampLin.minFilter = DkFilter_Linear;
    sampLin.magFilter = DkFilter_Linear;
    sampLin.wrapMode[0] = DkWrapMode_ClampToEdge;
    sampLin.wrapMode[1] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(&m_sampDescs[SampLinear], &sampLin);

    DkSampler sampNear;
    dkSamplerDefaults(&sampNear);
    sampNear.minFilter = DkFilter_Nearest;
    sampNear.magFilter = DkFilter_Nearest;
    sampNear.wrapMode[0] = DkWrapMode_ClampToEdge;
    sampNear.wrapMode[1] = DkWrapMode_ClampToEdge;
    dkSamplerDescriptorInitialize(&m_sampDescs[SampNearest], &sampNear);

    // 3. Uncached GPU<->CPU memory (timestamps + scene-cut SSBO)
    m_uncachedMemSize = DK_MEMBLOCK_ALIGNMENT; // 4096 B
    DkMemBlockMaker uncMaker;
    dkMemBlockMakerDefaults(&uncMaker, m_device, m_uncachedMemSize);
    uncMaker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuUncached | DkMemBlockFlags_ZeroFillInit;
    m_uncachedMem = dkMemBlockCreate(&uncMaker);
    if (!m_uncachedMem)
    {
        destroy();
        return false;
    }

    uint8_t* uncCpu = (uint8_t*)dkMemBlockGetCpuAddr(m_uncachedMem);
    DkGpuAddr uncGpu = dkMemBlockGetGpuAddr(m_uncachedMem);
    m_tsCpu = (GpuTimestamp*)uncCpu;
    m_tsGpu = uncGpu;
    m_sceneCutCpu = (SceneCutData*)(uncCpu + 256);
    m_sceneCutGpu = uncGpu + 256;

    if (!createResolutionResources(dstW, dstH))
    {
        destroy();
        return false;
    }

    return true;
}

void FgPipeline::destroyResolutionResources()
{
    if (m_imageMem)
    {
        dkMemBlockDestroy(m_imageMem);
        m_imageMem = nullptr;
    }
    m_imageMemSize = 0;
    m_hasPrevPyramid = false;
    m_hasPrevHud = false;
}

void FgPipeline::destroy()
{
    destroyResolutionResources();
    if (m_uncachedMem) { dkMemBlockDestroy(m_uncachedMem); m_uncachedMem = nullptr; }
    if (m_dataMem)     { dkMemBlockDestroy(m_dataMem); m_dataMem = nullptr; }
    if (m_codeMem)     { dkMemBlockDestroy(m_codeMem); m_codeMem = nullptr; }
    m_imgDescs = nullptr;
    m_sampDescs = nullptr;
    m_uboCpuBase = nullptr;
    m_tsCpu = nullptr;
    m_sceneCutCpu = nullptr;
    m_dstW = m_dstH = 0;
    m_l0W = m_l0H = 0;
    m_device = nullptr;
}

bool FgPipeline::resize(uint32_t dstW, uint32_t dstH)
{
    if (dstW == 0 || dstH == 0)
        return false;
    if (dstW == m_dstW && dstH == m_dstH && m_imageMem)
        return true;
    destroyResolutionResources();
    return createResolutionResources(dstW, dstH);
}

void FgPipeline::resetHistory()
{
    m_hasPrevPyramid = false;
    m_hasPrevHud = false;
    m_prevIdx = 0;
    m_currIdx = 1;
    m_hudPrevIdx = 0;
    m_hudCurrIdx = 1;
}

bool FgPipeline::createResolutionResources(uint32_t dstW, uint32_t dstH)
{
    m_dstW = dstW;
    m_dstH = dstH;

    // Cap L0 grid at 320x180 (<=720p) or 480x270 (>720p) to stay well within Maxwell bandwidth budget
    if (m_performance)
    {
        m_l0W = 240;
        m_l0H = 136;
    }
    else if (dstW <= 1280 && dstH <= 720)
    {
        m_l0W = 320;
        m_l0H = 180;
    }
    else
    {
        m_l0W = 480;
        m_l0H = 270;
    }
    m_l1W = divCeil(m_l0W, 2);
    m_l1H = divCeil(m_l0H, 2);
    m_l2W = divCeil(m_l1W, 2);
    m_l2H = divCeil(m_l1H, 2);
    m_l3W = divCeil(m_l2W, 2);
    m_l3H = divCeil(m_l2H, 2);

    const uint32_t pyrW[4] = { m_l0W, m_l1W, m_l2W, m_l3W };
    const uint32_t pyrH[4] = { m_l0H, m_l1H, m_l2H, m_l3H };
    const uint32_t flowW[5] = { m_l3W, m_l2W, m_l1W, m_l0W, m_l0W };
    const uint32_t flowH[5] = { m_l3H, m_l2H, m_l1H, m_l0H, m_l0H };

    DkImageLayout pyrLayouts[4];
    DkImageLayout flowLayouts[5];
    DkImageLayout hudLayout;

    uint64_t totalBytes = 0;
    auto addLayout = [&](DkImageLayout* layout, uint32_t w, uint32_t h, DkImageFormat fmt, uint32_t* outOffset) {
        DkImageLayoutMaker lm;
        dkImageLayoutMakerDefaults(&lm, m_device);
        lm.flags = DkImageFlags_UsageLoadStore;
        lm.format = fmt;
        lm.dimensions[0] = w;
        lm.dimensions[1] = h;
        dkImageLayoutInitialize(layout, &lm);

        totalBytes = alignUp64(totalBytes, dkImageLayoutGetAlignment(layout));
        *outOffset = (uint32_t)totalBytes;
        totalBytes += dkImageLayoutGetSize(layout);
    };

    uint32_t pyrOff[2][4];
    for (int s = 0; s < 2; ++s)
        for (int lvl = 0; lvl < 4; ++lvl)
            addLayout(&pyrLayouts[lvl], pyrW[lvl], pyrH[lvl], DkImageFormat_RGBA8_Unorm, &pyrOff[s][lvl]);

    uint32_t flowOff[5];
    for (int i = 0; i < 5; ++i)
        addLayout(&flowLayouts[i], flowW[i], flowH[i], DkImageFormat_RGBA16_Float, &flowOff[i]);

    uint32_t hudOff[2];
    for (int s = 0; s < 2; ++s)
        addLayout(&hudLayout, m_l0W, m_l0H, DkImageFormat_R8_Unorm, &hudOff[s]);

    m_imageMemSize = alignUp64(totalBytes, DK_MEMBLOCK_ALIGNMENT);

    DkMemBlockMaker imgMaker;
    dkMemBlockMakerDefaults(&imgMaker, m_device, (uint32_t)m_imageMemSize);
    imgMaker.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    m_imageMem = dkMemBlockCreate(&imgMaker);
    if (!m_imageMem)
        return false;

    for (int s = 0; s < 2; ++s)
        for (int lvl = 0; lvl < 4; ++lvl)
            dkImageInitialize(&m_pyr[s][lvl], &pyrLayouts[lvl], m_imageMem, pyrOff[s][lvl]);

    for (int i = 0; i < 5; ++i)
        dkImageInitialize(&m_flow[i], &flowLayouts[i], m_imageMem, flowOff[i]);

    for (int s = 0; s < 2; ++s)
        dkImageInitialize(&m_hudHist[s], &hudLayout, m_imageMem, hudOff[s]);

    updateInternalDescriptors();
    resetHistory();
    return true;
}

void FgPipeline::updateInternalDescriptors()
{
    auto initDesc = [&](uint32_t idx, DkImage const* img, bool asImage) {
        DkImageView view;
        dkImageViewDefaults(&view, img);
        dkImageDescriptorInitialize(&m_imgDescs[idx], &view, asImage, false);
    };

    for (int s = 0; s < 2; ++s)
    {
        for (int lvl = 0; lvl < 4; ++lvl)
        {
            initDesc(DescPyrTexBase + s * 4 + lvl, &m_pyr[s][lvl], false);
            initDesc(DescPyrImgBase + s * 4 + lvl, &m_pyr[s][lvl], true);
        }
    }

    for (int i = 0; i < 5; ++i)
    {
        initDesc(DescFlowTexBase + i, &m_flow[i], false);
        initDesc(DescFlowImgBase + i, &m_flow[i], true);
    }

    for (int s = 0; s < 2; ++s)
    {
        initDesc(DescHudTexBase + s, &m_hudHist[s], false);
        initDesc(DescHudImgBase + s, &m_hudHist[s], true);
    }
}

void FgPipeline::record(DkCmdBuf cmdbuf, FgRunParams const& p)
{
    if (!m_imageMem || !p.frameA || !p.frameB || !p.frameOut)
        return;

    // Write external frame descriptors into slots 0, 1, 2
    DkImageView vA, vB, vOut;
    dkImageViewDefaults(&vA, p.frameA);
    dkImageViewDefaults(&vB, p.frameB);
    dkImageViewDefaults(&vOut, p.frameOut);
    dkImageDescriptorInitialize(&m_imgDescs[DescFrameA_Tex], &vA, false, false);
    dkImageDescriptorInitialize(&m_imgDescs[DescFrameB_Tex], &vB, false, false);
    dkImageDescriptorInitialize(&m_imgDescs[DescFrameOut_Img], &vOut, true, false);

    // Populate UBO structs in CpuUncached memory
    auto writeUbo = [&](uint32_t slot, void const* src, size_t sz) {
        memcpy(m_uboCpuBase + slot * UboStride, src, sz);
    };

    UboExtract uExtA = { p.cropA.x, p.cropA.y, p.cropA.w, p.cropA.h, 1.0f / m_l0W, 1.0f / m_l0H, 0.0f, 0.0f };
    UboExtract uExtB = { p.cropB.x, p.cropB.y, p.cropB.w, p.cropB.h, 1.0f / m_l0W, 1.0f / m_l0H, 0.0f, 0.0f };
    UboPyramid uPyr = {
        (int32_t)m_l0W, (int32_t)m_l0H,
        (int32_t)m_l1W, (int32_t)m_l1H,
        (int32_t)m_l2W, (int32_t)m_l2H,
        (int32_t)m_l3W, (int32_t)m_l3H,
        1.0f / m_l0W, 1.0f / m_l0H, 0.0f, 0.0f
    };
    UboFlow uFlowL3 = { (int32_t)m_l3W, (int32_t)m_l3H, 1.0f / m_l3W, 1.0f / m_l3H, 0.008f, 0, 0.0f, 0.0f };
    UboFlow uFlowL2 = { (int32_t)m_l2W, (int32_t)m_l2H, 1.0f / m_l2W, 1.0f / m_l2H, 0.006f, 0, 0.0f, 0.0f };
    UboFlow uFlowL1 = { (int32_t)m_l1W, (int32_t)m_l1H, 1.0f / m_l1W, 1.0f / m_l1H, 0.005f, 0, 0.0f, 0.0f };
    UboFlow uFlowL0 = { (int32_t)m_l0W, (int32_t)m_l0H, 1.0f / m_l0W, 1.0f / m_l0H, 0.004f, 1, 0.0f, 0.0f };
    UboFilter uFilt = { (int32_t)m_l0W, (int32_t)m_l0H, 1.0f / m_l0W, 1.0f / m_l0H, p.hudSensitivity, m_hasPrevHud ? 1u : 0u, 0.0f, 0.0f };
    UboWarp uWarp = {
        p.cropA.x, p.cropA.y, p.cropA.w, p.cropA.h,
        p.cropB.x, p.cropB.y, p.cropB.w, p.cropB.h,
        (int32_t)m_dstW, (int32_t)m_dstH, 1.0f / m_dstW, 1.0f / m_dstH,
        p.blendT, p.hudStrength, p.dstIsBgra ? 1u : 0u, p.vizMode,
        p.preserveBrightEdges ? 1u : 0u, {0, 0, 0}
    };

    writeUbo(UboSlotExtractA, &uExtA, sizeof(uExtA));
    writeUbo(UboSlotExtractB, &uExtB, sizeof(uExtB));
    writeUbo(UboSlotPyramid,  &uPyr,  sizeof(uPyr));
    writeUbo(UboSlotFlowL3,   &uFlowL3, sizeof(uFlowL3));
    writeUbo(UboSlotFlowL2,   &uFlowL2, sizeof(uFlowL2));
    writeUbo(UboSlotFlowL1,   &uFlowL1, sizeof(uFlowL1));
    writeUbo(UboSlotFlowL0,   &uFlowL0, sizeof(uFlowL0));
    writeUbo(UboSlotFilter,   &uFilt,   sizeof(uFilt));
    writeUbo(UboSlotWarp,     &uWarp,   sizeof(uWarp));

    // Hoist scene-cut counter reset before the full barrier to remove an extra
    // mid-pipeline barrier before Pass 4.
    if (p.vizMode != 1)
    {
        const SceneCutData zeros = { 0u, 0u };
        dkCmdBufPushData(cmdbuf, m_sceneCutGpu, &zeros, sizeof(zeros));
    }

    // Invalidate Descriptors + Image + L2 + Shader so foreign/updated buffers, UBOs & descriptors are coherent
    dkCmdBufBarrier(cmdbuf, DkBarrier_Full,
        DkInvalidateFlags_Descriptors | DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache | DkInvalidateFlags_Shader);

    dkCmdBufBindImageDescriptorSet(cmdbuf, m_imgDescsGpu, MaxImgDescs);
    dkCmdBufBindSamplerDescriptorSet(cmdbuf, m_sampDescsGpu, MaxSampDescs);

    auto bindUbo = [&](uint32_t slot) {
        dkCmdBufBindUniformBuffer(cmdbuf, DkStage_Compute, 0, m_uboGpuBase + slot * UboStride, UboStride);
    };

    auto recordWarp = [&] {
        DkShader const* sh = &m_shWarp;
        dkCmdBufBindShaders(cmdbuf, DkStageFlag_Compute, &sh, 1);
        bindUbo(UboSlotWarp);
        dkCmdBufBindStorageBuffer(cmdbuf, DkStage_Compute, 0, m_sceneCutGpu, sizeof(SceneCutData));
        DkResHandle texs[3] = {
            dkMakeTextureHandle(DescFrameA_Tex, SampLinear),
            dkMakeTextureHandle(DescFrameB_Tex, SampLinear),
            dkMakeTextureHandle(DescFlowTexBase + 4, SampLinear),
        };
        DkResHandle outImg = dkMakeImageHandle(DescFrameOut_Img);
        dkCmdBufBindTextures(cmdbuf, DkStage_Compute, 0, texs, 3);
        dkCmdBufBindImages(cmdbuf, DkStage_Compute, 0, &outImg, 1);
        dkCmdBufDispatchCompute(cmdbuf, divCeil(m_dstW, 16), divCeil(m_dstH, 8), 1);
        dkCmdBufBarrier(cmdbuf, DkBarrier_Primitives, 0);
    };

    if (p.vizMode == 1)
    {
        recordWarp();
        return;
    }

    auto buildPyramidFor = [&](uint32_t srcFrameDesc, uint32_t dstPyrIdx, uint32_t uboExtractSlot, bool recordTs) {
        if (recordTs && p.recordTimestamps)
            dkCmdBufReportCounter(cmdbuf, DkCounter_Timestamp, m_tsGpu + 0 * sizeof(GpuTimestamp));

        // Pass 1: Feature Extract -> L0
        {
            DkShader const* sh = &m_shExtract;
            dkCmdBufBindShaders(cmdbuf, DkStageFlag_Compute, &sh, 1);
            bindUbo(uboExtractSlot);
            DkResHandle tex = dkMakeTextureHandle(srcFrameDesc, SampLinear);
            DkResHandle img = dkMakeImageHandle(DescPyrImgBase + dstPyrIdx * 4 + 0);
            dkCmdBufBindTextures(cmdbuf, DkStage_Compute, 0, &tex, 1);
            dkCmdBufBindImages(cmdbuf, DkStage_Compute, 0, &img, 1);
            dkCmdBufDispatchCompute(cmdbuf, divCeil(m_l0W, 16), divCeil(m_l0H, 8), 1);
        }

        dkCmdBufBarrier(cmdbuf, DkBarrier_Primitives, DkInvalidateFlags_Image);
        if (recordTs && p.recordTimestamps)
            dkCmdBufReportCounter(cmdbuf, DkCounter_Timestamp, m_tsGpu + 1 * sizeof(GpuTimestamp));

        // Pass 2: Fused Pyramid L1 -> L2 -> L3
        {
            DkShader const* sh = &m_shPyramid;
            dkCmdBufBindShaders(cmdbuf, DkStageFlag_Compute, &sh, 1);
            bindUbo(UboSlotPyramid);
            DkResHandle tex = dkMakeTextureHandle(DescPyrTexBase + dstPyrIdx * 4 + 0, SampLinear);
            DkResHandle imgs[3] = {
                dkMakeImageHandle(DescPyrImgBase + dstPyrIdx * 4 + 1),
                dkMakeImageHandle(DescPyrImgBase + dstPyrIdx * 4 + 2),
                dkMakeImageHandle(DescPyrImgBase + dstPyrIdx * 4 + 3),
            };
            dkCmdBufBindTextures(cmdbuf, DkStage_Compute, 0, &tex, 1);
            dkCmdBufBindImages(cmdbuf, DkStage_Compute, 0, imgs, 3);
            dkCmdBufDispatchCompute(cmdbuf, divCeil(m_l1W, 16), divCeil(m_l1H, 16), 1);
        }

        dkCmdBufBarrier(cmdbuf, DkBarrier_Primitives, DkInvalidateFlags_Image);
        if (recordTs && p.recordTimestamps)
            dkCmdBufReportCounter(cmdbuf, DkCounter_Timestamp, m_tsGpu + 2 * sizeof(GpuTimestamp));
    };

    if (!m_hasPrevPyramid || p.forceRebuildBothPyramids)
    {
        // Initial frame / crop discontinuity: build pyramid for A without distorting steady-state P1/P2 metrics
        buildPyramidFor(DescFrameA_Tex, m_prevIdx, UboSlotExtractA, false);
    }

    // Build pyramid for new Frame B (ping-pong!)
    buildPyramidFor(DescFrameB_Tex, m_currIdx, UboSlotExtractB, true);

    // Pass 3: Coarse-to-Fine Optical Flow (L3 -> L2 -> L1 -> L0)
    {
        // 3a. L3 coarse diamond search
        DkShader const* shL3 = &m_shFlowL3;
        dkCmdBufBindShaders(cmdbuf, DkStageFlag_Compute, &shL3, 1);
        bindUbo(UboSlotFlowL3);
        DkResHandle texL3[2] = {
            dkMakeTextureHandle(DescPyrTexBase + m_prevIdx * 4 + 3, SampLinear),
            dkMakeTextureHandle(DescPyrTexBase + m_currIdx * 4 + 3, SampLinear),
        };
        DkResHandle outL3 = dkMakeImageHandle(DescFlowImgBase + 0);
        dkCmdBufBindTextures(cmdbuf, DkStage_Compute, 0, texL3, 2);
        dkCmdBufBindImages(cmdbuf, DkStage_Compute, 0, &outL3, 1);
        dkCmdBufDispatchCompute(cmdbuf, divCeil(m_l3W, 8), divCeil(m_l3H, 8), 1);
        dkCmdBufBarrier(cmdbuf, DkBarrier_Primitives, DkInvalidateFlags_Image);

        // 3b..3d. L2, L1, L0 refinement
        DkShader const* shRef = &m_shFlowRefine;
        dkCmdBufBindShaders(cmdbuf, DkStageFlag_Compute, &shRef, 1);

        struct RefineLvl { uint32_t lvl; uint32_t w; uint32_t h; uint32_t ubo; uint32_t flowIn; uint32_t flowOut; };
        const RefineLvl levels[3] = {
            { 2, m_l2W, m_l2H, UboSlotFlowL2, 0, 1 },
            { 1, m_l1W, m_l1H, UboSlotFlowL1, 1, 2 },
            { 0, m_l0W, m_l0H, UboSlotFlowL0, 2, 3 },
        };
        for (auto const& rl : levels)
        {
            bindUbo(rl.ubo);
            DkResHandle texs[3] = {
                dkMakeTextureHandle(DescPyrTexBase + m_prevIdx * 4 + rl.lvl, SampLinear),
                dkMakeTextureHandle(DescPyrTexBase + m_currIdx * 4 + rl.lvl, SampLinear),
                dkMakeTextureHandle(DescFlowTexBase + rl.flowIn, SampLinear),
            };
            DkResHandle outF = dkMakeImageHandle(DescFlowImgBase + rl.flowOut);
            dkCmdBufBindTextures(cmdbuf, DkStage_Compute, 0, texs, 3);
            dkCmdBufBindImages(cmdbuf, DkStage_Compute, 0, &outF, 1);
            dkCmdBufDispatchCompute(cmdbuf, divCeil(rl.w, 16), divCeil(rl.h, 8), 1);
            dkCmdBufBarrier(cmdbuf, DkBarrier_Primitives, DkInvalidateFlags_Image);
        }
    }
    if (p.recordTimestamps)
        dkCmdBufReportCounter(cmdbuf, DkCounter_Timestamp, m_tsGpu + 3 * sizeof(GpuTimestamp));

    // Pass 4: Bilateral Filter + HUD Mask + Occlusion + SceneCut SSBO
    {
        DkShader const* sh = &m_shFilter;
        dkCmdBufBindShaders(cmdbuf, DkStageFlag_Compute, &sh, 1);
        bindUbo(UboSlotFilter);
        dkCmdBufBindStorageBuffer(cmdbuf, DkStage_Compute, 0, m_sceneCutGpu, sizeof(SceneCutData));
        DkResHandle texs[3] = {
            dkMakeTextureHandle(DescFlowTexBase + 3, SampNearest),
            dkMakeTextureHandle(DescPyrTexBase + m_currIdx * 4 + 0, SampNearest),
            dkMakeTextureHandle(DescHudTexBase + m_hudPrevIdx, SampNearest),
        };
        DkResHandle imgs[2] = {
            dkMakeImageHandle(DescFlowImgBase + 4),
            dkMakeImageHandle(DescHudImgBase + m_hudCurrIdx),
        };
        dkCmdBufBindTextures(cmdbuf, DkStage_Compute, 0, texs, 3);
        dkCmdBufBindImages(cmdbuf, DkStage_Compute, 0, imgs, 2);
        dkCmdBufDispatchCompute(cmdbuf, divCeil(m_l0W, 16), divCeil(m_l0H, 8), 1);
    }
    dkCmdBufBarrier(cmdbuf, DkBarrier_Primitives, DkInvalidateFlags_Image | DkInvalidateFlags_Shader);
    if (p.recordTimestamps)
        dkCmdBufReportCounter(cmdbuf, DkCounter_Timestamp, m_tsGpu + 4 * sizeof(GpuTimestamp));

    // Pass 5: Bidirectional Warp + Adaptive Blend -> Frame M
    recordWarp();
    if (p.recordTimestamps)
        dkCmdBufReportCounter(cmdbuf, DkCounter_Timestamp, m_tsGpu + 5 * sizeof(GpuTimestamp));

    if (p.advanceHistory)
    {
        // Ping-pong pyramid & HUD history indices for the next incoming frame
        uint32_t tmp = m_prevIdx;
        m_prevIdx = m_currIdx;
        m_currIdx = tmp;

        tmp = m_hudPrevIdx;
        m_hudPrevIdx = m_hudCurrIdx;
        m_hudCurrIdx = tmp;

        m_hasPrevPyramid = true;
        m_hasPrevHud = true;
    }
}

FgTimingsUs FgPipeline::readLastTimings() const
{
    FgTimingsUs out;
    if (!m_tsCpu)
        return out;

    auto deltaUs = [](uint64_t a, uint64_t b) -> double {
        if (b < a)
            return 0.0;
        return (double)dkTimestampToNs(b - a) / 1000.0;
    };

    out.pass1_extract_us = deltaUs(m_tsCpu[0].timestamp, m_tsCpu[1].timestamp);
    out.pass2_pyramid_us = deltaUs(m_tsCpu[1].timestamp, m_tsCpu[2].timestamp);
    out.pass3_flow_us    = deltaUs(m_tsCpu[2].timestamp, m_tsCpu[3].timestamp);
    out.pass4_filter_us  = deltaUs(m_tsCpu[3].timestamp, m_tsCpu[4].timestamp);
    out.pass5_warp_us    = deltaUs(m_tsCpu[4].timestamp, m_tsCpu[5].timestamp);
    out.total_gpu_us     = deltaUs(m_tsCpu[0].timestamp, m_tsCpu[5].timestamp);

    if (m_sceneCutCpu && m_sceneCutCpu->sample_count > 0)
        out.scene_cut_mean_q8 = m_sceneCutCpu->sum_sad_q8 / m_sceneCutCpu->sample_count;

    return out;
}

void FgPipeline::debugLogAddrs(void* filePtr) const
{
    FILE* f = (FILE*)filePtr;
    if (!f) return;
    fprintf(f, "[FG ADDRS] imgDesc=0x%llx sampDesc=0x%llx ubo=0x%llx ts=0x%llx cut=0x%llx imgBase=0x%llx(sz=0x%llx)\n",
            (unsigned long long)m_imgDescsGpu, (unsigned long long)m_sampDescsGpu,
            (unsigned long long)m_uboGpuBase, (unsigned long long)m_tsGpu,
            (unsigned long long)m_sceneCutGpu,
            (unsigned long long)dkImageGetGpuAddr(&m_pyr[0][0]), (unsigned long long)m_imageMemSize);
    for (int s = 0; s < 2; ++s)
        for (int l = 0; l < 4; ++l)
            fprintf(f, "  pyr[%d][%d]=0x%llx\n", s, l, (unsigned long long)dkImageGetGpuAddr(&m_pyr[s][l]));
    for (int i = 0; i < 5; ++i)
        fprintf(f, "  flow[%d]=0x%llx\n", i, (unsigned long long)dkImageGetGpuAddr(&m_flow[i]));
    for (int s = 0; s < 2; ++s)
        fprintf(f, "  hud[%d]=0x%llx\n", s, (unsigned long long)dkImageGetGpuAddr(&m_hudHist[s]));
    fflush(f);
}
