#include "mb_framegen.h"
#include "fg_pipeline.h"

#include <atomic>
#include <switch.h>

extern "C" {
#include "../sd2_config.h"
#include "../util.h"
}

namespace {
constexpr unsigned CommandBytes = 256 * 1024;
constexpr unsigned CommandHalfBytes = CommandBytes / 2;
constexpr uint64_t MaxSourceGapNs = 50000000;

struct Presentation {
    FgPipeline pipeline;
    DkMemBlock images{};
    DkMemBlock commands{};
    DkCmdBuf cmd{};
    DkImage history[2]{};
    DkImageRect rect{};
    DkFence finished{};
    bool submitted = false;
    bool computeSubmitted = false;
    bool historyValid = false;
    unsigned nextImage = 0;
    uint64_t lastSourceTick = 0;
    uint64_t windowTick = 0;
    unsigned realFrames = 0;
    unsigned generatedFrames = 0;
    unsigned gpuSamples = 0;
    unsigned sceneCuts = 0;
    double gpuUs = 0;
};

Presentation fg;
DkDevice renderDevice{};
unsigned renderWidth = 0;
unsigned renderHeight = 0;
int appliedMode = MB_FRAMEGEN_OFF;
std::atomic<int> selectedMode{MB_FRAMEGEN_OFF};
std::atomic<bool> available{false};
std::atomic<bool> enabledByLimit{true};
std::atomic<bool> focused{true};
std::atomic<bool> resetRequested{false};

void startCommands(unsigned half = 0)
{
    dkCmdBufClear(fg.cmd);
    dkCmdBufAddMemory(fg.cmd, fg.commands, half * CommandHalfBytes, CommandHalfBytes);
}

void syncImages()
{
    dkCmdBufBarrier(fg.cmd, DkBarrier_Full,
                    DkInvalidateFlags_Image | DkInvalidateFlags_L2Cache);
}

void copyImage(const DkImageView& src, const DkImageView& dst)
{
    dkCmdBufCopyImage(fg.cmd, &src, &fg.rect, &dst, &fg.rect, 0);
}

void submit(DkQueue queue)
{
    __asm__ volatile("dsb sy" ::: "memory");
    dkQueueSubmitCommands(queue, dkCmdBufFinishList(fg.cmd));
}

void resetHistory()
{
    fg.historyValid = false;
    fg.lastSourceTick = 0;
    fg.pipeline.resetHistory();
}

void recordStats(uint64_t tick)
{
    if (fg.windowTick == 0) fg.windowTick = tick;
    uint64_t elapsed = armTicksToNs(tick - fg.windowTick);
    if (elapsed < 5000000000ull) return;

    double seconds = elapsed / 1e9;
    double gpuMs = fg.gpuSamples ? fg.gpuUs / (fg.gpuSamples * 1000.0) : 0.0;
    static char format[] = "[framegen] source=%.1f submitted=%.1f generated=%u cuts=%u gpu=%.2fms\n";
    debugPrintf(format,
                fg.realFrames / seconds, (fg.realFrames + fg.generatedFrames) / seconds,
                fg.generatedFrames, fg.sceneCuts, gpuMs);
    fg.windowTick = tick;
    fg.realFrames = 0;
    fg.generatedFrames = 0;
    fg.gpuSamples = 0;
    fg.sceneCuts = 0;
    fg.gpuUs = 0;
}
bool initPresentation(DkDevice device, unsigned width, unsigned height, int mode)
{
    if (!device || width == 0 || height == 0) return false;

    DkImageLayoutMaker imageMaker;
    dkImageLayoutMakerDefaults(&imageMaker, device);
    imageMaker.type = DkImageType_2D;
    imageMaker.flags = DkImageFlags_Usage2DEngine | DkImageFlags_UsageLoadStore;
    imageMaker.format = DkImageFormat_RGBA8_Unorm;
    imageMaker.dimensions[0] = width;
    imageMaker.dimensions[1] = height;
    imageMaker.dimensions[2] = 1;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &imageMaker);
    unsigned imageAlignment = dkImageLayoutGetAlignment(&layout);
    unsigned stride = (dkImageLayoutGetSize(&layout) + imageAlignment - 1) & ~(imageAlignment - 1);
    unsigned bytes = (stride * 2 + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1);

    DkMemBlockMaker memory;
    dkMemBlockMakerDefaults(&memory, device, bytes);
    memory.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
    fg.images = dkMemBlockCreate(&memory);

    dkMemBlockMakerDefaults(&memory, device, CommandBytes);
    memory.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    fg.commands = dkMemBlockCreate(&memory);
    DkCmdBufMaker commands;
    dkCmdBufMakerDefaults(&commands, device);
    fg.cmd = dkCmdBufCreate(&commands);
    if (!fg.images || !fg.commands || !fg.cmd ||
        !fg.pipeline.init(device, width, height, mode == MB_FRAMEGEN_PERFORMANCE)) {
        return false;
    }

    dkImageInitialize(&fg.history[0], &layout, fg.images, 0);
    dkImageInitialize(&fg.history[1], &layout, fg.images, stride);
    fg.rect = {0, 0, 0, width, height, 1};
    available.store(true, std::memory_order_relaxed);
    static char format[] = "[framegen] mode=%d enabled: %ux%u flow=%ux%u, %u KiB images, %lu KiB compute\n";
    debugPrintf(format, mode, width, height, fg.pipeline.l0Width(), fg.pipeline.l0Height(),
                bytes / 1024, (unsigned long)(fg.pipeline.totalMemBytes() / 1024));
    return true;
}

void releasePresentation()
{
    available.store(false, std::memory_order_relaxed);
    fg.pipeline.destroy();
    if (fg.cmd) dkCmdBufDestroy(fg.cmd);
    if (fg.commands) dkMemBlockDestroy(fg.commands);
    if (fg.images) dkMemBlockDestroy(fg.images);
    fg = {};
}
}

extern "C" void mb_framegen_configure(DkDevice device, unsigned width, unsigned height, int mode)
{
    renderDevice = device;
    renderWidth = width;
    renderHeight = height;
    mb_framegen_set_mode(mode);
}

extern "C" void mb_framegen_shutdown(void)
{
    releasePresentation();
    renderDevice = nullptr;
    appliedMode = MB_FRAMEGEN_OFF;
}

extern "C" void mb_framegen_set_mode(int mode)
{
    if (mode >= MB_FRAMEGEN_OFF && mode < MB_FRAMEGEN_MODE_COUNT)
        selectedMode.store(mode, std::memory_order_relaxed);
}

extern "C" int mb_framegen_get_mode(void)
{
    return selectedMode.load(std::memory_order_relaxed);
}

extern "C" void mb_framegen_set_focus(bool hasFocus)
{
    focused.store(hasFocus, std::memory_order_relaxed);
    resetRequested.store(true, std::memory_order_relaxed);
}

extern "C" int mb_framegen_limit(int fps)
{
    enabledByLimit.store(fps >= 30, std::memory_order_relaxed);
    return available.load(std::memory_order_relaxed) && fps > 30 ? 30 : fps;
}

extern "C" bool mb_framegen_present(DkQueue queue, DkSwapchain swapchain,
                                    const DkImage *images, const DkImageView *slots,
                                    int slotCount, int sourceSlot, int baseSwapInterval)
{
    int mode = mb_framegen_get_mode();
    bool restoreInterval = false;
    if (mode != appliedMode) {
        if (fg.submitted) dkQueueWaitIdle(queue);
        bool wasAvailable = available.load(std::memory_order_relaxed);
        releasePresentation();
        appliedMode = mode;
        if (mode != MB_FRAMEGEN_OFF && !initPresentation(renderDevice, renderWidth, renderHeight, mode)) {
            releasePresentation();
            selectedMode.store(MB_FRAMEGEN_OFF, std::memory_order_relaxed);
            appliedMode = MB_FRAMEGEN_OFF;
            restoreInterval = wasAvailable;
            static char message[] = "[framegen] could not initialize selected mode; using native presentation\n";
            debugPrintf(message);
        } else if (mode == MB_FRAMEGEN_OFF && wasAvailable) {
            restoreInterval = true;
        }
    }
    if (!available.load(std::memory_order_relaxed)) {
        if (restoreInterval)
            dkSwapchainSetSwapInterval(swapchain, (uint32_t)(baseSwapInterval > 0 ? baseSwapInterval : 0));
        return false;
    }
    if (!focused.load(std::memory_order_relaxed) || !enabledByLimit.load(std::memory_order_relaxed)) {
        resetHistory();
        dkSwapchainSetSwapInterval(swapchain, (uint32_t)(baseSwapInterval > 0 ? baseSwapInterval : 0));
        return false;
    }

    const uint64_t tick = armGetSystemTick();
    if (resetRequested.exchange(false, std::memory_order_relaxed) ||
        (fg.lastSourceTick && armTicksToNs(tick - fg.lastSourceTick) > MaxSourceGapNs))
        resetHistory();
    fg.lastSourceTick = tick;

    if (fg.submitted) {
        // The pipeline's descriptors, uniforms and command memory have one owner.
        if (dkFenceWait(&fg.finished, 5000000000LL) != DkResult_Success) {
            dkQueueWaitIdle(queue);
            releasePresentation();
            selectedMode.store(MB_FRAMEGEN_OFF, std::memory_order_relaxed);
            appliedMode = MB_FRAMEGEN_OFF;
            dkSwapchainSetSwapInterval(swapchain, (uint32_t)(baseSwapInterval > 0 ? baseSwapInterval : 0));
            static char message[] = "[framegen] output fence timed out, released resources and returned to native presentation\n";
            debugPrintf(message);
            return false;
        }
        if (fg.computeSubmitted && sd2_config.log) {
            const FgTimingsUs timing = fg.pipeline.readLastTimings();
            fg.gpuUs += timing.total_gpu_us;
            fg.gpuSamples++;
            if (timing.scene_cut_mean_q8 > 71) fg.sceneCuts++;
        }
    }

    unsigned image = fg.nextImage;
    if (sourceSlot < 0 || sourceSlot >= slotCount)
        return false;
    DkImageView current;
    dkImageViewDefaults(&current, &fg.history[image]);
    startCommands(0);
    syncImages();
    copyImage(slots[sourceSlot], current);

    // Unity can change the native window interval when it requests new geometry.
    // Each generated/real pair needs consecutive display refreshes.
    dkSwapchainSetSwapInterval(swapchain, 1);
    bool interpolate = fg.historyValid;
    if (interpolate) {
        // Write Pass 5 directly into sourceSlot, present it, and only THEN
        // acquire realSlot (deko3d forbids two simultaneously acquired slots).
        FgRunParams params;
        params.frameA = &fg.history[image ^ 1u];
        params.frameB = &fg.history[image];
        params.frameOut = &images[sourceSlot];
        params.hudStrength = 1.5f;
        params.preserveBrightEdges = true;
        params.recordTimestamps = (sd2_config.log != 0);
        fg.pipeline.record(fg.cmd, params);
        syncImages();
        submit(queue);
        dkQueuePresentImage(queue, swapchain, sourceSlot);
        fg.generatedFrames++;

        int realSlot = dkQueueAcquireImage(queue, swapchain);
        if (realSlot >= 0 && realSlot < slotCount) {
            // Use the second half of fg.commands so we never overwrite the
            // first command list while the GPU is still executing it.
            startCommands(1);
            copyImage(current, slots[realSlot]);
            syncImages();
            submit(queue);
            dkQueueSignalFence(queue, &fg.finished, true);
            dkQueuePresentImage(queue, swapchain, realSlot);
        } else {
            static char badSlotMsg[] = "[framegen] invalid swapchain slot returned by dkQueueAcquireImage\n";
            debugPrintf(badSlotMsg);
            dkQueueSignalFence(queue, &fg.finished, true);
        }
    } else {
        submit(queue);
        dkQueueSignalFence(queue, &fg.finished, true);
        dkQueuePresentImage(queue, swapchain, sourceSlot);
    }

    fg.submitted = true;
    fg.computeSubmitted = interpolate;
    fg.historyValid = true;
    fg.nextImage ^= 1u;
    fg.realFrames++;
    if (sd2_config.log)
        recordStats(tick);
    return true;
}
