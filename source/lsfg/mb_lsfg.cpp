// Copyright 2026 StevensND / nfsmw-nx contributors, PalindromicBreadLoaf, Bánh Mì
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runtime Deko3D integration for real Lossless Scaling Frame Generation (lsfg-deko3d)
// with on-Switch Lossless.dll -> Cache/Deko3D/{Performance,Quality} compilation on an
// 8 MB-stack worker thread and an asynchronous PresentWorker thread.
#include "mb_lsfg.h"

#include "lsfg_order.h"

#include <deko3d.h>
#include <lsfg/backend/binding.hpp>
#include <lsfg/backend/cache_load.hpp>
#include <lsfg/backend/layout.hpp>
#include <lsfg/backend/schedule.hpp>
#include <lsfg/common/cache_format.hpp>
#include <lsfg/common/cache_store.hpp>
#include <lsfg/common/dksh.hpp>
#include <lsfg/common/error.hpp>
#include <lsfg/common/image_graph.hpp>
#include <lsfg/common/prepare.hpp>
#include <switch.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <vector>

extern "C" {
#include "../mb_overlay.h"
#include "../sd2_config.h"
int  debugPrintf(const char *fmt, ...);
void debug_log_flush(void);
}

namespace {

namespace backend = ::lsfg::backend;
namespace graph   = ::lsfg::graph;
namespace order   = ::renut::gpu::lsfg_order;

constexpr uint32_t kDescSize     = sizeof(DkImageDescriptor);
constexpr uint32_t kSlots        = 2;
constexpr uint32_t kCmdMemBytes  = 256u * 1024u;
constexpr uint32_t kPresCmdBytes = 64u * 1024u;
constexpr uint64_t kMemoryBudget = 128ull * 1024ull * 1024ull;
constexpr uint32_t kMaxScratch   = 65536u;
constexpr size_t   kCompileStack = 8u * 1024u * 1024u;
constexpr size_t   kPresentStack = 64u * 1024u;

static_assert(sizeof(DkImageDescriptor) == sizeof(DkSamplerDescriptor));
static_assert(backend::uniform_buffer_stride % DK_UNIFORM_BUF_ALIGNMENT == 0);
static_assert(backend::max_texture_slots <= DK_NUM_TEXTURE_BINDINGS);
static_assert(backend::max_storage_slots <= DK_NUM_IMAGE_BINDINGS);

uint64_t now_ns() {
  return armTicksToNs(armGetSystemTick());
}

bool file_exists(const std::string &path) {
  struct stat st;
  return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool read_file_bytes(const std::string &path, std::vector<uint8_t> &out) {
  out.clear();
  FILE *f = std::fopen(path.c_str(), "rb");
  if (!f) return false;
  std::fseek(f, 0, SEEK_END);
  const long sz = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  if (sz <= 0) {
    std::fclose(f);
    return false;
  }
  out.resize(static_cast<size_t>(sz));
  const size_t got = std::fread(out.data(), 1, out.size(), f);
  std::fclose(f);
  return got == out.size();
}

DkImageFormat format_of(graph::Format format) {
  switch (format) {
  case graph::Format::rgba8:   return DkImageFormat_RGBA8_Unorm;
  case graph::Format::r8:      return DkImageFormat_R8_Unorm;
  case graph::Format::rgba16f: return DkImageFormat_RGBA16_Float;
  }
  return DkImageFormat_None;
}

void describe_sampler(uint32_t index, DkSampler *sampler) {
  dkSamplerDefaults(sampler);
  sampler->minFilter = DkFilter_Linear;
  sampler->magFilter = DkFilter_Linear;
  sampler->mipFilter = DkMipFilter_Linear;
  const bool edge = (index == uint32_t(graph::Sampler::edge) ||
                     index == backend::introduced_sampler);
  for (DkWrapMode &mode : sampler->wrapMode)
    mode = edge ? DkWrapMode_ClampToEdge : DkWrapMode_ClampToBorder;
  if (index == uint32_t(graph::Sampler::border_white))
    for (auto &ch : sampler->borderColor) ch.value_f = 1.0f;
}

struct MemBlock {
  DkMemBlock block = nullptr;
  void      *cpu_ptr = nullptr;
  DkGpuAddr  gpu_addr = 0;

  MemBlock() = default;
  ~MemBlock() {
    if (block) dkMemBlockDestroy(block);
  }
  MemBlock(const MemBlock &) = delete;
  MemBlock &operator=(const MemBlock &) = delete;

  bool init(DkDevice dev, uint32_t size, uint32_t flags) {
    const uint32_t aligned = (size + DK_MEMBLOCK_ALIGNMENT - 1u) & ~(DK_MEMBLOCK_ALIGNMENT - 1u);
    DkMemBlockMaker m;
    dkMemBlockMakerDefaults(&m, dev, aligned);
    m.flags = flags;
    block = dkMemBlockCreate(&m);
    if (!block) return false;
    if (flags & (DkMemBlockFlags_CpuUncached | DkMemBlockFlags_CpuCached))
      cpu_ptr = dkMemBlockGetCpuAddr(block);
    gpu_addr = dkMemBlockGetGpuAddr(block);
    return true;
  }
};

struct OwnImage {
  MemBlock    mem;
  DkImage     image{};
  DkImageView view{};

  bool init(DkDevice dev, uint32_t w, uint32_t h, uint32_t flags) {
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, dev);
    lm.type = DkImageType_2D;
    lm.flags = flags;
    lm.format = DkImageFormat_RGBA8_Unorm;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    lm.dimensions[2] = 1;
    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &lm);
    if (!mem.init(dev, static_cast<uint32_t>(dkImageLayoutGetSize(&layout)),
                  DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit))
      return false;
    dkImageInitialize(&image, &layout, mem.block, 0);
    dkImageViewDefaults(&view, &image);
    return true;
  }
};

// --- LSFG Deko3D compute generator -------------------------------------------
class Generator {
 public:
  bool init(DkDevice dev, const std::string &cache_dir,
            uint32_t width, uint32_t height, bool performance, uint32_t flow_div) {
    device_ = dev;
    w_ = width;
    h_ = height;
    config_.performance = performance;
    config_.generated_frames = 1;
    config_.flow_numerator = 1;
    config_.flow_denominator = (flow_div >= 3) ? 4u : (flow_div >= 2 ? 2u : 1u);

    if (const auto rc = ::lsfg::cache::read(cache_dir, cache_); !::lsfg::succeeded(rc)) {
      debugPrintf("[lsfg] cache read failed (%s): %s\n",
                  std::string(::lsfg::error_name(rc)).c_str(), cache_dir.c_str());
      return false;
    }
    if (const auto rc = graph::build(config_, cache_.graph); !::lsfg::succeeded(rc)) {
      debugPrintf("[lsfg] graph build failed (%s)\n", std::string(::lsfg::error_name(rc)).c_str());
      return false;
    }
    ::lsfg::cache::describe(cache_.header, cache_.graph);
    {
      std::vector<::lsfg::cache::PassEntry> passes;
      std::vector<::lsfg::cache::SlotEntry> slots;
      for (const auto &pass : cache_.passes) {
        auto e = pass.entry;
        e.slot_first = static_cast<uint32_t>(slots.size());
        passes.push_back(e);
        slots.insert(slots.end(), pass.slots.begin(), pass.slots.end());
      }
      if (const auto rc = ::lsfg::cache::validate(cache_.header, passes, slots, cache_.graph);
          !::lsfg::succeeded(rc)) {
        debugPrintf("[lsfg] cache validate failed (%s)\n", std::string(::lsfg::error_name(rc)).c_str());
        return false;
      }
    }
    if (const auto rc = backend::schedule(cache_.graph, schedule_); !::lsfg::succeeded(rc) ||
        schedule_.cycle == 0 || (schedule_.cycle % graph::history_image_count) != 0) {
      debugPrintf("[lsfg] schedule failed (cycle=%u)\n", schedule_.cycle);
      return false;
    }

    // Load DKSH shaders into one code MemBlock
    {
      std::vector<uint32_t> offsets;
      backend::Arena arena;
      max_scratch_ = 0;
      for (const auto &pass : cache_.passes) {
        ::lsfg::dksh::FileHeader hdr{};
        std::memcpy(&hdr, pass.dksh.data(), sizeof(hdr));
        ::lsfg::dksh::ComputeProgram prog{};
        if (const auto rc = ::lsfg::dksh::validate(pass.dksh, prog); !::lsfg::succeeded(rc)) {
          debugPrintf("[lsfg] dksh validate failed\n");
          return false;
        }
        max_scratch_ = std::max(max_scratch_, prog.per_warp_scratch_bytes);
        offsets.push_back(arena.place(hdr.code_size, DK_SHADER_CODE_ALIGNMENT));
      }
      (void)arena.place(DK_SHADER_CODE_UNUSABLE_SIZE, 1);
      if (max_scratch_ > kMaxScratch) {
        debugPrintf("[lsfg] shader scratch %u > queue max %u\n", max_scratch_, kMaxScratch);
        return false;
      }
      if (arena.overflowed() ||
          !code_.init(dev, static_cast<uint32_t>(arena.block_size()),
                      DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code)) {
        debugPrintf("[lsfg] code MemBlock alloc failed\n");
        return false;
      }
      auto *bytes = static_cast<uint8_t *>(code_.cpu_ptr);
      shaders_.assign(cache_.passes.size(), DkShader{});
      for (size_t i = 0; i < cache_.passes.size(); ++i) {
        const auto &pass = cache_.passes[i];
        ::lsfg::dksh::FileHeader hdr{};
        std::memcpy(&hdr, pass.dksh.data(), sizeof(hdr));
        std::memcpy(bytes + offsets[i], pass.dksh.data() + hdr.control_size, hdr.code_size);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, code_.block, offsets[i]);
        maker.control = pass.dksh.data();
        dkShaderInitialize(&shaders_[i], &maker);
        if (!dkShaderIsValid(&shaders_[i])) {
          debugPrintf("[lsfg] dkShaderInitialize failed at pass %zu\n", i);
          return false;
        }
      }
    }

    // Plan and descriptor layout
    const backend::Request req{
        .config = config_,
        .precision = ::lsfg::cache::Precision::high,
        .output = {w_, h_},
        .memory_budget_bytes = kMemoryBudget,
    };
    backend::Rejection why{};
    if (!backend::accept(cache_, req, plan_, why)) {
      debugPrintf("[lsfg] accept failed at %ux%u: %.*s\n", w_, h_,
                  static_cast<int>(why.reason.size()), why.reason.data());
      return false;
    }
    if (const auto rc = backend::describe(cache_.graph, layout_); !::lsfg::succeeded(rc)) {
      debugPrintf("[lsfg] descriptor layout failed\n");
      return false;
    }
    for (uint32_t d = 0; d < cache_.graph.dispatches.size(); ++d) {
      for (uint32_t p = 0; p < cache_.graph.dispatches[d].variant_count; ++p) {
        backend::DispatchBinding b;
        if (const auto rc = backend::bind(cache_, plan_, layout_, d, p, b); !::lsfg::succeeded(rc)) {
          debugPrintf("[lsfg] bind check failed at dispatch %u phase %u (%s)\n",
                      d, p, std::string(::lsfg::error_name(rc)).c_str());
          return false;
        }
      }
    }

    // Allocate history[2] (direct Unity render targets) + disp_gen[2] (direct generate outputs)
    for (uint32_t i = 0; i < kSlots; ++i) {
      if (!history_[i].init(dev, w_, h_,
                            DkImageFlags_UsageRender | DkImageFlags_UsageLoadStore | DkImageFlags_Usage2DEngine) ||
          !disp_gen_[i].init(dev, w_, h_,
                             DkImageFlags_UsageLoadStore | DkImageFlags_Usage2DEngine)) {
        debugPrintf("[lsfg] failed to allocate history/output image %u\n", i);
        return false;
      }
    }

    // Allocate internal pyramid images in one zero-filled block
    const size_t count = plan_.images.size();
    std::vector<DkImageLayout> layouts(count);
    std::vector<uint32_t> offsets(count, 0);
    std::vector<bool> owned(count, false);
    images_.assign(count, DkImage{});
    chain_.assign(count, nullptr);
    backend::Arena arena;
    uint32_t gen_idx = 0;
    for (uint32_t i = 0; i < count; ++i) {
      const auto &im = plan_.images[i];
      if (im.role == graph::ImageRole::history) {
        if (i >= graph::history_image_count) return false;
        chain_[i] = &history_[i].image;
        continue;
      }
      if (im.role == graph::ImageRole::generated) {
        if (gen_idx != 0) return false;
        chain_[i] = &disp_gen_[0].image;
        ++gen_idx;
        continue;
      }
      DkImageLayoutMaker m;
      dkImageLayoutMakerDefaults(&m, dev);
      m.flags = DkImageFlags_UsageLoadStore | (im.extent.height <= 8 ? DkImageFlags_CustomTileSize : 0u);
      m.tileSize = DkTileSize_OneGob;
      m.format = format_of(im.format);
      m.dimensions[0] = im.extent.width;
      m.dimensions[1] = im.extent.height;
      dkImageLayoutInitialize(&layouts[i], &m);
      offsets[i] = arena.place(static_cast<uint32_t>(dkImageLayoutGetSize(&layouts[i])),
                               dkImageLayoutGetAlignment(&layouts[i]));
      owned[i] = true;
    }
    if (gen_idx != 1 || arena.overflowed() ||
        !image_mem_.init(dev, static_cast<uint32_t>(arena.block_size()),
                         DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image | DkMemBlockFlags_ZeroFillInit)) {
      debugPrintf("[lsfg] pyramid image pool alloc failed\n");
      return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (owned[i]) {
        dkImageInitialize(&images_[i], &layouts[i], image_mem_.block, offsets[i]);
        chain_[i] = &images_[i];
      }
    }

    // Descriptor tables (+ kSlots direct-out storage descriptors)
    image_descs_ = layout_.image_descriptors;
    if (!image_set_.init(dev, (image_descs_ + kSlots) * kDescSize,
                         DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached) ||
        !sampler_set_.init(dev, backend::sampler_descriptor_count * kDescSize,
                           DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
      debugPrintf("[lsfg] descriptor set alloc failed\n");
      return false;
    }
    auto *table = static_cast<uint8_t *>(image_set_.cpu_ptr);
    std::memset(table, 0, size_t(image_descs_ + kSlots) * kDescSize);
    for (uint32_t i = 0; i < layout_.images.size(); ++i) {
      const auto &e = layout_.images[i];
      if (!chain_[i]) continue;
      DkImageView v;
      dkImageViewDefaults(&v, chain_[i]);
      if (e.sampled != backend::no_descriptor)
        dkImageDescriptorInitialize(
            reinterpret_cast<DkImageDescriptor *>(table + e.sampled * kDescSize), &v, false, false);
      if (e.storage != backend::no_descriptor)
        dkImageDescriptorInitialize(
            reinterpret_cast<DkImageDescriptor *>(table + e.storage * kDescSize), &v, true, false);
    }
    for (uint32_t k = 0; k < kSlots; ++k) {
      dkImageDescriptorInitialize(
          reinterpret_cast<DkImageDescriptor *>(table + (image_descs_ + k) * kDescSize),
          &disp_gen_[k].view, true, false);
    }
    auto *samps = static_cast<uint8_t *>(sampler_set_.cpu_ptr);
    for (uint32_t i = 0; i < backend::sampler_descriptor_count; ++i) {
      DkSampler s;
      describe_sampler(i, &s);
      dkSamplerDescriptorInitialize(
          reinterpret_cast<DkSamplerDescriptor *>(samps + i * kDescSize), &s);
    }

    // Constant buffers
    if (plan_.uniform_buffers) {
      if (!uniforms_.init(dev, plan_.uniform_buffers * backend::uniform_buffer_stride,
                          DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
        return false;
      auto *u = static_cast<uint8_t *>(uniforms_.cpu_ptr);
      for (uint32_t i = 0; i < plan_.uniform_buffers; ++i) {
        const graph::ConstantBuffer cb = graph::constant_buffer(i, config_);
        std::memcpy(u + i * backend::uniform_buffer_stride, &cb, sizeof(cb));
      }
    }

    // Command buffer pool for LSFG compute submissions
    if (!cmd_mem_.init(dev, kSlots * kCmdMemBytes,
                       DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached))
      return false;
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, dev);
    cmd_ = dkCmdBufCreate(&cm);
    if (!cmd_) return false;

    // Precompute wave schedules for every phase
    hazards_.assign(cache_.graph.images.size(), 0);
    hazard_images_.reserve(cache_.graph.images.size());
    uint32_t waits_plain = 0, waits_waves = 0;
    waves_.assign(schedule_.cycle, {});
    for (uint32_t p = 0; p < schedule_.cycle; ++p) {
      std::vector<order::Step> plain;
      if (!order::Waves(cache_.graph, p, waves_[p]) ||
          !order::SameResult(cache_.graph, p, waves_[p]) ||
          !order::GraphOrder(cache_.graph, p, plain) ||
          order::Waits(waves_[p]) > order::Waits(plain)) {
        waves_.clear();
        break;
      }
      waits_plain = std::max(waits_plain, order::Waits(plain));
      waits_waves = std::max(waits_waves, order::Waits(waves_[p]));
    }

    debugPrintf("[lsfg] ready %ux%u %s flow 1/%u x2: %zu passes, %zu dispatches, cycle %u, warmup %u, %.1f MiB own, scratch %u, waits %u->%u\n",
                w_, h_, performance ? "performance" : "quality", config_.flow_denominator,
                cache_.passes.size(), cache_.graph.dispatches.size(), schedule_.cycle,
                schedule_.warmup_frames, double(arena.used()) / 1048576.0, max_scratch_,
                waits_plain, waves_.empty() ? waits_plain : waits_waves);
    debug_log_flush();
    return true;
  }

  ~Generator() {
    if (cmd_) dkCmdBufDestroy(cmd_);
  }

  uint32_t input_index() const { return phase_ % graph::history_image_count; }
  const OwnImage &history(uint32_t k) const { return history_[k % kSlots]; }
  const OwnImage &generated(uint32_t k) const { return disp_gen_[k % kSlots]; }
  void reset() { frames_since_reset_ = 0; }
  bool ready() const { return frames_since_reset_ > schedule_.warmup_frames; }

  bool record_and_submit(DkQueue queue, uint32_t slot, DkFence *ready_fence, DkFence *frame_fence) {
    dkCmdBufClear(cmd_);
    dkCmdBufAddMemory(cmd_, cmd_mem_.block, slot * kCmdMemBytes, kCmdMemBytes);
    dkCmdBufBindImageDescriptorSet(cmd_, image_set_.gpu_addr, image_descs_ + kSlots);
    dkCmdBufBindSamplerDescriptorSet(cmd_, sampler_set_.gpu_addr, backend::sampler_descriptor_count);
    dkCmdBufBarrier(cmd_, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);

    for (const uint32_t img : hazard_images_) hazards_[img] = 0;
    hazard_images_.clear();

    const int direct = static_cast<int>(slot);
    if (!waves_.empty() && phase_ < waves_.size() &&
        waves_[phase_].size() == cache_.graph.dispatches.size()) {
      for (const order::Step &step : waves_[phase_]) {
        if (step.wait)
          dkCmdBufBarrier(cmd_, DkBarrier_Primitives,
                          step.invalidate ? uint32_t(DkInvalidateFlags_Image) : 0u);
        backend::DispatchBinding binding;
        if (!::lsfg::succeeded(backend::bind(cache_, plan_, layout_, step.dispatch, phase_, binding)))
          return false;
        emit(cmd_, binding, direct);
      }
    } else {
      for (uint32_t d = 0; d < cache_.graph.dispatches.size(); ++d) {
        record_plain(cmd_, d, direct);
      }
    }

    dkCmdBufBarrier(cmd_, DkBarrier_Full, DkInvalidateFlags_Image | DkInvalidateFlags_Descriptors);
    const DkCmdList list = dkCmdBufFinishList(cmd_);
    dkQueueSubmitCommands(queue, list);
    dkQueueSignalFence(queue, ready_fence, true);
    if (frame_fence) dkQueueSignalFence(queue, frame_fence, true);
    dkQueueFlush(queue);

    phase_ = (phase_ + 1u) % schedule_.cycle;
    ++frames_since_reset_;
    return true;
  }

 private:
  void record_plain(DkCmdBuf cmd, uint32_t dispatch, int direct) {
    backend::DispatchBinding b;
    if (!::lsfg::succeeded(backend::bind(cache_, plan_, layout_, dispatch, phase_, b))) return;
    bool wait = false;
    uint32_t inv = 0;
    for (uint32_t i = 0; i < b.texture_count; ++i)
      if (hazards_[b.textures[i].image] & 2u) { wait = true; inv |= DkInvalidateFlags_Image; }
    for (uint32_t i = 0; i < b.storage_count; ++i)
      if (hazards_[b.storages[i].image] != 0) wait = true;
    if (wait) {
      dkCmdBufBarrier(cmd, DkBarrier_Primitives, inv);
      for (uint32_t img : hazard_images_) hazards_[img] = 0;
      hazard_images_.clear();
    }
    for (uint32_t i = 0; i < b.texture_count; ++i) {
      const uint32_t img = b.textures[i].image;
      if (!hazards_[img]) hazard_images_.push_back(img);
      hazards_[img] |= 1u;
    }
    for (uint32_t i = 0; i < b.storage_count; ++i) {
      const uint32_t img = b.storages[i].image;
      if (!hazards_[img]) hazard_images_.push_back(img);
      hazards_[img] |= 2u;
    }
    emit(cmd, b, direct);
  }

  void emit(DkCmdBuf cmd, const backend::DispatchBinding &b, int direct) {
    const DkShader *sh = &shaders_[b.pass];
    dkCmdBufBindShaders(cmd, DkStageFlag_Compute, &sh, 1);
    std::array<DkResHandle, backend::max_texture_slots> texs{};
    uint32_t ntex = 0;
    for (uint32_t i = 0; i < b.texture_count; ++i) {
      const auto &t = b.textures[i];
      texs[t.slot] = dkMakeTextureHandle(t.descriptor, t.sampler);
      ntex = std::max(ntex, t.slot + 1u);
    }
    if (ntex) dkCmdBufBindTextures(cmd, DkStage_Compute, 0, texs.data(), ntex);
    std::array<DkResHandle, backend::max_storage_slots> imgs{};
    uint32_t nimg = 0;
    for (uint32_t i = 0; i < b.storage_count; ++i) {
      const auto &s = b.storages[i];
      const bool out = (direct >= 0 && s.image == graph::history_image_count);
      imgs[s.slot] = dkMakeImageHandle(out ? image_descs_ + uint32_t(direct) : s.descriptor);
      nimg = std::max(nimg, s.slot + 1u);
    }
    if (nimg) dkCmdBufBindImages(cmd, DkStage_Compute, 0, imgs.data(), nimg);
    if (b.uniform_slot != backend::no_slot) {
      dkCmdBufBindUniformBuffer(cmd, DkStage_Compute, b.uniform_slot,
                                uniforms_.gpu_addr + b.uniform_buffer * backend::uniform_buffer_stride,
                                backend::uniform_buffer_stride);
    }
    dkCmdBufDispatchCompute(cmd, b.groups_x, b.groups_y, 1);
  }

  DkDevice device_ = nullptr;
  uint32_t w_ = 0, h_ = 0;
  graph::Config config_{};
  ::lsfg::cache::Loaded cache_{};
  backend::Schedule schedule_{};
  backend::Plan plan_{};
  backend::DescriptorLayout layout_{};
  MemBlock code_, image_mem_, image_set_, sampler_set_, uniforms_, cmd_mem_;
  DkCmdBuf cmd_ = nullptr;
  std::vector<DkShader> shaders_;
  std::vector<DkImage> images_;
  std::vector<const DkImage *> chain_;
  std::array<OwnImage, kSlots> history_;
  std::array<OwnImage, kSlots> disp_gen_;
  std::vector<uint8_t> hazards_;
  std::vector<uint32_t> hazard_images_;
  std::vector<std::vector<order::Step>> waves_;
  uint32_t image_descs_ = 0;
  uint32_t phase_ = 0;
  uint32_t frames_since_reset_ = 0;
  uint32_t max_scratch_ = 0;
};

// --- Global state ------------------------------------------------------------
struct PresentJob {
  uint32_t slot = 0;
  bool     emit_gen = false;
  int      mode = 0;
};

struct State {
  std::string game_root;
  std::string dll_path;
  std::string cache_dir;
  std::string write_cache_dir;

  DkDevice device = nullptr;
  DkSwapchain swapchain = nullptr;
  const DkImage *sc_images = nullptr;
  const DkImageView *sc_views = nullptr;
  int sc_count = 0;
  int width = 0;
  int height = 0;

  std::atomic<int> mode{0};
  std::atomic<int> status{MB_LSFG_STATUS_NOT_INSTALLED};
  std::atomic<int> compile_done{0};
  std::atomic<int> compile_total{25};
  std::atomic<bool> frame_active{false};
  std::atomic<bool> compile_started{false};
  std::atomic<bool> compile_running{false};
  bool compile_thread_created = false;
  Thread compile_thread{};

  std::unique_ptr<Generator> gen;
  uint32_t active_slot = 0;
  bool is_draining_needed = false;

  // Async PresentWorker
  DkQueue present_queue = nullptr;
  DkCmdBuf present_cmd = nullptr;
  MemBlock present_cmd_mem;
  DkFence ready[kSlots]{};
  DkFence done[kSlots]{};
  bool done_used[kSlots]{false, false};
  bool busy[kSlots]{false, false};
  uint32_t interval_now = 1;
  std::deque<PresentJob> jobs;
  Mutex mutex{};
  CondVar cv{};
  bool sync_init = false;
  bool worker_started = false;
  bool worker_stop = false;
  Thread worker_thread{};
};

State g;

void init_sync() {
  if (!g.sync_init) {
    mutexInit(&g.mutex);
    condvarInit(&g.cv);
    g.sync_init = true;
  }
}

void refresh_paths() {
  const char *variant = sd2_config.lsfg_perf ? "Performance" : "Quality";
  std::string local_cache = g.game_root + "/lsfg/Cache/Deko3D/" + variant;
  std::string shared_cache = std::string("sdmc:/config/lsfg/Cache/Deko3D/") + variant;
  std::string local_dll = g.game_root + "/lsfg/Lossless.dll";
  std::string shared_dll = "sdmc:/config/lsfg/Lossless.dll";

  g.cache_dir.clear();
  if (file_exists(local_cache + "/manifest.bin")) {
    g.cache_dir = local_cache;
  } else if (file_exists(shared_cache + "/manifest.bin")) {
    g.cache_dir = shared_cache;
  }

  g.dll_path.clear();
  if (file_exists(local_dll)) {
    g.dll_path = local_dll;
    g.write_cache_dir = local_cache;
  } else if (file_exists(shared_dll)) {
    g.dll_path = shared_dll;
    g.write_cache_dir = shared_cache;
  } else {
    g.write_cache_dir = local_cache;
  }

  if (!g.cache_dir.empty()) {
    g.status.store(MB_LSFG_STATUS_READY, std::memory_order_release);
  } else if (!g.dll_path.empty()) {
    g.status.store(MB_LSFG_STATUS_READY_DLL, std::memory_order_release);
  } else {
    g.status.store(MB_LSFG_STATUS_NOT_INSTALLED, std::memory_order_release);
  }
}

void compile_worker(void *) {
  const uint64_t t0 = now_ns();
  debugPrintf("[lsfg] on-Switch compile start: %s -> %s\n",
              g.dll_path.c_str(), g.write_cache_dir.c_str());
  debug_log_flush();

  std::vector<uint8_t> dll_bytes;
  if (!read_file_bytes(g.dll_path, dll_bytes)) {
    debugPrintf("[lsfg] failed to read %s\n", g.dll_path.c_str());
    debug_log_flush();
    g.status.store(MB_LSFG_STATUS_ERROR, std::memory_order_release);
    g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }

  ::lsfg::prepare::Options opts{};
  opts.precision = ::lsfg::shaders::Precision::high;
  opts.graph.performance = (sd2_config.lsfg_perf != 0);
  opts.graph.hdr = false;
  opts.graph.generated_frames = 1;
  opts.graph.flow_numerator = 1;
  opts.graph.flow_denominator = (sd2_config.lsfg_flow >= 3) ? 4u : (sd2_config.lsfg_flow >= 2 ? 2u : 1u);
  opts.translation.glsl_version = 450;
  opts.translation.unformatted_storage_image_format = ::lsfg::spirv::ImageFormat::rgba8;

  g.compile_done.store(0, std::memory_order_relaxed);
  g.compile_total.store(opts.graph.performance ? 25 : 25, std::memory_order_relaxed);

  ::lsfg::prepare::Result res;
  const auto rc = ::lsfg::prepare::run(
      dll_bytes, opts, res,
      [](const ::lsfg::prepare::ModuleReport &rep) {
        const int d = g.compile_done.fetch_add(1, std::memory_order_relaxed) + 1;
        debugPrintf("[lsfg] compiled %d/%d %s (id=%u glsl=%zuB dksh=%zuB regs=%u scratch=%u)\n",
                    d, g.compile_total.load(std::memory_order_relaxed),
                    rep.name.c_str(), rep.resource_id, rep.glsl_bytes, rep.dksh_bytes,
                    rep.registers, rep.scratch_bytes);
      });

  if (!::lsfg::succeeded(rc)) {
    debugPrintf("[lsfg] prepare failed: %s\n", std::string(::lsfg::error_name(rc)).c_str());
    debug_log_flush();
    g.status.store(MB_LSFG_STATUS_ERROR, std::memory_order_release);
    g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }

  const auto wrc = ::lsfg::cache::write(g.write_cache_dir, res.contents);
  fsdevCommitDevice("sdmc");
  if (!::lsfg::succeeded(wrc)) {
    debugPrintf("[lsfg] cache write failed: %s (%s)\n",
                std::string(::lsfg::error_name(wrc)).c_str(), g.write_cache_dir.c_str());
    debug_log_flush();
    g.status.store(MB_LSFG_STATUS_ERROR, std::memory_order_release);
    g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }

  g.cache_dir = g.write_cache_dir;
  const double sec = double(now_ns() - t0) / 1e9;
  debugPrintf("[lsfg] compile OK in %.2f s: %zu modules written to %s\n",
              sec, res.modules.size(), g.cache_dir.c_str());
  debug_log_flush();
  g.status.store(MB_LSFG_STATUS_READY, std::memory_order_release);
  g.compile_running.store(false, std::memory_order_release);
}

void maybe_start_compile() {
  if (g.status.load(std::memory_order_acquire) != MB_LSFG_STATUS_READY_DLL) return;
  bool expected = false;
  if (!g.compile_started.compare_exchange_strong(expected, true)) return;

  g.status.store(MB_LSFG_STATUS_COMPILING, std::memory_order_release);
  g.compile_running.store(true, std::memory_order_release);
  const Result rc = threadCreate(&g.compile_thread, compile_worker, nullptr, nullptr,
                                 kCompileStack, 0x3B, -2);
  if (R_FAILED(rc)) {
    debugPrintf("[lsfg] threadCreate(compile 8MB) failed: 0x%x\n", rc);
    g.status.store(MB_LSFG_STATUS_ERROR, std::memory_order_release);
    g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
    g.compile_running.store(false, std::memory_order_release);
    return;
  }
  g.compile_thread_created = true;
  threadStart(&g.compile_thread);
}

void present_worker(void *) {
  for (;;) {
    PresentJob job{};
    mutexLock(&g.mutex);
    while (g.jobs.empty() && !g.worker_stop) {
      condvarWait(&g.cv, &g.mutex);
    }
    if (g.jobs.empty() && g.worker_stop) {
      mutexUnlock(&g.mutex);
      break;
    }
    job = g.jobs.front();
    mutexUnlock(&g.mutex);

    const uint32_t k = job.slot;
    const uint32_t w = static_cast<uint32_t>(g.width);
    const uint32_t h = static_cast<uint32_t>(g.height);
    const DkImageRect rect{0, 0, 0, w, h, 1};

    dkQueueWaitFence(g.present_queue, &g.ready[k]);

    auto present_one = [&](const OwnImage &src, uint32_t sub) {
      const int target = dkQueueAcquireImage(g.present_queue, g.swapchain);
      dkCmdBufClear(g.present_cmd);
      dkCmdBufAddMemory(g.present_cmd, g.present_cmd_mem.block, (k * 2u + sub) * kPresCmdBytes, kPresCmdBytes);
      dkCmdBufBarrier(g.present_cmd, DkBarrier_Full, DkInvalidateFlags_Image);
      dkCmdBufCopyImage(g.present_cmd, &src.view, &rect, &g.sc_views[target], &rect, 0);
      mb_overlay_record_dk(g.present_cmd, &g.sc_views[target], g.width, g.height);
      dkCmdBufBarrier(g.present_cmd, DkBarrier_Full, DkInvalidateFlags_Image);
      const DkCmdList list = dkCmdBufFinishList(g.present_cmd);
      dkQueueSubmitCommands(g.present_queue, list);
      if (g.interval_now != 1u) {
        dkSwapchainSetSwapInterval(g.swapchain, 1u);
        g.interval_now = 1u;
      }
      dkQueuePresentImage(g.present_queue, g.swapchain, target);
      dkQueueFlush(g.present_queue);
    };

    if (job.emit_gen && g.gen) {
      present_one(g.gen->generated(k), 0u);
      const uint64_t step_ns =
          (job.mode == MB_LSFG_MODE_25_50) ? 20000000ull :
          (job.mode == MB_LSFG_MODE_20_40) ? 25000000ull : 0ull;
      if (step_ns > 2000000ull) {
        const uint64_t until = now_ns() + (step_ns - 2000000ull);
        while (now_ns() < until) {
          const uint64_t rem = until - now_ns();
          svcSleepThread(static_cast<int64_t>(std::min<uint64_t>(rem, 1000000ull)));
        }
      }
    }

    if (g.gen) {
      present_one(g.gen->history(k), 1u);
    }

    dkQueueSignalFence(g.present_queue, &g.done[k], true);
    dkQueueFlush(g.present_queue);

    mutexLock(&g.mutex);
    if (!g.jobs.empty()) g.jobs.pop_front();
    g.busy[k] = false;
    g.done_used[k] = true;
    condvarWakeAll(&g.cv);
    mutexUnlock(&g.mutex);
  }
}

bool ensure_present_worker() {
  if (g.worker_started) return true;
  init_sync();
  DkQueueMaker qm;
  dkQueueMakerDefaults(&qm, g.device);
  qm.flags = DkQueueFlags_Graphics;
  qm.commandMemorySize = DK_QUEUE_MIN_CMDMEM_SIZE;
  qm.flushThreshold = DK_QUEUE_MIN_CMDMEM_SIZE / 8;
  g.present_queue = dkQueueCreate(&qm);
  if (!g.present_queue) {
    debugPrintf("[lsfg] failed to create present_queue\n");
    return false;
  }
  DkCmdBufMaker cm;
  dkCmdBufMakerDefaults(&cm, g.device);
  g.present_cmd = dkCmdBufCreate(&cm);
  if (!g.present_cmd ||
      !g.present_cmd_mem.init(g.device, kSlots * 2u * kPresCmdBytes,
                              DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached)) {
    debugPrintf("[lsfg] failed to allocate present_cmd\n");
    return false;
  }
  g.worker_stop = false;
  const Result rc = threadCreate(&g.worker_thread, present_worker, nullptr, nullptr,
                                 kPresentStack, 0x2C, -2);
  if (R_FAILED(rc)) {
    debugPrintf("[lsfg] threadCreate(present) failed: 0x%x\n", rc);
    return false;
  }
  g.worker_started = true;
  threadStart(&g.worker_thread);
  return true;
}

}  // namespace

extern "C" {

void mb_lsfg_init(const char *game_root) {
  init_sync();
  g.game_root = game_root ? game_root : "sdmc:/switch/megabonk_nx";
  const int want = (sd2_config.lsfg >= 0 && sd2_config.lsfg < MB_LSFG_MODE_COUNT)
                       ? sd2_config.lsfg : MB_LSFG_MODE_OFF;
  g.mode.store(want, std::memory_order_release);
  refresh_paths();

  const int st = g.status.load(std::memory_order_acquire);
  const char *st_name =
      st == MB_LSFG_STATUS_READY     ? "ready" :
      st == MB_LSFG_STATUS_READY_DLL ? "ready_dll" :
      st == MB_LSFG_STATUS_COMPILING ? "compiling" :
      st == MB_LSFG_STATUS_ERROR     ? "error" : "not_installed";
  debugPrintf("[lsfg] init status=%s mode=%d perf=%d flow=1/%d cache=%s dll=%s\n",
              st_name, want, sd2_config.lsfg_perf, sd2_config.lsfg_flow,
              g.cache_dir.empty() ? "(none)" : g.cache_dir.c_str(),
              g.dll_path.empty() ? "(none)" : g.dll_path.c_str());
  debug_log_flush();

  if (want > 0 && st == MB_LSFG_STATUS_READY_DLL) {
    maybe_start_compile();
  }
}

void mb_lsfg_configure(void *dk_device, int width, int height,
                       const void *sc_images, const void *sc_views, int sc_count) {
  g.device = static_cast<DkDevice>(dk_device);
  g.width = width;
  g.height = height;
  g.sc_images = static_cast<const DkImage *>(sc_images);
  g.sc_views = static_cast<const DkImageView *>(sc_views);
  g.sc_count = sc_count;
}

int mb_lsfg_get_mode(void) {
  return g.mode.load(std::memory_order_acquire);
}

void mb_lsfg_set_mode(int mode) {
  if (mode < 0 || mode >= MB_LSFG_MODE_COUNT) mode = MB_LSFG_MODE_OFF;
  const int st = g.status.load(std::memory_order_acquire);
  if (mode > 0 && st == MB_LSFG_STATUS_NOT_INSTALLED) {
    debugPrintf("[lsfg] cannot enable: put Lossless.dll in %s/lsfg/\n", g.game_root.c_str());
    g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
    return;
  }
  if (mode > 0 && st == MB_LSFG_STATUS_ERROR) {
    g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
    return;
  }
  g.mode.store(mode, std::memory_order_release);
  if (mode > 0 && st == MB_LSFG_STATUS_READY_DLL) {
    maybe_start_compile();
  }
}

int mb_lsfg_is_active(void) {
  return (g.mode.load(std::memory_order_acquire) > 0 &&
          g.gen != nullptr &&
          g.status.load(std::memory_order_acquire) == MB_LSFG_STATUS_READY) ? 1 : 0;
}

int mb_lsfg_frame_active(void) {
  return g.frame_active.load(std::memory_order_relaxed) ? 1 : 0;
}

int mb_lsfg_frame_limit(int base_limit) {
  if (!mb_lsfg_is_active()) return base_limit;
  const int m = g.mode.load(std::memory_order_relaxed);
  const int cap =
      (m == MB_LSFG_MODE_30_60) ? 30 :
      (m == MB_LSFG_MODE_25_50) ? 25 :
      (m == MB_LSFG_MODE_20_40) ? 20 : base_limit;
  return (base_limit > 0 && base_limit < cap) ? base_limit : cap;
}

MbLsfgStatus mb_lsfg_get_status(int *out_done, int *out_total) {
  if (out_done)  *out_done  = g.compile_done.load(std::memory_order_relaxed);
  if (out_total) *out_total = g.compile_total.load(std::memory_order_relaxed);
  return static_cast<MbLsfgStatus>(g.status.load(std::memory_order_acquire));
}

void mb_lsfg_format_label(char *buf, size_t cap) {
  if (!buf || cap == 0) return;
  const MbLsfgStatus st = static_cast<MbLsfgStatus>(g.status.load(std::memory_order_acquire));
  if (st == MB_LSFG_STATUS_NOT_INSTALLED) {
    std::snprintf(buf, cap, "Not installed (put Lossless.dll in lsfg/)");
    return;
  }
  if (st == MB_LSFG_STATUS_COMPILING) {
    std::snprintf(buf, cap, "Compiling... (%d/%d)",
                  g.compile_done.load(std::memory_order_relaxed),
                  g.compile_total.load(std::memory_order_relaxed));
    return;
  }
  if (st == MB_LSFG_STATUS_ERROR) {
    std::snprintf(buf, cap, "Compile error (check logs)");
    return;
  }
  switch (g.mode.load(std::memory_order_acquire)) {
  case MB_LSFG_MODE_30_60: std::snprintf(buf, cap, "30 -> 60"); break;
  case MB_LSFG_MODE_25_50: std::snprintf(buf, cap, "25 -> 50"); break;
  case MB_LSFG_MODE_20_40: std::snprintf(buf, cap, "20 -> 40"); break;
  default:                 std::snprintf(buf, cap, "Off"); break;
  }
}

void mb_lsfg_drain(void *dk_swapchain, uint32_t base_swap_interval) {
  DkSwapchain sc = static_cast<DkSwapchain>(dk_swapchain);
  if (g.worker_started) {
    mutexLock(&g.mutex);
    while (!g.jobs.empty() || g.busy[0] || g.busy[1]) {
      condvarWait(&g.cv, &g.mutex);
    }
    mutexUnlock(&g.mutex);
    if (g.present_queue) dkQueueWaitIdle(g.present_queue);
  }
  if (sc && g.interval_now != base_swap_interval) {
    dkSwapchainSetSwapInterval(sc, base_swap_interval);
    g.interval_now = base_swap_interval;
  }
  if (g.gen) g.gen->reset();
  g.is_draining_needed = false;
  g.frame_active.store(false, std::memory_order_relaxed);
}

const void *mb_lsfg_begin_frame(void *dk_queue, void *dk_swapchain, uint32_t base_swap_interval) {
  (void)dk_queue;
  g.swapchain = static_cast<DkSwapchain>(dk_swapchain);

  const int mode = g.mode.load(std::memory_order_acquire);
  const int st = g.status.load(std::memory_order_acquire);
  if (mode <= 0 || st != MB_LSFG_STATUS_READY || !g.device || !g.swapchain ||
      g.width <= 0 || g.height <= 0) {
    if (g.is_draining_needed) {
      mb_lsfg_drain(dk_swapchain, base_swap_interval);
    }
    g.frame_active.store(false, std::memory_order_relaxed);
    return nullptr;
  }

  if (!g.gen) {
    auto made = std::make_unique<Generator>();
    if (!made->init(g.device, g.cache_dir,
                    static_cast<uint32_t>(g.width), static_cast<uint32_t>(g.height),
                    sd2_config.lsfg_perf != 0, static_cast<uint32_t>(sd2_config.lsfg_flow))) {
      g.status.store(MB_LSFG_STATUS_ERROR, std::memory_order_release);
      g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
      g.frame_active.store(false, std::memory_order_relaxed);
      return nullptr;
    }
    if (!ensure_present_worker()) {
      g.status.store(MB_LSFG_STATUS_ERROR, std::memory_order_release);
      g.mode.store(MB_LSFG_MODE_OFF, std::memory_order_release);
      g.frame_active.store(false, std::memory_order_relaxed);
      return nullptr;
    }
    g.gen = std::move(made);
    g.interval_now = base_swap_interval;
  }

  const uint32_t k = g.gen->input_index();
  mutexLock(&g.mutex);
  while (g.busy[k]) {
    condvarWait(&g.cv, &g.mutex);
  }
  const bool wait_done = g.done_used[k];
  mutexUnlock(&g.mutex);
  if (wait_done) {
    dkFenceWait(&g.done[k], 5000000000LL);
  }

  g.active_slot = k;
  g.is_draining_needed = true;
  g.frame_active.store(true, std::memory_order_relaxed);
  return &g.gen->history(k).view;
}

void mb_lsfg_submit_and_present(void *dk_queue, void *frame_fence) {
  DkQueue queue = static_cast<DkQueue>(dk_queue);
  DkFence *ff = static_cast<DkFence *>(frame_fence);
  if (!g.gen || !g.frame_active.load(std::memory_order_relaxed)) return;

  const uint32_t k = g.active_slot;
  const bool was_ready = g.gen->ready();
  if (!g.gen->record_and_submit(queue, k, &g.ready[k], ff)) {
    debugPrintf("[lsfg] dispatch record failed at slot %u\n", k);
    g.frame_active.store(false, std::memory_order_relaxed);
    return;
  }

  mutexLock(&g.mutex);
  g.busy[k] = true;
  g.jobs.push_back(PresentJob{
      .slot = k,
      .emit_gen = was_ready,
      .mode = g.mode.load(std::memory_order_relaxed),
  });
  condvarWakeAll(&g.cv);
  mutexUnlock(&g.mutex);

  g.frame_active.store(false, std::memory_order_relaxed);
}

void mb_lsfg_shutdown(void) {
  if (g.compile_thread_created) {
    threadWaitForExit(&g.compile_thread);
    threadClose(&g.compile_thread);
    g.compile_thread_created = false;
  }
  if (g.worker_started) {
    mutexLock(&g.mutex);
    g.worker_stop = true;
    condvarWakeAll(&g.cv);
    mutexUnlock(&g.mutex);
    threadWaitForExit(&g.worker_thread);
    threadClose(&g.worker_thread);
    g.worker_started = false;
  }
  if (g.present_queue) dkQueueWaitIdle(g.present_queue);
  g.gen.reset();
  if (g.present_cmd) { dkCmdBufDestroy(g.present_cmd); g.present_cmd = nullptr; }
  if (g.present_queue) { dkQueueDestroy(g.present_queue); g.present_queue = nullptr; }
  g.frame_active.store(false, std::memory_order_relaxed);
}

}  // extern "C"
