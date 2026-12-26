/* VULKAN 2D|3D|TEST [RADEON|SOFTWARE] [SECONDS]: what GPU VULKAN starts. Moving pictures, or checks of
   vulkan.c with pictures that are known beforehand (check.c). Written as a program for any Vulkan
   would be; only its window (sdwin.h) belongs to SDOS. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include "sdgl.h"
#include "sdvk.h"
#include "sdwin.h"
#include "demo_vert.h"
#include "demo_frag.h"
int vk_check(void); extern int sdwin_software;
#define FN(X) X(vkCreateInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkCreateDevice) X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateImage) X(vkCreateImageView) X(vkCreateSampler) X(vkCreateDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkCreateShaderModule) X(vkCreateGraphicsPipelines) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkQueueSubmit) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkCreateSwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdBindVertexBuffers) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdCopyBufferToImage) X(vkCmdPipelineBarrier)
#define X(n) static PFN_##n n;
FN(X)
#undef X
#define OK(x) do { VkResult r_ = (x); if (r_) { fprintf(stderr, "Vulkan error %d (line %d)\n", r_, __LINE__); exit(1); } } while (0)
#define INFO(T, name, type, ...) T name = {.sType = VK_STRUCTURE_TYPE_##type, __VA_ARGS__}
enum { W = 480, H = 300, SQUARES = 40, CUBES = 13 };
static VkDevice dev;
static void win_size(void* w, int* a, int* b) { (void)w; *a = W; *b = H; }
static void win_show(void* w) { (void)w; sdwin_swap(); }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }
static VkBuffer buffer(size_t n, VkBufferUsageFlags use, void** p) {
    INFO(VkBufferCreateInfo, c, BUFFER_CREATE_INFO, .size = n, .usage = use); VkBuffer b; OK(vkCreateBuffer(dev, &c, 0, &b)); VkMemoryRequirements r; vkGetBufferMemoryRequirements(dev, b, &r);
    INFO(VkMemoryAllocateInfo, a, MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = 1); VkDeviceMemory m; OK(vkAllocateMemory(dev, &a, 0, &m)); OK(vkBindBufferMemory(dev, b, m, 0)); OK(vkMapMemory(dev, m, 0, n, 0, p)); return b;
}
static VkImageView image(VkFormat f, int w, int h, VkImageUsageFlags use, VkImage* out) {
    INFO(VkImageCreateInfo, c, IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {(uint32_t)w, (uint32_t)h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = 1, .usage = use); OK(vkCreateImage(dev, &c, 0, out)); VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, *out, &r);
    INFO(VkMemoryAllocateInfo, a, MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = 0); VkDeviceMemory m; OK(vkAllocateMemory(dev, &a, 0, &m)); OK(vkBindImageMemory(dev, *out, m, 0));
    INFO(VkImageViewCreateInfo, v, IMAGE_VIEW_CREATE_INFO, .image = *out, .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = f, .subresourceRange = {f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}); VkImageView i; OK(vkCreateImageView(dev, &v, 0, &i)); return i;
}
static VkShaderModule module(const void* p, size_t n) { INFO(VkShaderModuleCreateInfo, c, SHADER_MODULE_CREATE_INFO, .codeSize = n, .pCode = p); VkShaderModule m; OK(vkCreateShaderModule(dev, &c, 0, &m)); return m; }
typedef struct { float p[3], n[3], t[2]; } Vert;
static int cube(Vert* v) {        /* six faces, each seen from outside clockwise with y down */
    int k = 0; for (int f = 0; f < 6; f++) { int a = f / 2, b = (a + 1) % 3, c = (a + 2) % 3, up = f & 1; static const int q[6][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}}; for (int i = 0; i < 6; i++) { int j = up ? i : 5 - i; Vert* o = &v[k++]; memset(o, 0, sizeof(*o)); o->p[a] = up ? 1 : -1; o->n[a] = up ? 1 : -1; o->p[b] = q[j][0] ? 1 : -1; o->p[c] = q[j][1] ? 1 : -1; o->t[0] = (float)q[j][0]; o->t[1] = (float)q[j][1]; } }
    return k;
}
static void picture(uint32_t* p) { /* 64 x 64: a frame, and V K in it */
    static const char* const art[8] = {"........", "V...V.K.", "V...VK..", "V...KK..", ".V.V.K..", ".V.V.K.K", "..V..K.K", "........"};
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) { int edge = x < 3 || y < 3 || x > 60 || y > 60, on = art[y / 8][x / 8] != '.'; int g = 200 + ((x ^ y) & 31); p[y * 64 + x] = edge ? 0xff303030u : on ? 0xff2020c0u : 0xff000000u | (uint32_t)g * 0x10101u; }
}
int main(int argc, char** argv) {
    int three_d = -1, test = 0, want = -1; double seconds = 1e9;
    for (int i = 1; i < argc; i++) if (!strcasecmp(argv[i], "2D")) three_d = 0; else if (!strcasecmp(argv[i], "3D")) three_d = 1; else if (!strcasecmp(argv[i], "TEST")) test = 1; else if (!strcasecmp(argv[i], "RADEON")) want = 1; else if (!strcasecmp(argv[i], "SOFTWARE")) want = 0; else if (atoi(argv[i]) > 0) seconds = atoi(argv[i]); else three_d = -2;
    if ((three_d < 0 && !test) || three_d == -2) { puts("GPU VULKAN 2D|3D|TEST [RADEON|SOFTWARE] [SECONDS]\nQ or Esc ends the moving pictures. TEST compares known pictures, without a window."); return 1; }
    sdwin_software = !want; if (!sdwin_surface(W, H)) { puts("Not enough memory"); return 1; } if (want == 1 && !sdgl_on_card()) { puts("There is no Radeon that SDOS can use, or its test failed (GPU SHADER TEST tells more)."); return 1; }
    if (test) return vk_check();
#define X(n) if (!(n = (PFN_##n)sdvk_get(#n))) { puts("missing " #n); return 1; }
    FN(X)
    const char *surface = VK_KHR_SURFACE_EXTENSION_NAME, *chain = VK_KHR_SWAPCHAIN_EXTENSION_NAME; INFO(VkInstanceCreateInfo, ic, INSTANCE_CREATE_INFO, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &surface); VkInstance in; OK(vkCreateInstance(&ic, 0, &in)); uint32_t one = 1; VkPhysicalDevice pd; OK(vkEnumeratePhysicalDevices(in, &one, &pd)); VkPhysicalDeviceProperties pp; vkGetPhysicalDeviceProperties(pd, &pp);
    float pri = 1; INFO(VkDeviceQueueCreateInfo, qc, DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &pri); INFO(VkDeviceCreateInfo, dc, DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &qc, .enabledExtensionCount = 1, .ppEnabledExtensionNames = &chain); OK(vkCreateDevice(pd, &dc, 0, &dev)); VkQueue queue; vkGetDeviceQueue(dev, 0, 0, &queue);
    char title[64]; snprintf(title, sizeof(title), "Vulkan %s - %s", three_d ? "3D" : "2D", sdgl_on_card() ? "RADEON" : "SOFTWARE"); if (!sdwin_open(W, H, title)) { puts("The desktop gave no window"); return 1; }
    VkFormat cf = VK_FORMAT_B8G8R8A8_UNORM, zf = VK_FORMAT_D32_SFLOAT; INFO(VkSwapchainCreateInfoKHR, sw, SWAPCHAIN_CREATE_INFO_KHR, .surface = (VkSurfaceKHR)sdvk_surface(0, win_size, win_show), .minImageCount = 2, .imageFormat = cf, .imageExtent = {W, H}, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .presentMode = VK_PRESENT_MODE_FIFO_KHR); VkSwapchainKHR sc; OK(vkCreateSwapchainKHR(dev, &sw, 0, &sc)); VkImage shown[8], depth, tex; uint32_t n = 8; OK(vkGetSwapchainImagesKHR(dev, sc, &n, shown));
    VkImageView zv = image(zf, W, H, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &depth), tv = image(VK_FORMAT_R8G8B8A8_UNORM, 64, 64, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, &tex);
    void *vp, *up, *sp; VkBuffer vb = buffer(4096, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, &vp), ub = buffer(256, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, &up), sb = buffer(64 * 64 * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &sp); int points = cube(vp); picture(sp);
    /* The view: a little from above, 60 degrees, y down. */
    float *u = up, f = 1.55f, a = (float)H / W, tilt = .42f, s = sinf(tilt), c = cosf(tilt), zn = .5f, zz = 20, far_ = zz / (zz - zn); float m[16] = {f * a, 0, 0, 0, 0, -f * c, -s * far_, -s, 0, f * s, -c * far_, -c, 0, 0, 4.2f * far_ - zn * far_, 4.2f}; memcpy(u, m, 64); u[16] = .48f; u[17] = .72f; u[18] = .5f;
    VkAttachmentDescription ad[2] = {{0, cf, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, 2, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR}, {0, zf, 1, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, 2, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}}; VkAttachmentReference cr = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, zr = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sd = {.colorAttachmentCount = 1, .pColorAttachments = &cr, .pDepthStencilAttachment = &zr}; INFO(VkRenderPassCreateInfo, rc, RENDER_PASS_CREATE_INFO, .attachmentCount = 2, .pAttachments = ad, .subpassCount = 1, .pSubpasses = &sd); VkRenderPass rp; OK(vkCreateRenderPass(dev, &rc, 0, &rp)); VkFramebuffer fb[8];
    for (uint32_t i = 0; i < n; i++) { INFO(VkImageViewCreateInfo, v, IMAGE_VIEW_CREATE_INFO, .image = shown[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = cf, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}); VkImageView at[2] = {0, zv}; OK(vkCreateImageView(dev, &v, 0, &at[0])); INFO(VkFramebufferCreateInfo, fi, FRAMEBUFFER_CREATE_INFO, .renderPass = rp, .attachmentCount = 2, .pAttachments = at, .width = W, .height = H, .layers = 1); OK(vkCreateFramebuffer(dev, &fi, 0, &fb[i])); }
    INFO(VkSamplerCreateInfo, si, SAMPLER_CREATE_INFO, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE); VkSampler sam; OK(vkCreateSampler(dev, &si, 0, &sam)); VkDescriptorSetLayoutBinding lb[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, 0}, {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, 0}};
    INFO(VkDescriptorSetLayoutCreateInfo, lc, DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 2, .pBindings = lb); VkDescriptorSetLayout sl; OK(vkCreateDescriptorSetLayout(dev, &lc, 0, &sl)); VkPushConstantRange pr = {VK_SHADER_STAGE_VERTEX_BIT, 0, 8}; INFO(VkPipelineLayoutCreateInfo, plc, PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr); VkPipelineLayout pl; OK(vkCreatePipelineLayout(dev, &plc, 0, &pl));
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}}; INFO(VkDescriptorPoolCreateInfo, pc, DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1, .poolSizeCount = 2, .pPoolSizes = ps); VkDescriptorPool dp; OK(vkCreateDescriptorPool(dev, &pc, 0, &dp)); INFO(VkDescriptorSetAllocateInfo, da, DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &sl); VkDescriptorSet set; OK(vkAllocateDescriptorSets(dev, &da, &set));
    VkDescriptorBufferInfo bi = {ub, 0, 80}; VkDescriptorImageInfo ii = {sam, tv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 0, &bi, 0}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, 0, 0}}; vkUpdateDescriptorSets(dev, 2, w, 0, 0);
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = module(demo_vert, demo_vert_len), .pName = "main"}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = module(demo_frag, demo_frag_len), .pName = "main"}};
    VkVertexInputBindingDescription vbd = {0, sizeof(Vert), VK_VERTEX_INPUT_RATE_VERTEX}; VkVertexInputAttributeDescription va[3] = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 12}, {2, 0, VK_FORMAT_R32G32_SFLOAT, 24}}; INFO(VkPipelineVertexInputStateCreateInfo, vi, PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &vbd, .vertexAttributeDescriptionCount = 3, .pVertexAttributeDescriptions = va);
    INFO(VkPipelineInputAssemblyStateCreateInfo, ia, PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST); VkViewport view = {0, 0, W, H, 0, 1}; VkRect2D all = {{0, 0}, {W, H}}; INFO(VkPipelineViewportStateCreateInfo, vps, PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &view, .scissorCount = 1, .pScissors = &all);
    INFO(VkPipelineRasterizationStateCreateInfo, rs, PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1); INFO(VkPipelineMultisampleStateCreateInfo, ms, PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = 1); INFO(VkPipelineDepthStencilStateCreateInfo, ds, PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, .depthTestEnable = (VkBool32)three_d, .depthWriteEnable = (VkBool32)three_d, .depthCompareOp = VK_COMPARE_OP_LESS);
    VkPipelineColorBlendAttachmentState ba = {(VkBool32)!three_d, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD, 15}; INFO(VkPipelineColorBlendStateCreateInfo, cbs, PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &ba);
    INFO(VkGraphicsPipelineCreateInfo, gp, GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vps, .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds, .pColorBlendState = &cbs, .layout = pl, .renderPass = rp); VkPipeline pipe; OK(vkCreateGraphicsPipelines(dev, 0, 1, &gp, 0, &pipe));
    INFO(VkCommandPoolCreateInfo, cp, COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT); VkCommandPool pool; OK(vkCreateCommandPool(dev, &cp, 0, &pool)); INFO(VkCommandBufferAllocateInfo, ca, COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1); VkCommandBuffer cb; OK(vkAllocateCommandBuffers(dev, &ca, &cb));
    INFO(VkFenceCreateInfo, fc, FENCE_CREATE_INFO); VkFence done; OK(vkCreateFence(dev, &fc, 0, &done)); INFO(VkSemaphoreCreateInfo, sm, SEMAPHORE_CREATE_INFO); VkSemaphore got, drawn; OK(vkCreateSemaphore(dev, &sm, 0, &got)); OK(vkCreateSemaphore(dev, &sm, 0, &drawn)); INFO(VkCommandBufferBeginInfo, bg, COMMAND_BUFFER_BEGIN_INFO);
    double start = now(), last = start; int pictures = 0, before = 0, first = 1, end = 0;
    while (!end) {
        double t = now() - start; if (t > seconds || sdwin_close_requested()) break; int k[4], mouse[6]; while (sdwin_key(k)) if (k[0] == 1 && (k[2] == 27 || k[2] == 'q' || k[2] == 'Q' || k[1] == 41)) end = 1; sdwin_mouse(mouse);
        uint32_t i; OK(vkAcquireNextImageKHR(dev, sc, ~0ull, got, 0, &i)); OK(vkResetCommandBuffer(cb, 0)); OK(vkBeginCommandBuffer(cb, &bg));
        if (first) {
            first = 0; VkBufferImageCopy r = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .imageExtent = {64, 64, 1}}; INFO(VkImageMemoryBarrier, b, IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .image = tex, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b); vkCmdCopyBufferToImage(cb, sb, tex, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r); b.srcAccessMask = b.dstAccessMask; b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT; b.oldLayout = b.newLayout; b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, 0, 0, 0, 1, &b);
        }
        VkClearValue cl[2] = {{.color = {{.05f, .07f, .16f, 1}}}, {.depthStencil = {1, 0}}}; INFO(VkRenderPassBeginInfo, rb, RENDER_PASS_BEGIN_INFO, .renderPass = rp, .framebuffer = fb[i], .renderArea = all, .clearValueCount = 2, .pClearValues = cl); vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE); vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe); vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl, 0, 1, &set, 0, 0);
        VkDeviceSize zero = 0; vkCmdBindVertexBuffers(cb, 0, 1, &vb, &zero); struct { float t; int d; } push = {(float)t, three_d}; vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_VERTEX_BIT, 0, 8, &push); if (three_d) vkCmdDraw(cb, (uint32_t)points, CUBES, 0, 0); else vkCmdDraw(cb, 6, SQUARES, 30, 0); vkCmdEndRenderPass(cb); OK(vkEndCommandBuffer(cb));
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT; INFO(VkSubmitInfo, su, SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &got, .pWaitDstStageMask = &stage, .commandBufferCount = 1, .pCommandBuffers = &cb, .signalSemaphoreCount = 1, .pSignalSemaphores = &drawn); OK(vkQueueSubmit(queue, 1, &su, done)); OK(vkWaitForFences(dev, 1, &done, 1, ~0ull)); OK(vkResetFences(dev, 1, &done));
        INFO(VkPresentInfoKHR, pi, PRESENT_INFO_KHR, .waitSemaphoreCount = 1, .pWaitSemaphores = &drawn, .swapchainCount = 1, .pSwapchains = &sc, .pImageIndices = &i); OK(vkQueuePresentKHR(queue, &pi)); pictures++; double at = now();
        if (at - last >= 1) { snprintf(title, sizeof(title), "Vulkan %s - %s  %.0f FPS", three_d ? "3D" : "2D", sdgl_on_card() ? "RADEON" : "SOFTWARE", (pictures - before) / (at - last)); sdwin_title(title); last = at; before = pictures; } usleep(500);
    }
    double t = now() - start; sdwin_close(); printf("%s, Vulkan %d.%d: %d pictures in %.1f s, %.1f per second\n", pp.deviceName, VK_API_VERSION_MAJOR(pp.apiVersion), VK_API_VERSION_MINOR(pp.apiVersion), pictures, t, pictures / t); return 0;
}
