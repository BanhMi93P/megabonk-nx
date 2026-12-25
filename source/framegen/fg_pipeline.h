#pragma once
#include <deko3d.h>
#include <stdint.h>

struct FgCropRect
{
    float x = 0.0f;
    float y = 0.0f;
    float w = 1.0f;
    float h = 1.0f;
};

struct FgTimingsUs
{
    double pass1_extract_us = 0.0;
    double pass2_pyramid_us = 0.0;
    double pass3_flow_us = 0.0;
    double pass4_filter_us = 0.0;
    double pass5_warp_us = 0.0;
    double total_gpu_us = 0.0;
    uint32_t scene_cut_mean_q8 = 0;
};

struct FgRunParams
{
    DkImage const* frameA = nullptr;
    DkImage const* frameB = nullptr;
    DkImage const* frameOut = nullptr;
    FgCropRect cropA;
    FgCropRect cropB;
    float blendT = 0.5f;
    float hudSensitivity = 1.0f;
    float hudStrength = 1.0f;
    uint32_t vizMode = 0; // 0=FrameGen, 1=BypassB, 2=MV, 3=HUD, 4=Occ
    bool dstIsBgra = false;
    bool forceRebuildBothPyramids = false;
    bool advanceHistory = true;
    bool preserveBrightEdges = false;
    bool recordTimestamps = false;
};

class FgPipeline
{
public:
    bool init(DkDevice device, uint32_t dstW, uint32_t dstH, bool performance = false);
    void destroy();

    bool resize(uint32_t dstW, uint32_t dstH);
    void resetHistory();

    // Records the five timed passes, or a single crop-aware copy in bypass mode.
    // Bypass leaves the temporal state and timing counters intact.
    // Note: Caller submits cmdbuf to queue; after queue completes, call readLastTimings().
    void record(DkCmdBuf cmdbuf, FgRunParams const& p);
    FgTimingsUs readLastTimings() const;
    void debugLogAddrs(void* filePtr) const;

    uint32_t width() const { return m_dstW; }
    uint32_t height() const { return m_dstH; }
    uint32_t l0Width() const { return m_l0W; }
    uint32_t l0Height() const { return m_l0H; }
    uint64_t imagePoolBytes() const { return m_imageMemSize; }
    uint64_t totalMemBytes() const { return m_imageMemSize + m_codeMemSize + m_dataMemSize + m_uncachedMemSize; }

private:
    bool m_performance = false;
    bool createResolutionResources(uint32_t dstW, uint32_t dstH);
    void destroyResolutionResources();
    void updateInternalDescriptors();

    DkDevice m_device = nullptr;

    DkMemBlock m_codeMem = nullptr;
    uint32_t m_codeMemSize = 0;

    DkMemBlock m_dataMem = nullptr;
    uint32_t m_dataMemSize = 0;

    DkMemBlock m_uncachedMem = nullptr;
    uint32_t m_uncachedMemSize = 0;

    DkMemBlock m_imageMem = nullptr;
    uint64_t m_imageMemSize = 0;

    DkShader m_shExtract = {};
    DkShader m_shPyramid = {};
    DkShader m_shFlowL3 = {};
    DkShader m_shFlowRefine = {};
    DkShader m_shFilter = {};
    DkShader m_shWarp = {};

    uint32_t m_dstW = 0;
    uint32_t m_dstH = 0;
    uint32_t m_l0W = 0, m_l0H = 0;
    uint32_t m_l1W = 0, m_l1H = 0;
    uint32_t m_l2W = 0, m_l2H = 0;
    uint32_t m_l3W = 0, m_l3H = 0;

    DkImage m_pyr[2][4] = {};
    DkImage m_flow[5] = {}; // 0=L3, 1=L2, 2=L1, 3=L0, 4=Clean
    DkImage m_hudHist[2] = {};

    uint32_t m_prevIdx = 0;
    uint32_t m_currIdx = 1;
    uint32_t m_hudPrevIdx = 0;
    uint32_t m_hudCurrIdx = 1;
    bool m_hasPrevPyramid = false;
    bool m_hasPrevHud = false;

    DkImageDescriptor* m_imgDescs = nullptr;
    DkGpuAddr m_imgDescsGpu = DK_GPU_ADDR_INVALID;
    DkSamplerDescriptor* m_sampDescs = nullptr;
    DkGpuAddr m_sampDescsGpu = DK_GPU_ADDR_INVALID;

    // UBO slots inside m_dataMem
    DkGpuAddr m_uboGpuBase = DK_GPU_ADDR_INVALID;
    uint8_t* m_uboCpuBase = nullptr;

    // Uncached GPU->CPU query & SSBO memory
    struct GpuTimestamp { uint64_t count; uint64_t timestamp; };
    struct SceneCutData { uint32_t sum_sad_q8; uint32_t sample_count; };
    GpuTimestamp* m_tsCpu = nullptr;
    DkGpuAddr m_tsGpu = DK_GPU_ADDR_INVALID;
    SceneCutData* m_sceneCutCpu = nullptr;
    DkGpuAddr m_sceneCutGpu = DK_GPU_ADDR_INVALID;
};
