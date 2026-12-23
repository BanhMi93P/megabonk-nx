/* vk_bridge.h -- Vulkan-to-Switch-NVK bridge for MiSide (libvulkan.so shim).
 *
 * MiSide 1.3 Android is Vulkan-only (BuildSettings.m_GraphicsAPIs = [21], 100%
 * SPIR-V shaders). This bridge exposes Mesa 26.2.4 NVK (libvulkan.a) to
 * libunity.so via dlopen("libvulkan.so") / dlsym(), translating
 * VK_KHR_android_surface -> VK_NN_vi_surface and logging all instance/device/
 * swapchain bring-up events.
 *
 * MIT.
 */
#ifndef VK_BRIDGE_H
#define VK_BRIDGE_H

#define VK_BRIDGE_HANDLE ((void *)0x564B0001ULL)

void *vk_bridge_dlsym(const char *symbol);

#endif /* VK_BRIDGE_H */
