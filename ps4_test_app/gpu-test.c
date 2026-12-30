// GPU half of the Bazzite PS4 test app (bazzite-ps4-test starts it).
//
//   gpu-test info                    name and driver of the GPU
//   gpu-test draw|image|compute|address
//                                    one off-screen test, checked pixel by pixel
//   gpu-test live [options]          moving scenes in a window, with CPU and GPU use
//     --atlas FILE   glyphs for the text panel (made by the Python half)
//     --seconds N    move on after N seconds per scene and quit after the last;
//                    without it the user switches scenes
//     --no-address   leave out the scene that needs the "address" test to pass
//     --windowed
//
// Prints one JSON object per line. Exit status: 0 passed, 1 failed, 2 the GPU
// never finished, 3 no usable Vulkan, 4 closed by the user.
//
// It is a separate program because a stuck GPU job can take its process down.
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include "shaders.h"

enum { PASSED, FAILED, STUCK, NO_VULKAN, CLOSED };

#define TIMEOUT_NS 5000000000ull
#define ST(name) .sType = VK_STRUCTURE_TYPE_##name
#define LEN(a) (sizeof(a) / sizeof(*(a)))
#define COLOR VK_IMAGE_ASPECT_COLOR_BIT
#define DEPTH VK_IMAGE_ASPECT_DEPTH_BIT

typedef struct {
    float size[2], time, dt;
    uint32_t particles[2];
    int32_t mode, pad;
} Push;

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    void *map;
    VkDeviceAddress address;
} Buffer;

typedef struct {
    VkImage img;
    VkDeviceMemory mem;
    VkImageView view;
    VkFormat format;
    uint32_t w, h, mips;
    VkImageAspectFlags aspect;
} Image;

static VkInstance instance;
static VkPhysicalDevice gpu;
static VkPhysicalDeviceProperties props;
static VkPhysicalDeviceMemoryProperties memory;
static VkDevice dev;
static VkQueue queue;
static uint32_t family;
static VkCommandPool pool;
static VkDescriptorSetLayout set_layout;
static VkPipelineLayout layout;
static VkDescriptorPool set_pool;
static VkSampler nearest, trilinear;
static VkSurfaceKHR surface;
static const char *stage = "start"; // for messages

static void json_text(const char *s)
{
    putchar('"');
    for (; *s; s++)
        if (*s == '"' || *s == '\\')
            printf("\\%c", *s);
        else if ((unsigned char)*s >= 32)
            putchar(*s);
    putchar('"');
}

// Print the result and leave at once: cleaning up would wait for a stuck GPU
static _Noreturn void finish(int status, const char *fmt, ...)
{
    char text[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    printf("{\"result\": %d, \"stage\": ", status);
    json_text(stage);
    printf(", \"detail\": ");
    json_text(text);
    printf("}\n");
    fflush(stdout);
    _exit(status);
}

static void check(VkResult r, const char *what)
{
    if (r >= 0 && r != VK_TIMEOUT)
        return;
    if (r == VK_TIMEOUT || r == VK_ERROR_DEVICE_LOST)
        finish(STUCK, "%s", r == VK_TIMEOUT ? "The GPU did not finish within 5 seconds"
                                            : "The GPU stopped responding and was reset");
    finish(FAILED, "%s returned %d", what, r);
}
#define VK(call) check((call), #call)

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// ---- device ----------------------------------------------------------------

static void create_instance(SDL_Window *window)
{
    const char *exts[16];
    unsigned count = 0;
    if (window) {
        count = LEN(exts);
        if (!SDL_Vulkan_GetInstanceExtensions(window, &count, exts))
            finish(NO_VULKAN, "%s", SDL_GetError());
    }
    VkApplicationInfo app = {ST(APPLICATION_INFO), .pApplicationName = "bazzite-ps4-test",
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ci = {ST(INSTANCE_CREATE_INFO), .pApplicationInfo = &app,
                               .enabledExtensionCount = count, .ppEnabledExtensionNames = exts};
    VkResult r = vkCreateInstance(&ci, NULL, &instance);
    if (r)
        finish(NO_VULKAN, "Vulkan could not start (%d)", r);
}

static void pick_gpu(void)
{
    VkPhysicalDevice list[16];
    uint32_t n = LEN(list);
    if (vkEnumeratePhysicalDevices(instance, &n, list) < 0 || !n)
        finish(NO_VULKAN, "No Vulkan driver found a GPU");
    int best = -1;
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(list[i], &p);
        int score = p.vendorID == 0x1002 ? 2 : p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
        if (score > best) {
            best = score;
            gpu = list[i];
            props = p;
        }
    }
    vkGetPhysicalDeviceMemoryProperties(gpu, &memory);
}

static void create_device(void)
{
    if (props.apiVersion < VK_API_VERSION_1_3)
        finish(NO_VULKAN, "%s only has Vulkan %u.%u, 1.3 is needed", props.deviceName,
               VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion));
    VkQueueFamilyProperties q[16];
    uint32_t n = LEN(q);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, q);
    for (family = 0; family < n; family++) {
        VkBool32 present = VK_TRUE;
        if (surface)
            VK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, surface, &present));
        if ((q[family].queueFlags & 3) == 3 && present)
            break;
    }
    if (family == n)
        finish(NO_VULKAN, "The GPU cannot draw to this screen");

    VkPhysicalDeviceVulkan13Features have13 = {ST(PHYSICAL_DEVICE_VULKAN_1_3_FEATURES)};
    VkPhysicalDeviceVulkan12Features have12 = {ST(PHYSICAL_DEVICE_VULKAN_1_2_FEATURES), .pNext = &have13};
    VkPhysicalDeviceFeatures2 have = {ST(PHYSICAL_DEVICE_FEATURES_2), .pNext = &have12};
    vkGetPhysicalDeviceFeatures2(gpu, &have);
    if (!have12.bufferDeviceAddress || !have13.dynamicRendering)
        finish(NO_VULKAN, "The driver lacks features that games need");

    VkPhysicalDeviceVulkan13Features f13 = {ST(PHYSICAL_DEVICE_VULKAN_1_3_FEATURES), .dynamicRendering = VK_TRUE};
    VkPhysicalDeviceVulkan12Features f12 = {ST(PHYSICAL_DEVICE_VULKAN_1_2_FEATURES), .pNext = &f13,
                                            .bufferDeviceAddress = VK_TRUE};
    float priority = 1;
    VkDeviceQueueCreateInfo qc = {ST(DEVICE_QUEUE_CREATE_INFO), .queueFamilyIndex = family,
                                  .queueCount = 1, .pQueuePriorities = &priority};
    const char *ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo ci = {ST(DEVICE_CREATE_INFO), .pNext = &f12, .queueCreateInfoCount = 1,
                             .pQueueCreateInfos = &qc, .enabledExtensionCount = surface ? 1 : 0,
                             .ppEnabledExtensionNames = &ext};
    VkResult r = vkCreateDevice(gpu, &ci, NULL, &dev);
    if (r)
        finish(NO_VULKAN, "The GPU could not be opened (%d)", r);
    vkGetDeviceQueue(dev, family, 0, &queue);

    VkCommandPoolCreateInfo pc = {ST(COMMAND_POOL_CREATE_INFO), .queueFamilyIndex = family,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
    VK(vkCreateCommandPool(dev, &pc, NULL, &pool));

    // One layout for everything: a buffer and two textures
    VkDescriptorSetLayoutBinding b[3] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL},
        {2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL}};
    VkDescriptorSetLayoutCreateInfo lc = {ST(DESCRIPTOR_SET_LAYOUT_CREATE_INFO), .bindingCount = 3, .pBindings = b};
    VK(vkCreateDescriptorSetLayout(dev, &lc, NULL, &set_layout));
    VkPushConstantRange range = {VK_SHADER_STAGE_ALL, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pl = {ST(PIPELINE_LAYOUT_CREATE_INFO), .setLayoutCount = 1, .pSetLayouts = &set_layout,
                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    VK(vkCreatePipelineLayout(dev, &pl, NULL, &layout));
    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16}};
    VkDescriptorPoolCreateInfo dp = {ST(DESCRIPTOR_POOL_CREATE_INFO), .maxSets = 8, .poolSizeCount = 2, .pPoolSizes = sizes};
    VK(vkCreateDescriptorPool(dev, &dp, NULL, &set_pool));
    VkSamplerCreateInfo sc = {ST(SAMPLER_CREATE_INFO), .maxLod = VK_LOD_CLAMP_NONE};
    VK(vkCreateSampler(dev, &sc, NULL, &nearest));
    sc.magFilter = sc.minFilter = VK_FILTER_LINEAR;
    sc.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    VK(vkCreateSampler(dev, &sc, NULL, &trilinear));
}

// ---- helpers ---------------------------------------------------------------

static VkDeviceMemory allocate(VkMemoryRequirements req, VkMemoryPropertyFlags want, bool address)
{
    uint32_t type = 0;
    while (type < memory.memoryTypeCount &&
           !((req.memoryTypeBits >> type & 1) && (memory.memoryTypes[type].propertyFlags & want) == want))
        type++;
    if (type == memory.memoryTypeCount)
        finish(FAILED, "No suitable GPU memory");
    VkMemoryAllocateFlagsInfo flags = {ST(MEMORY_ALLOCATE_FLAGS_INFO), .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkMemoryAllocateInfo ai = {ST(MEMORY_ALLOCATE_INFO), .pNext = address ? &flags : NULL,
                               .allocationSize = req.size, .memoryTypeIndex = type};
    VkDeviceMemory m;
    VK(vkAllocateMemory(dev, &ai, NULL, &m));
    return m;
}

static Buffer make_buffer(VkDeviceSize size, bool host)
{
    Buffer b = {0};
    VkBufferCreateInfo ci = {ST(BUFFER_CREATE_INFO), .size = size,
                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT};
    VK(vkCreateBuffer(dev, &ci, NULL, &b.buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(dev, b.buf, &req);
    b.mem = allocate(req, host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                               : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, true);
    VK(vkBindBufferMemory(dev, b.buf, b.mem, 0));
    if (host)
        VK(vkMapMemory(dev, b.mem, 0, VK_WHOLE_SIZE, 0, &b.map));
    VkBufferDeviceAddressInfo ai = {ST(BUFFER_DEVICE_ADDRESS_INFO), .buffer = b.buf};
    b.address = vkGetBufferDeviceAddress(dev, &ai);
    return b;
}

static VkImageView make_view(VkImage img, VkFormat format, VkImageAspectFlags aspect, uint32_t mips)
{
    VkImageViewCreateInfo ci = {ST(IMAGE_VIEW_CREATE_INFO), .image = img, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                .format = format, .subresourceRange = {aspect, 0, mips, 0, 1}};
    VkImageView v;
    VK(vkCreateImageView(dev, &ci, NULL, &v));
    return v;
}

static Image make_image(VkFormat format, uint32_t w, uint32_t h, uint32_t mips, VkImageUsageFlags usage)
{
    Image i = {.format = format, .w = w, .h = h, .mips = mips,
               .aspect = format == VK_FORMAT_D32_SFLOAT ? DEPTH : COLOR};
    VkImageCreateInfo ci = {ST(IMAGE_CREATE_INFO), .imageType = VK_IMAGE_TYPE_2D, .format = format,
                            .extent = {w, h, 1}, .mipLevels = mips, .arrayLayers = 1,
                            .samples = VK_SAMPLE_COUNT_1_BIT, .usage = usage};
    VK(vkCreateImage(dev, &ci, NULL, &i.img));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(dev, i.img, &req);
    i.mem = allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
    VK(vkBindImageMemory(dev, i.img, i.mem, 0));
    i.view = make_view(i.img, format, i.aspect, mips);
    return i;
}

static void free_buffer(Buffer *b)
{
    vkDestroyBuffer(dev, b->buf, NULL);
    vkFreeMemory(dev, b->mem, NULL);
}

static void free_image(Image *i)
{
    vkDestroyImageView(dev, i->view, NULL);
    vkDestroyImage(dev, i->img, NULL);
    vkFreeMemory(dev, i->mem, NULL);
}

static VkDescriptorSet make_set(Buffer *buffer, Image *tex, Image *atlas)
{
    VkDescriptorSetAllocateInfo ai = {ST(DESCRIPTOR_SET_ALLOCATE_INFO), .descriptorPool = set_pool,
                                      .descriptorSetCount = 1, .pSetLayouts = &set_layout};
    VkDescriptorSet set;
    VK(vkAllocateDescriptorSets(dev, &ai, &set));
    VkDescriptorBufferInfo bi = {buffer ? buffer->buf : VK_NULL_HANDLE, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo ti = {trilinear, tex ? tex->view : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo gi = {trilinear, atlas ? atlas->view : VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w[3];
    uint32_t n = 0;
    VkWriteDescriptorSet base = {ST(WRITE_DESCRIPTOR_SET), .dstSet = set, .descriptorCount = 1};
    if (buffer) {
        w[n] = base;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[n++].pBufferInfo = &bi;
    }
    if (tex) {
        w[n] = base;
        w[n].dstBinding = 1;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[n++].pImageInfo = &ti;
    }
    if (atlas) {
        w[n] = base;
        w[n].dstBinding = 2;
        w[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[n++].pImageInfo = &gi;
    }
    vkUpdateDescriptorSets(dev, n, w, 0, NULL);
    return set;
}

static VkCommandBuffer new_commands(void)
{
    VkCommandBufferAllocateInfo ai = {ST(COMMAND_BUFFER_ALLOCATE_INFO), .commandPool = pool, .commandBufferCount = 1};
    VkCommandBuffer c;
    VK(vkAllocateCommandBuffers(dev, &ai, &c));
    return c;
}

static void begin(VkCommandBuffer c)
{
    VkCommandBufferBeginInfo bi = {ST(COMMAND_BUFFER_BEGIN_INFO), .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    VK(vkBeginCommandBuffer(c, &bi));
}

// Submit and wait; a job that never finishes ends the program with STUCK
static void run(VkCommandBuffer c)
{
    VK(vkEndCommandBuffer(c));
    VkFenceCreateInfo fc = {ST(FENCE_CREATE_INFO)};
    VkFence fence;
    VK(vkCreateFence(dev, &fc, NULL, &fence));
    VkSubmitInfo si = {ST(SUBMIT_INFO), .commandBufferCount = 1, .pCommandBuffers = &c};
    VK(vkQueueSubmit(queue, 1, &si, fence));
    VK(vkWaitForFences(dev, 1, &fence, VK_TRUE, TIMEOUT_NS));
    vkDestroyFence(dev, fence, NULL);
    vkFreeCommandBuffers(dev, pool, 1, &c);
}

static void image_barrier(VkCommandBuffer c, VkImage img, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = {ST(IMAGE_MEMORY_BARRIER),
                              .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                              .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                              .oldLayout = from, .newLayout = to,
                              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .image = img, .subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, 1}};
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, 1, &b);
}

static void memory_barrier(VkCommandBuffer c)
{
    VkMemoryBarrier b = {ST(MEMORY_BARRIER), .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
                         .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &b, 0, NULL, 0, NULL);
}

static VkShaderModule module(const uint32_t *code, size_t size)
{
    VkShaderModuleCreateInfo ci = {ST(SHADER_MODULE_CREATE_INFO), .codeSize = size, .pCode = code};
    VkShaderModule m;
    VK(vkCreateShaderModule(dev, &ci, NULL, &m));
    return m;
}
#define MODULE(name) module(spv_##name, sizeof spv_##name)

static VkPipeline compute_pipeline(VkShaderModule m)
{
    VkComputePipelineCreateInfo ci = {ST(COMPUTE_PIPELINE_CREATE_INFO),
                                      .stage = {ST(PIPELINE_SHADER_STAGE_CREATE_INFO), .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                                                .module = m, .pName = "main"},
                                      .layout = layout};
    VkPipeline p;
    VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p));
    return p;
}

enum { OPAQUE, ADD, ALPHA };

static VkPipeline pipeline(VkShaderModule vert, VkShaderModule frag, VkPrimitiveTopology topology,
                           VkFormat color, VkFormat depth, int blend)
{
    VkPipelineShaderStageCreateInfo stages[2] = {
        {ST(PIPELINE_SHADER_STAGE_CREATE_INFO), .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vert, .pName = "main"},
        {ST(PIPELINE_SHADER_STAGE_CREATE_INFO), .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = frag, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vi = {ST(PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO)};
    VkPipelineInputAssemblyStateCreateInfo ia = {ST(PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO), .topology = topology};
    VkPipelineViewportStateCreateInfo vp = {ST(PIPELINE_VIEWPORT_STATE_CREATE_INFO), .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {ST(PIPELINE_RASTERIZATION_STATE_CREATE_INFO), .lineWidth = 1};
    VkPipelineMultisampleStateCreateInfo ms = {ST(PIPELINE_MULTISAMPLE_STATE_CREATE_INFO), .rasterizationSamples = 1};
    VkPipelineDepthStencilStateCreateInfo ds = {ST(PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO), .depthTestEnable = depth != 0,
                                                .depthWriteEnable = depth != 0, .depthCompareOp = VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState ba = {
        .blendEnable = blend != OPAQUE,
        .srcColorBlendFactor = blend == ALPHA ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_ONE,
        .dstColorBlendFactor = blend == ALPHA ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE,
        .srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO, .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE, .colorWriteMask = 15};
    VkPipelineColorBlendStateCreateInfo cb = {ST(PIPELINE_COLOR_BLEND_STATE_CREATE_INFO), .attachmentCount = 1, .pAttachments = &ba};
    VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dy = {ST(PIPELINE_DYNAMIC_STATE_CREATE_INFO), .dynamicStateCount = 2, .pDynamicStates = dyn};
    VkPipelineRenderingCreateInfo ri = {ST(PIPELINE_RENDERING_CREATE_INFO), .colorAttachmentCount = 1,
                                        .pColorAttachmentFormats = &color, .depthAttachmentFormat = depth};
    VkGraphicsPipelineCreateInfo ci = {ST(GRAPHICS_PIPELINE_CREATE_INFO), .pNext = &ri, .stageCount = 2, .pStages = stages,
                                       .pVertexInputState = &vi, .pInputAssemblyState = &ia, .pViewportState = &vp,
                                       .pRasterizationState = &rs, .pMultisampleState = &ms, .pDepthStencilState = &ds,
                                       .pColorBlendState = &cb, .pDynamicState = &dy, .layout = layout};
    VkPipeline p;
    VK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &ci, NULL, &p));
    return p;
}

static void begin_draw(VkCommandBuffer c, VkImageView view, uint32_t w, uint32_t h, VkImageView depth, bool clear)
{
    VkRenderingAttachmentInfo ca = {ST(RENDERING_ATTACHMENT_INFO), .imageView = view,
                                    .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                    .loadOp = clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                                    .clearValue = {.color = {{0.02f, 0.02f, 0.05f, 1}}}};
    VkRenderingAttachmentInfo da = {ST(RENDERING_ATTACHMENT_INFO), .imageView = depth,
                                    .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                    .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .clearValue = {.depthStencil = {1, 0}}};
    VkRenderingInfo ri = {ST(RENDERING_INFO), .renderArea = {{0, 0}, {w, h}}, .layerCount = 1,
                          .colorAttachmentCount = 1, .pColorAttachments = &ca, .pDepthAttachment = depth ? &da : NULL};
    vkCmdBeginRendering(c, &ri);
    VkViewport v = {0, 0, w, h, 0, 1};
    VkRect2D s = {{0, 0}, {w, h}};
    vkCmdSetViewport(c, 0, 1, &v);
    vkCmdSetScissor(c, 0, 1, &s);
}

static void push(VkCommandBuffer c, const Push *p)
{
    vkCmdPushConstants(c, layout, VK_SHADER_STAGE_ALL, 0, sizeof *p, p);
}

static void bind(VkCommandBuffer c, VkPipelineBindPoint point, VkPipeline p, VkDescriptorSet set)
{
    vkCmdBindPipeline(c, point, p);
    if (set)
        vkCmdBindDescriptorSets(c, point, layout, 0, 1, &set, 0, NULL);
}

static void upload(Image *img, Buffer *from, const VkBufferImageCopy *regions, uint32_t count)
{
    VkCommandBuffer c = new_commands();
    begin(c);
    image_barrier(c, img->img, img->aspect, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(c, from->buf, img->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
    image_barrier(c, img->img, img->aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    run(c);
}

// Copy an image in `from` layout into a buffer
static void read_back(VkCommandBuffer c, Image *img, VkImageLayout from, Buffer *to, const VkBufferImageCopy *regions, uint32_t count)
{
    image_barrier(c, img->img, img->aspect, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vkCmdCopyImageToBuffer(c, img->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to->buf, count, regions);
    memory_barrier(c);
}

// ---- off-screen tests ------------------------------------------------------

static void compare(const char *what, const uint8_t *want, const uint8_t *got, size_t n, int tolerance)
{
    size_t bad = 0;
    for (size_t i = 0; i < n; i++)
        bad += abs(want[i] - got[i]) > tolerance;
    if (bad)
        finish(FAILED, "%s: %.1f%% of the data is wrong", what, 100.0 * bad / n);
}

static void test_compute(bool address)
{
    enum { N = 16384 };
    stage = address ? "compute with addresses" : "compute";
    Buffer b = make_buffer(N * 4, true);
    uint32_t *d = b.map;
    for (uint32_t i = 0; i < N; i++)
        d[i] = i;
    VkPipeline p = compute_pipeline(address ? MODULE(test_address_comp) : MODULE(test_buffer_comp));
    VkCommandBuffer c = new_commands();
    begin(c);
    bind(c, VK_PIPELINE_BIND_POINT_COMPUTE, p, make_set(&b, NULL, NULL));
    Push pc = {.particles = {(uint32_t)b.address, (uint32_t)(b.address >> 32)}};
    push(c, &pc);
    vkCmdDispatch(c, 64, 1, 1);
    memory_barrier(c);
    run(c);
    for (uint32_t i = 0; i < 4096; i++) {
        uint32_t want = (address ? i : (i & ~63u) + 63 - (i & 63)) + 7;
        if (d[i + 4096] != want)
            finish(FAILED, "Value %u is %u instead of %u", i, d[i + 4096], want);
    }
    if (address) {
        if (d[8192] != 8192 + 4096)
            finish(FAILED, "The atomic counter is %u instead of %u", d[8192], 8192 + 4096);
        for (uint32_t i = 8200; i < 8216; i++)
            if (d[i] != 5)
                finish(FAILED, "Indirect value %u is %u instead of 5", i, d[i]);
    }
    finish(PASSED, "4096 GPU threads gave the right answers");
}

static void test_image(void)
{
    static const struct { VkFormat format; uint32_t bytes, block; const char *name; } formats[] = {
        {VK_FORMAT_R8G8B8A8_UNORM, 4, 1, "RGBA8"}, {VK_FORMAT_R8_UNORM, 1, 1, "R8"},
        {VK_FORMAT_R16G16B16A16_SFLOAT, 8, 1, "RGBA16F"},
        {VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, 4, "BC1"}, {VK_FORMAT_BC7_UNORM_BLOCK, 16, 4, "BC7"}};
    static const uint32_t sizes[] = {16, 64, 256, 1024, 2048};
    int done = 0;
    for (size_t f = 0; f < LEN(formats); f++)
        for (size_t s = 0; s < LEN(sizes); s++) {
            uint32_t w = sizes[s], mips = 0;
            VkBufferImageCopy r[12] = {0};
            size_t total = 0;
            char name[64];
            snprintf(name, sizeof name, "%s texture, %u x %u", formats[f].name, w, w);
            stage = name;
            VkFormatProperties fp;
            vkGetPhysicalDeviceFormatProperties(gpu, formats[f].format, &fp);
            if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
                finish(FAILED, "The driver does not support this format");
            for (; w >> mips; mips++) {
                uint32_t side = w >> mips, blocks = (side + formats[f].block - 1) / formats[f].block;
                r[mips] = (VkBufferImageCopy){.bufferOffset = total, .imageSubresource = {COLOR, mips, 0, 1},
                                              .imageExtent = {side, side, 1}};
                total += ((size_t)blocks * blocks * formats[f].bytes + 255) & ~(size_t)255;
            }
            Buffer a = make_buffer(total, true), b = make_buffer(total, true);
            uint8_t *in = a.map, *out = b.map;
            // Half floats need valid bit patterns; 0x3c in the high byte is about 1.0
            for (size_t i = 0; i < total; i++)
                in[i] = formats[f].format == VK_FORMAT_R16G16B16A16_SFLOAT && (i & 1) ? 0x3c : (uint8_t)(i * 7 + (i >> 9) * 13);
            memset(out, 0xEE, total);
            Image img = make_image(formats[f].format, w, w, mips,
                                   VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
            upload(&img, &a, r, mips);
            VkCommandBuffer c = new_commands();
            begin(c);
            read_back(c, &img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &b, r, mips);
            run(c);
            for (uint32_t m = 0; m < mips; m++) {
                uint32_t blocks = ((w >> m) + formats[f].block - 1) / formats[f].block;
                compare(name, in + r[m].bufferOffset, out + r[m].bufferOffset, (size_t)blocks * blocks * formats[f].bytes, 0);
            }
            free_image(&img);
            free_buffer(&a);
            free_buffer(&b);
            done++;
        }
    finish(PASSED, "%d textures came back unchanged", done);
}

static void test_draw(void)
{
    static const uint32_t sizes[][2] = {{64, 64}, {640, 360}, {1920, 1080}};
    const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkShaderModule full = MODULE(fullscreen_vert);
    VkPipeline pattern = pipeline(full, MODULE(test_pattern_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, format, 0, OPAQUE);
    VkPipeline sample = pipeline(full, MODULE(test_copy_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, format, 0, OPAQUE);
    VkPipeline deep = pipeline(MODULE(test_depth_vert), MODULE(test_depth_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                               format, VK_FORMAT_D32_SFLOAT, OPAQUE);
    for (size_t s = 0; s < LEN(sizes); s++) {
        uint32_t w = sizes[s][0], h = sizes[s][1];
        size_t bytes = (size_t)w * h * 4;
        stage = "drawing";
        const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Image a = make_image(format, w, h, 1, usage), b = make_image(format, w, h, 1, usage);
        Image z = make_image(VK_FORMAT_D32_SFLOAT, w, h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
        Buffer first = make_buffer(bytes, true), copy = make_buffer(bytes, true), depth = make_buffer(bytes, true);
        uint8_t *want = malloc(bytes);
        VkBufferImageCopy r = {.imageSubresource = {COLOR, 0, 0, 1}, .imageExtent = {w, h, 1}};
        VkDescriptorSet set = make_set(NULL, &a, NULL);
        Push pc = {0};

        // Draw a pattern, then use the result as a texture for a second draw
        VkCommandBuffer c = new_commands();
        begin(c);
        image_barrier(c, a.img, COLOR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        begin_draw(c, a.view, w, h, NULL, true);
        bind(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pattern, VK_NULL_HANDLE);
        vkCmdDraw(c, 3, 1, 0, 0);
        vkCmdEndRendering(c);
        image_barrier(c, a.img, COLOR, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        image_barrier(c, b.img, COLOR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        begin_draw(c, b.view, w, h, NULL, true);
        bind(c, VK_PIPELINE_BIND_POINT_GRAPHICS, sample, set);
        vkCmdDraw(c, 3, 1, 0, 0);
        vkCmdEndRendering(c);
        read_back(c, &a, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &first, &r, 1);
        read_back(c, &b, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, &copy, &r, 1);
        run(c);
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                uint8_t *p = want + (y * w + x) * 4;
                p[0] = x;
                p[1] = y;
                p[2] = (x >> 8) * 16 + (y >> 8);
                p[3] = 255;
            }
        compare("Drawing", want, first.map, bytes, 1);
        compare("Drawing from a drawn texture", want, copy.map, bytes, 1);

        // A near red half must stay in front of a far green quad drawn after it
        stage = "depth";
        c = new_commands();
        begin(c);
        image_barrier(c, b.img, COLOR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        image_barrier(c, z.img, DEPTH, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        begin_draw(c, b.view, w, h, z.view, true);
        bind(c, VK_PIPELINE_BIND_POINT_GRAPHICS, deep, VK_NULL_HANDLE);
        for (pc.mode = 0; pc.mode < 2; pc.mode++) {
            push(c, &pc);
            vkCmdDraw(c, 4, 1, 0, 0);
        }
        vkCmdEndRendering(c);
        read_back(c, &b, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, &depth, &r, 1);
        run(c);
        for (size_t i = 0; i < bytes; i += 4) {
            bool left = i / 4 % w < w / 2;
            memcpy(want + i, (uint8_t[]){left ? 255 : 0, left ? 0 : 255, 0, 255}, 4);
        }
        compare("Depth test", want, depth.map, bytes, 1);

        free(want);
        free_image(&a);
        free_image(&b);
        free_image(&z);
        free_buffer(&first);
        free_buffer(&copy);
        free_buffer(&depth);
    }
    finish(PASSED, "Drawing, textures and depth are correct up to 1920 x 1080");
}

// ---- CPU and GPU use -------------------------------------------------------

enum { MAX_CORES = 64 };
typedef struct {
    int cores;
    float total, core[MAX_CORES];
    unsigned long long busy[MAX_CORES + 1], all[MAX_CORES + 1];
} Cpu;

static void read_cpu(Cpu *cpu)
{
    FILE *f = fopen("/proc/stat", "r");
    if (!f)
        return;
    char line[512];
    int n = -1;
    while (n < MAX_CORES && fgets(line, sizeof line, f) && !strncmp(line, "cpu", 3)) {
        unsigned long long v[8] = {0}, sum = 0;
        sscanf(line, "%*s %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7);
        for (int i = 0; i < 8; i++)
            sum += v[i];
        unsigned long long busy = sum - v[3] - v[4]; // idle and iowait
        int slot = n + 1;
        float use = sum > cpu->all[slot] ? 100.0f * (busy - cpu->busy[slot]) / (sum - cpu->all[slot]) : 0;
        cpu->busy[slot] = busy;
        cpu->all[slot] = sum;
        if (n < 0)
            cpu->total = use;
        else
            cpu->core[n] = use;
        n++;
    }
    cpu->cores = n;
    fclose(f);
}

static long read_number(const char *path)
{
    FILE *f = fopen(path, "r");
    long v = -1;
    if (f) {
        if (fscanf(f, "%ld", &v) != 1)
            v = -1;
        fclose(f);
    }
    return v;
}

static long gpu_busy(void)
{
    char path[96];
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof path, "/sys/class/drm/card%d/device/gpu_busy_percent", i);
        long v = read_number(path);
        if (v >= 0)
            return v;
    }
    return -1;
}

// ---- live scenes -----------------------------------------------------------

enum { SHAPES, PARTICLES, CUBES, SCENES };
static const char *const scene_id[] = {"shapes", "particles", "cubes"};
static const char *const scene_title[] = {"Lit 3D shapes (pixel shaders)", "Particles (compute shaders)", "Spinning cubes (textures and depth)"};

enum { FRAMES = 2, MAX_SWAP = 8, COLS = 46, ROWS = 9, PARTICLE_COUNT = 262144, CUBE_COUNT = 225 };

static SDL_Window *window;
static VkSwapchainKHR swapchain;
static VkFormat swap_format;
static VkColorSpaceKHR swap_space;
static uint32_t swap_w, swap_h, swap_count;
static VkImage swap_images[MAX_SWAP];
static VkImageView swap_views[MAX_SWAP];
static VkSemaphore swap_done[MAX_SWAP];
static Image depth_image;

static void create_swapchain(void)
{
    VK(vkDeviceWaitIdle(dev));
    for (uint32_t i = 0; i < swap_count; i++) {
        vkDestroyImageView(dev, swap_views[i], NULL);
        vkDestroySemaphore(dev, swap_done[i], NULL);
    }
    if (depth_image.img)
        free_image(&depth_image);
    VkSurfaceCapabilitiesKHR caps;
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
    if (caps.currentExtent.width != UINT32_MAX) {
        swap_w = caps.currentExtent.width;
        swap_h = caps.currentExtent.height;
    } else {
        int w, h;
        SDL_Vulkan_GetDrawableSize(window, &w, &h);
        swap_w = w;
        swap_h = h;
    }
    if (!swap_w || !swap_h)
        finish(FAILED, "The window has no size");
    uint32_t want = caps.minImageCount < 3 ? 3 : caps.minImageCount;
    if (caps.maxImageCount && want > caps.maxImageCount)
        want = caps.maxImageCount;
    VkCompositeAlphaFlagBitsKHR alpha = caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
        ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    VkSwapchainKHR old = swapchain;
    VkSwapchainCreateInfoKHR ci = {ST(SWAPCHAIN_CREATE_INFO_KHR), .surface = surface, .minImageCount = want,
                                   .imageFormat = swap_format, .imageColorSpace = swap_space,
                                   .imageExtent = {swap_w, swap_h}, .imageArrayLayers = 1,
                                   .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, .preTransform = caps.currentTransform,
                                   .compositeAlpha = alpha, .presentMode = VK_PRESENT_MODE_FIFO_KHR,
                                   .clipped = VK_TRUE, .oldSwapchain = old};
    VK(vkCreateSwapchainKHR(dev, &ci, NULL, &swapchain));
    if (old)
        vkDestroySwapchainKHR(dev, old, NULL);
    VK(vkGetSwapchainImagesKHR(dev, swapchain, &swap_count, NULL));
    if (swap_count > MAX_SWAP)
        finish(FAILED, "The screen wants %u images", swap_count);
    VK(vkGetSwapchainImagesKHR(dev, swapchain, &swap_count, swap_images));
    VkSemaphoreCreateInfo sc = {ST(SEMAPHORE_CREATE_INFO)};
    for (uint32_t i = 0; i < swap_count; i++) {
        swap_views[i] = make_view(swap_images[i], swap_format, COLOR, 1);
        VK(vkCreateSemaphore(dev, &sc, NULL, &swap_done[i]));
    }
    depth_image = make_image(VK_FORMAT_D32_SFLOAT, swap_w, swap_h, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
}

static Image crate_texture(void)
{
    enum { SIDE = 256, MIPS = 9 };
    size_t total = 0;
    VkBufferImageCopy r[MIPS] = {0};
    for (uint32_t m = 0; m < MIPS; m++) {
        uint32_t s = SIDE >> m;
        r[m] = (VkBufferImageCopy){.bufferOffset = total, .imageSubresource = {COLOR, m, 0, 1}, .imageExtent = {s, s, 1}};
        total += (size_t)s * s * 4;
    }
    Buffer b = make_buffer(total, true);
    uint8_t *px = malloc(total);
    for (int y = 0; y < SIDE; y++)
        for (int x = 0; x < SIDE; x++) {
            bool frame = x < 22 || y < 22 || x >= SIDE - 22 || y >= SIDE - 22 || abs(x - y) < 12;
            int grain = (x * 31 + y * 17 + (x * y >> 4)) & 31;
            uint8_t v = (frame ? 225 : 150) - grain - (x % 43 < 2 ? 50 : 0);
            memcpy(px + (y * SIDE + x) * 4, (uint8_t[]){v, v, v, 255}, 4);
        }
    for (uint32_t m = 1; m < MIPS; m++) {
        uint32_t s = SIDE >> m;
        const uint8_t *up = px + r[m - 1].bufferOffset;
        uint8_t *to = px + r[m].bufferOffset;
        for (uint32_t i = 0; i < s * s * 4; i++) {
            uint32_t x = i / 4 % s * 2, y = i / 4 / s * 2, k = i % 4, row = s * 2;
            to[i] = (up[(y * row + x) * 4 + k] + up[(y * row + x + 1) * 4 + k] +
                     up[((y + 1) * row + x) * 4 + k] + up[((y + 1) * row + x + 1) * 4 + k]) / 4;
        }
    }
    memcpy(b.map, px, total);
    free(px);
    Image img = make_image(VK_FORMAT_R8G8B8A8_UNORM, SIDE, SIDE, MIPS, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    upload(&img, &b, r, MIPS);
    free_buffer(&b);
    return img;
}

// Atlas file: "<glyph width> <height> <count>\n", then one byte per pixel.
// Glyph n is character 32 + n, followed by eight bars of rising height.
static Image load_atlas(const char *path, int glyph[2], int *count)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f || fscanf(f, "%d %d %d", &glyph[0], &glyph[1], count) != 3 || fgetc(f) != '\n' ||
        glyph[0] < 1 || glyph[0] > 64 || glyph[1] < 1 || glyph[1] > 128 || *count < 1 || *count > 128)
        finish(FAILED, "The text glyphs could not be read");
    uint32_t w = glyph[0] * *count, h = glyph[1];
    Buffer b = make_buffer((size_t)w * h, true);
    if (fread(b.map, 1, (size_t)w * h, f) != (size_t)w * h)
        finish(FAILED, "The text glyphs are incomplete");
    fclose(f);
    Image img = make_image(VK_FORMAT_R8_UNORM, w, h, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    VkBufferImageCopy r = {.imageSubresource = {COLOR, 0, 0, 1}, .imageExtent = {w, h, 1}};
    upload(&img, &b, &r, 1);
    free_buffer(&b);
    return img;
}

typedef struct { int32_t cols, rows, glyph_w, glyph_h; uint32_t chars[COLS * ROWS]; } Text;

static __attribute__((format(printf, 3, 4))) void put_line(Text *t, int row, const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    for (size_t i = 0; i < COLS; i++)
        t->chars[row * COLS + i] = i < n && line[i] >= 32 && line[i] < 127 ? line[i] - 32 : 0;
}

static int by_value(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

typedef struct {
    float frame_ms[8192];
    int frames;
    double gpu_ms, start, cpu_sum, gpu_sum;
    int gpu_frames, cpu_samples, gpu_samples;
} Stats;

static void report_scene(int scene, Stats *s, bool complete)
{
    int n = s->frames < (int)LEN(s->frame_ms) ? s->frames : (int)LEN(s->frame_ms);
    if (n < 2)
        return;
    double sum = 0;
    for (int i = 0; i < n; i++)
        sum += s->frame_ms[i];
    qsort(s->frame_ms, n, sizeof *s->frame_ms, by_value);
    printf("{\"scene\": \"%s\", \"title\": \"%s\", \"complete\": %s, \"fps\": %.1f, \"slow_ms\": %.1f, "
           "\"gpu_ms\": %.2f, \"cpu\": %.0f, \"gpu\": %.0f, \"size\": \"%ux%u\"}\n",
           scene_id[scene], scene_title[scene], complete ? "true" : "false", 1000.0 * n / sum,
           s->frame_ms[n * 99 / 100], s->gpu_frames ? s->gpu_ms / s->gpu_frames : 0,
           s->cpu_samples ? s->cpu_sum / s->cpu_samples : 0,
           s->gpu_samples ? s->gpu_sum / s->gpu_samples : -1, swap_w, swap_h);
    fflush(stdout);
}

static int live(const char *atlas_path, double seconds, bool address, bool windowed)
{
    stage = "opening the window";
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER))
        finish(FAILED, "%s", SDL_GetError());
    SDL_DisplayMode mode = {.w = 1280, .h = 720};
    if (!windowed)
        SDL_GetDesktopDisplayMode(0, &mode);
    window = SDL_CreateWindow("Bazzite PS4 Test", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, mode.w, mode.h,
                              SDL_WINDOW_VULKAN | (windowed ? SDL_WINDOW_RESIZABLE : SDL_WINDOW_FULLSCREEN_DESKTOP));
    if (!window)
        finish(NO_VULKAN, "%s", SDL_GetError());
    SDL_ShowCursor(SDL_DISABLE);
    create_instance(window);
    if (!SDL_Vulkan_CreateSurface(window, instance, &surface))
        finish(FAILED, "%s", SDL_GetError());
    pick_gpu();
    create_device();

    VkSurfaceFormatKHR formats[64];
    uint32_t n = LEN(formats);
    VK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &n, formats));
    if (!n)
        finish(FAILED, "The screen offers no picture formats");
    swap_format = formats[0].format;
    swap_space = formats[0].colorSpace;
    for (uint32_t i = 0; i < n; i++)
        if ((formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            swap_format = formats[i].format;
            swap_space = formats[i].colorSpace;
            break;
        }
    create_swapchain();

    stage = "loading the scenes";
    int glyph[2], glyphs;
    Image atlas = load_atlas(atlas_path, glyph, &glyphs), crate = crate_texture();
    VkShaderModule full = MODULE(fullscreen_vert);
    const VkFormat d32 = VK_FORMAT_D32_SFLOAT;
    VkPipeline shapes = pipeline(full, MODULE(shapes_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, swap_format, 0, OPAQUE);
    VkPipeline cubes = pipeline(MODULE(cubes_vert), MODULE(cubes_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, swap_format, d32, OPAQUE);
    VkPipeline overlay = pipeline(full, MODULE(overlay_frag), VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, swap_format, 0, ALPHA);
    VkPipeline move = VK_NULL_HANDLE, points = VK_NULL_HANDLE;
    Buffer particles = {0};
    Push pc = {0};
    if (address) {
        points = pipeline(MODULE(particles_vert), MODULE(particles_frag), VK_PRIMITIVE_TOPOLOGY_POINT_LIST, swap_format, 0, ADD);
        move = compute_pipeline(MODULE(particles_comp));
        particles = make_buffer(PARTICLE_COUNT * 16, false);
        Buffer init = make_buffer(PARTICLE_COUNT * 16, true);
        float *p = init.map;
        srand(4);
        for (int i = 0; i < PARTICLE_COUNT; i++) {
            float a = rand() * (6.28318f / RAND_MAX), r = 0.2f + 0.7f * rand() / RAND_MAX;
            float v[4] = {cosf(a) * r, sinf(a) * r, -sinf(a) * 0.5f, cosf(a) * 0.5f};
            memcpy(p + i * 4, v, sizeof v);
        }
        VkCommandBuffer c = new_commands();
        begin(c);
        VkBufferCopy copy = {0, 0, PARTICLE_COUNT * 16};
        vkCmdCopyBuffer(c, init.buf, particles.buf, 1, &copy);
        memory_barrier(c);
        run(c);
        free_buffer(&init);
        pc.particles[0] = (uint32_t)particles.address;
        pc.particles[1] = (uint32_t)(particles.address >> 32);
    }

    VkQueryPool queries;
    VkQueryPoolCreateInfo qc = {ST(QUERY_POOL_CREATE_INFO), .queryType = VK_QUERY_TYPE_TIMESTAMP, .queryCount = FRAMES * 2};
    VK(vkCreateQueryPool(dev, &qc, NULL, &queries));
    struct { VkCommandBuffer c; VkFence fence; VkSemaphore ready; Buffer text; VkDescriptorSet set; bool used; } frame[FRAMES];
    for (int i = 0; i < FRAMES; i++) {
        VkFenceCreateInfo fc = {ST(FENCE_CREATE_INFO), .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        VkSemaphoreCreateInfo sc = {ST(SEMAPHORE_CREATE_INFO)};
        frame[i].c = new_commands();
        frame[i].used = false;
        VK(vkCreateFence(dev, &fc, NULL, &frame[i].fence));
        VK(vkCreateSemaphore(dev, &sc, NULL, &frame[i].ready));
        frame[i].text = make_buffer(sizeof(Text), true);
        frame[i].set = make_set(&frame[i].text, &crate, &atlas);
    }

    static Stats stats;
    static Cpu cpu;
    static Text text;
    text = (Text){COLS, ROWS, glyph[0], glyph[1], {0}};
    read_cpu(&cpu);
    int scene = SHAPES, status = PASSED, f = 0;
    double last = now(), next_text = 0, text_since = last;
    int text_frames = 0;
    stats.start = last;
    bool quit = false, resized = false;

    while (!quit) {
        int step = 0;
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_CONTROLLERDEVICEADDED)
                SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_QUIT)
                quit = true;
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
                resized = true;
            else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                SDL_Keycode k = e.key.keysym.sym;
                quit |= k == SDLK_ESCAPE || k == SDLK_BACKSPACE;
                step = k == SDLK_RIGHT ? 1 : k == SDLK_LEFT ? -1 : step;
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = e.cbutton.button;
                quit |= b == SDL_CONTROLLER_BUTTON_B;
                step = b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT || b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER || b == SDL_CONTROLLER_BUTTON_A ? 1
                     : b == SDL_CONTROLLER_BUTTON_DPAD_LEFT || b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER ? -1 : step;
            }
        }
        if (quit) {
            status = seconds > 0 ? CLOSED : PASSED;
            break;
        }
        double t = now();
        bool timed_out = seconds > 0 && t - stats.start >= seconds;
        if (timed_out || (step && seconds <= 0)) {
            report_scene(scene, &stats, true);
            int next = scene;
            do
                next += timed_out ? 1 : step;
            while (next == PARTICLES && !address);
            if (next >= SCENES && timed_out)
                break;
            scene = (next + SCENES) % SCENES;
            memset(&stats, 0, sizeof stats);
            stats.start = last = now();
            next_text = 0;
            text_frames = 0;
            text_since = last;
        }

        stage = scene_title[scene];
        VK(vkWaitForFences(dev, 1, &frame[f].fence, VK_TRUE, TIMEOUT_NS));
        if (frame[f].used) {
            uint64_t ts[2];
            if (!vkGetQueryPoolResults(dev, queries, f * 2, 2, sizeof ts, ts, 8, VK_QUERY_RESULT_64_BIT) && ts[1] > ts[0]) {
                stats.gpu_ms += (ts[1] - ts[0]) * props.limits.timestampPeriod / 1e6;
                stats.gpu_frames++;
            }
            frame[f].used = false;
        }
        uint32_t image;
        VkResult r = resized ? VK_ERROR_OUT_OF_DATE_KHR
                             : vkAcquireNextImageKHR(dev, swapchain, TIMEOUT_NS, frame[f].ready, VK_NULL_HANDLE, &image);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            create_swapchain();
            resized = false;
            continue;
        }
        if (r == VK_TIMEOUT || r == VK_NOT_READY)
            finish(FAILED, "The screen did not take a new picture for 5 seconds");
        check(r, "vkAcquireNextImageKHR");
        VK(vkResetFences(dev, 1, &frame[f].fence));

        t = now();
        pc.dt = t - last;
        pc.time = t - stats.start;
        // The first frames of a scene include loading, so leave them out
        if (pc.time > 0.5) {
            if (stats.frames < (int)LEN(stats.frame_ms))
                stats.frame_ms[stats.frames] = pc.dt * 1000;
            stats.frames++;
        }
        last = t;
        text_frames++;
        if (t >= next_text) {
            read_cpu(&cpu);
            long busy = gpu_busy();
            double fps = next_text ? text_frames / (t - text_since) : 0;
            if (next_text) {
                stats.cpu_sum += cpu.total;
                stats.cpu_samples++;
                if (busy >= 0) {
                    stats.gpu_sum += busy;
                    stats.gpu_samples++;
                }
            }
            next_text = t + 0.5;
            text_since = t;
            text_frames = 0;
            put_line(&text, 0, "%s", scene_title[scene]);
            put_line(&text, 1, "%s", props.deviceName);
            put_line(&text, 2, " ");
            if (fps > 0)
                put_line(&text, 3, "%5.1f FPS at %ux%u", fps, swap_w, swap_h);
            else
                put_line(&text, 3, "  ... FPS at %ux%u", swap_w, swap_h);
            char gpu_text[32] = "";
            if (busy >= 0)
                snprintf(gpu_text, sizeof gpu_text, "%3ld%%, ", busy);
            put_line(&text, 4, "GPU  %s%.1f ms per frame", gpu_text, stats.gpu_frames ? stats.gpu_ms / stats.gpu_frames : 0.0);
            put_line(&text, 5, "CPU  %3.0f%%", cpu.total);
            put_line(&text, 6, "Cores");
            for (int i = 0; i < cpu.cores && 6 + i * 2 < COLS && glyphs >= 103; i++) {
                int level = (int)(cpu.core[i] / 100 * 7.99f);
                text.chars[6 * COLS + 6 + i * 2] = 95 + (level < 0 ? 0 : level > 7 ? 7 : level);
            }
            put_line(&text, 7, " ");
            if (seconds > 0)
                put_line(&text, 8, "B: stop");
            else
                put_line(&text, 8, "Left/Right: change scene   B: back");
        }
        memcpy(frame[f].text.map, &text, sizeof text);

        VkCommandBuffer c = frame[f].c;
        begin(c);
        vkCmdResetQueryPool(c, queries, f * 2, 2);
        vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries, f * 2);
        pc.size[0] = swap_w;
        pc.size[1] = swap_h;
        push(c, &pc);
        if (scene == PARTICLES) {
            memory_barrier(c);
            bind(c, VK_PIPELINE_BIND_POINT_COMPUTE, move, VK_NULL_HANDLE);
            vkCmdDispatch(c, PARTICLE_COUNT / 64, 1, 1);
            memory_barrier(c);
        }
        image_barrier(c, swap_images[image], COLOR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        image_barrier(c, depth_image.img, DEPTH, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        begin_draw(c, swap_views[image], swap_w, swap_h, scene == CUBES ? depth_image.view : VK_NULL_HANDLE, true);
        bind(c, VK_PIPELINE_BIND_POINT_GRAPHICS, scene == SHAPES ? shapes : scene == CUBES ? cubes : points, frame[f].set);
        if (scene == SHAPES)
            vkCmdDraw(c, 3, 1, 0, 0);
        else if (scene == CUBES)
            vkCmdDraw(c, 36, CUBE_COUNT, 0, 0);
        else
            vkCmdDraw(c, PARTICLE_COUNT, 1, 0, 0);
        vkCmdEndRendering(c);
        begin_draw(c, swap_views[image], swap_w, swap_h, VK_NULL_HANDLE, false);
        bind(c, VK_PIPELINE_BIND_POINT_GRAPHICS, overlay, frame[f].set);
        Push panel = pc;
        panel.mode = (int)(64.0f * swap_h / 1080);
        push(c, &panel);
        vkCmdDraw(c, 3, 1, 0, 0);
        vkCmdEndRendering(c);
        image_barrier(c, swap_images[image], COLOR, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        vkCmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries, f * 2 + 1);
        VK(vkEndCommandBuffer(c));

        VkPipelineStageFlags wait = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo si = {ST(SUBMIT_INFO), .waitSemaphoreCount = 1, .pWaitSemaphores = &frame[f].ready, .pWaitDstStageMask = &wait,
                           .commandBufferCount = 1, .pCommandBuffers = &c, .signalSemaphoreCount = 1, .pSignalSemaphores = &swap_done[image]};
        VK(vkQueueSubmit(queue, 1, &si, frame[f].fence));
        frame[f].used = true;
        VkPresentInfoKHR pi = {ST(PRESENT_INFO_KHR), .waitSemaphoreCount = 1, .pWaitSemaphores = &swap_done[image],
                               .swapchainCount = 1, .pSwapchains = &swapchain, .pImageIndices = &image};
        r = vkQueuePresentKHR(queue, &pi);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR)
            resized = r == VK_ERROR_OUT_OF_DATE_KHR;
        else
            check(r, "vkQueuePresentKHR");
        f = (f + 1) % FRAMES;
    }
    if (status == CLOSED || seconds <= 0)
        report_scene(scene, &stats, seconds <= 0);
    vkDeviceWaitIdle(dev);
    SDL_DestroyWindow(window);
    stage = "live";
    finish(status, "%s", status == CLOSED ? "Closed before the end" : "The scenes ran to the end");
}

static int usage(void)
{
    fprintf(stderr, "usage: gpu-test info|draw|image|compute|address\n"
                    "       gpu-test live --atlas FILE [--seconds N] [--no-address] [--windowed]\n");
    return 64;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return usage();
    const char *what = argv[1];
    if (!strcmp(what, "live")) {
        const char *atlas = NULL;
        double seconds = 0;
        bool address = true, windowed = false;
        for (int i = 2; i < argc; i++)
            if (!strcmp(argv[i], "--atlas") && i + 1 < argc)
                atlas = argv[++i];
            else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)
                seconds = atof(argv[++i]);
            else if (!strcmp(argv[i], "--no-address"))
                address = false;
            else if (!strcmp(argv[i], "--windowed"))
                windowed = true;
            else
                return usage();
        return live(atlas, seconds, address, windowed);
    }
    bool info = !strcmp(what, "info");
    if (!info && strcmp(what, "draw") && strcmp(what, "image") && strcmp(what, "compute") && strcmp(what, "address"))
        return usage();
    create_instance(NULL);
    pick_gpu();
    if (info) {
        VkPhysicalDeviceDriverProperties driver = {ST(PHYSICAL_DEVICE_DRIVER_PROPERTIES)};
        VkPhysicalDeviceProperties2 p2 = {ST(PHYSICAL_DEVICE_PROPERTIES_2), .pNext = &driver};
        if (props.apiVersion >= VK_API_VERSION_1_2)
            vkGetPhysicalDeviceProperties2(gpu, &p2);
        unsigned long long vram = 0;
        for (uint32_t i = 0; i < memory.memoryHeapCount; i++)
            if (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                vram += memory.memoryHeaps[i].size;
        printf("{\"gpu\": ");
        json_text(props.deviceName);
        printf(", \"driver\": ");
        json_text(driver.driverInfo);
        printf(", \"software\": %s, \"device\": \"%04x:%04x\", \"vulkan\": \"%u.%u\", \"memory_mb\": %llu}\n",
               props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? "true" : "false", props.vendorID, props.deviceID,
               VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion), vram >> 20);
        return 0;
    }
    create_device();
    if (!strcmp(what, "draw"))
        test_draw();
    if (!strcmp(what, "image"))
        test_image();
    test_compute(!strcmp(what, "address"));
}
