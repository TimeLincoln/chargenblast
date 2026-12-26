/* gfx_vk.c: the drawing backend for Vulkan 1.0 (gfx.h), the same drawing as gfx_gl.c: no OpenGL, so a device that has Vulkan
   and not OpenGL (Android, ARM boards) runs it. The library is loaded through SDL (no link to it).

   The pictures are rows top first throughout (the shader's y runs down), so nothing is flipped on its way out.

   Work is recorded into two command buffers. The main one takes the texture uploads, a render (a pass), the read-backs: it is
   submitted at the end of each, and the next one to open waits for it, so the staging memory, the vertex buffer and the fog
   uniforms it used are free again. The second one only copies the picture into the swapchain image (swap). The windows' pictures
   are kept in TRANSFER_SRC layout at rest, so that a copy or a blit can take them. */
#include "gfx.h"

#if defined(__has_include) && !defined(__APPLE__)
#if __has_include(<vulkan/vulkan.h>)
#define HAVE_VK 1
#endif
#endif

#ifndef HAVE_VK
static int vk_init(SDL_Window *w) { (void)w; fprintf(stderr, "no Vulkan in this build\n"); return 0; }
const struct gfx_ops gfx_vk_ops = {"Vulkan", 0, vk_init};
#else

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <SDL3/SDL_vulkan.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port.h"

#define GLOBAL_FNS(X) X(CreateInstance) X(EnumerateInstanceExtensionProperties)
#define INSTANCE_FNS(X) X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) \
    X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceFormatProperties) \
    X(EnumerateDeviceExtensionProperties) X(CreateDevice) X(GetDeviceProcAddr) X(GetPhysicalDeviceSurfaceSupportKHR) \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) X(GetPhysicalDeviceSurfacePresentModesKHR) \
    X(DestroySurfaceKHR)
#define DEVICE_FNS(X) X(DestroyDevice) X(GetDeviceQueue) X(QueueSubmit) X(DeviceWaitIdle) X(AllocateMemory) X(MapMemory) \
    X(BindImageMemory) X(BindBufferMemory) X(GetImageMemoryRequirements) X(GetBufferMemoryRequirements) X(CreateFence) \
    X(ResetFences) X(WaitForFences) X(CreateSemaphore) X(DestroySemaphore) X(CreateImage) X(DestroyImage) X(CreateImageView) \
    X(DestroyImageView) X(CreateBuffer) X(DestroyBuffer) X(FreeMemory) X(CreateSampler) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreateRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateDescriptorSetLayout) X(CreatePipelineLayout) \
    X(CreateGraphicsPipelines) X(CreateDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateCommandPool) \
    X(AllocateCommandBuffers) X(ResetCommandBuffer) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdPipelineBarrier) \
    X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CmdBlitImage) X(CmdClearColorImage) X(CmdBeginRenderPass) \
    X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindVertexBuffers) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdSetViewport) \
    X(CmdSetScissor) X(CmdDraw) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) \
    X(QueuePresentKHR)

#define DECLARE(n) static PFN_vk##n vk##n;
GLOBAL_FNS(DECLARE) INSTANCE_FNS(DECLARE) DEVICE_FNS(DECLARE)
static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr_;

static const uint32_t vs_spv[] =
#include "shaders/gfx_vert.inc"
;
static const uint32_t fs_spv[] =
#include "shaders/gfx_frag.inc"
;

#define MAX_TEX 8192
#define MAX_SWAP 8

static VkInstance inst;
static VkSurfaceKHR surf;
static VkPhysicalDevice phys;
static VkDevice dev;
static VkQueue queue;
static uint32_t qfam;
static VkPhysicalDeviceMemoryProperties memprops;
static VkDeviceSize copy_align = 256;
static VkFormat depth_format;
static VkImageAspectFlags depth_aspect;

/* the swapchain */
static VkSwapchainKHR swapchain;
static VkFormat sc_format;
static VkPresentModeKHR sc_mode, sc_modes[16];
static uint32_t sc_nmodes;
static int sc_w, sc_h;
static uint32_t sc_n;
static VkImage sc_img[MAX_SWAP];
static VkSemaphore sc_done[MAX_SWAP], sc_acquired;

static VkCommandPool pool;
static VkCommandBuffer main_cb, present_cb;
static VkFence main_fence, present_fence;
static int main_open, main_inflight, present_inflight, in_pass;

static VkRenderPass render_pass;
static VkDescriptorSetLayout set_layout[3];
static VkPipelineLayout pipe_layout;
static VkShaderModule vs_mod, fs_mod;
static VkPipeline pipes[65][8][2];
static VkDescriptorPool desc_pool;
static VkDescriptorSet fog_set, sampler_set[2][3][3];
static VkSampler samplers[2][3][3];

static void fail(const char *what, VkResult r)
{
    fprintf(stderr, PORT_NAME ": Vulkan: %s: %d\n", what, (int)r);
    exit(2);
}
#define VKOK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) fail(#call, r_); } while (0)

/* --- memory ----------------------------------------------------------------------------------------------------------- */

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < memprops.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (memprops.memoryTypes[i].propertyFlags & want) == want)
            return i;
    return ~0u;
}

struct buf { VkBuffer b; VkDeviceMemory m; uint8_t *p; VkDeviceSize cap; };

/* a host-visible buffer (mapped, kept so) */
static void make_buf(struct buf *b, VkDeviceSize size, VkBufferUsageFlags usage, int cached)
{
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, size, usage, VK_SHARING_MODE_EXCLUSIVE};
    VKOK(vkCreateBuffer(dev, &bi, 0, &b->b));
    VkMemoryRequirements r;
    vkGetBufferMemoryRequirements(dev, b->b, &r);
    uint32_t t = ~0u;
    if (cached)
        t = memory_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (t == ~0u)
        t = memory_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (t == ~0u)
        fail("no host-visible memory", VK_ERROR_OUT_OF_HOST_MEMORY);
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, r.size, t};
    VKOK(vkAllocateMemory(dev, &ai, 0, &b->m));
    VKOK(vkBindBufferMemory(dev, b->b, b->m, 0));
    VKOK(vkMapMemory(dev, b->m, 0, VK_WHOLE_SIZE, 0, (void **)&b->p));
    b->cap = size;
}

static void free_buf(struct buf *b)
{
    if (b->b) {
        vkDestroyBuffer(dev, b->b, 0);
        vkFreeMemory(dev, b->m, 0);
    }
    memset(b, 0, sizeof *b);
}

/* the staging memory for uploads: chunks used from the start after each wait, bumped through */
static struct buf stage[16];
static int nstage, cur_stage;
static VkDeviceSize stage_used;

static uint8_t *stage_alloc(VkDeviceSize n, VkBuffer *buf, VkDeviceSize *off)
{
    for (;;) {
        if (cur_stage < nstage) {
            VkDeviceSize at = (stage_used + copy_align - 1) / copy_align * copy_align;
            if (at + n <= stage[cur_stage].cap) {
                stage_used = at + n;
                *buf = stage[cur_stage].b;
                *off = at;
                return stage[cur_stage].p + at;
            }
            cur_stage++, stage_used = 0;
            continue;
        }
        if (nstage >= 16)
            fail("staging memory", VK_ERROR_OUT_OF_HOST_MEMORY);
        make_buf(&stage[nstage++], n > (16u << 20) ? n : (16u << 20), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0);
    }
}

/* images live in big device-local blocks: a driver allows few allocations (4096 at least), and a game has many textures */
struct block { VkDeviceMemory m; VkDeviceSize size, used; uint32_t type; };
static struct block blocks[64];
static int nblocks;

struct img {
    VkImage image;
    VkImageView view;
    VkDeviceMemory mem;
    VkDeviceSize off, cap;      /* where its memory is, and how much room there is there (kept when it is made again) */
    int w, h;
    VkFormat format;
};

static void place(struct img *im, const VkMemoryRequirements *r)
{
    if (im->mem && im->cap >= r->size && im->off % r->alignment == 0)       /* the room it had */
        return;
    uint32_t t = memory_type(r->memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (t == ~0u)
        t = memory_type(r->memoryTypeBits, 0);
    for (int i = 0; i < nblocks; i++) {
        struct block *b = &blocks[i];
        VkDeviceSize at = (b->used + r->alignment - 1) / r->alignment * r->alignment;
        if (b->type == t && at + r->size <= b->size) {
            b->used = at + r->size;
            im->mem = b->m, im->off = at, im->cap = r->size;
            return;
        }
    }
    if (nblocks >= 64)
        fail("image memory", VK_ERROR_OUT_OF_DEVICE_MEMORY);
    struct block *b = &blocks[nblocks++];
    b->size = r->size > (64u << 20) ? r->size : (64u << 20);
    b->type = t;
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, b->size, t};
    VKOK(vkAllocateMemory(dev, &ai, 0, &b->m));
    b->used = r->size;
    im->mem = b->m, im->off = 0, im->cap = r->size;
}

/* (re)make an image of w x h; the caller has seen that nothing is using the old one */
static void make_image(struct img *im, int w, int h, VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect)
{
    if (im->image) {
        vkDestroyImageView(dev, im->view, 0);
        vkDestroyImage(dev, im->image, 0);
    }
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = (VkExtent3D){(uint32_t)w, (uint32_t)h, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VKOK(vkCreateImage(dev, &ci, 0, &im->image));
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(dev, im->image, &r);
    place(im, &r);
    VKOK(vkBindImageMemory(dev, im->image, im->mem, im->off));
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = im->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange = (VkImageSubresourceRange){aspect, 0, 1, 0, 1};
    VKOK(vkCreateImageView(dev, &vi, 0, &im->view));
    im->w = w, im->h = h, im->format = format;
}

/* --- command buffers --------------------------------------------------------------------------------------------------- */

static void wait_present(void)
{
    if (present_inflight) {
        VKOK(vkWaitForFences(dev, 1, &present_fence, VK_TRUE, UINT64_MAX));
        present_inflight = 0;
    }
}

static void sync_main(void)
{
    if (main_inflight) {
        VKOK(vkWaitForFences(dev, 1, &main_fence, VK_TRUE, UINT64_MAX));
        main_inflight = 0;
    }
    cur_stage = 0, stage_used = 0;
}

static void begin_cb(VkCommandBuffer cb)
{
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VKOK(vkResetCommandBuffer(cb, 0));
    VKOK(vkBeginCommandBuffer(cb, &bi));
    /* all that was submitted before is done before this: the images and buffers it used are free to be written or read again */
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, 0, 0, 0);
}

static VkCommandBuffer open_main(void)
{
    if (!main_open) {
        sync_main();
        begin_cb(main_cb);
        main_open = 1;
    }
    return main_cb;
}

static void submit_main(int wait)
{
    if (!main_open)
        return;
    VKOK(vkEndCommandBuffer(main_cb));
    VKOK(vkResetFences(dev, 1, &main_fence));
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 0, 0, 0, 1, &main_cb};
    VKOK(vkQueueSubmit(queue, 1, &si, main_fence));
    main_open = 0;
    main_inflight = 1;
    if (wait)
        sync_main();
}

static void layout(VkCommandBuffer cb, VkImage im, VkImageLayout from, VkImageLayout to, VkImageAspectFlags aspect)
{
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im;
    b.subresourceRange = (VkImageSubresourceRange){aspect, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &b);
}

/* --- textures --------------------------------------------------------------------------------------------------------- */

struct tex { struct img im; VkDescriptorSet set; };
static struct tex texs[MAX_TEX];     /* 0 is the white pixel */
static unsigned ntex = 1;

static void tex_describe(struct tex *t)
{
    VkDescriptorImageInfo ii = {0, t->im.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, t->set, 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii};
    vkUpdateDescriptorSets(dev, 1, &w, 0, 0);
}

static void vk_texture(unsigned *handle, int w, int h, const uint32_t *rgba)
{
    if (in_pass) {
        fprintf(stderr, PORT_NAME ": Vulkan: a texture changed during a render, left as it was\n");
        return;
    }
    if (!*handle) {
        if (ntex >= MAX_TEX) {
            fprintf(stderr, PORT_NAME ": Vulkan: too many textures\n");
            return;
        }
        *handle = ntex++;
    }
    struct tex *t = &texs[*handle];
    VkCommandBuffer cb = open_main();            /* waits for the work that may be using the old picture */
    int fresh = !t->set;
    if (fresh) {
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, desc_pool, 1, &set_layout[1]};
        VKOK(vkAllocateDescriptorSets(dev, &ai, &t->set));
    }
    if (fresh || t->im.w != w || t->im.h != h) {
        make_image(&t->im, w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        tex_describe(t);
    }
    VkBuffer sb;
    VkDeviceSize so;
    memcpy(stage_alloc((VkDeviceSize)w * h * 4, &sb, &so), rgba, (size_t)w * h * 4);
    layout(cb, t->im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {(uint32_t)w, (uint32_t)h, 1}};
    vkCmdCopyBufferToImage(cb, sb, t->im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    layout(cb, t->im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
}

/* --- renders ---------------------------------------------------------------------------------------------------------- */

struct target { struct img color, depth; VkFramebuffer fb; };
static struct target game, rtt;
static int last_w, last_h;                    /* the game's picture's size in its target */
static int pass_w, pass_h;
static struct buf vbuf, ubuf, rbuf;           /* the vertices; the fog; read-backs */

struct pc {
    float screen[2], squeeze, anchor, alpha_ref;
    int32_t alpha_test, shade, fog, textured, ignore_tex_alpha, pad[2];
};
static float scene_w, scene_h;

static void target_size(struct target *t, int w, int h)
{
    if (t->fb && w <= t->color.w && h <= t->color.h)
        return;
    wait_present();                           /* the window's copy may read the old picture */
    if (t->fb)
        vkDestroyFramebuffer(dev, t->fb, 0);
    w = w > t->color.w ? w : t->color.w;
    h = h > t->color.h ? h : t->color.h;
    make_image(&t->color, w, h, VK_FORMAT_R8G8B8A8_UNORM,
               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    make_image(&t->depth, w, h, depth_format, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depth_aspect);
    VkImageView views[2] = {t->color.view, t->depth.view};
    VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, render_pass, 2, views, (uint32_t)w, (uint32_t)h, 1};
    VKOK(vkCreateFramebuffer(dev, &fi, 0, &t->fb));
}

static struct target *cur;
static VkPipeline last_pipe;
static int last_tex, last_sampler, last_scissor;

static void vk_pass_begin(int to_texture, int w, int h, const float bg[3])
{
    VkCommandBuffer cb = open_main();
    cur = to_texture ? &rtt : &game;
    target_size(cur, w, h);
    if (!to_texture)
        last_w = w, last_h = h;
    pass_w = w, pass_h = h;
    VkClearValue clear[2];
    memset(clear, 0, sizeof clear);
    clear[0].color.float32[0] = bg[0], clear[0].color.float32[1] = bg[1], clear[0].color.float32[2] = bg[2], clear[0].color.float32[3] = 1.0f;
    clear[1].depthStencil.depth = 0.0f;
    VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, render_pass, cur->fb,
                                {{0, 0}, {(uint32_t)cur->color.w, (uint32_t)cur->color.h}}, 2, clear};
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = {0, 0, (float)w, (float)h, 0.0f, 1.0f};
    vkCmdSetViewport(cb, 0, 1, &vp);
    VkRect2D sc = {{0, 0}, {(uint32_t)w, (uint32_t)h}};
    vkCmdSetScissor(cb, 0, 1, &sc);
    in_pass = 1;
    last_pipe = 0, last_tex = -1, last_sampler = -1, last_scissor = 0;
}

struct fogu { int32_t table[128]; float density[4], color[4], vertex[4]; };

static void vk_scene(float sw, float sh, const struct gfx_fog *fog, const struct rvert *v, unsigned n)
{
    VkCommandBuffer cb = main_cb;
    VkDeviceSize bytes = (VkDeviceSize)sizeof *v * n;
    if (vbuf.cap < bytes) {                   /* nothing recorded uses it: this pass is the first to take it after the last wait */
        free_buf(&vbuf);
        make_buf(&vbuf, bytes + bytes / 2 + 4096, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, 0);
    }
    memcpy(vbuf.p, v, bytes);
    struct fogu *u = (struct fogu *)ubuf.p;
    memcpy(u->table, fog->table, sizeof u->table);
    u->density[0] = fog->density;
    for (int k = 0; k < 3; k++)
        u->color[k] = fog->color[k], u->vertex[k] = fog->vertex_color[k];
    scene_w = sw, scene_h = sh;
    VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cb, 0, 1, &vbuf.b, &zero);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout, 0, 1, &fog_set, 0, 0);
}

static const VkBlendFactor src_factor[8] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR,
                                            VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA};
static const VkBlendFactor dst_factor[8] = {VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR,
                                            VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA};
static const VkCompareOp compare[8] = {VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL,
                                       VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_ALWAYS};

/* the pipeline for a blend (0 none, else 1 + src * 8 + dst), a depth compare and whether it writes: made when first wanted */
static VkPipeline pipeline(int blend, int func, int write)
{
    VkPipeline *slot = &pipes[blend][func][write];
    if (*slot)
        return *slot;
    VkPipelineShaderStageCreateInfo st[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main"},
    };
    VkVertexInputBindingDescription bind = {0, sizeof(struct rvert), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription at[6] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, 12},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, 20},
        {3, 0, VK_FORMAT_R8G8B8A8_UNORM, 24},
        {4, 0, VK_FORMAT_R32_SFLOAT, 28},
        {5, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(struct rvert, box)},
    };
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, 1, &bind, 6, at};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0};
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = write ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = compare[func];
    VkPipelineColorBlendAttachmentState ba = {0};
    ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (blend) {
        ba.blendEnable = VK_TRUE;
        ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = src_factor[(blend - 1) >> 3];
        ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = dst_factor[(blend - 1) & 7];
        ba.colorBlendOp = ba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 2, dyn};
    VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2;
    pi.pStages = st;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &dy;
    pi.layout = pipe_layout;
    pi.renderPass = render_pass;
    VKOK(vkCreateGraphicsPipelines(dev, 0, 1, &pi, 0, slot));
    return *slot;
}

static void vk_draw(const struct gfx_state *s, unsigned first, unsigned count)
{
    VkCommandBuffer cb = main_cb;
    VkPipeline p = pipeline(s->blend ? 1 + (s->src & 7) * 8 + (s->dst & 7) : 0, s->depth_func & 7, s->depth_write != 0);
    if (p != last_pipe)
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, last_pipe = p);
    unsigned handle = s->texture < ntex ? s->texture : 0;
    if ((int)handle != last_tex) {
        struct tex *t = handle && texs[handle].set ? &texs[handle] : &texs[0];
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout, 1, 1, &t->set, 0, 0);
        last_tex = (int)handle;
    }
    int sk = (s->filter ? 1 : 0) * 9 + s->wrap_u * 3 + s->wrap_v;
    if (sk != last_sampler) {
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout, 2, 1, &sampler_set[s->filter ? 1 : 0][s->wrap_u % 3][s->wrap_v % 3], 0, 0);
        last_sampler = sk;
    }
    if (s->scissor || last_scissor) {
        VkRect2D r = {{0, 0}, {(uint32_t)pass_w, (uint32_t)pass_h}};
        if (s->scissor) {
            int x0 = s->sx < 0 ? 0 : s->sx, y0 = s->sy < 0 ? 0 : s->sy;
            int x1 = s->sx + s->sw > pass_w ? pass_w : s->sx + s->sw, y1 = s->sy + s->sh > pass_h ? pass_h : s->sy + s->sh;
            r.offset.x = x0, r.offset.y = y0;
            r.extent.width = x1 > x0 ? (uint32_t)(x1 - x0) : 0, r.extent.height = y1 > y0 ? (uint32_t)(y1 - y0) : 0;
        }
        vkCmdSetScissor(cb, 0, 1, &r);
        last_scissor = s->scissor;
    }
    struct pc pc = {{scene_w, scene_h}, s->squeeze, s->anchor, s->alpha_ref, s->alpha_test, s->shade, s->fog, s->textured, s->ignore_tex_alpha, {0, 0}};
    vkCmdPushConstants(cb, pipe_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(cb, count, 1, first, 0);
}

static void vk_pass_end(void)
{
    vkCmdEndRenderPass(main_cb);     /* the picture is left in TRANSFER_SRC layout */
    in_pass = 0;
    submit_main(0);
}

/* --- the pictures going out ------------------------------------------------------------------------------------------- */

/* what the window shows after the next swap: a picture (the game's, or the OSD's and the filters' made one), and where it goes */
static struct { VkImage image; int w, h, x, y, vw, vh; VkFilter filter; } win_src;
static struct img shown, grabbed;      /* a picture from show(); a scaled copy for grab() */

static void blit(VkCommandBuffer cb, VkImage src, int sw, int sh, VkImage dst, int x, int y, int vw, int vh, VkFilter filter)
{
    VkImageBlit b;
    memset(&b, 0, sizeof b);
    b.srcSubresource = b.dstSubresource = (VkImageSubresourceLayers){VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    b.srcOffsets[1] = (VkOffset3D){sw, sh, 1};
    b.dstOffsets[0] = (VkOffset3D){x, y, 0};
    b.dstOffsets[1] = (VkOffset3D){x + vw, y + vh, 1};
    vkCmdBlitImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, filter);
}

static void clear_black(VkCommandBuffer cb, VkImage im)
{
    VkClearColorValue black = {{0, 0, 0, 1}};
    VkImageSubresourceRange r = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &r);
}

static void need_buf(struct buf *b, VkDeviceSize n)
{
    if (b->cap < n) {
        free_buf(b);
        make_buf(b, n, VK_BUFFER_USAGE_TRANSFER_DST_BIT, 1);
    }
}

/* a w x h copy of an image's pixels to the host, once the commands before are done: the picture's 0xAARRGGBB */
static const uint32_t *read_image(VkCommandBuffer cb, VkImage im, int w, int h)
{
    need_buf(&rbuf, (VkDeviceSize)w * h * 4);
    VkBufferImageCopy c = {0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {(uint32_t)w, (uint32_t)h, 1}};
    vkCmdCopyImageToBuffer(cb, im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rbuf.b, 1, &c);
    submit_main(1);
    return (const uint32_t *)rbuf.p;
}

static void vk_present(int fw, int fh, int x, int y, int vw, int vh)
{
    win_src.image = game.color.image;
    win_src.w = fw, win_src.h = fh, win_src.x = x, win_src.y = y, win_src.vw = vw, win_src.vh = vh;
    win_src.filter = fw == vw && fh == vh ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

/* the retro filters: a pass of their own over the game's picture, drawn into a window-sized picture that the window's copy then takes */
static const uint32_t fvs_spv[] =
#include "shaders/filter_vert.inc"
;
static const uint32_t ffs_spv[] =
#include "shaders/filter_frag.inc"
;

static void vk_filter(int fw, int fh, int x, int y, int vw, int vh, const struct gfx_filter *f)
{
    static VkRenderPass fpass;
    static VkDescriptorSetLayout fsl;
    static VkPipelineLayout fpl;
    static VkPipeline fpipe;
    static VkDescriptorSet fset;
    static VkSampler fsampler;
    static VkFramebuffer ffb;
    static struct img filt;
    if (!fpipe) {
        VkAttachmentDescription at = {0};
        at.format = VK_FORMAT_R8G8B8A8_UNORM;
        at.samples = VK_SAMPLE_COUNT_1_BIT;
        at.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        at.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        at.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &cref};
        VkSubpassDependency dep = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, 0};   /* the window's copy comes after, in the next submit */
        VkRenderPassCreateInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 1, &at, 1, &sub, 1, &dep};
        VKOK(vkCreateRenderPass(dev, &ri, 0, &fpass));
        VkDescriptorSetLayoutBinding b = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT};
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, &b};
        VKOK(vkCreateDescriptorSetLayout(dev, &li, 0, &fsl));
        VkPushConstantRange pr = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 48};
        VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &fsl, 1, &pr};
        VKOK(vkCreatePipelineLayout(dev, &pli, 0, &fpl));
        VkDescriptorPoolSize ps = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, 1, 1, &ps};
        VkDescriptorPool fdp;
        VKOK(vkCreateDescriptorPool(dev, &dp, 0, &fdp));
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, fdp, 1, &fsl};
        VKOK(vkAllocateDescriptorSets(dev, &ai, &fset));
        VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = 0.25f;
        VKOK(vkCreateSampler(dev, &sci, 0, &fsampler));
        VkShaderModule vm, fm;
        VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof fvs_spv, fvs_spv};
        VKOK(vkCreateShaderModule(dev, &mi, 0, &vm));
        mi.codeSize = sizeof ffs_spv, mi.pCode = ffs_spv;
        VKOK(vkCreateShaderModule(dev, &mi, 0, &fm));
        VkPipelineShaderStageCreateInfo st[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, vm, "main"},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fm, "main"},
        };
        VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
        VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0};
        VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, VK_SAMPLE_COUNT_1_BIT};
        VkPipelineColorBlendAttachmentState ba = {0};
        ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cbs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, 1, &ba};
        VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 2, dyn};
        VkGraphicsPipelineCreateInfo pi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pi.stageCount = 2, pi.pStages = st, pi.pVertexInputState = &vi, pi.pInputAssemblyState = &ia, pi.pViewportState = &vp;
        pi.pRasterizationState = &rs, pi.pMultisampleState = &ms, pi.pColorBlendState = &cbs, pi.pDynamicState = &dy;
        pi.layout = fpl, pi.renderPass = fpass;
        VKOK(vkCreateGraphicsPipelines(dev, 0, 1, &pi, 0, &fpipe));
    }
    int w, h;
    SDL_GetWindowSizeInPixels(port_window, &w, &h);
    VkCommandBuffer cb = open_main();
    if (!ffb || filt.w != w || filt.h != h) {
        wait_present();                               /* the window's copy may be reading the old one */
        if (ffb)
            vkDestroyFramebuffer(dev, ffb, 0);
        make_image(&filt, w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
        VkFramebufferCreateInfo fi = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, fpass, 1, &filt.view, (uint32_t)w, (uint32_t)h, 1};
        VKOK(vkCreateFramebuffer(dev, &fi, 0, &ffb));
    }
    VkDescriptorImageInfo ii = {fsampler, game.color.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, fset, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii};
    vkUpdateDescriptorSets(dev, 1, &wr, 0, 0);
    layout(cb, game.color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkClearValue clear;
    memset(&clear, 0, sizeof clear);
    clear.color.float32[3] = 1.0f;
    VkRenderPassBeginInfo bi = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, fpass, ffb, {{0, 0}, {(uint32_t)w, (uint32_t)h}}, 1, &clear};
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, fpipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, fpl, 0, 1, &fset, 0, 0);
    VkViewport vp = {(float)x, (float)y, (float)vw, (float)vh, 0.0f, 1.0f};
    vkCmdSetViewport(cb, 0, 1, &vp);
    VkRect2D sc = {{0, 0}, {(uint32_t)w, (uint32_t)h}};
    vkCmdSetScissor(cb, 0, 1, &sc);
    float pcv[12] = {(float)f->scaler, f->scanlines, (float)f->size, f->mask, 0.28f * f->curve, (float)fw, (float)fh, 0.0f,
                     1.0f / game.color.w, 1.0f / game.color.h, 0.0f, 0.0f};
    vkCmdPushConstants(cb, fpl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pcv, pcv);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRenderPass(cb);
    layout(cb, game.color.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    submit_main(0);
    win_src.image = filt.image;
    win_src.w = w, win_src.h = h, win_src.x = 0, win_src.y = 0, win_src.vw = w, win_src.vh = h;
    win_src.filter = VK_FILTER_NEAREST;
}

static void vk_grab(uint32_t *px, int w, int h)
{
    VkCommandBuffer cb = open_main();
    if (grabbed.w != w || grabbed.h != h) {
        make_image(&grabbed, w, h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    layout(cb, grabbed.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    blit(cb, game.color.image, last_w, last_h, grabbed.image, 0, 0, w, h, VK_FILTER_LINEAR);
    layout(cb, grabbed.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    memcpy(px, read_image(cb, grabbed.image, w, h), (size_t)w * h * 4);
}

static void vk_show(const uint32_t *px, int w, int h, int win_w, int win_h)
{
    VkCommandBuffer cb = open_main();
    if (shown.w != w || shown.h != h) {
        wait_present();
        make_image(&shown, w, h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    VkBuffer sb;
    VkDeviceSize so;
    memcpy(stage_alloc((VkDeviceSize)w * h * 4, &sb, &so), px, (size_t)w * h * 4);
    layout(cb, shown.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {(uint32_t)w, (uint32_t)h, 1}};
    vkCmdCopyBufferToImage(cb, sb, shown.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    layout(cb, shown.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    submit_main(0);
    int vw = win_w, vh = win_h;
    if (win_w * h > win_h * w)
        vw = win_h * w / h;
    else
        vh = win_w * h / w;
    win_src.image = shown.image;
    win_src.w = w, win_src.h = h, win_src.x = (win_w - vw) / 2, win_src.y = (win_h - vh) / 2, win_src.vw = vw, win_src.vh = vh;
    win_src.filter = VK_FILTER_LINEAR;
}

static void vk_read_target(uint32_t *out, int w, int h)
{
    VkCommandBuffer cb = open_main();
    memcpy(out, read_image(cb, rtt.color.image, w, h), (size_t)w * h * 4);   /* RGBA bytes, as they are */
}

static void vk_screenshot(unsigned char *rgb, int w, int h)
{
    if (!win_src.image)
        return;
    VkCommandBuffer cb = open_main();
    static struct img shot;
    if (shot.w != w || shot.h != h)
        make_image(&shot, w, h, VK_FORMAT_B8G8R8A8_UNORM, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    layout(cb, shot.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    clear_black(cb, shot.image);
    if (win_src.vw > 0 && win_src.vh > 0)
        blit(cb, win_src.image, win_src.w, win_src.h, shot.image, win_src.x, win_src.y, win_src.vw, win_src.vh, win_src.filter);
    layout(cb, shot.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    const uint32_t *p = read_image(cb, shot.image, w, h);
    for (int i = 0; i < w * h; i++)
        rgb[i * 3] = (p[i] >> 16) & 255, rgb[i * 3 + 1] = (p[i] >> 8) & 255, rgb[i * 3 + 2] = p[i] & 255;
}

/* --- the swapchain ---------------------------------------------------------------------------------------------------- */

static int make_swapchain(void)
{
    int w, h;
    SDL_GetWindowSizeInPixels(port_window, &w, &h);
    VkSurfaceCapabilitiesKHR caps;
    VKOK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys, surf, &caps));
    if (caps.currentExtent.width != 0xFFFFFFFFu)
        w = (int)caps.currentExtent.width, h = (int)caps.currentExtent.height;
    if (w < (int)caps.minImageExtent.width) w = (int)caps.minImageExtent.width;
    if (h < (int)caps.minImageExtent.height) h = (int)caps.minImageExtent.height;
    if (w > (int)caps.maxImageExtent.width) w = (int)caps.maxImageExtent.width;
    if (h > (int)caps.maxImageExtent.height) h = (int)caps.maxImageExtent.height;
    if (w <= 0 || h <= 0)
        return 0;                                       /* minimised */
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        fprintf(stderr, PORT_NAME ": Vulkan: the window cannot be copied to\n");
        return -1;
    }
    VkSwapchainKHR old = swapchain;
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surf;
    ci.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount && ci.minImageCount > caps.maxImageCount)
        ci.minImageCount = caps.maxImageCount;
    if (ci.minImageCount > MAX_SWAP)
        ci.minImageCount = MAX_SWAP;
    ci.imageFormat = sc_format;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = (VkExtent2D){(uint32_t)w, (uint32_t)h};
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                      : (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ? VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
                      : VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    ci.presentMode = sc_mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = old;
    if (old) {
        wait_present();
        VKOK(vkDeviceWaitIdle(dev));
    }
    VKOK(vkCreateSwapchainKHR(dev, &ci, 0, &swapchain));
    if (old)
        vkDestroySwapchainKHR(dev, old, 0);
    sc_n = MAX_SWAP;
    VKOK(vkGetSwapchainImagesKHR(dev, swapchain, &sc_n, sc_img));
    for (uint32_t i = 0; i < sc_n; i++)
        if (!sc_done[i]) {
            VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VKOK(vkCreateSemaphore(dev, &si, 0, &sc_done[i]));
        }
    sc_w = w, sc_h = h;
    return 1;
}

/* how the window is presented: with vsync the display's own pace (FIFO); without, not tearing where the display can avoid it
   (mailbox, else immediate). PORT_VK_PRESENT=immediate|fifo still decides the unsynced one */
static void choose_mode(int vsync)
{
    const char *pm = getenv("PORT_VK_PRESENT");
    sc_mode = VK_PRESENT_MODE_FIFO_KHR;
    VkPresentModeKHR order[3] = {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR};
    if (vsync || (pm && !strcmp(pm, "fifo")))
        order[0] = order[1] = VK_PRESENT_MODE_FIFO_KHR;
    else if (pm && !strcmp(pm, "immediate"))
        order[0] = VK_PRESENT_MODE_IMMEDIATE_KHR, order[1] = VK_PRESENT_MODE_MAILBOX_KHR;
    for (int k = 0; k < 3; k++) {
        int have = 0;
        for (uint32_t i = 0; i < sc_nmodes; i++)
            have |= sc_modes[i] == order[k];
        if (have) {
            sc_mode = order[k];
            break;
        }
    }
}

static void vk_set_vsync(int on)
{
    VkPresentModeKHR before = sc_mode;
    choose_mode(on);
    if (sc_mode != before)
        sc_w = 0;                                     /* the swapchain is made again, in the new mode, at the next swap */
}

static void vk_swap(void)
{
    if (!win_src.image)
        return;
    int w, h;
    SDL_GetWindowSizeInPixels(port_window, &w, &h);
    if (!swapchain || w != sc_w || h != sc_h) {
        if (make_swapchain() <= 0)
            goto done;
    }
    uint32_t idx;
    for (int tries = 0;; tries++) {
        wait_present();                                  /* the semaphore and the command buffer are free again */
        VkResult r = vkAcquireNextImageKHR(dev, swapchain, UINT64_MAX, sc_acquired, 0, &idx);
        if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR)
            break;
        if (r != VK_ERROR_OUT_OF_DATE_KHR || tries > 2)
            goto done;
        if (make_swapchain() <= 0)
            goto done;
    }
    VkCommandBuffer cb = present_cb;
    begin_cb(cb);
    layout(cb, sc_img[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    clear_black(cb, sc_img[idx]);
    if (win_src.vw > 0 && win_src.vh > 0)
        blit(cb, win_src.image, win_src.w, win_src.h, sc_img[idx], win_src.x, win_src.y, win_src.vw, win_src.vh, win_src.filter);
    layout(cb, sc_img[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT);
    VKOK(vkEndCommandBuffer(cb));
    VKOK(vkResetFences(dev, 1, &present_fence));
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, 1, &sc_acquired, &wait_stage, 1, &cb, 1, &sc_done[idx]};
    VKOK(vkQueueSubmit(queue, 1, &si, present_fence));
    present_inflight = 1;
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &sc_done[idx], 1, &swapchain, &idx};
    VkResult r = vkQueuePresentKHR(queue, &pi);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR && r != VK_ERROR_OUT_OF_DATE_KHR)
        fail("vkQueuePresentKHR", r);
done:
    win_src.image = 0;
}

/* --- start ------------------------------------------------------------------------------------------------------------ */

static int load_functions(void)
{
    vkGetInstanceProcAddr_ = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!vkGetInstanceProcAddr_)
        return 0;
#define LOAD_GLOBAL(n) if (!(vk##n = (PFN_vk##n)vkGetInstanceProcAddr_(0, "vk" #n))) return 0;
    GLOBAL_FNS(LOAD_GLOBAL)
    return 1;
}

static int pick_device(void)
{
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(inst, &n, 0);
    VkPhysicalDevice devs[16];
    if (n > 16)
        n = 16;
    if (!n || vkEnumeratePhysicalDevices(inst, &n, devs) < 0)
        return 0;
    const char *want = getenv("PORT_VK_DEVICE");
    int best = -1, best_score = -1;
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(devs[i], &p);
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, 0);
        VkQueueFamilyProperties qp[32];
        if (nq > 32)
            nq = 32;
        vkGetPhysicalDeviceQueueFamilyProperties(devs[i], &nq, qp);
        int fam = -1;
        for (uint32_t q = 0; q < nq && fam < 0; q++) {
            VkBool32 ok = 0;
            vkGetPhysicalDeviceSurfaceSupportKHR(devs[i], q, surf, &ok);
            if (ok && (qp[q].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                fam = (int)q;
        }
        uint32_t ne = 0;
        vkEnumerateDeviceExtensionProperties(devs[i], 0, &ne, 0);
        VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof *ep);
        vkEnumerateDeviceExtensionProperties(devs[i], 0, &ne, ep);
        int swap = 0;
        for (uint32_t k = 0; k < ne; k++)
            if (!strcmp(ep[k].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                swap = 1;
        free(ep);
        if (fam < 0 || !swap)
            continue;
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                  : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 0 : 1;
        if (want && atoi(want) == (int)i)
            score = 100;
        if (score > best_score)
            best = (int)i, best_score = score, qfam = (uint32_t)fam;
    }
    if (best < 0)
        return 0;
    phys = devs[best];
    return 1;
}

static int vk_init(SDL_Window *window)
{
    if (!load_functions())
        return 0;
    uint32_t next = 0;
    const char *const *exts = SDL_Vulkan_GetInstanceExtensions(&next);
    if (!exts)
        return 0;
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, PORT_NAME, 1, PORT_NAME, 1, VK_API_VERSION_1_0};
    VkInstanceCreateInfo ic = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &app, 0, 0, next, exts};
    if (vkCreateInstance(&ic, 0, &inst) != VK_SUCCESS)
        return 0;
#define LOAD_INSTANCE(n) if (!(vk##n = (PFN_vk##n)vkGetInstanceProcAddr_(inst, "vk" #n))) return 0;
    INSTANCE_FNS(LOAD_INSTANCE)
    if (!SDL_Vulkan_CreateSurface(window, inst, 0, &surf))
        return 0;
    if (!pick_device()) {
        fprintf(stderr, PORT_NAME ": Vulkan: no device that can show the window\n");
        return 0;
    }
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(phys, &props);
    vkGetPhysicalDeviceMemoryProperties(phys, &memprops);
    if (props.limits.optimalBufferCopyOffsetAlignment > copy_align)
        copy_align = props.limits.optimalBufferCopyOffsetAlignment;
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, qfam, 1, &prio};
    const char *dext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, 0, 0, 1, &qi, 0, 0, 1, &dext};
    if (vkCreateDevice(phys, &di, 0, &dev) != VK_SUCCESS)
        return 0;
#define LOAD_DEVICE(n) if (!(vk##n = (PFN_vk##n)vkGetDeviceProcAddr(dev, "vk" #n))) return 0;
    DEVICE_FNS(LOAD_DEVICE)
    vkGetDeviceQueue(dev, qfam, 0, &queue);

    /* the window's format and how it is presented: not tearing where the display can avoid it */
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surf, &nf, 0);
    VkSurfaceFormatKHR fm[64];
    if (nf > 64)
        nf = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(phys, surf, &nf, fm);
    sc_format = nf ? fm[0].format : VK_FORMAT_B8G8R8A8_UNORM;
    for (uint32_t i = 0; i < nf; i++)
        if (fm[i].format == VK_FORMAT_B8G8R8A8_UNORM || fm[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            sc_format = fm[i].format;
            break;
        }
    uint32_t nm = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys, surf, &nm, 0);
    VkPresentModeKHR modes[16];
    if (nm > 16)
        nm = 16;
    vkGetPhysicalDeviceSurfacePresentModesKHR(phys, surf, &nm, modes);
    for (uint32_t i = 0; i < nm; i++)
        sc_modes[i] = modes[i];
    sc_nmodes = nm;
    choose_mode(0);

    /* the depth buffer's format: 32-bit float, else the 24-bit the device has */
    static const struct { VkFormat f; VkImageAspectFlags a; } depths[] = {
        {VK_FORMAT_D32_SFLOAT, VK_IMAGE_ASPECT_DEPTH_BIT}, {VK_FORMAT_X8_D24_UNORM_PACK32, VK_IMAGE_ASPECT_DEPTH_BIT},
        {VK_FORMAT_D32_SFLOAT_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT},
        {VK_FORMAT_D24_UNORM_S8_UINT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT},
    };
    depth_format = VK_FORMAT_UNDEFINED;
    for (int i = 0; i < 4 && depth_format == VK_FORMAT_UNDEFINED; i++) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(phys, depths[i].f, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
            depth_format = depths[i].f, depth_aspect = depths[i].a;
    }
    if (depth_format == VK_FORMAT_UNDEFINED)
        return 0;

    VkAttachmentDescription at[2];
    memset(at, 0, sizeof at);
    at[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    at[0].samples = VK_SAMPLE_COUNT_1_BIT;
    at[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    at[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    at[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    at[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    at[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    at[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    at[1] = at[0];
    at[1].format = depth_format;
    at[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    at[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, dref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, 1, &cref, 0, &dref};
    VkRenderPassCreateInfo ri = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, 2, at, 1, &sub};
    VKOK(vkCreateRenderPass(dev, &ri, 0, &render_pass));

    /* descriptors: set 0 the fog, set 1 the texture, set 2 the sampler */
    VkDescriptorSetLayoutBinding b0 = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutBinding b1 = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutBinding b2 = {0, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutBinding *bs[3] = {&b0, &b1, &b2};
    for (int i = 0; i < 3; i++) {
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, 1, bs[i]};
        VKOK(vkCreateDescriptorSetLayout(dev, &li, 0, &set_layout[i]));
    }
    VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(struct pc)};
    VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 3, set_layout, 1, &pr};
    VKOK(vkCreatePipelineLayout(dev, &pli, 0, &pipe_layout));
    VkDescriptorPoolSize ps[3] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, MAX_TEX}, {VK_DESCRIPTOR_TYPE_SAMPLER, 18}};
    VkDescriptorPoolCreateInfo dp = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, MAX_TEX + 32, 3, ps};
    VKOK(vkCreateDescriptorPool(dev, &dp, 0, &desc_pool));

    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, sizeof vs_spv, vs_spv};
    VKOK(vkCreateShaderModule(dev, &mi, 0, &vs_mod));
    mi.codeSize = sizeof fs_spv, mi.pCode = fs_spv;
    VKOK(vkCreateShaderModule(dev, &mi, 0, &fs_mod));

    make_buf(&ubuf, sizeof(struct fogu), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 0);
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, desc_pool, 1, &set_layout[0]};
    VKOK(vkAllocateDescriptorSets(dev, &ai, &fog_set));
    VkDescriptorBufferInfo bi = {ubuf.b, 0, sizeof(struct fogu)};
    VkWriteDescriptorSet wr = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, fog_set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0, &bi};
    vkUpdateDescriptorSets(dev, 1, &wr, 0, 0);
    static const VkSamplerAddressMode wrap[3] = {VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT};
    for (int f = 0; f < 2; f++)
        for (int u = 0; u < 3; u++)
            for (int v = 0; v < 3; v++) {
                VkFilter fl = f ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
                VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                sci.magFilter = sci.minFilter = fl;
                sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
                sci.addressModeU = wrap[u];
                sci.addressModeV = wrap[v];
                sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
                sci.maxLod = 0.25f;
                sci.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
                VKOK(vkCreateSampler(dev, &sci, 0, &samplers[f][u][v]));
                VkDescriptorSetAllocateInfo sa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, desc_pool, 1, &set_layout[2]};
                VKOK(vkAllocateDescriptorSets(dev, &sa, &sampler_set[f][u][v]));
                VkDescriptorImageInfo ii = {samplers[f][u][v]};
                VkWriteDescriptorSet sw = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, sampler_set[f][u][v], 0, 0, 1, VK_DESCRIPTOR_TYPE_SAMPLER, &ii};
                vkUpdateDescriptorSets(dev, 1, &sw, 0, 0);
            }

    VkCommandPoolCreateInfo cpi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qfam};
    VKOK(vkCreateCommandPool(dev, &cpi, 0, &pool));
    VkCommandBuffer cbs[2];
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2};
    VKOK(vkAllocateCommandBuffers(dev, &cai, cbs));
    main_cb = cbs[0], present_cb = cbs[1];
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VKOK(vkCreateFence(dev, &fi, 0, &main_fence));
    VKOK(vkCreateFence(dev, &fi, 0, &present_fence));
    VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VKOK(vkCreateSemaphore(dev, &si, 0, &sc_acquired));
    if (make_swapchain() < 0)
        return 0;

    /* texture 0: one white pixel, for a polygon without a texture */
    uint32_t white = 0xFFFFFFFFu;
    VkDescriptorSetAllocateInfo wa = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, desc_pool, 1, &set_layout[1]};
    VKOK(vkAllocateDescriptorSets(dev, &wa, &texs[0].set));
    make_image(&texs[0].im, 1, 1, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    tex_describe(&texs[0]);
    VkCommandBuffer cb = open_main();
    VkBuffer sb;
    VkDeviceSize so;
    memcpy(stage_alloc(4, &sb, &so), &white, 4);
    layout(cb, texs[0].im.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    VkBufferImageCopy c = {so, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, 0}, {1, 1, 1}};
    vkCmdCopyBufferToImage(cb, sb, texs[0].im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    layout(cb, texs[0].im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT);
    submit_main(1);

    static const char *const kinds[] = {"other", "integrated", "discrete", "virtual", "cpu"};
    fprintf(stderr, PORT_NAME ": Vulkan %u.%u.%u, %s (%s), %s presenting\n", VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
            VK_VERSION_PATCH(props.apiVersion), props.deviceName, props.deviceType < 5 ? kinds[props.deviceType] : "?",
            sc_mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : sc_mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo");
    return 1;
}

const struct gfx_ops gfx_vk_ops = {
    "Vulkan", SDL_WINDOW_VULKAN, vk_init, vk_texture, vk_pass_begin, vk_scene, vk_draw, vk_pass_end,
    vk_present, vk_filter, vk_grab, vk_show, vk_read_target, vk_screenshot, vk_swap, vk_set_vsync,
};
#endif
