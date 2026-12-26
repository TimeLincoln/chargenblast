# Vulkan headers

`vulkan/vulkan.h`, `vulkan/vulkan_core.h`, `vulkan/vk_platform.h` and `vk_video/*.h` are the Khronos Group's Vulkan headers (header version 370),
copied unchanged, so that the build does not need the system's. They are licensed Apache-2.0 OR MIT (the licence is in each file's
header); `runtime/gfx_vk.c` loads the Vulkan library at run time through SDL and links nothing from it.
