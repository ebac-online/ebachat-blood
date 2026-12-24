// The app's renderer for Linux: quads, pictures and glyphs through the system's Vulkan loader, in place of
// upstream's wgpu one (its library alone is bigger than the whole app). It draws what `app/gx` draws and no
// more: canvas strokes, triangles, SF icons and the overlay layer of other `ui` programs are not drawn.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include "ui_linux.h"
#include "../ui_clips.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#if UI_LINUX_HAS_SHELL && UI_LINUX_HAS_TEXT && __has_include(<vulkan/vulkan_core.h>)
#include <dlfcn.h>
#include <math.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>
#include <xcb/xcb.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_wayland.h>
#include <vulkan/vulkan_xcb.h>
#include "gx/spv.inc"

#define FRAMES     2u
#define MAX_IMAGES 2048u
#define MAX_SWAP   8u
#define MAX_GLYPHS 131072u
#define MAX_RUN_CLIPS 65535u // a glyph names its clip in 16 bits
#define BANDS      (UI_MAX_DRAW_BAND + 1u)

#define GLOBAL_FNS(X) X(CreateInstance) X(EnumerateInstanceExtensionProperties)
#define INSTANCE_FNS(X) X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) \
    X(GetPhysicalDeviceQueueFamilyProperties) X(GetPhysicalDeviceMemoryProperties) X(CreateDevice) X(GetDeviceProcAddr) \
    X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR) X(GetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(GetPhysicalDeviceSurfaceFormatsKHR) X(GetPhysicalDeviceSurfacePresentModesKHR) X(EnumerateDeviceExtensionProperties)
#define DEVICE_FNS(X) X(DestroyDevice) X(GetDeviceQueue) X(DeviceWaitIdle) X(QueueWaitIdle) X(QueueSubmit) \
    X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
    X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(CreateImageView) X(DestroyImageView) \
    X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(AllocateMemory) X(FreeMemory) X(MapMemory) \
    X(CreateRenderPass) X(DestroyRenderPass) X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateGraphicsPipelines) X(DestroyPipeline) X(CreateSampler) X(DestroySampler) \
    X(CreateDescriptorSetLayout) X(DestroyDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) \
    X(AllocateDescriptorSets) X(FreeDescriptorSets) X(UpdateDescriptorSets) X(CreateCommandPool) X(DestroyCommandPool) \
    X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) \
    X(CreateSemaphore) X(DestroySemaphore) X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) \
    X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdSetViewport) \
    X(CmdSetScissor) X(CmdDraw)

typedef struct { VkImage img; VkDeviceMemory mem; VkImageView view; VkDescriptorSet set; } Tex;
typedef struct { VkBuffer buf; VkDeviceMemory mem; uint8_t *map; VkDeviceSize cap; } Buf;
typedef struct { Tex tex; Buf from; uint32_t w, h; } Upload;
typedef struct { Tex tex; Buf buf; uint64_t frame; } Trash;
typedef struct { VkCommandBuffer cmd; VkFence fence; VkSemaphore acquired; VkDescriptorSet set; Buf data; } Frame;
// As in gx/common.glsl.
typedef struct { float gamma[4]; float viewport[2]; float scale, contrast; uint32_t clip_count; } Push;

struct UiGpu {
#define X(n) PFN_vk##n n;
    GLOBAL_FNS(X) INSTANCE_FNS(X) DEVICE_FNS(X)
#undef X
    void            *lib;
    VkInstance       inst;
    VkSurfaceKHR     surface;
    VkPhysicalDevice phys;
    VkPhysicalDeviceMemoryProperties mem;
    VkDeviceSize     align;
    VkDevice         dev;
    uint32_t         family;
    VkQueue          queue;
    VkFormat         format;
    VkRenderPass     pass;
    VkDescriptorSetLayout data_l, tex_l;
    VkPipelineLayout layout;
    VkPipeline       quad_p, image_p, glyph_p;
    VkSampler        linear, nearest;
    VkDescriptorPool pool;
    VkCommandPool    cmds;
    Frame            frames[FRAMES];
    uint64_t         frame; // the number of the frame drawn next, from 1
    VkSwapchainKHR   swap;
    uint32_t         swap_n;
    VkImage          swap_img[MAX_SWAP];
    VkImageView      swap_view[MAX_SWAP];
    VkFramebuffer    swap_fb[MAX_SWAP];
    VkSemaphore      drawn[MAX_SWAP];
    bool             swap_stale, headless, lost, atlas_ready;
    Tex              target; // headless: what every frame is drawn into
    VkFramebuffer    target_fb;
    Tex              atlas;
    Tex              images[MAX_IMAGES];
    Upload          *up;
    uint32_t         up_n, up_cap;
    VkDeviceSize     up_bytes;
    Trash           *trash;
    uint32_t         trash_n, trash_cap;
    uint32_t         w_pt, h_pt, w, h;
    float            scale;
    float            gamma[4], contrast;
    UiText          *text;
    GlyphInst       *glyphs;
    ClipRect        *clips;
    uint32_t        *order;
    uint32_t         order_cap;
};

static uint32_t px_of(uint32_t pt, float scale) {
    float f = roundf((float)pt * scale);
    return f < 1.0f ? 1u : f > 16384.0f ? 16384u : (uint32_t)f;
}

static uint32_t memory_type(const UiGpu *g, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g->mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static VkDeviceMemory take_memory(UiGpu *g, const VkMemoryRequirements *r, VkMemoryPropertyFlags want) {
    uint32_t type = memory_type(g, r->memoryTypeBits, want);
    if (type == UINT32_MAX) type = memory_type(g, r->memoryTypeBits, 0);
    if (type == UINT32_MAX) return VK_NULL_HANDLE;
    VkMemoryAllocateInfo mi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r->size, type };
    VkDeviceMemory m = VK_NULL_HANDLE;
    return g->AllocateMemory(g->dev, &mi, NULL, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}

static void drop_buf(UiGpu *g, Buf *b) {
    if (b->buf) g->DestroyBuffer(g->dev, b->buf, NULL);
    if (b->mem) g->FreeMemory(g->dev, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static bool make_buf(UiGpu *g, Buf *b, VkDeviceSize size, VkBufferUsageFlags usage) {
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage };
    if (g->CreateBuffer(g->dev, &bi, NULL, &b->buf) != VK_SUCCESS) { b->buf = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements r;
    g->GetBufferMemoryRequirements(g->dev, b->buf, &r);
    uint32_t type = memory_type(g, r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo mi = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, r.size, type };
    if (type == UINT32_MAX || g->AllocateMemory(g->dev, &mi, NULL, &b->mem) != VK_SUCCESS
        || g->BindBufferMemory(g->dev, b->buf, b->mem, 0) != VK_SUCCESS
        || g->MapMemory(g->dev, b->mem, 0, VK_WHOLE_SIZE, 0, (void **)&b->map) != VK_SUCCESS) { drop_buf(g, b); return false; }
    b->cap = size;
    return true;
}

static void drop_tex(UiGpu *g, Tex *t) {
    if (t->set) g->FreeDescriptorSets(g->dev, g->pool, 1, &t->set);
    if (t->view) g->DestroyImageView(g->dev, t->view, NULL);
    if (t->img) g->DestroyImage(g->dev, t->img, NULL);
    if (t->mem) g->FreeMemory(g->dev, t->mem, NULL);
    memset(t, 0, sizeof *t);
}

// ponytail: each picture has a memory block of its own; drivers allow 4096 of them, and there are 2048 slots.
static bool make_tex(UiGpu *g, Tex *t, uint32_t w, uint32_t h, VkFormat format, VkImageUsageFlags usage, VkSampler sampler) {
    memset(t, 0, sizeof *t);
    VkImageCreateInfo ii = {
        VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format, .extent = { w, h, 1 },
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL, .usage = usage,
    };
    VkMemoryRequirements r;
    if (g->CreateImage(g->dev, &ii, NULL, &t->img) != VK_SUCCESS) { t->img = VK_NULL_HANDLE; return false; }
    g->GetImageMemoryRequirements(g->dev, t->img, &r);
    t->mem = take_memory(g, &r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!t->mem || g->BindImageMemory(g->dev, t->img, t->mem, 0) != VK_SUCCESS) { drop_tex(g, t); return false; }
    VkImageViewCreateInfo vi = {
        VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = t->img, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
        .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    if (g->CreateImageView(g->dev, &vi, NULL, &t->view) != VK_SUCCESS) { t->view = VK_NULL_HANDLE; drop_tex(g, t); return false; }
    if (!sampler) return true;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g->pool, 1, &g->tex_l };
    if (g->AllocateDescriptorSets(g->dev, &ai, &t->set) != VK_SUCCESS) { t->set = VK_NULL_HANDLE; drop_tex(g, t); return false; }
    VkDescriptorImageInfo di = { sampler, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet wr = {
        VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = t->set, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &di,
    };
    g->UpdateDescriptorSets(g->dev, 1, &wr, 0, NULL);
    return true;
}

// Frees `t` and `b` once the frame drawn next, the last that may use them, is done.
static void throw_away(UiGpu *g, Tex t, Buf b) {
    if (!t.img && !b.buf) return;
    if (g->trash_n == g->trash_cap) {
        uint32_t cap = g->trash_cap ? g->trash_cap * 2 : 64;
        Trash *p = realloc(g->trash, cap * sizeof *p);
        if (!p) { g->DeviceWaitIdle(g->dev); drop_tex(g, &t); drop_buf(g, &b); return; }
        g->trash = p; g->trash_cap = cap;
    }
    g->trash[g->trash_n++] = (Trash){ t, b, g->frame };
}

static void empty_trash(UiGpu *g, uint64_t done) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < g->trash_n; i++) {
        if (g->trash[i].frame <= done) { drop_tex(g, &g->trash[i].tex); drop_buf(g, &g->trash[i].buf); }
        else g->trash[n++] = g->trash[i];
    }
    g->trash_n = n;
}

static void turn_image(UiGpu *g, VkCommandBuffer c, VkImage img, VkImageLayout from, VkImageLayout to) {
    // Pictures change rarely and the atlas a little a frame: one wide barrier does for them all.
    VkImageMemoryBarrier b = {
        VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
        .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, .oldLayout = from, .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
    };
    g->CmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void copy_rows(UiGpu *g, VkCommandBuffer c, VkBuffer from, VkDeviceSize at, VkImage to, uint32_t y, uint32_t w, uint32_t h, bool fresh) {
    turn_image(g, c, to, fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy bc = {
        .bufferOffset = at, .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageOffset = { 0, (int32_t)y, 0 }, .imageExtent = { w, h, 1 },
    };
    g->CmdCopyBufferToImage(c, from, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &bc);
    turn_image(g, c, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

static void record_uploads(UiGpu *g, VkCommandBuffer c) {
    for (uint32_t i = 0; i < g->up_n; i++) {
        Upload *u = &g->up[i];
        copy_rows(g, c, u->from.buf, 0, u->tex.img, 0, u->w, u->h, true);
        throw_away(g, (Tex){ 0 }, u->from);
    }
    g->up_n = 0;
    g->up_bytes = 0;
}

static bool begin(UiGpu *g, VkCommandBuffer c) {
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
    return g->BeginCommandBuffer(c, &bi) == VK_SUCCESS;
}

// The device can be lost for good (a driver reset): nothing is drawn any more, and nothing waits for it.
static bool fine(UiGpu *g, VkResult r) {
    if (r == VK_ERROR_DEVICE_LOST && !g->lost) { g->lost = true; fprintf(stderr, "ui vulkan: the device was lost\n"); }
    return r == VK_SUCCESS;
}

// Waits for the frame whose slot comes next, then frees what only it still used.
static bool next_slot(UiGpu *g, Frame **out) {
    Frame *f = &g->frames[g->frame % FRAMES];
    if (g->lost || !fine(g, g->WaitForFences(g->dev, 1, &f->fence, VK_TRUE, 2000000000ull))) return false;
    if (g->frame > FRAMES) empty_trash(g, g->frame - FRAMES);
    *out = f;
    return true;
}

static bool submit(UiGpu *g, Frame *f, VkSemaphore wait, VkSemaphore done) {
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = {
        VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = wait ? 1 : 0, .pWaitSemaphores = &wait, .pWaitDstStageMask = &stage,
        .commandBufferCount = 1, .pCommandBuffers = &f->cmd, .signalSemaphoreCount = done ? 1 : 0, .pSignalSemaphores = &done,
    };
    if (g->EndCommandBuffer(f->cmd) != VK_SUCCESS) return false;
    g->ResetFences(g->dev, 1, &f->fence);
    if (!fine(g, g->QueueSubmit(g->queue, 1, &si, f->fence))) {
        // An unsignalled fence nobody will signal would stop every later frame.
        g->DestroyFence(g->dev, f->fence, NULL);
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT };
        if (g->CreateFence(g->dev, &fi, NULL, &f->fence) != VK_SUCCESS) { f->fence = VK_NULL_HANDLE; g->lost = true; }
        return false;
    }
    g->frame++;
    return true;
}

static void drop_swap(UiGpu *g) {
    for (uint32_t i = 0; i < g->swap_n; i++) {
        if (g->swap_fb[i]) g->DestroyFramebuffer(g->dev, g->swap_fb[i], NULL);
        if (g->swap_view[i]) g->DestroyImageView(g->dev, g->swap_view[i], NULL);
        if (g->drawn[i]) g->DestroySemaphore(g->dev, g->drawn[i], NULL);
        g->swap_fb[i] = VK_NULL_HANDLE; g->swap_view[i] = VK_NULL_HANDLE; g->drawn[i] = VK_NULL_HANDLE;
    }
    g->swap_n = 0;
}

static bool make_fb(UiGpu *g, VkImageView v, VkFramebuffer *out) {
    VkFramebufferCreateInfo fi = {
        VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = g->pass, .attachmentCount = 1, .pAttachments = &v, .width = g->w, .height = g->h, .layers = 1,
    };
    return g->CreateFramebuffer(g->dev, &fi, NULL, out) == VK_SUCCESS;
}

static bool make_swap(UiGpu *g) {
    VkSurfaceCapabilitiesKHR cap;
    if (g->GetPhysicalDeviceSurfaceCapabilitiesKHR(g->phys, g->surface, &cap) != VK_SUCCESS) return false;
    uint32_t w = px_of(g->w_pt, g->scale), h = px_of(g->h_pt, g->scale);
    // X11 says how big its window is; Wayland takes the size from the buffer.
    if (cap.currentExtent.width != UINT32_MAX) { w = cap.currentExtent.width; h = cap.currentExtent.height; }
    if (cap.maxImageExtent.width && w > cap.maxImageExtent.width) w = cap.maxImageExtent.width;
    if (cap.maxImageExtent.height && h > cap.maxImageExtent.height) h = cap.maxImageExtent.height;
    if (w == 0 || h == 0) return false;
    VkPresentModeKHR modes[8], mode = VK_PRESENT_MODE_FIFO_KHR;
    uint32_t mn = 8;
    g->GetPhysicalDeviceSurfacePresentModesKHR(g->phys, g->surface, &mn, modes);
    // The window's own pacing decides when to draw; waiting here for a screen that is covered would hang the app.
    for (uint32_t i = 0; i < mn; i++) if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) mode = modes[i];
    uint32_t n = cap.minImageCount + 1;
    if (mode == VK_PRESENT_MODE_MAILBOX_KHR && n < 3) n = 3;
    if (cap.maxImageCount && n > cap.maxImageCount) n = cap.maxImageCount;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(cap.supportedCompositeAlpha & alpha)) alpha = (VkCompositeAlphaFlagBitsKHR)(cap.supportedCompositeAlpha & -cap.supportedCompositeAlpha);
    VkSwapchainKHR old = g->swap;
    VkSwapchainCreateInfoKHR ci = {
        VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g->surface, .minImageCount = n, .imageFormat = g->format,
        .imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, .imageExtent = { w, h }, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = cap.currentTransform, .compositeAlpha = alpha, .presentMode = mode, .clipped = VK_TRUE, .oldSwapchain = old,
    };
    g->DeviceWaitIdle(g->dev);
    drop_swap(g);
    VkResult r = g->CreateSwapchainKHR(g->dev, &ci, NULL, &g->swap);
    if (old) g->DestroySwapchainKHR(g->dev, old, NULL);
    if (r != VK_SUCCESS) { g->swap = VK_NULL_HANDLE; return false; }
    g->w = w; g->h = h;
    uint32_t got = 0;
    g->GetSwapchainImagesKHR(g->dev, g->swap, &got, NULL);
    if (got == 0 || got > MAX_SWAP) return false;
    g->GetSwapchainImagesKHR(g->dev, g->swap, &got, g->swap_img);
    g->swap_n = got;
    for (uint32_t i = 0; i < got; i++) {
        VkImageViewCreateInfo vi = {
            VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g->swap_img[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = g->format,
            .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
        };
        VkSemaphoreCreateInfo si = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        if (g->CreateImageView(g->dev, &vi, NULL, &g->swap_view[i]) != VK_SUCCESS || !make_fb(g, g->swap_view[i], &g->swap_fb[i])
            || g->CreateSemaphore(g->dev, &si, NULL, &g->drawn[i]) != VK_SUCCESS) return false;
    }
    g->swap_stale = false;
    return true;
}

static bool make_target(UiGpu *g) {
    g->DeviceWaitIdle(g->dev);
    if (g->target_fb) { g->DestroyFramebuffer(g->dev, g->target_fb, NULL); g->target_fb = VK_NULL_HANDLE; }
    drop_tex(g, &g->target);
    g->w = px_of(g->w_pt, g->scale); g->h = px_of(g->h_pt, g->scale);
    if (!make_tex(g, &g->target, g->w, g->h, g->format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_NULL_HANDLE)) return false;
    if (!make_fb(g, g->target.view, &g->target_fb)) return false;
    g->swap_stale = false;
    return true;
}

static VkPipeline make_pipeline(UiGpu *g, const uint32_t *vs, size_t vn, const uint32_t *fs, size_t fn) {
    VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = vn, .pCode = vs };
    VkShaderModule v = VK_NULL_HANDLE, f = VK_NULL_HANDLE;
    VkPipeline p = VK_NULL_HANDLE;
    if (g->CreateShaderModule(g->dev, &mi, NULL, &v) != VK_SUCCESS) return p;
    mi.codeSize = fn; mi.pCode = fs;
    if (g->CreateShaderModule(g->dev, &mi, NULL, &f) != VK_SUCCESS) { g->DestroyShaderModule(g->dev, v, NULL); return p; }
    VkPipelineShaderStageCreateInfo st[2] = {
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = v, .pName = "main" },
        { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = f, .pName = "main" },
    };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1 };
    VkPipelineRasterizationStateCreateInfo rs = {
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
    VkPipelineColorBlendAttachmentState ba = {
        VK_TRUE, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD,
        VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 0xF,
    };
    VkPipelineColorBlendStateCreateInfo cb = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba };
    VkDynamicState dy[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, .dynamicStateCount = 2, .pDynamicStates = dy };
    VkGraphicsPipelineCreateInfo pi = {
        VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
        .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cb, .pDynamicState = &ds,
        .layout = g->layout, .renderPass = g->pass,
    };
    if (g->CreateGraphicsPipelines(g->dev, VK_NULL_HANDLE, 1, &pi, NULL, &p) != VK_SUCCESS) p = VK_NULL_HANDLE;
    g->DestroyShaderModule(g->dev, v, NULL);
    g->DestroyShaderModule(g->dev, f, NULL);
    return p;
}

static bool has_ext(const VkExtensionProperties *e, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++) if (strcmp(e[i].extensionName, name) == 0) return true;
    return false;
}

static bool open_instance(UiGpu *g, const UiSurface *s) {
    g->lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!g->lib) { fprintf(stderr, "ui vulkan: libvulkan.so.1 is not installed\n"); return false; }
    PFN_vkGetInstanceProcAddr get = (PFN_vkGetInstanceProcAddr)dlsym(g->lib, "vkGetInstanceProcAddr");
    if (!get) return false;
#define X(n) if (!(g->n = (PFN_vk##n)get(NULL, "vk" #n))) return false;
    GLOBAL_FNS(X)
#undef X
    const char *ext[2] = { "VK_KHR_surface", s && s->kind == UI_SURFACE_WAYLAND ? "VK_KHR_wayland_surface" : "VK_KHR_xcb_surface" };
    VkApplicationInfo ai = { VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "ebachat", .apiVersion = VK_API_VERSION_1_0 };
    VkInstanceCreateInfo ii = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &ai, .enabledExtensionCount = g->headless ? 0 : 2, .ppEnabledExtensionNames = ext };
    VkResult r = g->CreateInstance(&ii, NULL, &g->inst);
    if (r != VK_SUCCESS) { g->inst = VK_NULL_HANDLE; fprintf(stderr, "ui vulkan: no instance (%d)\n", (int)r); return false; }
#define X(n) if (!(g->n = (PFN_vk##n)get(g->inst, "vk" #n)) && !(g->headless && strstr(#n, "KHR"))) return false;
    INSTANCE_FNS(X)
#undef X
    if (g->headless) return true;
    if (s->kind == UI_SURFACE_WAYLAND) {
        PFN_vkCreateWaylandSurfaceKHR make = (PFN_vkCreateWaylandSurfaceKHR)get(g->inst, "vkCreateWaylandSurfaceKHR");
        VkWaylandSurfaceCreateInfoKHR ci = { VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, .display = s->display, .surface = s->wl_surface };
        return make && make(g->inst, &ci, NULL, &g->surface) == VK_SUCCESS;
    }
    PFN_vkCreateXcbSurfaceKHR make = (PFN_vkCreateXcbSurfaceKHR)get(g->inst, "vkCreateXcbSurfaceKHR");
    VkXcbSurfaceCreateInfoKHR ci = { VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR, .connection = s->display, .window = s->xcb_window };
    return make && make(g->inst, &ci, NULL, &g->surface) == VK_SUCCESS;
}

// The graphics card that can show the window: a chat needs little, so the one built in, which wakes no other.
static bool open_device(UiGpu *g) {
    VkPhysicalDevice all[16];
    uint32_t n = 16, best = 0;
    VkResult r = g->EnumeratePhysicalDevices(g->inst, &n, all);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) n = 0;
    const char *want = getenv("EBACHAT_GPU"); // a part of its name, for a driver that misbehaves
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        g->GetPhysicalDeviceProperties(all[i], &p);
        VkExtensionProperties ex[512];
        uint32_t en = 512;
        g->EnumerateDeviceExtensionProperties(all[i], NULL, &en, ex);
        if (!g->headless && !has_ext(ex, en, "VK_KHR_swapchain")) continue;
        VkQueueFamilyProperties q[16];
        uint32_t qn = 16;
        g->GetPhysicalDeviceQueueFamilyProperties(all[i], &qn, q);
        for (uint32_t k = 0; k < qn; k++) {
            VkBool32 shows = VK_TRUE;
            if (!(q[k].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            if (!g->headless && (g->GetPhysicalDeviceSurfaceSupportKHR(all[i], k, g->surface, &shows) != VK_SUCCESS || !shows)) continue;
            uint32_t score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 4 : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
                : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU ? 2 : 1;
            if (want && *want && strstr(p.deviceName, want)) score = 9;
            if (score > best) { best = score; g->phys = all[i]; g->family = k; g->align = p.limits.minStorageBufferOffsetAlignment; }
            break;
        }
    }
    if (!best) { fprintf(stderr, "ui vulkan: no Vulkan driver can show this window (on Debian and Ubuntu: mesa-vulkan-drivers)\n"); return false; }
    g->GetPhysicalDeviceMemoryProperties(g->phys, &g->mem);
    float one = 1.0f;
    const char *ext[1] = { "VK_KHR_swapchain" };
    VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g->family, .queueCount = 1, .pQueuePriorities = &one };
    VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = g->headless ? 0 : 1, .ppEnabledExtensionNames = ext };
    if (g->CreateDevice(g->phys, &di, NULL, &g->dev) != VK_SUCCESS) { g->dev = VK_NULL_HANDLE; return false; }
#define X(n) if (!(g->n = (PFN_vk##n)g->GetDeviceProcAddr(g->dev, "vk" #n)) && !(g->headless && strstr(#n, "KHR"))) return false;
    DEVICE_FNS(X)
#undef X
    g->GetDeviceQueue(g->dev, g->family, 0, &g->queue);
    g->format = VK_FORMAT_B8G8R8A8_UNORM;
    if (g->headless) return true;
    VkSurfaceFormatKHR fs[64];
    uint32_t fc = 64;
    g->GetPhysicalDeviceSurfaceFormatsKHR(g->phys, g->surface, &fc, fs);
    // Not an sRGB format: colours leave the shaders encoded, so alpha blends as browsers and GPUI blend it.
    g->format = VK_FORMAT_UNDEFINED;
    for (uint32_t i = 0; i < fc && !g->format; i++)
        if ((fs[i].format == VK_FORMAT_B8G8R8A8_UNORM || fs[i].format == VK_FORMAT_R8G8B8A8_UNORM) && fs[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) g->format = fs[i].format;
    if (!g->format) fprintf(stderr, "ui vulkan: the window takes no 8-bit colour format\n");
    return g->format != VK_FORMAT_UNDEFINED;
}

static bool open_pipelines(UiGpu *g) {
    VkAttachmentDescription at = {
        .format = g->format, .samples = VK_SAMPLE_COUNT_1_BIT, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .finalLayout = g->headless ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
    };
    VkAttachmentReference ref = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub = { .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &ref };
    VkSubpassDependency dep = {
        VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0,
    };
    VkRenderPassCreateInfo ri = {
        VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &at, .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 1, .pDependencies = &dep,
    };
    if (g->CreateRenderPass(g->dev, &ri, NULL, &g->pass) != VK_SUCCESS) return false;
    VkDescriptorSetLayoutBinding b[4];
    for (uint32_t i = 0; i < 4; i++) b[i] = (VkDescriptorSetLayoutBinding){ i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutBinding tb = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 4, .pBindings = b };
    if (g->CreateDescriptorSetLayout(g->dev, &li, NULL, &g->data_l) != VK_SUCCESS) return false;
    li.bindingCount = 1; li.pBindings = &tb;
    if (g->CreateDescriptorSetLayout(g->dev, &li, NULL, &g->tex_l) != VK_SUCCESS) return false;
    VkDescriptorSetLayout ls[2] = { g->data_l, g->tex_l };
    VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push) };
    VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 2, .pSetLayouts = ls, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr };
    if (g->CreatePipelineLayout(g->dev, &pi, NULL, &g->layout) != VK_SUCCESS) return false;
    g->quad_p = make_pipeline(g, spv_quad_vert, sizeof spv_quad_vert, spv_quad_frag, sizeof spv_quad_frag);
    g->image_p = make_pipeline(g, spv_image_vert, sizeof spv_image_vert, spv_image_frag, sizeof spv_image_frag);
    g->glyph_p = make_pipeline(g, spv_glyph_vert, sizeof spv_glyph_vert, spv_glyph_frag, sizeof spv_glyph_frag);
    if (!g->quad_p || !g->image_p || !g->glyph_p) return false;
    VkSamplerCreateInfo si = {
        VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
    };
    if (g->CreateSampler(g->dev, &si, NULL, &g->linear) != VK_SUCCESS) return false;
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    if (g->CreateSampler(g->dev, &si, NULL, &g->nearest) != VK_SUCCESS) return false;
    // Pictures thrown away keep their set for two frames more: room for as many again.
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MAX_IMAGES * 2 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, FRAMES * 4 } };
    VkDescriptorPoolCreateInfo dp = {
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, .maxSets = MAX_IMAGES * 2 + FRAMES, .poolSizeCount = 2, .pPoolSizes = ps,
    };
    if (g->CreateDescriptorPool(g->dev, &dp, NULL, &g->pool) != VK_SUCCESS) return false;
    VkCommandPoolCreateInfo ci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, g->family };
    if (g->CreateCommandPool(g->dev, &ci, NULL, &g->cmds) != VK_SUCCESS) return false;
    for (uint32_t i = 0; i < FRAMES; i++) {
        Frame *f = &g->frames[i];
        VkCommandBufferAllocateInfo ca = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, g->cmds, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
        VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT };
        VkSemaphoreCreateInfo se = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        VkDescriptorSetAllocateInfo da = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, NULL, g->pool, 1, &g->data_l };
        if (g->AllocateCommandBuffers(g->dev, &ca, &f->cmd) != VK_SUCCESS || g->CreateFence(g->dev, &fi, NULL, &f->fence) != VK_SUCCESS
            || g->CreateSemaphore(g->dev, &se, NULL, &f->acquired) != VK_SUCCESS || g->AllocateDescriptorSets(g->dev, &da, &f->set) != VK_SUCCESS) return false;
    }
    return make_tex(g, &g->atlas, UI_ATLAS_DIM, UI_ATLAS_DIM, VK_FORMAT_R8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, g->nearest);
}

UiGpu *ui_gpu_create(const UiSurface *surf, uint32_t width_pt, uint32_t height_pt, float scale) {
    UiGpu *g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->headless = !surf || surf->kind == UI_SURFACE_HEADLESS;
    g->frame = 1;
    g->w_pt = width_pt ? width_pt : 1;
    g->h_pt = height_pt ? height_pt : 1;
    g->scale = isfinite(scale) && scale >= 0.25f ? scale : 1.0f;
    g->swap_stale = true;
    // GPUI's ratios for gamma 1.8, and its contrast for text of one coverage a pixel.
    const float n13 = 65536.0f / (255.0f * 255.0f), n24 = 256.0f / 255.0f;
    g->gamma[0] = 0.1469f * n13; g->gamma[1] = -0.8911f * n24; g->gamma[2] = 1.4644f * n13; g->gamma[3] = -0.3234f * n24;
    g->contrast = 1.0f;
    g->glyphs = malloc(MAX_GLYPHS * sizeof *g->glyphs);
    g->clips = malloc(MAX_RUN_CLIPS * sizeof *g->clips);
    if (!g->glyphs || !g->clips || !open_instance(g, surf) || !open_device(g) || !open_pipelines(g) || !(g->text = ui_text_create(g->scale))) {
        ui_gpu_destroy(g);
        return NULL;
    }
    return g;
}

void ui_gpu_resize(UiGpu *g, uint32_t width_pt, uint32_t height_pt, float scale) {
    if (!g) return;
    float sc = isfinite(scale) && scale >= 0.25f ? scale : g->scale;
    if (!width_pt) width_pt = g->w_pt;
    if (!height_pt) height_pt = g->h_pt;
    if (width_pt == g->w_pt && height_pt == g->h_pt && sc == g->scale) return;
    if (sc != g->scale) ui_text_set_scale(g->text, sc);
    g->w_pt = width_pt; g->h_pt = height_pt; g->scale = sc;
    g->swap_stale = true;
}

bool ui_gpu_register_face(UiGpu *g, uint32_t face, const uint8_t *spec, uint64_t spec_len, uint32_t weight) {
    return g && ui_text_register_face(g->text, face, spec, spec_len, weight);
}

UiText *ui_gpu_text(UiGpu *g) { return g ? g->text : NULL; }

// Pictures of a window that draws nothing would pile up in memory both sides share: sent on their own.
static void flush_uploads(UiGpu *g) {
    Frame *f;
    if (!next_slot(g, &f) || !begin(g, f->cmd)) return;
    record_uploads(g, f->cmd);
    submit(g, f, VK_NULL_HANDLE, VK_NULL_HANDLE);
}

uint32_t ui_gpu_upload_image(UiGpu *g, uint32_t image, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    if (!g || g->lost || !rgba || !w || !h || w > 16384u || h > 16384u || (uint64_t)w * h * 4u > len || image > MAX_IMAGES) return 0;
    uint32_t slot = image;
    if (!image) {
        while (slot < MAX_IMAGES && g->images[slot].img) slot++;
        if (slot == MAX_IMAGES) return 0;
        slot++;
    }
    if (g->up_n == g->up_cap) {
        uint32_t cap = g->up_cap ? g->up_cap * 2 : 32;
        Upload *p = realloc(g->up, cap * sizeof *p);
        if (!p) return 0;
        g->up = p; g->up_cap = cap;
    }
    // Always a new texture: the old one may be on its way to the screen.
    Upload u = { .w = w, .h = h };
    VkDeviceSize size = (VkDeviceSize)w * h * 4;
    if (!make_buf(g, &u.from, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) return 0;
    if (!make_tex(g, &u.tex, w, h, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, g->linear)) { drop_buf(g, &u.from); return 0; }
    memcpy(u.from.map, rgba, size);
    throw_away(g, g->images[slot - 1], (Buf){ 0 });
    g->images[slot - 1] = u.tex;
    g->up[g->up_n++] = u;
    g->up_bytes += size;
    if (g->up_bytes > 64u << 20) flush_uploads(g);
    return slot;
}

void ui_gpu_release_image(UiGpu *g, uint32_t image) {
    if (!g || !image || image > MAX_IMAGES) return;
    throw_away(g, g->images[image - 1], (Buf){ 0 });
    memset(&g->images[image - 1], 0, sizeof(Tex));
}

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

// Where each band's things begin once `n` of them are put in the order of their bands; `at[BANDS]` is `n`.
#define ORDER(n, band_of, put) do { \
    memset(at, 0, sizeof at); \
    for (uint32_t i = 0; i < (n); i++) at[(band_of) + 1]++; \
    for (uint32_t b = 0; b < BANDS; b++) at[b + 1] += at[b]; \
    uint32_t to[BANDS]; memcpy(to, at, sizeof to); \
    for (uint32_t i = 0; i < (n); i++) { uint32_t k = to[band_of]++; put; } } while (0)

uint64_t ui_gpu_render_scene(
    UiGpu *g,
    const TriInst *tris, uint32_t tri_count,
    const QuadInst *quads, uint32_t quad_count,
    const TextRun *runs, uint32_t run_count,
    const uint8_t *text_bytes, uint64_t text_len,
    const StrokeInst *strokes, uint32_t stroke_count,
    const ImageInst *images, uint32_t image_count,
    const ClipRect *clips, uint32_t clip_count,
    float sidebar_w_pt
) {
    (void)tris; (void)tri_count; (void)strokes; (void)stroke_count; (void)sidebar_w_pt;
    if (!g || g->lost) return 0;
    uint64_t t0 = now_us();
    if (!quads) quad_count = 0;
    if (!images) image_count = 0;
    if (!runs || !text_bytes) run_count = 0;
    if (g->swap_stale && !(g->headless ? make_target(g) : make_swap(g))) return 0;
    Frame *f;
    if (!next_slot(g, &f)) return 0;

    // Letters first: they say how much room the frame takes. A glyph's clips follow the frame's own.
    uint32_t cn = clips ? (clip_count < MAX_RUN_CLIPS ? clip_count : MAX_RUN_CLIPS) : 0, own = cn, gn = 0;
    if (cn) memcpy(g->clips, clips, cn * sizeof *clips);
    if (run_count > g->order_cap) {
        uint32_t *p = realloc(g->order, run_count * sizeof *p);
        if (!p) return 0;
        g->order = p; g->order_cap = run_count;
    }
    uint32_t at[BANDS + 1], g_at[BANDS + 1], q_at[BANDS + 1], i_at[BANDS + 1];
    ORDER(run_count, ui_run_band(&runs[i]), g->order[k] = i);
    for (int again = 0; again < 2; again++) {
        ui_text_begin_frame(g->text);
        gn = 0; cn = own;
        for (uint32_t b = 0; b < BANDS; b++) {
            g_at[b] = gn;
            for (uint32_t i = at[b]; i < at[b + 1]; i++)
                ui_text_run(g->text, &runs[g->order[i]], text_bytes, text_len, g->glyphs, &gn, MAX_GLYPHS, g->clips, &cn, MAX_RUN_CLIPS, own);
        }
        if (!ui_text_full(g->text)) break; // the atlas filled up on the way: once more, from an empty one
    }
    g_at[BANDS] = gn;

    uint32_t y0 = 0, y1 = 0;
    if (!ui_text_take_dirty(g->text, &y0, &y1)) y0 = y1 = 0;
    if (!g->atlas_ready) { y0 = 0; y1 = UI_ATLAS_DIM; }
    VkDeviceSize al = g->align < 16 ? 16 : g->align, off[6] = { 0 };
    const VkDeviceSize size[5] = {
        quad_count * sizeof *quads, image_count * sizeof *images, gn * sizeof *g->glyphs, cn * sizeof *g->clips, (VkDeviceSize)(y1 - y0) * UI_ATLAS_DIM,
    };
    // A range may not be empty: every part has room for one thing more.
    for (int i = 0; i < 5; i++) off[i + 1] = (off[i] + size[i] + 128 + al - 1) / al * al;
    if (off[5] > f->data.cap) {
        drop_buf(g, &f->data);
        if (!make_buf(g, &f->data, off[5] + off[5] / 2, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT)) goto undrawn;
    }
    {
        QuadInst *q = (QuadInst *)f->data.map;
        ORDER(quad_count, ui_draw_band(quads[i].flags), q[k] = quads[i]);
        memcpy(q_at, at, sizeof at);
    }
    ImageInst *im = (ImageInst *)(f->data.map + off[1]);
    if (image_count > g->order_cap) {
        uint32_t *p = realloc(g->order, image_count * sizeof *p);
        if (!p) goto undrawn;
        g->order = p; g->order_cap = image_count;
    }
    ORDER(image_count, ui_draw_band(images[i].flags), (im[k] = images[i], g->order[k] = images[i].image));
    memcpy(i_at, at, sizeof at);
    memcpy(f->data.map + off[2], g->glyphs, size[2]);
    memcpy(f->data.map + off[3], g->clips, size[3]);
    if (y1 > y0) memcpy(f->data.map + off[4], ui_text_atlas(g->text) + (size_t)y0 * UI_ATLAS_DIM, size[4]);

    uint32_t img = 0;
    if (!g->headless) {
        VkResult r = g->AcquireNextImageKHR(g->dev, g->swap, 1000000000ull, f->acquired, VK_NULL_HANDLE, &img);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            if (!make_swap(g)) { g->swap_stale = true; goto undrawn; }
            r = g->AcquireNextImageKHR(g->dev, g->swap, 1000000000ull, f->acquired, VK_NULL_HANDLE, &img);
        }
        if (r == VK_SUBOPTIMAL_KHR) g->swap_stale = true;
        else if (!fine(g, r)) { g->swap_stale = true; goto undrawn; }
    }
    VkDescriptorBufferInfo bi[4];
    VkWriteDescriptorSet wr[4];
    for (uint32_t i = 0; i < 4; i++) {
        bi[i] = (VkDescriptorBufferInfo){ f->data.buf, off[i], off[i + 1] - off[i] };
        wr[i] = (VkWriteDescriptorSet){ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, NULL, f->set, i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, NULL, &bi[i], NULL };
    }
    g->UpdateDescriptorSets(g->dev, 4, wr, 0, NULL);
    VkCommandBuffer c = f->cmd;
    if (!begin(g, c)) goto undrawn;
    record_uploads(g, c);
    if (y1 > y0) copy_rows(g, c, f->data.buf, off[4], g->atlas.img, y0, UI_ATLAS_DIM, y1 - y0, !g->atlas_ready);

    VkClearValue clear = { .color = { .float32 = { 0.0f, 0.0f, 0.0f, 1.0f } } };
    VkRenderPassBeginInfo rb = {
        VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = g->pass, .framebuffer = g->headless ? g->target_fb : g->swap_fb[img],
        .renderArea = { { 0, 0 }, { g->w, g->h } }, .clearValueCount = 1, .pClearValues = &clear,
    };
    g->CmdBeginRenderPass(c, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp = { 0.0f, 0.0f, (float)g->w, (float)g->h, 0.0f, 1.0f };
    g->CmdSetViewport(c, 0, 1, &vp);
    g->CmdSetScissor(c, 0, 1, &rb.renderArea);
    Push push = { .viewport = { (float)g->w, (float)g->h }, .scale = g->scale, .contrast = g->contrast, .clip_count = cn };
    memcpy(push.gamma, g->gamma, sizeof push.gamma);
    g->CmdPushConstants(c, g->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    g->CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 0, 1, &f->set, 0, NULL);
    for (uint32_t b = 0; b < BANDS; b++) {
        if (q_at[b + 1] > q_at[b]) {
            g->CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g->quad_p);
            g->CmdDraw(c, 6, q_at[b + 1] - q_at[b], 0, q_at[b]);
        }
        if (i_at[b + 1] > i_at[b]) g->CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g->image_p);
        for (uint32_t i = i_at[b]; i < i_at[b + 1];) {
            uint32_t id = g->order[i], j = i + 1;
            while (j < i_at[b + 1] && g->order[j] == id) j++;
            if (id && id <= MAX_IMAGES && g->images[id - 1].set) {
                g->CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 1, 1, &g->images[id - 1].set, 0, NULL);
                g->CmdDraw(c, 6, j - i, 0, i);
            }
            i = j;
        }
        if (g_at[b + 1] > g_at[b]) {
            g->CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g->glyph_p);
            g->CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, g->layout, 1, 1, &g->atlas.set, 0, NULL);
            g->CmdDraw(c, 6, g_at[b + 1] - g_at[b], 0, g_at[b]);
        }
    }
    g->CmdEndRenderPass(c);
    if (!submit(g, f, g->headless ? VK_NULL_HANDLE : f->acquired, g->headless ? VK_NULL_HANDLE : g->drawn[img])) goto undrawn;
    g->atlas_ready = true;
    if (!g->headless) {
        VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &g->drawn[img], .swapchainCount = 1, .pSwapchains = &g->swap, .pImageIndices = &img };
        VkResult r = g->QueuePresentKHR(g->queue, &pi);
        if (r == VK_SUBOPTIMAL_KHR || r == VK_ERROR_OUT_OF_DATE_KHR) g->swap_stale = true;
        else if (!fine(g, r)) return 0;
    }
    uint64_t us = now_us() - t0;
    return us ? us : 1;
undrawn: // its new letters go up with the next frame
    ui_text_mark_dirty(g->text, y0, y1);
    return 0;
}

void ui_gpu_set_icon_run_prefix(UiGpu *g, uint32_t count) { (void)g; (void)count; }
bool ui_gpu_post_next(UiGpu *g, UiLinuxPostPass fn, void *ctx) { (void)g; (void)fn; (void)ctx; return false; }
// Only upstream's own headless scripts write one; the app's `png_write` is in its native layer.
bool ui_gpu_save_png(UiGpu *g, const char *path) { (void)g; (void)path; errno = ENOSYS; return false; }

// Headless: the last frame, BGRA rows from the top. With no room given it answers the size.
uint64_t ui_gpu_read_pixels(UiGpu *g, uint8_t *dst, uint64_t dst_cap) {
    if (!g || !g->headless || !g->target.img || g->lost) return 0;
    uint64_t size = (uint64_t)g->w * g->h * 4;
    if (!dst_cap) return (uint64_t)g->w << 32 | g->h;
    Frame *f;
    Buf b = { 0 };
    if (!dst || dst_cap < size || !next_slot(g, &f) || !make_buf(g, &b, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) return 0;
    if (!begin(g, f->cmd)) { drop_buf(g, &b); return 0; }
    turn_image(g, f->cmd, g->target.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy bc = { .imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, .imageExtent = { g->w, g->h, 1 } };
    g->CmdCopyImageToBuffer(f->cmd, g->target.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b.buf, 1, &bc);
    bool ok = submit(g, f, VK_NULL_HANDLE, VK_NULL_HANDLE) && fine(g, g->QueueWaitIdle(g->queue));
    if (ok) memcpy(dst, b.map, size);
    g->DeviceWaitIdle(g->dev);
    drop_buf(g, &b);
    return ok ? size : 0;
}

void ui_gpu_destroy(UiGpu *g) {
    if (!g) return;
    if (g->dev && g->DeviceWaitIdle) {
        g->DeviceWaitIdle(g->dev);
        for (uint32_t i = 0; i < g->up_n; i++) drop_buf(g, &g->up[i].from);
        empty_trash(g, UINT64_MAX);
        for (uint32_t i = 0; i < MAX_IMAGES; i++) drop_tex(g, &g->images[i]);
        drop_tex(g, &g->atlas);
        if (g->target_fb) g->DestroyFramebuffer(g->dev, g->target_fb, NULL);
        drop_tex(g, &g->target);
        drop_swap(g);
        if (g->swap) g->DestroySwapchainKHR(g->dev, g->swap, NULL);
        for (uint32_t i = 0; i < FRAMES; i++) {
            drop_buf(g, &g->frames[i].data);
            if (g->frames[i].fence) g->DestroyFence(g->dev, g->frames[i].fence, NULL);
            if (g->frames[i].acquired) g->DestroySemaphore(g->dev, g->frames[i].acquired, NULL);
        }
        if (g->cmds) g->DestroyCommandPool(g->dev, g->cmds, NULL);
        if (g->pool) g->DestroyDescriptorPool(g->dev, g->pool, NULL);
        if (g->linear) g->DestroySampler(g->dev, g->linear, NULL);
        if (g->nearest) g->DestroySampler(g->dev, g->nearest, NULL);
        VkPipeline ps[3] = { g->quad_p, g->image_p, g->glyph_p };
        for (int i = 0; i < 3; i++) if (ps[i]) g->DestroyPipeline(g->dev, ps[i], NULL);
        if (g->layout) g->DestroyPipelineLayout(g->dev, g->layout, NULL);
        if (g->data_l) g->DestroyDescriptorSetLayout(g->dev, g->data_l, NULL);
        if (g->tex_l) g->DestroyDescriptorSetLayout(g->dev, g->tex_l, NULL);
        if (g->pass) g->DestroyRenderPass(g->dev, g->pass, NULL);
        g->DestroyDevice(g->dev, NULL);
    }
    if (g->surface) g->DestroySurfaceKHR(g->inst, g->surface, NULL);
    if (g->inst && g->DestroyInstance) g->DestroyInstance(g->inst, NULL);
    // The loader stays: some drivers leave threads and exit handlers behind.
    ui_text_destroy(g->text);
    free(g->glyphs); free(g->clips); free(g->order); free(g->up); free(g->trash);
    free(g);
}

uint64_t ui_gpu_render(
    UiGpu *g, const QuadInst *quads, uint32_t quad_count, const TextRun *runs, uint32_t run_count, const uint8_t *text_bytes, uint64_t text_len,
    const StrokeInst *strokes, uint32_t stroke_count, const ImageInst *images, uint32_t image_count, const ClipRect *clips, uint32_t clip_count, float sidebar_w_pt
) {
    return ui_gpu_render_scene(g, NULL, 0, quads, quad_count, runs, run_count, text_bytes, text_len, strokes, stroke_count, images, image_count, clips, clip_count, sidebar_w_pt);
}
#else
#error "Linux build: the headers of Wayland, xcb, xkbcommon, Vulkan, HarfBuzz, FreeType and Fontconfig are needed (tools/linux.Dockerfile)"
#endif
