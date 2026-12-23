/* vk_bridge.c -- Vulkan-to-Switch-NVK bridge for MiSide (libvulkan.so shim).
 *
 * Bridges Android Vulkan calls from Unity 6000.6.4f1 (libunity.so) onto
 * Horizon OS using Mesa 26.2.4 NVK (libvulkan.a + vkCreateViSurfaceNN).
 *
 * Key responsibilities:
 *   1. vkEnumerateInstanceExtensionProperties: advertise VK_KHR_android_surface
 *      whenever VK_NN_vi_surface is available.
 *   2. vkCreateInstance: rewrite "VK_KHR_android_surface" -> "VK_NN_vi_surface",
 *      strip unsupported Android/validation layers, log enabled extensions.
 *   3. vkCreateAndroidSurfaceKHR: translate to vkCreateViSurfaceNN using
 *      libnx's NWindow* (configured with screen_width x screen_height).
 *   4. vkCreateDevice: filter requested device extensions against what NVK
 *      actually supports (e.g. strip Android-only AHardwareBuffer / Google
 *      display timing extensions), logging any stripped extensions.
 *   5. vkCreateSwapchainKHR / vkQueuePresentKHR: clamp minImageCount / extent /
 *      presentMode cleanly and log first frames & errors.
 *
 * MIT.
 */
#include "config.h"
#if MISIDE_USE_VULKAN
#define VK_USE_PLATFORM_VI_NN 1
#define VK_USE_PLATFORM_ANDROID_KHR 1
#define VK_NO_PROTOTYPES 1

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <stdio.h>
#include <pthread.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_vi.h>
#include <vulkan/vulkan_android.h>

#include "vk_bridge.h"
#include "sd2_config.h"
#include "util.h"
#include "android_native_unity.h"

/* Real Mesa NVK loaderless/exported functions inside libvulkan.a */
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(
    VkInstance instance, const char *pName);
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(
    VkDevice device, const char *pName);

static PFN_vkEnumerateInstanceExtensionProperties pfn_real_EnumInstExt = NULL;
static PFN_vkEnumerateInstanceLayerProperties     pfn_real_EnumInstLay = NULL;
static PFN_vkEnumerateInstanceVersion             pfn_real_EnumInstVer = NULL;
static PFN_vkCreateInstance                       pfn_real_CreateInst  = NULL;
static PFN_vkDestroyInstance                      pfn_real_DestroyInst = NULL;
static PFN_vkCreateViSurfaceNN                    pfn_real_CreateViSfc = NULL;
static PFN_vkEnumeratePhysicalDevices             pfn_real_EnumPhys    = NULL;
static PFN_vkGetPhysicalDeviceProperties          pfn_real_GetPhysProps= NULL;
static PFN_vkEnumerateDeviceExtensionProperties   pfn_real_EnumDevExt  = NULL;
static PFN_vkCreateDevice                         pfn_real_CreateDev   = NULL;
static PFN_vkCreateSwapchainKHR                   pfn_real_CreateSwap  = NULL;
static PFN_vkDestroySwapchainKHR                  pfn_real_DestroySwap = NULL;
static PFN_vkDestroySurfaceKHR                    pfn_real_DestroySfc  = NULL;
static PFN_vkQueuePresentKHR                      pfn_real_QueuePres   = NULL;
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR pfn_real_GetSfcCaps = NULL;
static PFN_vkGetPhysicalDeviceSurfaceFormatsKHR   pfn_real_GetSfcFmts  = NULL;
static PFN_vkGetPhysicalDeviceSurfacePresentModesKHR pfn_real_GetSfcModes = NULL;
static PFN_vkGetPhysicalDeviceMemoryProperties    pfn_real_GetPhysMemProps = NULL;
static int g_post_swap_log = 0;

/* Built-in Vulkan FPS HUD state (frameless green-only text in shim_QueuePresentKHR). */
#define HUD_W          112u
#define HUD_H           24u
#define HUD_POS_X       16
#define HUD_POS_Y       16
#define HUD_MAX_IMGS     8u
#define HUD_BUF_PIXELS  64u
#define HUD_MAX_REGIONS 256u

static VkPhysicalDevice g_vk_phys = VK_NULL_HANDLE;
static VkDevice         g_vk_dev  = VK_NULL_HANDLE;
static uint32_t         g_vk_gfx_qfam = 0;

static PFN_vkGetSwapchainImagesKHR    pfn_real_GetSwapImages  = NULL;
static PFN_vkCreateCommandPool        pfn_real_CreateCmdPool  = NULL;
static PFN_vkDestroyCommandPool       pfn_real_DestroyCmdPool = NULL;
static PFN_vkAllocateCommandBuffers   pfn_real_AllocCmdBufs   = NULL;
static PFN_vkBeginCommandBuffer       pfn_real_BeginCmdBuf    = NULL;
static PFN_vkEndCommandBuffer         pfn_real_EndCmdBuf      = NULL;
static PFN_vkResetCommandBuffer       pfn_real_ResetCmdBuf    = NULL;
static PFN_vkCmdPipelineBarrier       pfn_real_CmdBarrier     = NULL;
static PFN_vkCmdCopyBufferToImage     pfn_real_CmdCopyB2I     = NULL;
static PFN_vkCreateBuffer             pfn_real_CreateBuf      = NULL;
static PFN_vkDestroyBuffer            pfn_real_DestroyBuf     = NULL;
static PFN_vkGetBufferMemoryRequirements pfn_real_GetBufMemReq = NULL;
static PFN_vkAllocateMemory           pfn_real_AllocMem       = NULL;
static PFN_vkFreeMemory               pfn_real_FreeMem        = NULL;
static PFN_vkBindBufferMemory         pfn_real_BindBufMem     = NULL;
static PFN_vkMapMemory                pfn_real_MapMem         = NULL;
static PFN_vkCreateFence              pfn_real_CreateFence    = NULL;
static PFN_vkDestroyFence             pfn_real_DestroyFence   = NULL;
static PFN_vkWaitForFences            pfn_real_WaitFences     = NULL;
static PFN_vkResetFences              pfn_real_ResetFences    = NULL;
static PFN_vkCreateSemaphore          pfn_real_CreateSem      = NULL;
static PFN_vkDestroySemaphore         pfn_real_DestroySem     = NULL;
static PFN_vkQueueSubmit              pfn_real_QueueSubmit    = NULL;
static PFN_vkDeviceWaitIdle           pfn_real_DevWaitIdle    = NULL;

static int             g_hud_ready = 0;
static VkFormat        g_swap_fmt = VK_FORMAT_UNDEFINED;
static uint32_t        g_swap_w = 0, g_swap_h = 0;
static uint32_t        g_hud_img_cnt = 0;
static VkImage         g_hud_imgs[HUD_MAX_IMGS];
static VkCommandPool   g_hud_pool = VK_NULL_HANDLE;
static VkCommandBuffer g_hud_cmd[HUD_MAX_IMGS];
static VkFence         g_hud_fence[HUD_MAX_IMGS];
static uint8_t         g_hud_fence_used[HUD_MAX_IMGS];
static VkSemaphore     g_hud_sem[HUD_MAX_IMGS];
static VkBuffer        g_hud_buf = VK_NULL_HANDLE;
static VkDeviceMemory  g_hud_mem = VK_NULL_HANDLE;
static uint32_t       *g_hud_mapped = NULL;
static VkBufferImageCopy g_hud_regions[HUD_MAX_REGIONS];
static uint32_t        g_hud_region_cnt = 0;
static int             g_hud_fps = 0;
static int             g_hud_last_drawn_fps = -1;
static uint64_t        g_hud_last_tick = 0;
static uint32_t        g_hud_frames_win = 0;

static inline uint32_t hud_pack_px(uint8_t r, uint8_t g, uint8_t b, int is_bgra) {
  return is_bgra
      ? (0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b)
      : (0xFF000000u | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r);
}

static const uint8_t *hud_glyph_5x7(char c) {
  static const uint8_t kDigits[10][7] = {
    { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E }, /* 0 */
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E }, /* 1 */
    { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F }, /* 2 */
    { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E }, /* 3 */
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 }, /* 4 */
    { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E }, /* 5 */
    { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E }, /* 6 */
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 }, /* 7 */
    { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E }, /* 8 */
    { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C }, /* 9 */
  };
  static const uint8_t kF[7]     = { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 };
  static const uint8_t kP[7]     = { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 };
  static const uint8_t kS[7]     = { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E };
  static const uint8_t kSpace[7] = { 0, 0, 0, 0, 0, 0, 0 };
  if (c >= '0' && c <= '9') return kDigits[c - '0'];
  if (c == 'F') return kF;
  if (c == 'P') return kP;
  if (c == 'S') return kS;
  return kSpace;
}

static void hud_build_regions(int fps) {
  if (fps < 0) fps = 0;
  if (fps > 999) fps = 999;

  char text[12];
  snprintf(text, sizeof text, "%d FPS", fps);
  g_hud_region_cnt = 0;

  int x0 = HUD_POS_X;
  int y0 = HUD_POS_Y;
  for (int i = 0; text[i]; i++) {
    const uint8_t *g = hud_glyph_5x7(text[i]);
    for (int gy = 0; gy < 7; gy++) {
      uint8_t bits = g[gy];
      int gx = 0;
      while (gx < 5) {
        if ((bits & (1u << (4 - gx))) == 0) {
          gx++;
          continue;
        }
        int start = gx;
        while (gx < 5 && (bits & (1u << (4 - gx))) != 0)
          gx++;
        if (g_hud_region_cnt < HUD_MAX_REGIONS) {
          VkBufferImageCopy *r = &g_hud_regions[g_hud_region_cnt++];
          memset(r, 0, sizeof *r);
          r->imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
          r->imageSubresource.layerCount = 1;
          r->imageOffset.x = x0 + start * 2;
          r->imageOffset.y = y0 + gy * 2;
          r->imageExtent.width  = (uint32_t)(gx - start) * 2u;
          r->imageExtent.height = 2u;
          r->imageExtent.depth  = 1u;
        }
      }
    }
    x0 += 12; /* 5*2 + 2px spacing */
  }
}

static void hud_destroy_swapchain(VkDevice dev) {
  if (!dev || !g_hud_ready) {
    g_hud_ready = 0;
    return;
  }
  if (pfn_real_DevWaitIdle) pfn_real_DevWaitIdle(dev);
  for (uint32_t i = 0; i < g_hud_img_cnt; i++) {
    if (g_hud_fence[i] && pfn_real_DestroyFence) pfn_real_DestroyFence(dev, g_hud_fence[i], NULL);
    if (g_hud_sem[i] && pfn_real_DestroySem)     pfn_real_DestroySem(dev, g_hud_sem[i], NULL);
    g_hud_fence[i] = VK_NULL_HANDLE;
    g_hud_fence_used[i] = 0;
    g_hud_sem[i] = VK_NULL_HANDLE;
    g_hud_cmd[i] = VK_NULL_HANDLE;
  }
  if (g_hud_pool && pfn_real_DestroyCmdPool) {
    pfn_real_DestroyCmdPool(dev, g_hud_pool, NULL);
    g_hud_pool = VK_NULL_HANDLE;
  }
  if (g_hud_buf && pfn_real_DestroyBuf) {
    pfn_real_DestroyBuf(dev, g_hud_buf, NULL);
    g_hud_buf = VK_NULL_HANDLE;
  }
  if (g_hud_mem && pfn_real_FreeMem) {
    pfn_real_FreeMem(dev, g_hud_mem, NULL);
    g_hud_mem = VK_NULL_HANDLE;
  }
  g_hud_mapped = NULL;
  g_hud_img_cnt = 0;
  g_hud_last_drawn_fps = -1;
  g_hud_ready = 0;
}

static uint32_t hud_find_mem_type(uint32_t type_bits, VkMemoryPropertyFlags want) {
  if (!g_vk_phys || !pfn_real_GetPhysMemProps) return UINT32_MAX;
  VkPhysicalDeviceMemoryProperties mp;
  pfn_real_GetPhysMemProps(g_vk_phys, &mp);
  for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
    if ((type_bits & (1u << i)) && ((mp.memoryTypes[i].propertyFlags & want) == want))
      return i;
  }
  return UINT32_MAX;
}

static void hud_init_swapchain(VkDevice dev, VkSwapchainKHR swap, VkFormat fmt, uint32_t w, uint32_t h) {
  hud_destroy_swapchain(dev);
  g_swap_fmt = fmt;
  g_swap_w = w;
  g_swap_h = h;
  if (!dev || !swap || !pfn_real_GetSwapImages || !pfn_real_CreateCmdPool ||
      !pfn_real_AllocCmdBufs || !pfn_real_BeginCmdBuf || !pfn_real_EndCmdBuf ||
      !pfn_real_ResetCmdBuf || !pfn_real_CmdBarrier || !pfn_real_CmdCopyB2I ||
      !pfn_real_CreateBuf || !pfn_real_GetBufMemReq || !pfn_real_AllocMem ||
      !pfn_real_BindBufMem || !pfn_real_MapMem || !pfn_real_CreateFence ||
      !pfn_real_WaitFences || !pfn_real_ResetFences || !pfn_real_CreateSem ||
      !pfn_real_QueueSubmit) {
    debugPrintf("[hud] disabled: missing Vulkan HUD proc(s)\n");
    return;
  }

  uint32_t cnt = 0;
  if (pfn_real_GetSwapImages(dev, swap, &cnt, NULL) != VK_SUCCESS || cnt == 0)
    return;
  if (cnt > HUD_MAX_IMGS) cnt = HUD_MAX_IMGS;
  if (pfn_real_GetSwapImages(dev, swap, &cnt, g_hud_imgs) != VK_SUCCESS)
    return;
  g_hud_img_cnt = cnt;

  VkBufferCreateInfo bci;
  memset(&bci, 0, sizeof bci);
  bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bci.size  = (VkDeviceSize)HUD_BUF_PIXELS * 4u;
  bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (pfn_real_CreateBuf(dev, &bci, NULL, &g_hud_buf) != VK_SUCCESS) goto fail;

  VkMemoryRequirements mreq;
  pfn_real_GetBufMemReq(dev, g_hud_buf, &mreq);
  uint32_t mtype = hud_find_mem_type(mreq.memoryTypeBits,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (mtype == UINT32_MAX) goto fail;

  VkMemoryAllocateInfo mai;
  memset(&mai, 0, sizeof mai);
  mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  mai.allocationSize = mreq.size;
  mai.memoryTypeIndex = mtype;
  if (pfn_real_AllocMem(dev, &mai, NULL, &g_hud_mem) != VK_SUCCESS) goto fail;
  if (pfn_real_BindBufMem(dev, g_hud_buf, g_hud_mem, 0) != VK_SUCCESS) goto fail;
  void *mapped = NULL;
  if (pfn_real_MapMem(dev, g_hud_mem, 0, bci.size, 0, &mapped) != VK_SUCCESS || !mapped) goto fail;
  g_hud_mapped = (uint32_t *)mapped;
  {
    int is_bgra = (fmt == VK_FORMAT_B8G8R8A8_UNORM || fmt == VK_FORMAT_B8G8R8A8_SRGB);
    uint32_t green = hud_pack_px(0x40, 0xFF, 0x50, is_bgra);
    for (uint32_t i = 0; i < HUD_BUF_PIXELS; i++)
      g_hud_mapped[i] = green;
  }

  VkCommandPoolCreateInfo pci;
  memset(&pci, 0, sizeof pci);
  pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pci.queueFamilyIndex = g_vk_gfx_qfam;
  if (pfn_real_CreateCmdPool(dev, &pci, NULL, &g_hud_pool) != VK_SUCCESS) goto fail;

  VkCommandBufferAllocateInfo cbai;
  memset(&cbai, 0, sizeof cbai);
  cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  cbai.commandPool = g_hud_pool;
  cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cbai.commandBufferCount = g_hud_img_cnt;
  if (pfn_real_AllocCmdBufs(dev, &cbai, g_hud_cmd) != VK_SUCCESS) goto fail;

  VkFenceCreateInfo fci;
  memset(&fci, 0, sizeof fci);
  fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  VkSemaphoreCreateInfo sci;
  memset(&sci, 0, sizeof sci);
  sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  for (uint32_t i = 0; i < g_hud_img_cnt; i++) {
    g_hud_fence_used[i] = 0;
    if (pfn_real_CreateFence(dev, &fci, NULL, &g_hud_fence[i]) != VK_SUCCESS) goto fail;
    if (pfn_real_CreateSem(dev, &sci, NULL, &g_hud_sem[i]) != VK_SUCCESS) goto fail;
  }

  g_hud_ready = 1;
  debugPrintf("[hud] Vulkan FPS overlay ready (%ux%u fmt=%d imgs=%u, toggle L+R+Minus)\n",
              w, h, (int)fmt, g_hud_img_cnt);
  return;

fail:
  g_hud_ready = 1;
  hud_destroy_swapchain(dev);
  debugPrintf("[hud] Vulkan FPS overlay init failed (disabled)\n");
}

extern void nx_window_report(const char *when);

static void ensure_global_pfns(void) {
  if (!pfn_real_EnumInstExt)
    pfn_real_EnumInstExt = (PFN_vkEnumerateInstanceExtensionProperties)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
  if (!pfn_real_EnumInstLay)
    pfn_real_EnumInstLay = (PFN_vkEnumerateInstanceLayerProperties)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceLayerProperties");
  if (!pfn_real_EnumInstVer)
    pfn_real_EnumInstVer = (PFN_vkEnumerateInstanceVersion)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
  if (!pfn_real_CreateInst)
    pfn_real_CreateInst = (PFN_vkCreateInstance)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_EnumerateInstanceVersion(uint32_t *pApiVersion) {
  ensure_global_pfns();
  if (pfn_real_EnumInstVer) {
    VkResult r = pfn_real_EnumInstVer(pApiVersion);
    debugPrintf("[vk] EnumerateInstanceVersion -> r=%d ver=%u.%u.%u\n",
                (int)r,
                pApiVersion ? VK_VERSION_MAJOR(*pApiVersion) : 0,
                pApiVersion ? VK_VERSION_MINOR(*pApiVersion) : 0,
                pApiVersion ? VK_VERSION_PATCH(*pApiVersion) : 0);
    return r;
  }
  if (pApiVersion) *pApiVersion = VK_API_VERSION_1_0;
  return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_EnumerateInstanceLayerProperties(
    uint32_t *pPropertyCount, VkLayerProperties *pProperties) {
  ensure_global_pfns();
  if (pfn_real_EnumInstLay)
    return pfn_real_EnumInstLay(pPropertyCount, pProperties);
  if (pPropertyCount) *pPropertyCount = 0;
  return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_EnumerateInstanceExtensionProperties(
    const char *pLayerName, uint32_t *pPropertyCount, VkExtensionProperties *pProperties) {
  ensure_global_pfns();
  if (!pfn_real_EnumInstExt) {
    if (pPropertyCount) *pPropertyCount = 0;
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  uint32_t real_cnt = 0;
  VkResult rc = pfn_real_EnumInstExt(pLayerName, &real_cnt, NULL);
  if (rc != VK_SUCCESS) return rc;

  VkExtensionProperties *tmp = NULL;
  if (real_cnt > 0) {
    tmp = (VkExtensionProperties *)calloc(real_cnt, sizeof(VkExtensionProperties));
    if (!tmp) return VK_ERROR_OUT_OF_HOST_MEMORY;
    rc = pfn_real_EnumInstExt(pLayerName, &real_cnt, tmp);
    if (rc != VK_SUCCESS && rc != VK_INCOMPLETE) { free(tmp); return rc; }
  }

  int has_vi = 0, has_android = 0;
  for (uint32_t i = 0; i < real_cnt; i++) {
    if (strcmp(tmp[i].extensionName, VK_NN_VI_SURFACE_EXTENSION_NAME) == 0) has_vi = 1;
    if (strcmp(tmp[i].extensionName, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME) == 0) has_android = 1;
  }

  uint32_t total = real_cnt + ((has_vi && !has_android) ? 1u : 0u);
  if (!pProperties) {
    *pPropertyCount = total;
    free(tmp);
    return VK_SUCCESS;
  }

  static int logged_ext = 0;
  if (!logged_ext && !pLayerName) {
    logged_ext = 1;
    debugPrintf("[vk] Instance extensions (%u real, synth_android=%d):\n", real_cnt, (has_vi && !has_android));
    for (uint32_t i = 0; i < real_cnt; i++)
      debugPrintf("[vk]   inst_ext: %s (v%u)\n", tmp[i].extensionName, tmp[i].specVersion);
  }

  uint32_t cap = *pPropertyCount;
  uint32_t out_n = (cap < total) ? cap : total;
  for (uint32_t i = 0; i < out_n; i++) {
    if (i < real_cnt) {
      pProperties[i] = tmp[i];
    } else {
      memset(&pProperties[i], 0, sizeof(VkExtensionProperties));
      strncpy(pProperties[i].extensionName, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
              VK_MAX_EXTENSION_NAME_SIZE - 1);
      pProperties[i].specVersion = VK_KHR_ANDROID_SURFACE_SPEC_VERSION;
    }
  }
  *pPropertyCount = out_n;
  free(tmp);
  return (out_n < total) ? VK_INCOMPLETE : VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_CreateInstance(
    const VkInstanceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkInstance *pInstance) {
  ensure_global_pfns();
  if (!pfn_real_CreateInst) return VK_ERROR_INITIALIZATION_FAILED;

  /* Query real instance extensions to filter unsupported ones cleanly. */
  uint32_t real_cnt = 0;
  VkExtensionProperties *real_exts = NULL;
  if (pfn_real_EnumInstExt && pfn_real_EnumInstExt(NULL, &real_cnt, NULL) == VK_SUCCESS && real_cnt > 0) {
    real_exts = (VkExtensionProperties *)calloc(real_cnt, sizeof(VkExtensionProperties));
    if (real_exts) pfn_real_EnumInstExt(NULL, &real_cnt, real_exts);
  }

  VkInstanceCreateInfo ci = *pCreateInfo;
  const char **new_exts = NULL;
  if (pCreateInfo->enabledExtensionCount > 0 && pCreateInfo->ppEnabledExtensionNames) {
    new_exts = (const char **)calloc(pCreateInfo->enabledExtensionCount + 1, sizeof(const char *));
    uint32_t n_out = 0;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
      const char *req = pCreateInfo->ppEnabledExtensionNames[i];
      const char *mapped = req;
      if (strcmp(req, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME) == 0)
        mapped = VK_NN_VI_SURFACE_EXTENSION_NAME;

      int supported = (real_exts == NULL);
      for (uint32_t j = 0; j < real_cnt; j++) {
        if (strcmp(real_exts[j].extensionName, mapped) == 0) { supported = 1; break; }
      }
      if (supported) {
        int dup = 0;
        for (uint32_t k = 0; k < n_out; k++) {
          if (strcmp(new_exts[k], mapped) == 0) { dup = 1; break; }
        }
        if (!dup) {
          new_exts[n_out++] = mapped;
          debugPrintf("[vk] CreateInstance ext[%u]: %s%s\n", i, mapped,
                      (mapped != req) ? " (mapped from VK_KHR_android_surface)" : "");
        }
      } else {
        debugPrintf("[vk] CreateInstance STRIP unsupported ext: %s\n", req);
      }
    }
    ci.enabledExtensionCount = n_out;
    ci.ppEnabledExtensionNames = new_exts;
  }

  /* Strip validation layers on Switch if Unity requested any */
  if (ci.enabledLayerCount > 0) {
    debugPrintf("[vk] CreateInstance stripping %u requested layer(s)\n", ci.enabledLayerCount);
    ci.enabledLayerCount = 0;
    ci.ppEnabledLayerNames = NULL;
  }

  uint32_t api = ci.pApplicationInfo ? ci.pApplicationInfo->apiVersion : 0;
  debugPrintf("[vk] vkCreateInstance(app=%s, api=%u.%u.%u, exts=%u)...\n",
              (ci.pApplicationInfo && ci.pApplicationInfo->pApplicationName)
                  ? ci.pApplicationInfo->pApplicationName : "(null)",
              VK_VERSION_MAJOR(api), VK_VERSION_MINOR(api), VK_VERSION_PATCH(api),
              ci.enabledExtensionCount);

  VkResult res = pfn_real_CreateInst(&ci, pAllocator, pInstance);
  debugPrintf("[vk] vkCreateInstance -> %d (inst=%p)\n",
              (int)res, pInstance ? (void *)*pInstance : NULL);

  free(new_exts);
  free(real_exts);

  if (res == VK_SUCCESS && pInstance && *pInstance) {
    pfn_real_CreateViSfc = (PFN_vkCreateViSurfaceNN)
        vkGetInstanceProcAddr(*pInstance, "vkCreateViSurfaceNN");
    pfn_real_DestroyInst = (PFN_vkDestroyInstance)
        vkGetInstanceProcAddr(*pInstance, "vkDestroyInstance");
    pfn_real_EnumPhys = (PFN_vkEnumeratePhysicalDevices)
        vkGetInstanceProcAddr(*pInstance, "vkEnumeratePhysicalDevices");
    pfn_real_GetPhysProps = (PFN_vkGetPhysicalDeviceProperties)
        vkGetInstanceProcAddr(*pInstance, "vkGetPhysicalDeviceProperties");
    pfn_real_EnumDevExt = (PFN_vkEnumerateDeviceExtensionProperties)
        vkGetInstanceProcAddr(*pInstance, "vkEnumerateDeviceExtensionProperties");
    pfn_real_CreateDev = (PFN_vkCreateDevice)
        vkGetInstanceProcAddr(*pInstance, "vkCreateDevice");
    pfn_real_GetSfcCaps = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
        vkGetInstanceProcAddr(*pInstance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    pfn_real_GetSfcFmts = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)
        vkGetInstanceProcAddr(*pInstance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    pfn_real_GetSfcModes = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)
        vkGetInstanceProcAddr(*pInstance, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    pfn_real_DestroySfc = (PFN_vkDestroySurfaceKHR)
        vkGetInstanceProcAddr(*pInstance, "vkDestroySurfaceKHR");
    pfn_real_GetPhysMemProps = (PFN_vkGetPhysicalDeviceMemoryProperties)
        vkGetInstanceProcAddr(*pInstance, "vkGetPhysicalDeviceMemoryProperties");
    debugPrintf("[vk] instance PFNs: CreateViSfc=%p EnumPhys=%p CreateDev=%p\n",
                (void *)pfn_real_CreateViSfc, (void *)pfn_real_EnumPhys, (void *)pfn_real_CreateDev);
  }
  return res;
}

static VKAPI_ATTR void VKAPI_CALL shim_DestroyInstance(
    VkInstance instance, const VkAllocationCallbacks *pAllocator) {
  debugPrintf("[vk] vkDestroyInstance(inst=%p)\n", (void *)instance);
  if (pfn_real_DestroyInst) pfn_real_DestroyInst(instance, pAllocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_CreateAndroidSurfaceKHR(
    VkInstance instance,
    const VkAndroidSurfaceCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkSurfaceKHR *pSurface) {
  (void)pCreateInfo;
  debugPrintf("[vk] vkCreateAndroidSurfaceKHR ENTER\n");
  if (!pfn_real_CreateViSfc)
    pfn_real_CreateViSfc = (PFN_vkCreateViSurfaceNN)
        vkGetInstanceProcAddr(instance, "vkCreateViSurfaceNN");
  if (!pfn_real_CreateViSfc) {
    debugPrintf("[vk] FATAL: vkCreateViSurfaceNN unavailable!\n");
    return VK_ERROR_EXTENSION_NOT_PRESENT;
  }

  /* Obtain libnx NWindow and configure its dimensions for Switch display. */
  NWindow *win = (NWindow *)android_native_window();
  VkViSurfaceCreateInfoNN vi;
  memset(&vi, 0, sizeof vi);
  vi.sType  = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN;
  vi.pNext  = NULL;
  vi.flags  = 0;
  vi.window = (void *)win;

  VkResult res = pfn_real_CreateViSfc(instance, &vi, pAllocator, pSurface);
  debugPrintf("[vk] vkCreateAndroidSurfaceKHR -> vkCreateViSurfaceNN(win=%p %ux%u) = %d (sfc=%p)\n",
              (void *)win, android_native_width(), android_native_height(),
              (int)res, pSurface ? (void *)(uintptr_t)*pSurface : NULL);
  return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_EnumeratePhysicalDevices(
    VkInstance instance, uint32_t *pPhysicalDeviceCount, VkPhysicalDevice *pPhysicalDevices) {
  if (!pfn_real_EnumPhys) return VK_ERROR_INITIALIZATION_FAILED;
  VkResult res = pfn_real_EnumPhys(instance, pPhysicalDeviceCount, pPhysicalDevices);
  static int logged = 0;
  if (!logged && pPhysicalDevices && pPhysicalDeviceCount && *pPhysicalDeviceCount > 0) {
    logged = 1;
    debugPrintf("[vk] EnumeratePhysicalDevices -> %u device(s)\n", *pPhysicalDeviceCount);
    if (pfn_real_GetPhysProps) {
      VkPhysicalDeviceProperties props;
      pfn_real_GetPhysProps(pPhysicalDevices[0], &props);
      debugPrintf("[vk] GPU: %s (vendor=0x%x dev=0x%x api=%u.%u.%u drv=0x%x)\n",
                  props.deviceName, props.vendorID, props.deviceID,
                  VK_VERSION_MAJOR(props.apiVersion),
                  VK_VERSION_MINOR(props.apiVersion),
                  VK_VERSION_PATCH(props.apiVersion),
                  props.driverVersion);
    }
  }
  return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_CreateDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo *pCreateInfo,
    const VkAllocationCallbacks *pAllocator,
    VkDevice *pDevice) {
  if (!pfn_real_CreateDev) return VK_ERROR_INITIALIZATION_FAILED;
  debugPrintf("[vk] vkCreateDevice ENTER (reqExts=%u)\n",
              pCreateInfo ? pCreateInfo->enabledExtensionCount : 0);

  uint32_t real_cnt = 0;
  VkExtensionProperties *real_exts = NULL;
  if (pfn_real_EnumDevExt &&
      pfn_real_EnumDevExt(physicalDevice, NULL, &real_cnt, NULL) == VK_SUCCESS && real_cnt > 0) {
    real_exts = (VkExtensionProperties *)calloc(real_cnt, sizeof(VkExtensionProperties));
    if (real_exts) pfn_real_EnumDevExt(physicalDevice, NULL, &real_cnt, real_exts);
  }

  VkDeviceCreateInfo ci = *pCreateInfo;
  const char **kept = NULL;
  if (pCreateInfo->enabledExtensionCount > 0 && pCreateInfo->ppEnabledExtensionNames) {
    kept = (const char **)calloc(pCreateInfo->enabledExtensionCount, sizeof(const char *));
    uint32_t n_kept = 0;
    for (uint32_t i = 0; i < pCreateInfo->enabledExtensionCount; i++) {
      const char *req = pCreateInfo->ppEnabledExtensionNames[i];
      int ok = (real_exts == NULL);
      for (uint32_t j = 0; j < real_cnt; j++) {
        if (strcmp(real_exts[j].extensionName, req) == 0) { ok = 1; break; }
      }
      if (ok) {
        kept[n_kept++] = req;
        debugPrintf("[vk] CreateDevice keep ext: %s\n", req);
      } else {
        debugPrintf("[vk] CreateDevice STRIP unsupported ext: %s\n", req);
      }
    }
    ci.enabledExtensionCount = n_kept;
    ci.ppEnabledExtensionNames = kept;
  }

  VkResult res = pfn_real_CreateDev(physicalDevice, &ci, pAllocator, pDevice);
  debugPrintf("[vk] vkCreateDevice(exts=%u) -> %d (dev=%p)\n",
              ci.enabledExtensionCount, (int)res, pDevice ? (void *)*pDevice : NULL);
  if (res == VK_SUCCESS && pDevice && *pDevice) {
    VkDevice dev = *pDevice;
    g_vk_phys = physicalDevice;
    g_vk_dev  = dev;
    g_vk_gfx_qfam = (pCreateInfo && pCreateInfo->queueCreateInfoCount > 0 && pCreateInfo->pQueueCreateInfos)
        ? pCreateInfo->pQueueCreateInfos[0].queueFamilyIndex : 0u;
    pfn_real_GetSwapImages  = (PFN_vkGetSwapchainImagesKHR)vkGetDeviceProcAddr(dev, "vkGetSwapchainImagesKHR");
    pfn_real_CreateCmdPool  = (PFN_vkCreateCommandPool)vkGetDeviceProcAddr(dev, "vkCreateCommandPool");
    pfn_real_DestroyCmdPool = (PFN_vkDestroyCommandPool)vkGetDeviceProcAddr(dev, "vkDestroyCommandPool");
    pfn_real_AllocCmdBufs   = (PFN_vkAllocateCommandBuffers)vkGetDeviceProcAddr(dev, "vkAllocateCommandBuffers");
    pfn_real_BeginCmdBuf    = (PFN_vkBeginCommandBuffer)vkGetDeviceProcAddr(dev, "vkBeginCommandBuffer");
    pfn_real_EndCmdBuf      = (PFN_vkEndCommandBuffer)vkGetDeviceProcAddr(dev, "vkEndCommandBuffer");
    pfn_real_ResetCmdBuf    = (PFN_vkResetCommandBuffer)vkGetDeviceProcAddr(dev, "vkResetCommandBuffer");
    pfn_real_CmdBarrier     = (PFN_vkCmdPipelineBarrier)vkGetDeviceProcAddr(dev, "vkCmdPipelineBarrier");
    pfn_real_CmdCopyB2I     = (PFN_vkCmdCopyBufferToImage)vkGetDeviceProcAddr(dev, "vkCmdCopyBufferToImage");
    pfn_real_CreateBuf      = (PFN_vkCreateBuffer)vkGetDeviceProcAddr(dev, "vkCreateBuffer");
    pfn_real_DestroyBuf     = (PFN_vkDestroyBuffer)vkGetDeviceProcAddr(dev, "vkDestroyBuffer");
    pfn_real_GetBufMemReq   = (PFN_vkGetBufferMemoryRequirements)vkGetDeviceProcAddr(dev, "vkGetBufferMemoryRequirements");
    pfn_real_AllocMem       = (PFN_vkAllocateMemory)vkGetDeviceProcAddr(dev, "vkAllocateMemory");
    pfn_real_FreeMem        = (PFN_vkFreeMemory)vkGetDeviceProcAddr(dev, "vkFreeMemory");
    pfn_real_BindBufMem     = (PFN_vkBindBufferMemory)vkGetDeviceProcAddr(dev, "vkBindBufferMemory");
    pfn_real_MapMem         = (PFN_vkMapMemory)vkGetDeviceProcAddr(dev, "vkMapMemory");
    pfn_real_CreateFence    = (PFN_vkCreateFence)vkGetDeviceProcAddr(dev, "vkCreateFence");
    pfn_real_DestroyFence   = (PFN_vkDestroyFence)vkGetDeviceProcAddr(dev, "vkDestroyFence");
    pfn_real_WaitFences     = (PFN_vkWaitForFences)vkGetDeviceProcAddr(dev, "vkWaitForFences");
    pfn_real_ResetFences    = (PFN_vkResetFences)vkGetDeviceProcAddr(dev, "vkResetFences");
    pfn_real_CreateSem      = (PFN_vkCreateSemaphore)vkGetDeviceProcAddr(dev, "vkCreateSemaphore");
    pfn_real_DestroySem     = (PFN_vkDestroySemaphore)vkGetDeviceProcAddr(dev, "vkDestroySemaphore");
    pfn_real_QueueSubmit    = (PFN_vkQueueSubmit)vkGetDeviceProcAddr(dev, "vkQueueSubmit");
    pfn_real_DevWaitIdle    = (PFN_vkDeviceWaitIdle)vkGetDeviceProcAddr(dev, "vkDeviceWaitIdle");
  }
  free(kept);
  free(real_exts);
  return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_GetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR *pCaps) {
  VkResult res = pfn_real_GetSfcCaps(physicalDevice, surface, pCaps);
  if (res == VK_SUCCESS && pCaps) {
    /* Ensure extent is valid for Switch NWindow if driver reports 0xFFFFFFFF */
    if (pCaps->currentExtent.width == 0xFFFFFFFFu || pCaps->currentExtent.width == 0) {
      pCaps->currentExtent.width  = android_native_width();
      pCaps->currentExtent.height = android_native_height();
    }
    static int logged = 0;
    if (!logged) {
      logged = 1;
      debugPrintf("[vk] SurfaceCaps: minImg=%u maxImg=%u cur=%ux%u min=%ux%u max=%ux%u\n",
                  pCaps->minImageCount, pCaps->maxImageCount,
                  pCaps->currentExtent.width, pCaps->currentExtent.height,
                  pCaps->minImageExtent.width, pCaps->minImageExtent.height,
                  pCaps->maxImageExtent.width, pCaps->maxImageExtent.height);
    }
  }
  return res;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_GetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t *pSurfaceFormatCount, VkSurfaceFormatKHR *pSurfaceFormats) {
  if (!pfn_real_GetSfcFmts) return VK_ERROR_INITIALIZATION_FAILED;
  VkResult res = pfn_real_GetSfcFmts(physicalDevice, surface, pSurfaceFormatCount, pSurfaceFormats);
  static int logged = 0;
  if (!logged && pSurfaceFormats && pSurfaceFormatCount &&
      (res == VK_SUCCESS || res == VK_INCOMPLETE)) {
    logged = 1;
    uint32_t n = *pSurfaceFormatCount;
    debugPrintf("[vk] SurfaceFormats (%u):\n", n);
    for (uint32_t i = 0; i < n && i < 32; i++) {
      debugPrintf("[vk]   sfc_fmt[%u]: fmt=%d colorSpace=%d\n",
                  i, (int)pSurfaceFormats[i].format, (int)pSurfaceFormats[i].colorSpace);
    }
  }
  return res;
}

static void vk_pick_swapchain_format(VkSurfaceKHR surface, VkFormat *out_fmt, VkColorSpaceKHR *out_cs) {
  VkFormat chosen_fmt = VK_FORMAT_R8G8B8A8_UNORM;
  VkColorSpaceKHR chosen_cs = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  if (g_vk_phys && pfn_real_GetSfcFmts) {
    VkSurfaceFormatKHR fmts[32];
    uint32_t cnt = 32;
    VkResult r = pfn_real_GetSfcFmts(g_vk_phys, surface, &cnt, fmts);
    if ((r == VK_SUCCESS || r == VK_INCOMPLETE) && cnt > 0) {
      static const VkFormat kPref[] = {
        VK_FORMAT_R8G8B8A8_SRGB,
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R8G8B8A8_UNORM,
        VK_FORMAT_B8G8R8A8_UNORM,
      };
      int found = 0;
      for (size_t p = 0; p < sizeof(kPref) / sizeof(*kPref) && !found; p++) {
        for (uint32_t i = 0; i < cnt; i++) {
          if (fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
              fmts[i].format == kPref[p]) {
            chosen_fmt = fmts[i].format;
            chosen_cs  = fmts[i].colorSpace;
            found = 1;
            break;
          }
        }
      }
      if (!found) {
        chosen_fmt = fmts[0].format;
        chosen_cs  = fmts[0].colorSpace;
      }
    }
  }
  *out_fmt = chosen_fmt;
  *out_cs  = chosen_cs;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_GetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t *pPresentModeCount, VkPresentModeKHR *pPresentModes) {
  (void)physicalDevice; (void)surface;
  if (!pPresentModeCount) return VK_ERROR_INITIALIZATION_FAILED;
  if (!pPresentModes) {
    *pPresentModeCount = 1;
    return VK_SUCCESS;
  }
  uint32_t cap = *pPresentModeCount;
  if (cap >= 1) {
    pPresentModes[0] = VK_PRESENT_MODE_FIFO_KHR;
    *pPresentModeCount = 1;
    return VK_SUCCESS;
  }
  *pPresentModeCount = 0;
  return VK_INCOMPLETE;
}

static VKAPI_ATTR void VKAPI_CALL shim_DestroySurfaceKHR(
    VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *pAllocator) {
  debugPrintf("[vk] DestroySurfaceKHR(sfc=%p)\n", (void *)(uintptr_t)surface);
  if (!pfn_real_DestroySfc)
    pfn_real_DestroySfc = (PFN_vkDestroySurfaceKHR)
        vkGetInstanceProcAddr(instance, "vkDestroySurfaceKHR");
  if (pfn_real_DestroySfc)
    pfn_real_DestroySfc(instance, surface, pAllocator);
}

static VKAPI_ATTR void VKAPI_CALL shim_DestroySwapchainKHR(
    VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *pAllocator) {
  debugPrintf("[vk] DestroySwapchainKHR(swap=%p)\n", (void *)(uintptr_t)swapchain);
  hud_destroy_swapchain(device);
  if (!pfn_real_DestroySwap)
    pfn_real_DestroySwap = (PFN_vkDestroySwapchainKHR)
        vkGetDeviceProcAddr(device, "vkDestroySwapchainKHR");
  if (pfn_real_DestroySwap)
    pfn_real_DestroySwap(device, swapchain, pAllocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_CreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR *pCreateInfo,
    const VkAllocationCallbacks *pAllocator, VkSwapchainKHR *pSwapchain) {
  if (!pfn_real_CreateSwap)
    pfn_real_CreateSwap = (PFN_vkCreateSwapchainKHR)
        vkGetDeviceProcAddr(device, "vkCreateSwapchainKHR");
  if (!pfn_real_CreateSwap) return VK_ERROR_EXTENSION_NOT_PRESENT;

  VkSwapchainCreateInfoKHR ci = *pCreateInfo;
  if (ci.presentMode != VK_PRESENT_MODE_FIFO_KHR) {
    debugPrintf("[vk] CreateSwapchainKHR clamping presentMode %d -> %d (FIFO)\n",
                (int)ci.presentMode, (int)VK_PRESENT_MODE_FIFO_KHR);
    ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  }
  ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;

  debugPrintf("[vk] CreateSwapchainKHR: %ux%u minImgs=%u fmt=%d colorSpace=%d presentMode=%d flags=0x%x pNext=%p oldSwap=%p\n",
              ci.imageExtent.width, ci.imageExtent.height,
              ci.minImageCount, (int)ci.imageFormat,
              (int)ci.imageColorSpace, (int)ci.presentMode,
              ci.flags, ci.pNext,
              (void *)(uintptr_t)ci.oldSwapchain);

  if (ci.imageFormat == VK_FORMAT_UNDEFINED) {
    vk_pick_swapchain_format(ci.surface, &ci.imageFormat, &ci.imageColorSpace);
    ci.flags &= ~VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
    ci.pNext = NULL;
    debugPrintf("[vk] CreateSwapchainKHR: overriding fmt=0 -> fmt=%d colorSpace=%d\n",
                (int)ci.imageFormat, (int)ci.imageColorSpace);
  }

  int hud_ok_usage = 1;
  VkResult res = pfn_real_CreateSwap(device, &ci, pAllocator, pSwapchain);
  if (res == VK_ERROR_FORMAT_NOT_SUPPORTED && pCreateInfo->imageFormat != VK_FORMAT_UNDEFINED) {
    VkFormat orig_fmt = ci.imageFormat;
    vk_pick_swapchain_format(ci.surface, &ci.imageFormat, &ci.imageColorSpace);
    ci.flags &= ~VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
    ci.pNext = NULL;
    debugPrintf("[vk] CreateSwapchainKHR: fmt=%d unsupported -> retry fmt=%d colorSpace=%d\n",
                (int)orig_fmt, (int)ci.imageFormat, (int)ci.imageColorSpace);
    res = pfn_real_CreateSwap(device, &ci, pAllocator, pSwapchain);
  }
  if (res != VK_SUCCESS && (pCreateInfo->imageUsage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0) {
    hud_ok_usage = 0;
    ci.imageUsage = pCreateInfo->imageUsage;
    res = pfn_real_CreateSwap(device, &ci, pAllocator, pSwapchain);
  }
  debugPrintf("[vk] CreateSwapchainKHR -> %d (swap=%p)\n",
              (int)res, pSwapchain ? (void *)(uintptr_t)*pSwapchain : NULL);
  if (res == VK_SUCCESS && pSwapchain && *pSwapchain) {
    if (hud_ok_usage)
      hud_init_swapchain(device, *pSwapchain, ci.imageFormat, ci.imageExtent.width, ci.imageExtent.height);
    else
      hud_destroy_swapchain(device);
  }
  nx_window_reassert();
  nx_window_report("post-swap");
  g_post_swap_log = 3;
  return res;
}

static int hud_draw_frame(VkQueue queue, uint32_t img_idx, const VkPresentInfoKHR *pPresentInfo) {
  if (!g_hud_ready || !g_hud_mapped || img_idx >= g_hud_img_cnt ||
      g_swap_w < (uint32_t)HUD_POS_X + HUD_W || g_swap_h < (uint32_t)HUD_POS_Y + HUD_H)
    return 0;
  if (pPresentInfo->waitSemaphoreCount > 8u)
    return 0;

  if (g_hud_fence_used[img_idx]) {
    if (pfn_real_WaitFences(g_vk_dev, 1, &g_hud_fence[img_idx], VK_TRUE, 100000000ULL) != VK_SUCCESS)
      return 0;
    pfn_real_ResetFences(g_vk_dev, 1, &g_hud_fence[img_idx]);
  }

  if (g_hud_last_drawn_fps != g_hud_fps) {
    hud_build_regions(g_hud_fps);
    g_hud_last_drawn_fps = g_hud_fps;
  }
  if (g_hud_region_cnt == 0)
    return 0;

  VkCommandBuffer cmd = g_hud_cmd[img_idx];
  pfn_real_ResetCmdBuf(cmd, 0);
  VkCommandBufferBeginInfo bi;
  memset(&bi, 0, sizeof bi);
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  if (pfn_real_BeginCmdBuf(cmd, &bi) != VK_SUCCESS)
    return 0;

  VkImage img = g_hud_imgs[img_idx];
  VkImageMemoryBarrier b1;
  memset(&b1, 0, sizeof b1);
  b1.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b1.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
  b1.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b1.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  b1.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b1.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b1.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b1.image = img;
  b1.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  b1.subresourceRange.levelCount = 1;
  b1.subresourceRange.layerCount = 1;
  pfn_real_CmdBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      0, 0, NULL, 0, NULL, 1, &b1);

  pfn_real_CmdCopyB2I(cmd, g_hud_buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                      g_hud_region_cnt, g_hud_regions);

  VkImageMemoryBarrier b2 = b1;
  b2.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b2.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
  b2.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b2.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  pfn_real_CmdBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                      0, 0, NULL, 0, NULL, 1, &b2);

  if (pfn_real_EndCmdBuf(cmd) != VK_SUCCESS)
    return 0;

  VkPipelineStageFlags wait_stages[8];
  for (uint32_t i = 0; i < pPresentInfo->waitSemaphoreCount; i++)
    wait_stages[i] = VK_PIPELINE_STAGE_TRANSFER_BIT;

  VkSubmitInfo si;
  memset(&si, 0, sizeof si);
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.waitSemaphoreCount = pPresentInfo->waitSemaphoreCount;
  si.pWaitSemaphores    = pPresentInfo->pWaitSemaphores;
  si.pWaitDstStageMask  = pPresentInfo->waitSemaphoreCount ? wait_stages : NULL;
  si.commandBufferCount = 1;
  si.pCommandBuffers    = &cmd;
  si.signalSemaphoreCount = 1;
  si.pSignalSemaphores    = &g_hud_sem[img_idx];

  if (pfn_real_QueueSubmit(queue, 1, &si, g_hud_fence[img_idx]) != VK_SUCCESS)
    return 0;

  g_hud_fence_used[img_idx] = 1;
  return 1;
}

static VKAPI_ATTR VkResult VKAPI_CALL shim_QueuePresentKHR(
    VkQueue queue, const VkPresentInfoKHR *pPresentInfo) {
  if (!pfn_real_QueuePres)
    return VK_ERROR_EXTENSION_NOT_PRESENT;

  uint64_t now = armGetSystemTick();
  if (g_hud_last_tick == 0) g_hud_last_tick = now;
  g_hud_frames_win++;
  uint64_t dt_ns = armTicksToNs(now - g_hud_last_tick);
  if (dt_ns >= 250000000ull) {
    g_hud_fps = (int)((g_hud_frames_win * 1000000000.0 / (double)dt_ns) + 0.5);
    g_hud_frames_win = 0;
    g_hud_last_tick = now;
  }

  static uint64_t pres_n = 0;
  uint64_t n = ++pres_n;
  int post_report = (g_post_swap_log == 3);
  int verbose = (n <= 10) || (n % 1800 == 0) || (g_post_swap_log > 0);
  if (g_post_swap_log > 0) g_post_swap_log--;
  if (verbose) debugPrintf("[vk] QueuePresentKHR #%llu enter\n", (unsigned long long)n);

  const VkPresentInfoKHR *pi = pPresentInfo;
  VkPresentInfoKHR patched;
  if (sd2_config.show_fps && pPresentInfo && pPresentInfo->swapchainCount >= 1 && pPresentInfo->pImageIndices) {
    uint32_t idx = pPresentInfo->pImageIndices[0];
    if (hud_draw_frame(queue, idx, pPresentInfo)) {
      patched = *pPresentInfo;
      patched.waitSemaphoreCount = 1;
      patched.pWaitSemaphores = &g_hud_sem[idx];
      pi = &patched;
    }
  }

  VkResult res = pfn_real_QueuePres(queue, pi);
  if (verbose || res != VK_SUCCESS)
    debugPrintf("[vk] QueuePresentKHR #%llu -> %d\n", (unsigned long long)n, (int)res);
  if (post_report)
    nx_window_report("post-present");
  return res;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL shim_GetDeviceProcAddr(
    VkDevice device, const char *pName) {
  if (!pName) return NULL;
  if (strcmp(pName, "vkCreateSwapchainKHR") == 0) {
    PFN_vkVoidFunction real = vkGetDeviceProcAddr(device, pName);
    if (real) pfn_real_CreateSwap = (PFN_vkCreateSwapchainKHR)real;
    return real ? (PFN_vkVoidFunction)shim_CreateSwapchainKHR : NULL;
  }
  if (strcmp(pName, "vkDestroySwapchainKHR") == 0) {
    PFN_vkVoidFunction real = vkGetDeviceProcAddr(device, pName);
    if (real) pfn_real_DestroySwap = (PFN_vkDestroySwapchainKHR)real;
    return real ? (PFN_vkVoidFunction)shim_DestroySwapchainKHR : NULL;
  }
  if (strcmp(pName, "vkQueuePresentKHR") == 0) {
    PFN_vkVoidFunction real = vkGetDeviceProcAddr(device, pName);
    if (real) pfn_real_QueuePres = (PFN_vkQueuePresentKHR)real;
    return real ? (PFN_vkVoidFunction)shim_QueuePresentKHR : NULL;
  }
  PFN_vkVoidFunction fn = vkGetDeviceProcAddr(device, pName);
  if (!fn) debugPrintf("[vk] GetDeviceProcAddr(%s) -> NULL\n", pName);
  return fn;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL shim_GetInstanceProcAddr(
    VkInstance instance, const char *pName) {
  if (!pName) return NULL;
  if (strcmp(pName, "vkGetInstanceProcAddr") == 0) return (PFN_vkVoidFunction)shim_GetInstanceProcAddr;
  if (strcmp(pName, "vkGetDeviceProcAddr") == 0)   return (PFN_vkVoidFunction)shim_GetDeviceProcAddr;
  if (strcmp(pName, "vkEnumerateInstanceVersion") == 0) return (PFN_vkVoidFunction)shim_EnumerateInstanceVersion;
  if (strcmp(pName, "vkEnumerateInstanceLayerProperties") == 0) return (PFN_vkVoidFunction)shim_EnumerateInstanceLayerProperties;
  if (strcmp(pName, "vkEnumerateInstanceExtensionProperties") == 0) return (PFN_vkVoidFunction)shim_EnumerateInstanceExtensionProperties;
  if (strcmp(pName, "vkCreateInstance") == 0) return (PFN_vkVoidFunction)shim_CreateInstance;
  if (strcmp(pName, "vkDestroyInstance") == 0) return (PFN_vkVoidFunction)shim_DestroyInstance;
  if (strcmp(pName, "vkCreateAndroidSurfaceKHR") == 0) return (PFN_vkVoidFunction)shim_CreateAndroidSurfaceKHR;
  if (strcmp(pName, "vkDestroySurfaceKHR") == 0 && instance)
    return (PFN_vkVoidFunction)shim_DestroySurfaceKHR;
  if (strcmp(pName, "vkEnumeratePhysicalDevices") == 0) return (PFN_vkVoidFunction)shim_EnumeratePhysicalDevices;
  if (strcmp(pName, "vkCreateDevice") == 0) return (PFN_vkVoidFunction)shim_CreateDevice;
  if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0 && instance)
    return (PFN_vkVoidFunction)shim_GetPhysicalDeviceSurfaceCapabilitiesKHR;
  if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0 && instance) {
    if (!pfn_real_GetSfcFmts)
      pfn_real_GetSfcFmts = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)
          vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    return pfn_real_GetSfcFmts ? (PFN_vkVoidFunction)shim_GetPhysicalDeviceSurfaceFormatsKHR : NULL;
  }
  if (strcmp(pName, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0 && instance)
    return (PFN_vkVoidFunction)shim_GetPhysicalDeviceSurfacePresentModesKHR;
  if (strcmp(pName, "vkCreateSwapchainKHR") == 0 && instance) {
    PFN_vkVoidFunction real = vkGetInstanceProcAddr(instance, pName);
    if (real) pfn_real_CreateSwap = (PFN_vkCreateSwapchainKHR)real;
    return real ? (PFN_vkVoidFunction)shim_CreateSwapchainKHR : NULL;
  }
  if (strcmp(pName, "vkDestroySwapchainKHR") == 0 && instance) {
    PFN_vkVoidFunction real = vkGetInstanceProcAddr(instance, pName);
    if (real) pfn_real_DestroySwap = (PFN_vkDestroySwapchainKHR)real;
    return real ? (PFN_vkVoidFunction)shim_DestroySwapchainKHR : NULL;
  }
  if (strcmp(pName, "vkQueuePresentKHR") == 0 && instance) {
    PFN_vkVoidFunction real = vkGetInstanceProcAddr(instance, pName);
    if (real) pfn_real_QueuePres = (PFN_vkQueuePresentKHR)real;
    return real ? (PFN_vkVoidFunction)shim_QueuePresentKHR : NULL;
  }

  PFN_vkVoidFunction fn = vkGetInstanceProcAddr(instance, pName);
  if (!fn)
    debugPrintf("[vk] GetInstanceProcAddr(%p, %s) -> NULL\n", (void *)instance, pName);
  return fn;
}

void *vk_bridge_dlsym(const char *symbol) {
  if (!symbol) return NULL;
  void *p = (void *)shim_GetInstanceProcAddr(VK_NULL_HANDLE, symbol);
  if (p) debugPrintf("[vk] dlsym(%s) -> %p [vk_bridge]\n", symbol, p);
  else   debugPrintf("[vk] dlsym(%s) -> NULL\n", symbol);
  return p;
}

/* Mesa fossilize_db.c calls POSIX flockfile/funlockfile which newlib omits
 * unless _POSIX_THREADS stdio locking is built in. Provide a clean recursive
 * mutex lock for Mesa's shader-cache DB file operations. */
static pthread_mutex_t g_stdio_flock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

void flockfile(FILE *f) {
  (void)f;
  pthread_mutex_lock(&g_stdio_flock);
}

void funlockfile(FILE *f) {
  (void)f;
  pthread_mutex_unlock(&g_stdio_flock);
}

int ftrylockfile(FILE *f) {
  (void)f;
  return pthread_mutex_trylock(&g_stdio_flock);
}
#endif /* MISIDE_USE_VULKAN */
