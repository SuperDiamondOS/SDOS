/* Vulkan for SDOS, on top of the OpenGL of gl.c: with a Radeon the card fills the triangles, else
   the processor. Shaders come as SPIR-V and become GLSL (spirv.c).

   Command buffers are lists of functions with their arguments. vkQueueSubmit() carries them out at
   once, so fences and semaphores are signalled when it returns; only a submission that waits for a
   timeline semaphore of the future is kept until then.

   Rows: Vulkan counts them from the top, OpenGL from the bottom, but both begin with the row whose
   y is -1. So pictures lie in memory the same way and nothing is turned but the sense of rotation
   of front faces, and the window when it is shown.

   Not here: compute, geometry and tessellation shaders, storage images, writing to storage buffers,
   more than one colour attachment, multisampling, array textures, sparse memory. */
#define GL_GLEXT_PROTOTYPES
#define VK_NO_PROTOTYPES
#include <GL/gl.h>
#include <GL/glext.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan_core.h>
#include "sdgl.h"
#include "sdvk.h"
#include "spirv.h"

enum { SETS = 8, SLOTS = 16, PUSH = 256, SHARED_TYPE = 1, UNITS = 16, LEVELS_ = 12 };
#define NEW(T) ((T*)calloc(1, sizeof(T)))
#define H(x) ((uint64_t)(uintptr_t)(x))
#define P(T, h) ((T*)(uintptr_t)(h))

/* Memory that only commands see is there as far as it is used: programs ask for 64 MiB and fill a few. */
typedef struct Memory { unsigned char* p; size_t size, held; int type; struct Part* parts; } Memory;
typedef struct Part { struct Part *next, **me; Memory* m; GLuint gl; size_t at, size; int shared; } Part;       /* what a buffer or its view has of it */
typedef struct { GLuint gl; Memory* m; VkDeviceSize at, size; Part part; } Buffer;
typedef struct { GLuint* gl; int textures, cube, dim, w, h, d, layers, levels; VkFormat f; uint64_t serial; } Image;
typedef struct { Image* i; VkImageViewType type; int level, levels, layer, layers; uint64_t serial; } View;
typedef struct { GLuint gl; Buffer* b; VkDeviceSize at, size; Part part; } BufferView;
typedef struct { VkSamplerCreateInfo i; uint64_t serial; } Sampler;
typedef struct { uint32_t* w; size_t words; } Module;
typedef struct { int n, used, first; VkDescriptorType type; Sampler** fixed; } Binding;
typedef struct { int bindings, all; Binding* b; } SetLayout;
typedef struct { int sets; SetLayout* set[SETS]; } PipelineLayout;
typedef struct { Sampler* s; View* v; Buffer* b; BufferView* bv; VkDeviceSize at, n; } Desc;
typedef struct Set { struct Set *next; struct Pool* pool; SetLayout* l; Desc d[]; } Set;
typedef struct Pool { Set* sets; } Pool;
typedef struct { VkFormat f; VkImageUsageFlags usage; VkAttachmentLoadOp load, sload; } Attachment;
typedef struct { int color, depth, colors; } Subpass;
typedef struct { int n, subs; Attachment* a; Subpass* s; } Pass;
typedef struct { int n, w, h; View* v[]; } Frame;
typedef struct { int loc, bind, size, whole; GLenum type; GLboolean one; uint32_t off; } Attrib;
typedef struct { VkBool32 on, write, stencil, cull_on; GLenum func, cull, front; VkStencilOpState sten[2]; GLenum mode; } Dynamic;
typedef struct {
    GLuint prog[2]; char *vs, *fs; SpirvThing* thing; int things, *where; GLint base[2][3];     /* where: the binding point or texture unit of each thing */
    Attrib at[SLOTS]; int ats; uint32_t stride[SLOTS], divisor[SLOTS]; Dynamic d; int bias_on, discard, flat, restart, dyn_view, dyn_scissor, dyn_line, dyn_bias, dyn_blend, dyn_mask, dyn_wmask, dyn_ref, dyn_stride; uint64_t dyn_ext;
    GLenum poly; float bias[3], line, blendc[4]; VkPipelineColorBlendAttachmentState blend; int logic; GLenum logicop; VkViewport view; VkRect2D scissor;
} Pipeline;
typedef struct { VkSemaphoreType type; uint64_t v; } Semaphore;
typedef struct { int set; } Fence;
typedef struct { VkQueryType type; int n; uint64_t* v; char* there; } Queries;
typedef struct { void* window; void (*size)(void*, int*, int*); void (*show)(void*); } Surface;
typedef struct { Surface* s; int n, next, w, h; Image* i[8]; } Swapchain;
typedef struct Block { struct Block* next; size_t used, room; char d[]; } Room;
typedef struct Cmd { struct Cmd* next; void (*run)(const void*); _Alignas(16) char d[]; } Cmd;
typedef struct CommandBuffer { void* loader; struct CommandBuffer* next; struct CmdPool* pool; Room* room; Cmd *first, **last; int failed; } CommandBuffer;
typedef struct CmdPool { CommandBuffer* all; } CmdPool;
typedef struct { void* loader; } Dispatch;

static Dispatch the_instance, the_card, the_device, the_queue; static uint64_t serials; static pthread_mutex_t lock; static pthread_once_t lock_made = PTHREAD_ONCE_INIT;
static void make_lock(void) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&lock, &a); pthread_mutexattr_destroy(&a); }
#define LOCK pthread_mutex_lock(&lock)
#define UNLOCK pthread_mutex_unlock(&lock)
static void say(const char* s, const char* t) { fprintf(stderr, "Vulkan: %s%s\n", s, t ? t : ""); }
static void once(int* said, const char* s) { if (!*said) { *said = 1; say(s, 0); } }
#define ONCE(s) do { static int said_; once(&said_, s); } while (0)

/* ---- formats ------------------------------------------------------------------------------- */
/* Pictures are kept as R, G, B, A bytes, depths as floats. A picture of floats is bytes as well, so of its numbers
   only those from 0 to 1 are kept, in steps of 1/255: "real" is how many bytes one has where the program sees it. */
typedef struct { VkFormat f; int bytes, depth, srgb, bgr, n, real; } Form;
static const Form forms[] = {{VK_FORMAT_R8G8B8A8_UNORM, 4, 0, 0, 0, 4}, {VK_FORMAT_B8G8R8A8_UNORM, 4, 0, 0, 1, 4}, {VK_FORMAT_R8G8B8A8_SRGB, 4, 0, 1, 0, 4}, {VK_FORMAT_B8G8R8A8_SRGB, 4, 0, 1, 1, 4}, {VK_FORMAT_A8B8G8R8_UNORM_PACK32, 4, 0, 0, 0, 4}, {VK_FORMAT_A8B8G8R8_SRGB_PACK32, 4, 0, 1, 0, 4}, {VK_FORMAT_R8_UNORM, 1, 0, 0, 0, 1}, {VK_FORMAT_R8G8_UNORM, 2, 0, 0, 0, 2},
    {VK_FORMAT_R16_SFLOAT, 2, 0, 0, 0, 1, 2}, {VK_FORMAT_R16G16_SFLOAT, 4, 0, 0, 0, 2, 2}, {VK_FORMAT_R16G16B16A16_SFLOAT, 8, 0, 0, 0, 4, 2}, {VK_FORMAT_R32_SFLOAT, 4, 0, 0, 0, 1, 4}, {VK_FORMAT_R32G32_SFLOAT, 8, 0, 0, 0, 2, 4}, {VK_FORMAT_R32G32B32A32_SFLOAT, 16, 0, 0, 0, 4, 4},
    {VK_FORMAT_D32_SFLOAT, 4, 1, 0, 0, 1}, {VK_FORMAT_D16_UNORM, 2, 2, 0, 0, 1}, {VK_FORMAT_X8_D24_UNORM_PACK32, 4, 3, 0, 0, 1}, {VK_FORMAT_D24_UNORM_S8_UINT, 4, 3, 0, 0, 1}, {VK_FORMAT_D32_SFLOAT_S8_UINT, 4, 1, 0, 0, 1}};
static const Form* form(VkFormat f) { for (size_t i = 0; i < sizeof(forms) / sizeof(forms[0]); i++) if (forms[i].f == f) return &forms[i]; return 0; }
static unsigned char light[2][256];
static void make_light(void) { if (light[0][255]) return; for (int i = 0; i < 256; i++) { double x = i / 255., a = x <= .04045 ? x / 12.92 : __builtin_pow((x + .055) / 1.055, 2.4), b = x <= .0031308 ? x * 12.92 : 1.055 * __builtin_pow(x, 1 / 2.4) - .055; light[0][i] = (unsigned char)(a * 255 + .5); light[1][i] = (unsigned char)(b * 255 + .5); } }
static uint32_t lit(uint32_t v, int way) { return (v & 0xff000000u) | light[way][v & 255] | (uint32_t)light[way][v >> 8 & 255] << 8 | (uint32_t)light[way][v >> 16 & 255] << 16; }
static uint32_t turn(uint32_t v) { return (v & 0xff00ff00u) | (v & 255) << 16 | (v >> 16 & 255); }
static float half_in(unsigned v) { int e = v >> 10 & 31; float m = (float)(v & 1023); m = !e ? m / 16777216.f : e == 31 ? 65536.f : (1024.f + m) * __builtin_ldexpf(1.f, e - 25); return v & 0x8000 ? -m : m; }
/* x from 0 to 1. */
static unsigned half_out(float x) { int e; if (x < 1.f / 16384) return (unsigned)(x * 16777216.f + .5f); float m = __builtin_frexpf(x, &e); return (unsigned)(e + 13) * 1024u + (unsigned)(m * 2048.f + .5f); }
static uint32_t byte_of(float x) { return !(x > 0) ? 0 : x >= 1 ? 255 : (uint32_t)(x * 255 + .5f); }
static void reals_in(const Form* f, const unsigned char* p, uint32_t* o, int n) {
    for (int i = 0; i < n; i++) { uint32_t v = f->n < 4 ? 0xff000000u : 0; for (int k = 0; k < f->n; k++, p += f->real) { float x; unsigned short h; if (f->real == 2) { memcpy(&h, p, 2); x = half_in(h); } else memcpy(&x, p, 4); v |= byte_of(x) << 8 * k; } o[i] = v; }
}
static void reals_out(const Form* f, const uint32_t* in, unsigned char* p, int n) {
    for (int i = 0; i < n; i++) for (int k = 0; k < f->n; k++, p += f->real) { float x = (float)(in[i] >> 8 * k & 255) / 255.f; unsigned short h = (unsigned short)half_out(x); if (f->real == 2) memcpy(p, &h, 2); else memcpy(p, &x, 4); }
}
static void row_in(const Form* f, const unsigned char* p, uint32_t* o, int n) {
    if (f->real) { reals_in(f, p, o, n); return; }
    if (f->depth == 1 || (f->bytes == 4 && !f->depth && !f->bgr && !f->srgb)) { memcpy(o, p, (size_t)n * 4); return; }
    for (int i = 0; i < n; i++, p += f->bytes) {
        uint32_t v = 0; memcpy(&v, p, (size_t)f->bytes); if (f->depth) { float d = f->depth == 2 ? (float)v / 65535.f : (float)(v & 0xffffff) / 16777215.f; memcpy(&o[i], &d, 4); continue; }
        if (f->n < 4) v |= 0xff000000u; if (f->bgr) v = turn(v); o[i] = f->srgb ? lit(v, 0) : v;
    }
}
static void row_out(const Form* f, const uint32_t* in, unsigned char* p, int n) {
    if (f->real) { reals_out(f, in, p, n); return; }
    if (f->depth == 1 || (f->bytes == 4 && !f->depth && !f->bgr && !f->srgb)) { memcpy(p, in, (size_t)n * 4); return; }
    for (int i = 0; i < n; i++, p += f->bytes) { uint32_t v = in[i]; if (f->depth) { float d; memcpy(&d, &v, 4); v = (uint32_t)(d * (f->depth == 2 ? 65535.f : 16777215.f) + .5f); } else { if (f->srgb) v = lit(v, 1); if (f->bgr) v = turn(v); } memcpy(p, &v, (size_t)f->bytes); }
}
static uint32_t clear_color(const Form* f, const VkClearColorValue* c) { uint32_t v = 0; for (int k = 0; k < 4; k++) { float x = c->float32[k]; x = !(x > 0) ? 0 : x > 1 ? 1 : x; if (k >= f->n) x = k == 3; v |= (uint32_t)(x * 255 + .5f) << 8 * k; } return v; }
/* Numbers of a vertex. */
static int vertex_format(VkFormat f, Attrib* a) {
#define V(name, n, t, o, i) case VK_FORMAT_##name: a->size = n; a->type = t; a->one = o; a->whole = i; return 1;
#define V4(bits, kind, t, o, i) V(R##bits##_##kind, 1, t, o, i) V(R##bits##G##bits##_##kind, 2, t, o, i) V(R##bits##G##bits##B##bits##_##kind, 3, t, o, i) V(R##bits##G##bits##B##bits##A##bits##_##kind, 4, t, o, i)
    switch ((int)f) { V4(32, SFLOAT, GL_FLOAT, 0, 0) V4(32, SINT, GL_INT, 0, 1) V4(32, UINT, GL_UNSIGNED_INT, 0, 1) V4(8, UNORM, GL_UNSIGNED_BYTE, 1, 0) V4(8, SNORM, GL_BYTE, 1, 0) V4(8, UINT, GL_UNSIGNED_BYTE, 0, 1) V4(8, SINT, GL_BYTE, 0, 1)
        V4(16, UNORM, GL_UNSIGNED_SHORT, 1, 0) V4(16, SNORM, GL_SHORT, 1, 0) V4(16, UINT, GL_UNSIGNED_SHORT, 0, 1) V4(16, SINT, GL_SHORT, 0, 1) V(A8B8G8R8_UNORM_PACK32, 4, GL_UNSIGNED_BYTE, 1, 0) V(A8B8G8R8_SNORM_PACK32, 4, GL_BYTE, 1, 0) }
    return 0;
}
static GLenum texel_format(VkFormat f) { switch ((int)f) { case VK_FORMAT_R8_UNORM: return GL_R8; case VK_FORMAT_R8_SINT: return GL_R8I; case VK_FORMAT_R8_UINT: return GL_R8UI; case VK_FORMAT_R16_SINT: return GL_R16I; case VK_FORMAT_R16_UINT: return GL_R16UI; case VK_FORMAT_R32_SINT: return GL_R32I; case VK_FORMAT_R32_UINT: return GL_R32UI; case VK_FORMAT_R32_SFLOAT: return GL_R32F; case VK_FORMAT_R8G8B8A8_UNORM: return GL_RGBA8; case VK_FORMAT_R32G32B32A32_SFLOAT: return GL_RGBA32F; case VK_FORMAT_R32G32B32A32_SINT: return GL_RGBA32I; case VK_FORMAT_R32G32B32A32_UINT: return GL_RGBA32UI; } return 0; }

/* ---- instance and card ------------------------------------------------------------------------ */
#define VKF static VKAPI_ATTR
typedef struct { const char* name; uint32_t v; } Ext;
static const Ext instance_ext[] = {{VK_KHR_SURFACE_EXTENSION_NAME, 25}, {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, 2}, {VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME, 1}, {VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME, 1}},
    device_ext[] = {{VK_KHR_SWAPCHAIN_EXTENSION_NAME, 70}, {VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, 1}, {VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME, 2}, {VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME, 1}, {VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME, 1}, {VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME, 3}, {VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME, 1},
        {VK_KHR_SHADER_DRAW_PARAMETERS_EXTENSION_NAME, 1}, {VK_EXT_HOST_QUERY_RESET_EXTENSION_NAME, 1}, {VK_KHR_COPY_COMMANDS_2_EXTENSION_NAME, 1}, {VK_KHR_MAINTENANCE_1_EXTENSION_NAME, 2}, {VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME, 3}, {VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME, 1}, {VK_KHR_BIND_MEMORY_2_EXTENSION_NAME, 1}, {VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME, 1}};
static VkResult give_ext(const Ext* e, uint32_t n, uint32_t* count, VkExtensionProperties* out) {
    if (!out) { *count = n; return VK_SUCCESS; } uint32_t k = *count < n ? *count : n; for (uint32_t i = 0; i < k; i++) { memset(&out[i], 0, sizeof(out[i])); strcpy(out[i].extensionName, e[i].name); out[i].specVersion = e[i].v; } *count = k; return k < n ? VK_INCOMPLETE : VK_SUCCESS;
}
#define COUNT(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))
static int known(const Ext* e, uint32_t n, const char* s) { for (uint32_t i = 0; i < n; i++) if (!strcmp(e[i].name, s)) return 1; return 0; }
VKF VkResult vkEnumerateInstanceVersion(uint32_t* v) { *v = VK_API_VERSION_1_2; return VK_SUCCESS; }
VKF VkResult vkEnumerateInstanceExtensionProperties(const char* layer, uint32_t* n, VkExtensionProperties* p) { return layer ? VK_ERROR_LAYER_NOT_PRESENT : give_ext(instance_ext, COUNT(instance_ext), n, p); }
VKF VkResult vkEnumerateInstanceLayerProperties(uint32_t* n, VkLayerProperties* p) { (void)p; *n = 0; return VK_SUCCESS; }
VKF VkResult vkEnumerateDeviceLayerProperties(VkPhysicalDevice d, uint32_t* n, VkLayerProperties* p) { (void)d; return vkEnumerateInstanceLayerProperties(n, p); }
VKF VkResult vkEnumerateDeviceExtensionProperties(VkPhysicalDevice d, const char* layer, uint32_t* n, VkExtensionProperties* p) { (void)d; return layer ? VK_ERROR_LAYER_NOT_PRESENT : give_ext(device_ext, COUNT(device_ext), n, p); }
VKF VkResult vkCreateInstance(const VkInstanceCreateInfo* i, const VkAllocationCallbacks* a, VkInstance* out) {
    (void)a; if (i->enabledLayerCount) return VK_ERROR_LAYER_NOT_PRESENT; for (uint32_t k = 0; k < i->enabledExtensionCount; k++) if (!known(instance_ext, COUNT(instance_ext), i->ppEnabledExtensionNames[k])) { say("no extension ", i->ppEnabledExtensionNames[k]); return VK_ERROR_EXTENSION_NOT_PRESENT; }
    make_light(); *out = (VkInstance)&the_instance; return VK_SUCCESS;
}
VKF void vkDestroyInstance(VkInstance i, const VkAllocationCallbacks* a) { (void)i; (void)a; }
VKF VkResult vkEnumeratePhysicalDevices(VkInstance i, uint32_t* n, VkPhysicalDevice* d) { (void)i; if (!d) { *n = 1; return VK_SUCCESS; } if (!*n) return VK_INCOMPLETE; d[0] = (VkPhysicalDevice)&the_card; *n = 1; return VK_SUCCESS; }
VKF VkResult vkEnumeratePhysicalDeviceGroups(VkInstance i, uint32_t* n, VkPhysicalDeviceGroupProperties* p) { (void)i; if (!p) { *n = 1; return VK_SUCCESS; } if (!*n) return VK_INCOMPLETE; *n = 1; p->physicalDeviceCount = 1; p->physicalDevices[0] = (VkPhysicalDevice)&the_card; p->subsetAllocation = 0; return VK_SUCCESS; }
static void features(VkPhysicalDeviceFeatures* f) { memset(f, 0, sizeof(*f)); f->fullDrawIndexUint32 = f->multiDrawIndirect = f->drawIndirectFirstInstance = f->fillModeNonSolid = f->samplerAnisotropy = f->logicOp = 1; }
VKF void vkGetPhysicalDeviceFeatures(VkPhysicalDevice d, VkPhysicalDeviceFeatures* f) { (void)d; features(f); }
VKF void vkGetPhysicalDeviceFeatures2(VkPhysicalDevice d, VkPhysicalDeviceFeatures2* f) {
    (void)d; features(&f->features);
#define NONE(T, x) memset((char*)(x) + sizeof(VkBaseOutStructure), 0, sizeof(T) - sizeof(VkBaseOutStructure))
    for (VkBaseOutStructure* p = f->pNext; p; p = p->pNext) switch ((int)p->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES: { VkPhysicalDeviceVulkan11Features* x = (void*)p; NONE(VkPhysicalDeviceVulkan11Features, x); x->shaderDrawParameters = 1; break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES: { VkPhysicalDeviceVulkan12Features* x = (void*)p; NONE(VkPhysicalDeviceVulkan12Features, x); x->timelineSemaphore = x->hostQueryReset = x->drawIndirectCount = x->imagelessFramebuffer = x->separateDepthStencilLayouts = 1; break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES: { VkPhysicalDeviceVulkan13Features* x = (void*)p; NONE(VkPhysicalDeviceVulkan13Features, x); x->synchronization2 = x->dynamicRendering = 1; break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES: ((VkPhysicalDeviceShaderDrawParametersFeatures*)p)->shaderDrawParameters = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES: ((VkPhysicalDeviceTimelineSemaphoreFeatures*)p)->timelineSemaphore = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES: ((VkPhysicalDeviceHostQueryResetFeatures*)p)->hostQueryReset = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES: ((VkPhysicalDeviceSynchronization2Features*)p)->synchronization2 = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES: ((VkPhysicalDeviceDynamicRenderingFeatures*)p)->dynamicRendering = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES: ((VkPhysicalDeviceImagelessFramebufferFeatures*)p)->imagelessFramebuffer = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT: ((VkPhysicalDeviceExtendedDynamicStateFeaturesEXT*)p)->extendedDynamicState = 1; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES: ((VkPhysicalDeviceVertexAttributeDivisorFeatures*)p)->vertexAttributeInstanceRateDivisor = 1; ((VkPhysicalDeviceVertexAttributeDivisorFeatures*)p)->vertexAttributeInstanceRateZeroDivisor = 0; break;
        default: break; }                                        /* others stay as the caller made them: 0 */
}
VKF void vkGetPhysicalDeviceProperties(VkPhysicalDevice d, VkPhysicalDeviceProperties* p) {
    (void)d; memset(p, 0, sizeof(*p)); int card = sdgl_on_card(), big = sdgl_largest(); p->apiVersion = VK_API_VERSION_1_2; p->driverVersion = VK_MAKE_VERSION(0, 1, 0); p->vendorID = card ? 0x1002 : VK_VENDOR_ID_KHRONOS; p->deviceID = 1; p->deviceType = card ? VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU : VK_PHYSICAL_DEVICE_TYPE_CPU;
    strcpy(p->deviceName, card ? "SDOS on AMD Radeon" : "SDOS software renderer"); memcpy(p->pipelineCacheUUID, "SDOS Vulkan 0001", 16);
    VkPhysicalDeviceLimits* l = &p->limits; int units = sdgl_units();
    l->maxImageDimension1D = l->maxImageDimension2D = l->maxImageDimensionCube = (uint32_t)big; l->maxImageDimension3D = 256; l->maxImageArrayLayers = 256; l->maxTexelBufferElements = 1 << 26; l->maxUniformBufferRange = 65536; l->maxStorageBufferRange = 65536; l->maxPushConstantsSize = PUSH; l->maxMemoryAllocationCount = 4096; l->maxSamplerAllocationCount = 4000; l->bufferImageGranularity = 1;
    l->maxBoundDescriptorSets = SETS; l->maxPerStageDescriptorSamplers = l->maxPerStageDescriptorSampledImages = (uint32_t)units; l->maxPerStageDescriptorUniformBuffers = 15; l->maxPerStageDescriptorStorageBuffers = 8; l->maxPerStageResources = 64; l->maxDescriptorSetSamplers = l->maxDescriptorSetSampledImages = (uint32_t)units; l->maxDescriptorSetUniformBuffers = 30; l->maxDescriptorSetUniformBuffersDynamic = 30; l->maxDescriptorSetStorageBuffers = 16; l->maxDescriptorSetStorageBuffersDynamic = 16;
    l->maxVertexInputAttributes = l->maxVertexInputBindings = SLOTS; l->maxVertexInputAttributeOffset = 65535; l->maxVertexInputBindingStride = 65535; l->maxVertexOutputComponents = l->maxFragmentInputComponents = 64; l->maxFragmentOutputAttachments = 1; l->maxFragmentCombinedOutputResources = 16;
    l->subPixelPrecisionBits = l->subTexelPrecisionBits = 8; l->mipmapPrecisionBits = 4; l->maxDrawIndexedIndexValue = 0xffffffffu; l->maxDrawIndirectCount = 1 << 20; l->maxSamplerLodBias = 16; l->maxSamplerAnisotropy = 1; l->maxViewports = 1; l->maxViewportDimensions[0] = l->maxViewportDimensions[1] = 4096; l->viewportBoundsRange[0] = -8192; l->viewportBoundsRange[1] = 8191;
    l->minMemoryMapAlignment = 4096; l->minTexelBufferOffsetAlignment = l->minUniformBufferOffsetAlignment = l->minStorageBufferOffsetAlignment = 16; l->minTexelOffset = -8; l->maxTexelOffset = 7; l->maxFramebufferWidth = l->maxFramebufferHeight = (uint32_t)big; l->maxFramebufferLayers = 1;
    l->framebufferColorSampleCounts = l->framebufferDepthSampleCounts = l->framebufferStencilSampleCounts = l->framebufferNoAttachmentsSampleCounts = l->sampledImageColorSampleCounts = l->sampledImageIntegerSampleCounts = l->sampledImageDepthSampleCounts = l->sampledImageStencilSampleCounts = l->storageImageSampleCounts = VK_SAMPLE_COUNT_1_BIT; l->maxSampleMaskWords = 1; l->maxColorAttachments = 1;
    l->timestampComputeAndGraphics = 1; l->timestampPeriod = 1; l->maxClipDistances = 6; l->maxCombinedClipAndCullDistances = 6; l->discreteQueuePriorities = 2; l->pointSizeRange[0] = 1; l->pointSizeRange[1] = 64; l->lineWidthRange[0] = l->lineWidthRange[1] = 1; l->pointSizeGranularity = 1; l->standardSampleLocations = 1; l->optimalBufferCopyOffsetAlignment = l->optimalBufferCopyRowPitchAlignment = 4; l->nonCoherentAtomSize = 1;
}
VKF void vkGetPhysicalDeviceProperties2(VkPhysicalDevice d, VkPhysicalDeviceProperties2* q) {
    vkGetPhysicalDeviceProperties(d, &q->properties);
    for (VkBaseOutStructure* p = q->pNext; p; p = p->pNext) switch ((int)p->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES: { VkPhysicalDeviceDriverProperties* x = (void*)p; NONE(VkPhysicalDeviceDriverProperties, x); strcpy(x->driverName, "SDOS"); strcpy(x->driverInfo, "on OpenGL, incomplete"); break; }       /* conformance 0.0.0.0: never tested */
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES: { VkPhysicalDeviceVulkan12Properties* x = (void*)p; NONE(VkPhysicalDeviceVulkan12Properties, x); strcpy(x->driverName, "SDOS"); strcpy(x->driverInfo, "on OpenGL, incomplete"); x->maxTimelineSemaphoreValueDifference = 1ull << 62; x->framebufferIntegerColorSampleCounts = 1; break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES: { VkPhysicalDeviceIDProperties* x = (void*)p; NONE(VkPhysicalDeviceIDProperties, x); memcpy(x->deviceUUID, "SDOS card 000001", 16); memcpy(x->driverUUID, "SDOS Vulkan 0001", 16); break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES: { VkPhysicalDeviceVulkan11Properties* x = (void*)p; NONE(VkPhysicalDeviceVulkan11Properties, x); memcpy(x->deviceUUID, "SDOS card 000001", 16); memcpy(x->driverUUID, "SDOS Vulkan 0001", 16); x->maxPerSetDescriptors = 1024; x->maxMemoryAllocationSize = 1u << 30; x->subgroupSize = 1; break; }
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES: ((VkPhysicalDeviceMaintenance3Properties*)p)->maxPerSetDescriptors = 1024; ((VkPhysicalDeviceMaintenance3Properties*)p)->maxMemoryAllocationSize = 1u << 30; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_PROPERTIES: ((VkPhysicalDeviceTimelineSemaphoreProperties*)p)->maxTimelineSemaphoreValueDifference = 1ull << 62; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES_EXT: ((VkPhysicalDeviceVertexAttributeDivisorPropertiesEXT*)p)->maxVertexAttribDivisor = 0x7fffffff; break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES: ((VkPhysicalDeviceVertexAttributeDivisorProperties*)p)->maxVertexAttribDivisor = 0x7fffffff; ((VkPhysicalDeviceVertexAttributeDivisorProperties*)p)->supportsNonZeroFirstInstance = 1; break;
        default: break; }
}
/* Vulkan wants a queue for both drawing and computing on each device that draws, and Minecraft 26 takes no other (it computes nothing).
   There are no compute shaders all the same: vkCreateComputePipelines says VK_ERROR_FEATURE_NOT_PRESENT. */
VKF void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice d, uint32_t* n, VkQueueFamilyProperties* p) { (void)d; if (!p) { *n = 1; return; } if (!*n) return; *n = 1; *p = (VkQueueFamilyProperties){VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT, 1, 64, {1, 1, 1}}; }
VKF void vkGetPhysicalDeviceQueueFamilyProperties2(VkPhysicalDevice d, uint32_t* n, VkQueueFamilyProperties2* p) { vkGetPhysicalDeviceQueueFamilyProperties(d, n, p ? &p->queueFamilyProperties : 0); }
/* Type 0 is seen by commands only, so what lies there changes only through them: gl.c then remembers
   things about triangles. Both are the same memory in truth. */
VKF void vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice d, VkPhysicalDeviceMemoryProperties* p) { (void)d; memset(p, 0, sizeof(*p)); p->memoryTypeCount = 2; p->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT; p->memoryTypes[SHARED_TYPE].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT; p->memoryTypes[SHARED_TYPE].heapIndex = 1; p->memoryHeapCount = 2; p->memoryHeaps[0] = (VkMemoryHeap){512u << 20, VK_MEMORY_HEAP_DEVICE_LOCAL_BIT}; p->memoryHeaps[1] = (VkMemoryHeap){512u << 20, 0}; }
VKF void vkGetPhysicalDeviceMemoryProperties2(VkPhysicalDevice d, VkPhysicalDeviceMemoryProperties2* p) { vkGetPhysicalDeviceMemoryProperties(d, &p->memoryProperties); }
VKF void vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice d, VkFormat f, VkFormatProperties* p) {
    (void)d; memset(p, 0, sizeof(*p)); const Form* q = form(f); Attrib a; VkFormatFeatureFlags copy = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if (q) p->optimalTilingFeatures = copy | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT | (q->depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : q->srgb ? 0 : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT);
    if (vertex_format(f, &a)) p->bufferFeatures |= VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT; if (texel_format(f)) p->bufferFeatures |= VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT;
}
VKF void vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice d, VkFormat f, VkFormatProperties2* p) { vkGetPhysicalDeviceFormatProperties(d, f, &p->formatProperties); }
VKF VkResult vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice d, VkFormat f, VkImageType t, VkImageTiling tiling, VkImageUsageFlags u, VkImageCreateFlags c, VkImageFormatProperties* p) {
    (void)d; (void)c; memset(p, 0, sizeof(*p)); const Form* q = form(f); if (!q || tiling != VK_IMAGE_TILING_OPTIMAL || u & VK_IMAGE_USAGE_STORAGE_BIT || (u & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT && (q->depth || q->srgb)) || (u & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT && !q->depth)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    uint32_t big = t == VK_IMAGE_TYPE_3D ? 256 : (uint32_t)sdgl_largest(); p->maxExtent = (VkExtent3D){big, t == VK_IMAGE_TYPE_1D ? 1 : big, t == VK_IMAGE_TYPE_3D ? big : 1}; p->maxMipLevels = LEVELS_; p->maxArrayLayers = t == VK_IMAGE_TYPE_3D ? 1 : 256; p->sampleCounts = 1; p->maxResourceSize = 1u << 30; return VK_SUCCESS;
}
VKF VkResult vkGetPhysicalDeviceImageFormatProperties2(VkPhysicalDevice d, const VkPhysicalDeviceImageFormatInfo2* i, VkImageFormatProperties2* p) { return vkGetPhysicalDeviceImageFormatProperties(d, i->format, i->type, i->tiling, i->usage, i->flags, &p->imageFormatProperties); }
VKF void vkGetPhysicalDeviceSparseImageFormatProperties(VkPhysicalDevice d, VkFormat f, VkImageType t, VkSampleCountFlagBits s, VkImageUsageFlags u, VkImageTiling g, uint32_t* n, VkSparseImageFormatProperties* p) { (void)d; (void)f; (void)t; (void)s; (void)u; (void)g; (void)p; *n = 0; }
VKF void vkGetPhysicalDeviceExternalSemaphoreProperties(VkPhysicalDevice d, const VkPhysicalDeviceExternalSemaphoreInfo* i, VkExternalSemaphoreProperties* p) { (void)d; (void)i; p->exportFromImportedHandleTypes = p->compatibleHandleTypes = 0; p->externalSemaphoreFeatures = 0; }
VKF void vkGetPhysicalDeviceExternalFenceProperties(VkPhysicalDevice d, const VkPhysicalDeviceExternalFenceInfo* i, VkExternalFenceProperties* p) { (void)d; (void)i; p->exportFromImportedHandleTypes = p->compatibleHandleTypes = 0; p->externalFenceFeatures = 0; }
VKF void vkGetPhysicalDeviceExternalBufferProperties(VkPhysicalDevice d, const VkPhysicalDeviceExternalBufferInfo* i, VkExternalBufferProperties* p) { (void)d; (void)i; memset(&p->externalMemoryProperties, 0, sizeof(p->externalMemoryProperties)); }

/* ---- device, memory, buffers -------------------------------------------------------------------- */
static GLuint push_buf; static unsigned char push_mem[PUSH] __attribute__((aligned(16)));
static struct Units { uint64_t sampler, view; } unit_now[UNITS]; static GLuint unit_sampler_[UNITS];
VKF VkResult vkCreateDevice(VkPhysicalDevice d, const VkDeviceCreateInfo* i, const VkAllocationCallbacks* a, VkDevice* out) {
    (void)d; (void)a; for (uint32_t k = 0; k < i->enabledExtensionCount; k++) if (!known(device_ext, COUNT(device_ext), i->ppEnabledExtensionNames[k])) { say("no extension ", i->ppEnabledExtensionNames[k]); return VK_ERROR_EXTENSION_NOT_PRESENT; }
    LOCK; int w, h; if (!sdgl_pixels(&w, &h)) sdgl_resize(16, 16); sdgl_version(3, 3);
    if (!push_buf) { glGenBuffers(1, &push_buf); sdgl_buffer_at(push_buf, push_mem, PUSH, 1); glGenSamplers(sdgl_units() < UNITS ? sdgl_units() : UNITS, unit_sampler_); glPixelStorei(GL_UNPACK_ALIGNMENT, 1); }
    UNLOCK; *out = (VkDevice)&the_device; return VK_SUCCESS;
}
VKF void vkDestroyDevice(VkDevice d, const VkAllocationCallbacks* a) { (void)d; (void)a; }
VKF void vkGetDeviceQueue(VkDevice d, uint32_t f, uint32_t i, VkQueue* q) { (void)d; (void)f; (void)i; *q = (VkQueue)&the_queue; }
VKF void vkGetDeviceQueue2(VkDevice d, const VkDeviceQueueInfo2* i, VkQueue* q) { (void)d; (void)i; *q = (VkQueue)&the_queue; }
static void part_show(const Part* q) { const Memory* m = q->m; size_t n = m->held > q->at ? m->held - q->at : 0; sdgl_buffer_at(q->gl, 0, 0, 0); if (n) sdgl_buffer_at(q->gl, m->p + q->at, n < q->size ? n : q->size, q->shared); }
static void part_out(Part* q) { if (!q->me) return; sdgl_buffer_at(q->gl, 0, 0, 0); *q->me = q->next; if (q->next) q->next->me = q->me; q->me = 0; }
static void part_in(Part* q, Memory* m, GLuint gl, size_t at, size_t size, int shared) { part_out(q); *q = (Part){m->parts, &m->parts, m, gl, at, size, shared}; if (q->next) q->next->me = &q->next; m->parts = q; part_show(q); }
/* Whether the memory is there up to "end". It may move. */
static int reach(Memory* m, size_t end) {
    if (end > m->size) end = m->size; if (end <= m->held) return 1;
    size_t n = m->held + m->held / 2; if (n < end) n = end; n = (n + 0xfffff) & ~(size_t)0xfffff; if (n > m->size) n = m->size;
    unsigned char* p = realloc(m->p, n); if (!p && n > end) p = realloc(m->p, n = end); if (!p) { ONCE("no memory for a buffer"); return 0; }
    memset(p + m->held, 0, n - m->held); m->p = p; m->held = n; for (Part* q = m->parts; q; q = q->next) part_show(q); return 1;
}
VKF VkResult vkAllocateMemory(VkDevice d, const VkMemoryAllocateInfo* i, const VkAllocationCallbacks* a, VkDeviceMemory* out) {
    (void)d; (void)a; Memory* m = NEW(Memory); void* p = 0; if (!m) return VK_ERROR_OUT_OF_HOST_MEMORY; m->size = (size_t)i->allocationSize; m->type = (int)i->memoryTypeIndex; if (m->type == SHARED_TYPE) { if (posix_memalign(&p, 4096, m->size)) { free(m); return VK_ERROR_OUT_OF_DEVICE_MEMORY; } memset(p, 0, m->size); m->held = m->size; } m->p = p; *out = (VkDeviceMemory)H(m); return VK_SUCCESS;
}
VKF void vkFreeMemory(VkDevice d, VkDeviceMemory h, const VkAllocationCallbacks* a) { (void)d; (void)a; Memory* m = P(Memory, h); if (!m) return; LOCK; while (m->parts) part_out(m->parts); UNLOCK; free(m->p); free(m); }
VKF VkResult vkMapMemory(VkDevice d, VkDeviceMemory h, VkDeviceSize at, VkDeviceSize n, VkMemoryMapFlags f, void** p) { (void)d; (void)n; (void)f; Memory* m = P(Memory, h); if (m->type != SHARED_TYPE) return VK_ERROR_MEMORY_MAP_FAILED; *p = m->p + at; return VK_SUCCESS; }
VKF void vkUnmapMemory(VkDevice d, VkDeviceMemory h) { (void)d; (void)h; }
VKF VkResult vkFlushMappedMemoryRanges(VkDevice d, uint32_t n, const VkMappedMemoryRange* r) { (void)d; (void)n; (void)r; return VK_SUCCESS; }
VKF VkResult vkInvalidateMappedMemoryRanges(VkDevice d, uint32_t n, const VkMappedMemoryRange* r) { (void)d; (void)n; (void)r; return VK_SUCCESS; }
VKF void vkGetDeviceMemoryCommitment(VkDevice d, VkDeviceMemory h, VkDeviceSize* n) { (void)d; *n = P(Memory, h)->held; }
VKF VkResult vkCreateBuffer(VkDevice d, const VkBufferCreateInfo* i, const VkAllocationCallbacks* a, VkBuffer* out) { (void)d; (void)a; Buffer* b = NEW(Buffer); if (!b) return VK_ERROR_OUT_OF_HOST_MEMORY; b->size = i->size; LOCK; glGenBuffers(1, &b->gl); UNLOCK; *out = (VkBuffer)H(b); return VK_SUCCESS; }
static void drop_buffer(GLuint id) { sdgl_buffer_at(id, 0, 0, 0); glDeleteBuffers(1, &id); }
VKF void vkDestroyBuffer(VkDevice d, VkBuffer h, const VkAllocationCallbacks* a) { (void)d; (void)a; Buffer* b = P(Buffer, h); if (!b) return; LOCK; part_out(&b->part); drop_buffer(b->gl); UNLOCK; free(b); }
static VkMemoryRequirements need(VkDeviceSize n) { return (VkMemoryRequirements){(n + 63) / 64 * 64, 64, 3}; }
VKF void vkGetBufferMemoryRequirements(VkDevice d, VkBuffer h, VkMemoryRequirements* r) { (void)d; *r = need(P(Buffer, h)->size); }
VKF VkResult vkBindBufferMemory(VkDevice d, VkBuffer h, VkDeviceMemory mh, VkDeviceSize at) { (void)d; Buffer* b = P(Buffer, h); b->m = P(Memory, mh); b->at = at; LOCK; part_in(&b->part, b->m, b->gl, (size_t)at, (size_t)b->size, b->m->type == SHARED_TYPE); UNLOCK; return VK_SUCCESS; }
/* n bytes of the buffer from "at"; valid until the next call. */
static unsigned char* bytes(const Buffer* b, VkDeviceSize at, VkDeviceSize n) { return at + n <= b->size && reach(b->m, (size_t)(b->at + at + n)) ? b->m->p + b->at + at : 0; }
/* The pixels of an image lie in its texture. Only a token of memory is asked for them. */
VKF void vkGetImageMemoryRequirements(VkDevice d, VkImage h, VkMemoryRequirements* r) { (void)d; (void)h; *r = need(64); r->memoryTypeBits = 1; }
VKF VkResult vkBindImageMemory(VkDevice d, VkImage h, VkDeviceMemory m, VkDeviceSize at) { (void)d; (void)h; (void)m; (void)at; return VK_SUCCESS; }
static void dedicated(VkBaseOutStructure* p) { for (; p; p = p->pNext) if (p->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS) { VkMemoryDedicatedRequirements* q = (void*)p; q->prefersDedicatedAllocation = q->requiresDedicatedAllocation = 0; } }
VKF void vkGetBufferMemoryRequirements2(VkDevice d, const VkBufferMemoryRequirementsInfo2* i, VkMemoryRequirements2* r) { vkGetBufferMemoryRequirements(d, i->buffer, &r->memoryRequirements); dedicated(r->pNext); }
VKF void vkGetImageMemoryRequirements2(VkDevice d, const VkImageMemoryRequirementsInfo2* i, VkMemoryRequirements2* r) { vkGetImageMemoryRequirements(d, i->image, &r->memoryRequirements); dedicated(r->pNext); }
VKF void vkGetImageSparseMemoryRequirements(VkDevice d, VkImage h, uint32_t* n, VkSparseImageMemoryRequirements* p) { (void)d; (void)h; (void)p; *n = 0; }
VKF VkResult vkBindBufferMemory2(VkDevice d, uint32_t n, const VkBindBufferMemoryInfo* i) { for (uint32_t k = 0; k < n; k++) { VkResult r = vkBindBufferMemory(d, i[k].buffer, i[k].memory, i[k].memoryOffset); if (r) return r; } return VK_SUCCESS; }
VKF VkResult vkBindImageMemory2(VkDevice d, uint32_t n, const VkBindImageMemoryInfo* i) { (void)d; (void)n; (void)i; return VK_SUCCESS; }
VKF VkResult vkCreateBufferView(VkDevice d, const VkBufferViewCreateInfo* i, const VkAllocationCallbacks* a, VkBufferView* out) {
    (void)d; (void)a; GLenum f = texel_format(i->format); if (!f) return VK_ERROR_FORMAT_NOT_SUPPORTED; BufferView* v = NEW(BufferView); if (!v) return VK_ERROR_OUT_OF_HOST_MEMORY; v->b = P(Buffer, i->buffer); v->at = i->offset; v->size = i->range == VK_WHOLE_SIZE ? v->b->size - i->offset : i->range;
    /* From the start of a buffer that only copies write to, the buffer itself will do: games make a view for every drawing, and what is kept about the buffer (glfetch.h) stays good. */
    LOCK; GLuint both[2]; int own = v->at || v->b->m->type == SHARED_TYPE; if (own) { glGenBuffers(1, &both[0]); part_in(&v->part, v->b->m, both[0], (size_t)(v->b->at + v->at), (size_t)v->size, 1); } else both[0] = v->b->gl;
    glGenTextures(1, &both[1]); glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_BUFFER, both[1]); glTexBuffer(GL_TEXTURE_BUFFER, f, both[0]); v->gl = both[1]; v->at = own ? both[0] : 0; UNLOCK; *out = (VkBufferView)H(v); return VK_SUCCESS;
}
VKF void vkDestroyBufferView(VkDevice d, VkBufferView h, const VkAllocationCallbacks* a) { (void)d; (void)a; BufferView* v = P(BufferView, h); if (!v) return; LOCK; glDeleteTextures(1, &v->gl); part_out(&v->part); if (v->at) drop_buffer((GLuint)v->at); UNLOCK; free(v); }

/* ---- images ---------------------------------------------------------------------------------------- */
static int low(int v, int level) { v >>= level; return v ? v : 1; }
static GLuint tex_of(const Image* i, int layer, int* face) { if (i->cube) { *face = layer % 6; return i->gl[layer / 6]; } *face = 0; return i->gl[layer < i->textures ? layer : 0]; }
static void free_image(Image* i) { if (!i) return; if (i->gl) glDeleteTextures(i->textures, i->gl); free(i->gl); free(i); }
static VkResult make_image(const VkImageCreateInfo* c, Image** out) {
    const Form* f = form(c->format); if (!f || c->samples != 1 || c->usage & VK_IMAGE_USAGE_STORAGE_BIT) return VK_ERROR_FORMAT_NOT_SUPPORTED; if (f->real) ONCE("pictures of floats keep only 0 to 1, in 8 bits"); Image* i = NEW(Image); if (!i) return VK_ERROR_OUT_OF_HOST_MEMORY;
    i->f = c->format; i->w = (int)c->extent.width; i->h = (int)c->extent.height; i->d = (int)c->extent.depth; i->layers = (int)c->arrayLayers; i->levels = (int)c->mipLevels; i->dim = c->imageType == VK_IMAGE_TYPE_3D ? 3 : 2; i->cube = c->flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT && i->layers % 6 == 0; i->textures = i->cube ? i->layers / 6 : i->layers; i->serial = ++serials;
    if (!(i->gl = calloc((size_t)i->textures, sizeof(GLuint)))) { free(i); return VK_ERROR_OUT_OF_HOST_MEMORY; } while (glGetError()) {} glBindFramebuffer(GL_FRAMEBUFFER, 0); glGenTextures(i->textures, i->gl); glActiveTexture(GL_TEXTURE0);
    GLint inner = f->depth ? GL_DEPTH_COMPONENT32F : GL_RGBA8; GLenum gf = f->depth ? GL_DEPTH_COMPONENT : GL_RGBA, t = f->depth ? GL_FLOAT : GL_UNSIGNED_BYTE, target = i->cube ? GL_TEXTURE_CUBE_MAP : i->dim == 3 ? GL_TEXTURE_3D : GL_TEXTURE_2D;
    for (int k = 0; k < i->textures; k++) { glBindTexture(target, i->gl[k]); for (int l = 0; l < i->levels && l < LEVELS_; l++) for (int s = 0; s < (i->cube ? 6 : 1); s++) { int w = low(i->w, l), h = low(i->h, l); if (i->dim == 3) glTexImage3D(target, l, inner, w, h, low(i->d, l), 0, gf, t, 0); else glTexImage2D(i->cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)s : GL_TEXTURE_2D, l, inner, w, h, 0, gf, t, 0); } glBindTexture(target, 0); }
    memset(unit_now, 0, sizeof(unit_now)); if (glGetError()) { free_image(i); return VK_ERROR_OUT_OF_DEVICE_MEMORY; } *out = i; return VK_SUCCESS;
}
VKF VkResult vkCreateImage(VkDevice d, const VkImageCreateInfo* c, const VkAllocationCallbacks* a, VkImage* out) { (void)d; (void)a; Image* i = 0; LOCK; VkResult r = make_image(c, &i); UNLOCK; *out = (VkImage)H(i); return r; }
VKF void vkDestroyImage(VkDevice d, VkImage h, const VkAllocationCallbacks* a) { (void)d; (void)a; LOCK; free_image(P(Image, h)); UNLOCK; }
VKF void vkGetImageSubresourceLayout(VkDevice d, VkImage h, const VkImageSubresource* s, VkSubresourceLayout* l) { (void)d; (void)h; (void)s; memset(l, 0, sizeof(*l)); }
VKF VkResult vkCreateImageView(VkDevice d, const VkImageViewCreateInfo* c, const VkAllocationCallbacks* a, VkImageView* out) {
    (void)d; (void)a; View* v = NEW(View); if (!v) return VK_ERROR_OUT_OF_HOST_MEMORY; const VkComponentSwizzle* z = &c->components.r; for (int k = 0; k < 4; k++) if (z[k] != VK_COMPONENT_SWIZZLE_IDENTITY && (int)z[k] != VK_COMPONENT_SWIZZLE_R + k) ONCE("views that exchange colours are not there");
    v->i = P(Image, c->image); v->type = c->viewType; v->level = (int)c->subresourceRange.baseMipLevel; v->layer = (int)c->subresourceRange.baseArrayLayer; v->levels = c->subresourceRange.levelCount == VK_REMAINING_MIP_LEVELS ? v->i->levels - v->level : (int)c->subresourceRange.levelCount; v->layers = c->subresourceRange.layerCount == VK_REMAINING_ARRAY_LAYERS ? v->i->layers - v->layer : (int)c->subresourceRange.layerCount; LOCK; v->serial = ++serials; UNLOCK; *out = (VkImageView)H(v); return VK_SUCCESS;
}
#define SIMPLE_DESTROY(name, T) VKF void name(VkDevice d, T h, const VkAllocationCallbacks* a) { (void)d; (void)a; free(P(void, h)); }
SIMPLE_DESTROY(vkDestroyImageView, VkImageView) SIMPLE_DESTROY(vkDestroySampler, VkSampler) SIMPLE_DESTROY(vkDestroyPipelineLayout, VkPipelineLayout) SIMPLE_DESTROY(vkDestroyFramebuffer, VkFramebuffer) SIMPLE_DESTROY(vkDestroySemaphore, VkSemaphore) SIMPLE_DESTROY(vkDestroyFence, VkFence) SIMPLE_DESTROY(vkDestroyEvent, VkEvent) SIMPLE_DESTROY(vkDestroyPipelineCache, VkPipelineCache) SIMPLE_DESTROY(vkDestroySurface_, VkSurfaceKHR)
VKF void vkDestroySurfaceKHR(VkInstance i, VkSurfaceKHR s, const VkAllocationCallbacks* a) { (void)i; vkDestroySurface_(0, s, a); }
VKF VkResult vkCreateSampler(VkDevice d, const VkSamplerCreateInfo* c, const VkAllocationCallbacks* a, VkSampler* out) { (void)d; (void)a; Sampler* s = NEW(Sampler); if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY; s->i = *c; s->i.pNext = 0; LOCK; s->serial = ++serials; UNLOCK; *out = (VkSampler)H(s); return VK_SUCCESS; }

/* ---- descriptors ------------------------------------------------------------------------------------- */
VKF VkResult vkCreateDescriptorSetLayout(VkDevice d, const VkDescriptorSetLayoutCreateInfo* c, const VkAllocationCallbacks* a, VkDescriptorSetLayout* out) {
    (void)d; (void)a; SetLayout* l = NEW(SetLayout); if (!l) return VK_ERROR_OUT_OF_HOST_MEMORY; for (uint32_t k = 0; k < c->bindingCount; k++) if ((int)c->pBindings[k].binding >= l->bindings) l->bindings = (int)c->pBindings[k].binding + 1;
    if (!(l->b = calloc((size_t)l->bindings + 1, sizeof(Binding)))) { free(l); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    for (uint32_t k = 0; k < c->bindingCount; k++) { const VkDescriptorSetLayoutBinding* q = &c->pBindings[k]; Binding* b = &l->b[q->binding]; b->used = 1; b->n = (int)q->descriptorCount; b->type = q->descriptorType; if (q->pImmutableSamplers && q->descriptorCount && (b->type == VK_DESCRIPTOR_TYPE_SAMPLER || b->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) && (b->fixed = calloc(q->descriptorCount, sizeof(Sampler*)))) for (uint32_t j = 0; j < q->descriptorCount; j++) b->fixed[j] = P(Sampler, q->pImmutableSamplers[j]); }
    for (int k = 0; k < l->bindings; k++) { l->b[k].first = l->all; l->all += l->b[k].n; } *out = (VkDescriptorSetLayout)H(l); return VK_SUCCESS;
}
VKF void vkDestroyDescriptorSetLayout(VkDevice d, VkDescriptorSetLayout h, const VkAllocationCallbacks* a) { (void)d; (void)h; (void)a; /* sets and pipelines may still need it; it is small */ }
VKF void vkGetDescriptorSetLayoutSupport(VkDevice d, const VkDescriptorSetLayoutCreateInfo* c, VkDescriptorSetLayoutSupport* s) { (void)d; (void)c; s->supported = 1; }
VKF VkResult vkCreatePipelineLayout(VkDevice d, const VkPipelineLayoutCreateInfo* c, const VkAllocationCallbacks* a, VkPipelineLayout* out) { (void)d; (void)a; PipelineLayout* l = NEW(PipelineLayout); if (!l) return VK_ERROR_OUT_OF_HOST_MEMORY; l->sets = (int)c->setLayoutCount; for (int k = 0; k < l->sets && k < SETS; k++) l->set[k] = P(SetLayout, c->pSetLayouts[k]); *out = (VkPipelineLayout)H(l); return VK_SUCCESS; }
VKF VkResult vkCreateDescriptorPool(VkDevice d, const VkDescriptorPoolCreateInfo* c, const VkAllocationCallbacks* a, VkDescriptorPool* out) { (void)d; (void)c; (void)a; Pool* p = NEW(Pool); if (!p) return VK_ERROR_OUT_OF_HOST_MEMORY; *out = (VkDescriptorPool)H(p); return VK_SUCCESS; }
VKF VkResult vkResetDescriptorPool(VkDevice d, VkDescriptorPool h, VkDescriptorPoolResetFlags f) { (void)d; (void)f; Pool* p = P(Pool, h); while (p->sets) { Set* s = p->sets; p->sets = s->next; free(s); } return VK_SUCCESS; }
VKF void vkDestroyDescriptorPool(VkDevice d, VkDescriptorPool h, const VkAllocationCallbacks* a) { (void)a; if (h) vkResetDescriptorPool(d, h, 0); free(P(Pool, h)); }
VKF VkResult vkAllocateDescriptorSets(VkDevice d, const VkDescriptorSetAllocateInfo* c, VkDescriptorSet* out) {
    (void)d; Pool* p = P(Pool, c->descriptorPool); for (uint32_t k = 0; k < c->descriptorSetCount; k++) { SetLayout* l = P(SetLayout, c->pSetLayouts[k]); Set* s = calloc(1, sizeof(Set) + (size_t)l->all * sizeof(Desc)); if (!s) { for (; k < c->descriptorSetCount; k++) out[k] = 0; return VK_ERROR_OUT_OF_HOST_MEMORY; }
        s->l = l; s->pool = p; s->next = p->sets; p->sets = s; for (int b = 0; b < l->bindings; b++) if (l->b[b].fixed) for (int j = 0; j < l->b[b].n; j++) s->d[l->b[b].first + j].s = l->b[b].fixed[j]; out[k] = (VkDescriptorSet)H(s); }
    return VK_SUCCESS;
}
VKF VkResult vkFreeDescriptorSets(VkDevice d, VkDescriptorPool h, uint32_t n, const VkDescriptorSet* list) { (void)d; Pool* p = P(Pool, h); for (uint32_t k = 0; k < n; k++) for (Set** q = &p->sets; *q; q = &(*q)->next) if (*q == P(Set, list[k])) { Set* s = *q; *q = s->next; free(s); break; } return VK_SUCCESS; }
static void write_desc(Set* s, uint32_t binding, uint32_t from, uint32_t n, VkDescriptorType t, const VkDescriptorImageInfo* im, const VkDescriptorBufferInfo* bu, const VkBufferView* bv) {
    if ((int)binding >= s->l->bindings) return; int at = s->l->b[binding].first + (int)from;
    for (uint32_t k = 0; k < n && at + (int)k < s->l->all; k++) { Desc* d = &s->d[at + (int)k]; switch ((int)t) {
        case VK_DESCRIPTOR_TYPE_SAMPLER: case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER: if (!s->l->b[binding].fixed) d->s = P(Sampler, im[k].sampler); if (t == VK_DESCRIPTOR_TYPE_SAMPLER) break; d->v = P(View, im[k].imageView); break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: d->v = P(View, im[k].imageView); break;
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER: case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: d->bv = P(BufferView, bv[k]); break;
        default: d->b = P(Buffer, bu[k].buffer); d->at = bu[k].offset; d->n = !d->b ? 0 : bu[k].range == VK_WHOLE_SIZE ? d->b->size - d->at : bu[k].range; } }
}
VKF void vkUpdateDescriptorSets(VkDevice d, uint32_t n, const VkWriteDescriptorSet* w, uint32_t m, const VkCopyDescriptorSet* c) {
    (void)d; for (uint32_t k = 0; k < n; k++) write_desc(P(Set, w[k].dstSet), w[k].dstBinding, w[k].dstArrayElement, w[k].descriptorCount, w[k].descriptorType, w[k].pImageInfo, w[k].pBufferInfo, w[k].pTexelBufferView);
    for (uint32_t k = 0; k < m; k++) { Set *a = P(Set, c[k].srcSet), *b = P(Set, c[k].dstSet); memcpy(&b->d[b->l->b[c[k].dstBinding].first + (int)c[k].dstArrayElement], &a->d[a->l->b[c[k].srcBinding].first + (int)c[k].srcArrayElement], c[k].descriptorCount * sizeof(Desc)); }
}
typedef struct { int n; VkDescriptorUpdateTemplateEntry e[]; } Template;
VKF VkResult vkCreateDescriptorUpdateTemplate(VkDevice d, const VkDescriptorUpdateTemplateCreateInfo* c, const VkAllocationCallbacks* a, VkDescriptorUpdateTemplate* out) { (void)d; (void)a; Template* t = calloc(1, sizeof(*t) + c->descriptorUpdateEntryCount * sizeof(t->e[0])); if (!t) return VK_ERROR_OUT_OF_HOST_MEMORY; t->n = (int)c->descriptorUpdateEntryCount; memcpy(t->e, c->pDescriptorUpdateEntries, (size_t)t->n * sizeof(t->e[0])); *out = (VkDescriptorUpdateTemplate)H(t); return VK_SUCCESS; }
SIMPLE_DESTROY(vkDestroyDescriptorUpdateTemplate, VkDescriptorUpdateTemplate)
VKF void vkUpdateDescriptorSetWithTemplate(VkDevice d, VkDescriptorSet s, VkDescriptorUpdateTemplate h, const void* data) { (void)d; const Template* t = P(Template, h); for (int k = 0; k < t->n; k++) for (uint32_t j = 0; j < t->e[k].descriptorCount; j++) { const void* p = (const char*)data + t->e[k].offset + j * t->e[k].stride; write_desc(P(Set, s), t->e[k].dstBinding, t->e[k].dstArrayElement + j, 1, t->e[k].descriptorType, p, p, p); } }

/* ---- passes -------------------------------------------------------------------------------------------- */
VKF VkResult vkCreateRenderPass2(VkDevice d, const VkRenderPassCreateInfo2* c, const VkAllocationCallbacks* a, VkRenderPass* out) {
    (void)d; (void)a; Pass* p = NEW(Pass); if (!p) return VK_ERROR_OUT_OF_HOST_MEMORY; p->n = (int)c->attachmentCount; p->subs = (int)c->subpassCount; p->a = calloc((size_t)p->n + 1, sizeof(Attachment)); p->s = calloc((size_t)p->subs + 1, sizeof(Subpass)); if (!p->a || !p->s) { free(p->a); free(p->s); free(p); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    for (int k = 0; k < p->n; k++) p->a[k] = (Attachment){c->pAttachments[k].format, 0, c->pAttachments[k].loadOp, c->pAttachments[k].stencilLoadOp};
    for (int k = 0; k < p->subs; k++) { const VkSubpassDescription2* s = &c->pSubpasses[k]; p->s[k].color = p->s[k].depth = -1; for (uint32_t j = 0; j < s->colorAttachmentCount; j++) if (s->pColorAttachments[j].attachment != VK_ATTACHMENT_UNUSED) { if (j) ONCE("only the first colour attachment is drawn to"); else p->s[k].color = (int)s->pColorAttachments[j].attachment; } if (s->pDepthStencilAttachment && s->pDepthStencilAttachment->attachment != VK_ATTACHMENT_UNUSED) p->s[k].depth = (int)s->pDepthStencilAttachment->attachment; }
    *out = (VkRenderPass)H(p); return VK_SUCCESS;
}
VKF VkResult vkCreateRenderPass(VkDevice d, const VkRenderPassCreateInfo* c, const VkAllocationCallbacks* a, VkRenderPass* out) {
    (void)d; (void)a; Pass* p = NEW(Pass); if (!p) return VK_ERROR_OUT_OF_HOST_MEMORY; p->n = (int)c->attachmentCount; p->subs = (int)c->subpassCount; p->a = calloc((size_t)p->n + 1, sizeof(Attachment)); p->s = calloc((size_t)p->subs + 1, sizeof(Subpass)); if (!p->a || !p->s) { free(p->a); free(p->s); free(p); return VK_ERROR_OUT_OF_HOST_MEMORY; }
    for (int k = 0; k < p->n; k++) p->a[k] = (Attachment){c->pAttachments[k].format, 0, c->pAttachments[k].loadOp, c->pAttachments[k].stencilLoadOp};
    for (int k = 0; k < p->subs; k++) { const VkSubpassDescription* s = &c->pSubpasses[k]; p->s[k].color = s->colorAttachmentCount && s->pColorAttachments[0].attachment != VK_ATTACHMENT_UNUSED ? (int)s->pColorAttachments[0].attachment : -1; p->s[k].depth = s->pDepthStencilAttachment && s->pDepthStencilAttachment->attachment != VK_ATTACHMENT_UNUSED ? (int)s->pDepthStencilAttachment->attachment : -1; if (s->colorAttachmentCount > 1) ONCE("only the first colour attachment is drawn to"); }
    *out = (VkRenderPass)H(p); return VK_SUCCESS;
}
VKF void vkDestroyRenderPass(VkDevice d, VkRenderPass h, const VkAllocationCallbacks* a) { (void)d; (void)a; Pass* p = P(Pass, h); if (p) { free(p->a); free(p->s); free(p); } }
VKF VkResult vkCreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo* c, const VkAllocationCallbacks* a, VkFramebuffer* out) { (void)d; (void)a; Frame* f = calloc(1, sizeof(Frame) + (c->attachmentCount + 1) * sizeof(View*)); if (!f) return VK_ERROR_OUT_OF_HOST_MEMORY; f->n = (int)c->attachmentCount; f->w = (int)c->width; f->h = (int)c->height; if (!(c->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT)) for (int k = 0; k < f->n; k++) f->v[k] = P(View, c->pAttachments[k]); *out = (VkFramebuffer)H(f); return VK_SUCCESS; }
VKF void vkGetRenderAreaGranularity(VkDevice d, VkRenderPass h, VkExtent2D* e) { (void)d; (void)h; e->width = e->height = 1; }

/* ---- pipelines -------------------------------------------------------------------------------------------- */
VKF VkResult vkCreateShaderModule(VkDevice d, const VkShaderModuleCreateInfo* c, const VkAllocationCallbacks* a, VkShaderModule* out) { (void)d; (void)a; Module* m = NEW(Module); if (!m || !(m->w = malloc(c->codeSize + 4))) { free(m); return VK_ERROR_OUT_OF_HOST_MEMORY; } memcpy(m->w, c->pCode, c->codeSize); m->words = c->codeSize / 4; *out = (VkShaderModule)H(m); return VK_SUCCESS; }
VKF void vkDestroyShaderModule(VkDevice d, VkShaderModule h, const VkAllocationCallbacks* a) { (void)d; (void)a; Module* m = P(Module, h); if (m) { free(m->w); free(m); } }
VKF VkResult vkCreatePipelineCache(VkDevice d, const VkPipelineCacheCreateInfo* c, const VkAllocationCallbacks* a, VkPipelineCache* out) { (void)d; (void)c; (void)a; void* p = calloc(1, 16); *out = (VkPipelineCache)H(p); return p ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY; }
VKF VkResult vkGetPipelineCacheData(VkDevice d, VkPipelineCache c, size_t* n, void* p) { (void)d; (void)c; struct { uint32_t size, version, vendor, device; char id[16]; } h = {32, 1, sdgl_on_card() ? 0x1002 : VK_VENDOR_ID_KHRONOS, 1, "SDOS Vulkan 000"}; memcpy(h.id, "SDOS Vulkan 0001", 16); if (!p) { *n = 32; return VK_SUCCESS; } if (*n < 32) { *n = 0; return VK_INCOMPLETE; } memcpy(p, &h, 32); *n = 32; return VK_SUCCESS; }
VKF VkResult vkMergePipelineCaches(VkDevice d, VkPipelineCache c, uint32_t n, const VkPipelineCache* p) { (void)d; (void)c; (void)n; (void)p; return VK_SUCCESS; }
static GLenum compare(VkCompareOp c) { return GL_NEVER + (GLenum)c; }
static GLenum factor(VkBlendFactor f) {
    static const GLenum t[] = {GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_CONSTANT_COLOR, GL_ONE_MINUS_CONSTANT_COLOR, GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_SRC_ALPHA_SATURATE}; if (f < 15) return t[f]; ONCE("a second colour for blending is not there"); return GL_ONE;
}
static GLenum equation(VkBlendOp o) { static const GLenum t[] = {GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX}; return o < 5 ? t[o] : GL_FUNC_ADD; }
static GLenum stencil_op(VkStencilOp o) { static const GLenum t[] = {GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP}; return t[o & 7]; }
static GLenum topology(VkPrimitiveTopology t) { static const GLenum m[] = {GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN}; return t < 6 ? m[t] : GL_TRIANGLES; }
/* The faces of Vulkan turn the other way: its y points down. */
static GLenum front(VkFrontFace f) { return f == VK_FRONT_FACE_COUNTER_CLOCKWISE ? GL_CW : GL_CCW; }
static GLenum cull(VkCullModeFlags c) { return c == 3 ? GL_FRONT_AND_BACK : c == VK_CULL_MODE_FRONT_BIT ? GL_FRONT : GL_BACK; }
static char* translate(const VkPipelineShaderStageCreateInfo* s, int fragment, SpirvText* t) {
    const uint32_t* w = 0; size_t n = 0; const Module* m = P(Module, s->module); if (m) { w = m->w; n = m->words; } else for (const VkBaseInStructure* p = s->pNext; p; p = p->pNext) if (p->sType == VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO) { w = ((const VkShaderModuleCreateInfo*)p)->pCode; n = ((const VkShaderModuleCreateInfo*)p)->codeSize / 4; }
    SpirvSpec spec[64]; int k = 0; const VkSpecializationInfo* i = s->pSpecializationInfo; for (uint32_t j = 0; i && j < i->mapEntryCount && k < 64; j++) { spec[k].id = i->pMapEntries[j].constantID; spec[k].value = 0; size_t b = i->pMapEntries[j].size; memcpy(&spec[k].value, (const char*)i->pData + i->pMapEntries[j].offset, b < 4 ? b : 4); k++; }
    if (!spirv_to_glsl(w, n, fragment, s->pName, spec, k, t)) { say("a shader cannot be translated: ", t->error); return 0; } return t->text;
}
static GLuint compile(GLenum type, const char* text) { GLuint s = glCreateShader(type); glShaderSource(s, 1, &text, 0); glCompileShader(s); GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok); if (!ok) { char log[1024] = ""; glGetShaderInfoLog(s, sizeof(log), 0, log); say("a translated shader does not compile: ", log); if (getenv("SDVK_SHOW")) fputs(text, stderr); glDeleteShader(s); return 0; } return s; }
/* turned: for viewports with a negative height. */
static GLuint build(const Pipeline* p, int turned) {
    char* vs = 0; if (turned) { const char *mark = "gl_Position.z = 2.0 *", *at = 0; for (const char* q = p->vs; (q = strstr(q, mark)); q++) at = q; if (!at || !(vs = malloc(strlen(p->vs) + 64))) return 0; memcpy(vs, p->vs, (size_t)(at - p->vs)); strcpy(vs + (at - p->vs), "gl_Position.y = -gl_Position.y;\n"); strcat(vs, at); }
    GLuint a = compile(GL_VERTEX_SHADER, vs ? vs : p->vs), b = a ? compile(GL_FRAGMENT_SHADER, p->fs) : 0, prog = 0; free(vs); if (a && b) { prog = glCreateProgram(); glAttachShader(prog, a); glAttachShader(prog, b); glLinkProgram(prog); GLint ok = 0; glGetProgramiv(prog, GL_LINK_STATUS, &ok); if (!ok) { char log[1024] = ""; glGetProgramInfoLog(prog, sizeof(log), 0, log); say("shaders do not fit together: ", log); if (getenv("SDVK_SHOW")) { fputs(p->vs, stderr); fputs(p->fs, stderr); } glDeleteProgram(prog); prog = 0; } }
    if (a) glDeleteShader(a); if (b) glDeleteShader(b); if (!prog) return 0; glUseProgram(prog);
    for (int k = 0; k < p->things; k++) if (p->thing[k].kind) { GLint l = glGetUniformLocation(prog, p->thing[k].name); if (l >= 0) glUniform1i(l, p->where[k]); } else { GLuint i = glGetUniformBlockIndex(prog, p->thing[k].name); if (i != GL_INVALID_INDEX) glUniformBlockBinding(prog, i, (GLuint)p->where[k]); }
    return prog;
}
static void free_pipeline(Pipeline* p) { if (!p) return; for (int k = 0; k < 2; k++) if (p->prog[k]) glDeleteProgram(p->prog[k]); free(p->vs); free(p->fs); free(p->thing); free(p->where); free(p); }
static void find_bases(Pipeline* p, int k) { static const char* const n[3] = {"vk_base_vertex", "vk_base_instance", "vk_draw"}; for (int j = 0; j < 3; j++) p->base[k][j] = glGetUniformLocation(p->prog[k], n[j]); }
static VkResult make_pipeline(const VkGraphicsPipelineCreateInfo* c, Pipeline** out) {
    Pipeline* p = NEW(Pipeline); if (!p) return VK_ERROR_OUT_OF_HOST_MEMORY; const VkPipelineShaderStageCreateInfo *vs = 0, *fs = 0;
    for (uint32_t k = 0; k < c->stageCount; k++) if (c->pStages[k].stage == VK_SHADER_STAGE_VERTEX_BIT) vs = &c->pStages[k]; else if (c->pStages[k].stage == VK_SHADER_STAGE_FRAGMENT_BIT) fs = &c->pStages[k]; else { say("only vertex and fragment shaders are there", 0); free(p); return VK_ERROR_FEATURE_NOT_PRESENT; }
    p->discard = c->pRasterizationState && c->pRasterizationState->rasterizerDiscardEnable; if (!vs) { free(p); return VK_ERROR_FEATURE_NOT_PRESENT; }
    SpirvText t[2]; memset(t, 0, sizeof(t)); if (!translate(vs, 0, &t[0]) || (fs && !translate(fs, 1, &t[1]))) { spirv_free(&t[0]); spirv_free(&t[1]); free(p); return VK_ERROR_INITIALIZATION_FAILED; }
    p->vs = strdup(t[0].text); p->fs = strdup(fs ? t[1].text : "#version 330\nvoid main() {\n}\n"); p->thing = calloc((size_t)(t[0].things + t[1].things) + 1, sizeof(SpirvThing)); p->where = calloc((size_t)(t[0].things + t[1].things) + 1, sizeof(int));
    if (!p->vs || !p->fs || !p->thing || !p->where) { spirv_free(&t[0]); spirv_free(&t[1]); free_pipeline(p); return VK_ERROR_OUT_OF_HOST_MEMORY; } int blocks = 0, units = 0;
    for (int s = 0; s < 2; s++) for (int k = 0; k < t[s].things; k++) { const SpirvThing* q = &t[s].thing[k]; int j = 0; while (j < p->things && strcmp(p->thing[j].name, q->name)) j++; if (j < p->things) continue; p->thing[p->things] = *q; p->where[p->things++] = q->kind ? units++ : blocks++; }
    spirv_free(&t[0]); spirv_free(&t[1]); if (units > sdgl_units() || blocks > 32) { say("a pipeline has too many textures or buffers", 0); free_pipeline(p); return VK_ERROR_FEATURE_NOT_PRESENT; } p->flat = strstr(p->fs, "flat in ") != 0;
    if (!(p->prog[0] = build(p, 0))) { free_pipeline(p); return VK_ERROR_INITIALIZATION_FAILED; } find_bases(p, 0);

    const VkPipelineVertexInputStateCreateInfo* v = c->pVertexInputState; for (int k = 0; k < SLOTS; k++) p->divisor[k] = 0;
    for (uint32_t k = 0; v && k < v->vertexBindingDescriptionCount; k++) { const VkVertexInputBindingDescription* b = &v->pVertexBindingDescriptions[k]; if (b->binding >= SLOTS) continue; p->stride[b->binding] = b->stride; p->divisor[b->binding] = b->inputRate == VK_VERTEX_INPUT_RATE_INSTANCE; }
    for (const VkBaseInStructure* q = v ? v->pNext : 0; q; q = q->pNext) if (q->sType == VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO) { const VkPipelineVertexInputDivisorStateCreateInfo* x = (const void*)q; for (uint32_t k = 0; k < x->vertexBindingDivisorCount; k++) if (x->pVertexBindingDivisors[k].binding < SLOTS) p->divisor[x->pVertexBindingDivisors[k].binding] = x->pVertexBindingDivisors[k].divisor; }
    for (uint32_t k = 0; v && k < v->vertexAttributeDescriptionCount && p->ats < SLOTS; k++) { const VkVertexInputAttributeDescription* a = &v->pVertexAttributeDescriptions[k]; Attrib* q = &p->at[p->ats]; if (a->location >= 16 || a->binding >= SLOTS || !vertex_format(a->format, q)) { say("a vertex format is not there", 0); free_pipeline(p); return VK_ERROR_FORMAT_NOT_SUPPORTED; } q->loc = (int)a->location; q->bind = (int)a->binding; q->off = a->offset; p->ats++; }
    p->d.mode = topology(c->pInputAssemblyState ? c->pInputAssemblyState->topology : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST); p->restart = c->pInputAssemblyState && c->pInputAssemblyState->primitiveRestartEnable;
    const VkPipelineRasterizationStateCreateInfo* r = c->pRasterizationState; p->line = 1; if (r) { p->poly = r->polygonMode == VK_POLYGON_MODE_LINE ? GL_LINE : r->polygonMode == VK_POLYGON_MODE_POINT ? GL_POINT : GL_FILL; p->d.cull_on = r->cullMode != 0; p->d.cull = cull(r->cullMode); p->d.front = front(r->frontFace); p->bias_on = (int)r->depthBiasEnable; p->bias[0] = r->depthBiasConstantFactor; p->bias[1] = r->depthBiasClamp; p->bias[2] = r->depthBiasSlopeFactor; p->line = r->lineWidth; }
    const VkPipelineDepthStencilStateCreateInfo* z = p->discard ? 0 : c->pDepthStencilState; p->d.func = GL_ALWAYS; if (z) { p->d.on = z->depthTestEnable; p->d.write = z->depthWriteEnable; p->d.func = compare(z->depthCompareOp); p->d.stencil = z->stencilTestEnable; p->d.sten[0] = z->front; p->d.sten[1] = z->back; if (z->depthBoundsTestEnable) ONCE("the depth bounds test is not there"); }
    const VkPipelineColorBlendStateCreateInfo* b = p->discard ? 0 : c->pColorBlendState; p->blend.colorWriteMask = b && b->attachmentCount ? 0 : 15; if (b) { if (b->attachmentCount) p->blend = b->pAttachments[0]; memcpy(p->blendc, b->blendConstants, 16); p->logic = (int)b->logicOpEnable; p->logicop = GL_CLEAR + (GLenum)b->logicOp; }
    if (c->pViewportState && !p->discard) { if (c->pViewportState->pViewports) p->view = c->pViewportState->pViewports[0]; if (c->pViewportState->pScissors) p->scissor = c->pViewportState->pScissors[0]; }
    for (uint32_t k = 0; c->pDynamicState && k < c->pDynamicState->dynamicStateCount; k++) switch ((int)c->pDynamicState->pDynamicStates[k]) { case VK_DYNAMIC_STATE_VIEWPORT: case VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT: p->dyn_view = 1; break; case VK_DYNAMIC_STATE_SCISSOR: case VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT: p->dyn_scissor = 1; break; case VK_DYNAMIC_STATE_LINE_WIDTH: p->dyn_line = 1; break; case VK_DYNAMIC_STATE_DEPTH_BIAS: p->dyn_bias = 1; break; case VK_DYNAMIC_STATE_BLEND_CONSTANTS: p->dyn_blend = 1; break;
        case VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK: p->dyn_mask = 1; break; case VK_DYNAMIC_STATE_STENCIL_WRITE_MASK: p->dyn_wmask = 1; break; case VK_DYNAMIC_STATE_STENCIL_REFERENCE: p->dyn_ref = 1; break; case VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE: p->dyn_stride = 1; break;
        case VK_DYNAMIC_STATE_CULL_MODE: p->dyn_ext |= 1; break; case VK_DYNAMIC_STATE_FRONT_FACE: p->dyn_ext |= 2; break; case VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY: p->dyn_ext |= 4; break; case VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE: p->dyn_ext |= 8; break; case VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE: p->dyn_ext |= 16; break; case VK_DYNAMIC_STATE_DEPTH_COMPARE_OP: p->dyn_ext |= 32; break; case VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE: p->dyn_ext |= 64; break; case VK_DYNAMIC_STATE_STENCIL_OP: p->dyn_ext |= 128; break; default: ONCE("a dynamic state is not there"); }
    *out = p; return VK_SUCCESS;
}
static void forget_state(void);
VKF VkResult vkCreateGraphicsPipelines(VkDevice d, VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo* c, const VkAllocationCallbacks* a, VkPipeline* out) { (void)d; (void)cache; (void)a; VkResult all = VK_SUCCESS; LOCK; for (uint32_t k = 0; k < n; k++) { Pipeline* p = 0; VkResult r = make_pipeline(&c[k], &p); if (r) all = r; out[k] = (VkPipeline)H(p); } forget_state(); UNLOCK; return all; }
VKF VkResult vkCreateComputePipelines(VkDevice d, VkPipelineCache cache, uint32_t n, const VkComputePipelineCreateInfo* c, const VkAllocationCallbacks* a, VkPipeline* out) { (void)d; (void)cache; (void)c; (void)a; for (uint32_t k = 0; k < n; k++) out[k] = 0; say("compute shaders are not there", 0); return VK_ERROR_FEATURE_NOT_PRESENT; }
VKF void vkDestroyPipeline(VkDevice d, VkPipeline h, const VkAllocationCallbacks* a) { (void)d; (void)a; LOCK; if (h) glUseProgram(0); free_pipeline(P(Pipeline, h)); forget_state(); UNLOCK; }

/* ---- command buffers ---------------------------------------------------------------------------------------- */
static void* record(VkCommandBuffer h, void (*run)(const void*), size_t n) {
    static __thread char lost[65536]; CommandBuffer* c = (CommandBuffer*)h; size_t all = (sizeof(Cmd) + n + 15) / 16 * 16;
    if (!c->room || c->room->used + all > c->room->room) { size_t r = all > 32768 ? all : 32768; Room* q = malloc(sizeof(Room) + r + 16); if (!q) { c->failed = 1; return n <= sizeof(lost) ? lost : 0; } q->next = c->room; q->used = 0; q->room = r; c->room = q; }
    Cmd* k = (Cmd*)(((uintptr_t)c->room->d + 15) / 16 * 16 + c->room->used); c->room->used += all; k->next = 0; k->run = run; *c->last = k; c->last = &k->next; return k->d;
}
#define REC(T, run, extra) T* c = record(cb, run, sizeof(T) + (extra)); if (!c) return
static void empty(CommandBuffer* c, int all) { while (c->room && (all || c->room->next)) { Room* r = c->room; c->room = r->next; free(r); } if (c->room) c->room->used = 0; c->first = 0; c->last = &c->first; c->failed = 0; }
VKF VkResult vkCreateCommandPool(VkDevice d, const VkCommandPoolCreateInfo* c, const VkAllocationCallbacks* a, VkCommandPool* out) { (void)d; (void)c; (void)a; CmdPool* p = NEW(CmdPool); *out = (VkCommandPool)H(p); return p ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY; }
VKF VkResult vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo* i, VkCommandBuffer* out) { (void)d; CmdPool* p = P(CmdPool, i->commandPool); for (uint32_t k = 0; k < i->commandBufferCount; k++) { CommandBuffer* c = NEW(CommandBuffer); out[k] = (VkCommandBuffer)c; if (!c) return VK_ERROR_OUT_OF_HOST_MEMORY; c->last = &c->first; c->pool = p; c->next = p->all; p->all = c; } return VK_SUCCESS; }
VKF void vkFreeCommandBuffers(VkDevice d, VkCommandPool h, uint32_t n, const VkCommandBuffer* list) { (void)d; CmdPool* p = P(CmdPool, h); for (uint32_t k = 0; k < n; k++) for (CommandBuffer** q = &p->all; list[k] && *q; q = &(*q)->next) if (*q == (CommandBuffer*)list[k]) { CommandBuffer* c = *q; *q = c->next; empty(c, 1); free(c); break; } }
VKF VkResult vkResetCommandPool(VkDevice d, VkCommandPool h, VkCommandPoolResetFlags f) { (void)d; for (CommandBuffer* c = P(CmdPool, h)->all; c; c = c->next) empty(c, (f & 1) != 0); return VK_SUCCESS; }
VKF void vkTrimCommandPool(VkDevice d, VkCommandPool h, VkCommandPoolTrimFlags f) { (void)d; (void)h; (void)f; }
VKF void vkDestroyCommandPool(VkDevice d, VkCommandPool h, const VkAllocationCallbacks* a) { (void)d; (void)a; CmdPool* p = P(CmdPool, h); if (!p) return; while (p->all) { CommandBuffer* c = p->all; p->all = c->next; empty(c, 1); free(c); } free(p); }
VKF VkResult vkBeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo* i) { (void)i; empty((CommandBuffer*)cb, 0); return VK_SUCCESS; }
VKF VkResult vkEndCommandBuffer(VkCommandBuffer cb) { return ((CommandBuffer*)cb)->failed ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; }
VKF VkResult vkResetCommandBuffer(VkCommandBuffer cb, VkCommandBufferResetFlags f) { empty((CommandBuffer*)cb, (f & 1) != 0); return VK_SUCCESS; }

/* ---- carrying out: state ----------------------------------------------------------------------------------------- */
typedef struct { Buffer* b; VkDeviceSize at; } Bound;
static struct {
    Pipeline* p; Bound v[SLOTS], index; GLenum itype; Set* set[SETS]; uint32_t dyn[SETS][16]; uint32_t vstride[SLOTS]; VkViewport view; VkRect2D scissor; float line, bias[3], blendc[4]; uint32_t mask[2], wmask[2], ref[2]; Dynamic d;
    int in_pass, w, h, sub; Pass* pass; Frame* frame; View* views[16]; VkClearValue clear[16]; int nclear; char cleared[16]; VkRect2D area; Form const* color; int no_color;
} x;
static int state_new = 1, arrays_new = 1; static GLuint prog_now; static Queries* occluding;
static void forget_state(void) { state_new = arrays_new = 1; prog_now = 0; memset(unit_now, 0, sizeof(unit_now)); }

/* Framebuffer objects, by their two views. */
static struct Fb { uint64_t color, depth; GLuint gl; uint64_t used; } fbs[48]; static uint64_t fb_clock;
static GLuint fbo_for(const View* c, const View* d) {
    uint64_t a = c ? c->serial : 0, b = d ? d->serial : 0; struct Fb* old = &fbs[0]; for (int k = 0; k < 48; k++) { if (fbs[k].gl && fbs[k].color == a && fbs[k].depth == b) { fbs[k].used = ++fb_clock; return fbs[k].gl; } if (fbs[k].used < old->used) old = &fbs[k]; }
    glBindFramebuffer(GL_FRAMEBUFFER, 0); if (old->gl) glDeleteFramebuffers(1, &old->gl); glGenFramebuffers(1, &old->gl); old->color = a; old->depth = b; old->used = ++fb_clock; glBindFramebuffer(GL_FRAMEBUFFER, old->gl);
    for (int k = 0; k < 2; k++) { const View* v = k ? d : c; if (!v) continue; int face; GLuint t = tex_of(v->i, v->layer, &face); glFramebufferTexture2D(GL_FRAMEBUFFER, k ? GL_DEPTH_ATTACHMENT : GL_COLOR_ATTACHMENT0, v->i->cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)face : GL_TEXTURE_2D, t, v->level); }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) ONCE("a framebuffer is not complete"); return old->gl;
}
static void clear_now(const VkRect2D* r, int what, uint32_t color, float depth, uint32_t stencil) {
    GLbitfield m = 0; glEnable(GL_SCISSOR_TEST); glScissor(r->offset.x, r->offset.y, (GLsizei)r->extent.width, (GLsizei)r->extent.height);
    if (what & 1) { glColorMask(1, 1, 1, 1); glClearColor((float)(color & 255) / 255.f, (float)(color >> 8 & 255) / 255.f, (float)(color >> 16 & 255) / 255.f, (float)(color >> 24) / 255.f); m |= GL_COLOR_BUFFER_BIT; }
    if (what & 2) { glDepthMask(1); glClearDepth(depth); m |= GL_DEPTH_BUFFER_BIT; } if (what & 4) { glStencilMaskSeparate(GL_FRONT_AND_BACK, 255); glClearStencil((GLint)stencil); m |= GL_STENCIL_BUFFER_BIT; } glClear(m); state_new = 1;
}
static void to_views(View* c, View* d) { x.color = c ? form(c->i->f) : 0; x.no_color = !c; View* any = c ? c : d; glBindFramebuffer(GL_FRAMEBUFFER, any ? fbo_for(c, d) : 0); x.w = any ? low(any->i->w, any->level) : 0; x.h = any ? low(any->i->h, any->level) : 0; state_new = 1; }
static void enter_sub(int k) {
    x.sub = k; const Subpass* s = &x.pass->s[k]; View *c = s->color >= 0 ? x.views[s->color & 15] : 0, *d = s->depth >= 0 ? x.views[s->depth & 15] : 0; to_views(c, d);
    if (c && !x.cleared[s->color & 15]) { x.cleared[s->color & 15] = 1; if (x.pass->a[s->color].load == VK_ATTACHMENT_LOAD_OP_CLEAR && s->color < x.nclear) clear_now(&x.area, 1, clear_color(x.color, &x.clear[s->color].color), 0, 0); }
    if (d && !x.cleared[s->depth & 15]) { x.cleared[s->depth & 15] = 1; int what = (x.pass->a[s->depth].load == VK_ATTACHMENT_LOAD_OP_CLEAR ? 2 : 0) | (x.pass->a[s->depth].sload == VK_ATTACHMENT_LOAD_OP_CLEAR ? 4 : 0); if (what && s->depth < x.nclear) clear_now(&x.area, what, 0, x.clear[s->depth].depthStencil.depth, x.clear[s->depth].depthStencil.stencil); }
}
static void leave_pass(void) { x.in_pass = 0; glBindFramebuffer(GL_FRAMEBUFFER, 0); }

/* ---- carrying out: drawing ------------------------------------------------------------------------------------------ */
static const Desc* desc(int set, int binding, int index, uint32_t* dyn) {
    if (set >= SETS || !x.set[set] || binding >= x.set[set]->l->bindings || index >= x.set[set]->l->b[binding].n) return 0; const SetLayout* l = x.set[set]->l; *dyn = 0;
    if (l->b[binding].type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || l->b[binding].type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) { int k = index; for (int b = 0; b < binding; b++) if (l->b[b].type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || l->b[b].type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) k += l->b[b].n; if (k < 16) *dyn = x.dyn[set][k]; }
    return &x.set[set]->d[l->b[binding].first + index];
}
static GLenum wrap(VkSamplerAddressMode m) { return m == VK_SAMPLER_ADDRESS_MODE_REPEAT ? GL_REPEAT : m == VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT ? GL_MIRRORED_REPEAT : m == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER ? GL_CLAMP_TO_BORDER : GL_CLAMP_TO_EDGE; }
static void set_sampler(GLuint g, const Sampler* s, const View* v) {
    const VkSamplerCreateInfo* i = &s->i; int mips = v->levels > 1, lin = i->minFilter == VK_FILTER_LINEAR, ml = i->mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR; int one = v->level > 0 || mips;      /* a view of a higher level: only levels tell OpenGL about it */
    glSamplerParameteri(g, GL_TEXTURE_MIN_FILTER, !one ? lin ? GL_LINEAR : GL_NEAREST : lin ? ml ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR_MIPMAP_NEAREST : ml ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_NEAREST); glSamplerParameteri(g, GL_TEXTURE_MAG_FILTER, i->magFilter == VK_FILTER_LINEAR ? GL_LINEAR : GL_NEAREST);
    glSamplerParameteri(g, GL_TEXTURE_WRAP_S, (GLint)wrap(i->addressModeU)); glSamplerParameteri(g, GL_TEXTURE_WRAP_T, (GLint)wrap(i->addressModeV)); glSamplerParameteri(g, GL_TEXTURE_WRAP_R, (GLint)wrap(i->addressModeW));
    float top = (float)(v->level + v->levels - 1), a = i->minLod + (float)v->level, b = i->maxLod + (float)v->level; if (a > top) a = top; if (b > top) b = top; glSamplerParameterf(g, GL_TEXTURE_MIN_LOD, a); glSamplerParameterf(g, GL_TEXTURE_MAX_LOD, b); glSamplerParameterf(g, GL_TEXTURE_LOD_BIAS, i->mipLodBias + (float)v->level);
    glSamplerParameteri(g, GL_TEXTURE_COMPARE_MODE, i->compareEnable ? GL_COMPARE_REF_TO_TEXTURE : GL_NONE); glSamplerParameteri(g, GL_TEXTURE_COMPARE_FUNC, (GLint)compare(i->compareOp)); int bc = i->borderColor; float one_ = bc >= VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE, c[4] = {one_, one_, one_, bc >= VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK}; glSamplerParameterfv(g, GL_TEXTURE_BORDER_COLOR, c);
}
static Sampler plain_sampler = {{.magFilter = VK_FILTER_NEAREST, .minFilter = VK_FILTER_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 1000}, ~0ull};
static void bind_things(const Pipeline* p) {
    for (int k = 0; k < p->things; k++) {
        const SpirvThing* t = &p->thing[k]; uint32_t dyn; if (t->push) { glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)p->where[k], push_buf, 0, PUSH); continue; } const Desc* d = desc(t->set, t->binding, t->index, &dyn);
        if (!t->kind) { if (d && d->b && d->b->m && d->n) { size_t at = d->at + dyn; if (at % 16) ONCE("a buffer is bound at a crooked place"); glBindBufferRange(GL_UNIFORM_BUFFER, (GLuint)p->where[k], d->b->gl, (GLintptr)at, (GLsizeiptr)d->n); } else glBindBufferBase(GL_UNIFORM_BUFFER, (GLuint)p->where[k], 0); continue; }
        int u = p->where[k]; uint32_t none; if (d && d->bv) { unit_now[u] = (struct Units){0, 0}; glActiveTexture(GL_TEXTURE0 + (GLenum)u); glBindSampler((GLuint)u, 0); glBindTexture(GL_TEXTURE_BUFFER, d->bv->gl); continue; }
        const Desc* e = desc(t->set2, t->binding2, t->index2, &none); const Sampler* s = e && e->s ? e->s : &plain_sampler; const View* v = d ? d->v : 0; if (!v) { ONCE("a texture is missing"); continue; }
        if (unit_now[u].sampler == s->serial && unit_now[u].view == v->serial) continue; unit_now[u] = (struct Units){s->serial, v->serial}; int face; GLuint g = tex_of(v->i, v->layer, &face);
        glActiveTexture(GL_TEXTURE0 + (GLenum)u); glBindTexture(v->type == VK_IMAGE_VIEW_TYPE_CUBE ? GL_TEXTURE_CUBE_MAP : v->type == VK_IMAGE_VIEW_TYPE_3D ? GL_TEXTURE_3D : GL_TEXTURE_2D, g); glBindSampler((GLuint)u, unit_sampler_[u]); set_sampler(unit_sampler_[u], s, v);
    }
}
static void able(GLenum what, int on) { if (on) glEnable(what); else glDisable(what); }
static int ready(void) {
    Pipeline* p = x.p; if (!p || !x.in_pass || p->discard) return 0; VkViewport v = p->dyn_view ? x.view : p->view; int turned = v.height < 0; if (turned) { v.y += v.height; v.height = -v.height; }
    if (!p->prog[turned]) { if (!(p->prog[turned] = build(p, turned))) return 0; find_bases(p, turned); prog_now = 0; } if (prog_now != p->prog[turned]) glUseProgram(prog_now = p->prog[turned]);
    if (state_new) {
        state_new = 0; Dynamic d = p->d; uint64_t e = p->dyn_ext; if (e & 1) { d.cull_on = x.d.cull_on; d.cull = x.d.cull; } if (e & 2) d.front = x.d.front; if (e & 4) d.mode = x.d.mode; if (e & 8) d.on = x.d.on; if (e & 16) d.write = x.d.write; if (e & 32) d.func = x.d.func; if (e & 64) d.stencil = x.d.stencil; if (e & 128) for (int k = 0; k < 2; k++) { d.sten[k].failOp = x.d.sten[k].failOp; d.sten[k].passOp = x.d.sten[k].passOp; d.sten[k].depthFailOp = x.d.sten[k].depthFailOp; d.sten[k].compareOp = x.d.sten[k].compareOp; }
        x.d.mode = d.mode; glViewport((GLint)__builtin_floorf(v.x + .5f), (GLint)__builtin_floorf(v.y + .5f), (GLsizei)(v.width + .5f), (GLsizei)(v.height + .5f)); glDepthRange(v.minDepth, v.maxDepth);
        VkRect2D r = p->dyn_scissor ? x.scissor : p->scissor; int ax = r.offset.x, ay = r.offset.y, bx = ax + (int)(r.extent.width > 65535 ? 65535 : r.extent.width), by = ay + (int)(r.extent.height > 65535 ? 65535 : r.extent.height); if (ax < x.area.offset.x) ax = x.area.offset.x; if (ay < x.area.offset.y) ay = x.area.offset.y; int cx = x.area.offset.x + (int)x.area.extent.width, cy = x.area.offset.y + (int)x.area.extent.height; if (bx > cx) bx = cx; if (by > cy) by = cy; if (bx < ax) bx = ax; if (by < ay) by = ay;
        able(GL_SCISSOR_TEST, ax > 0 || ay > 0 || bx < x.w || by < x.h); glScissor(ax, ay, bx - ax, by - ay); able(GL_DEPTH_TEST, d.on != 0); glDepthMask(d.on && d.write); glDepthFunc(d.func); able(GL_CULL_FACE, d.cull_on != 0); glCullFace(d.cull); glFrontFace(d.front ? d.front : GL_CW); glPolygonMode(GL_FRONT_AND_BACK, p->poly ? p->poly : GL_FILL); glLineWidth(p->dyn_line ? x.line : p->line);
        const float* o = p->dyn_bias ? x.bias : p->bias; able(GL_POLYGON_OFFSET_FILL, p->bias_on); glPolygonOffset(o[2], o[0]); const VkPipelineColorBlendAttachmentState* b = &p->blend; able(GL_BLEND, b->blendEnable != 0); if (b->blendEnable) { glBlendFuncSeparate(factor(b->srcColorBlendFactor), factor(b->dstColorBlendFactor), factor(b->srcAlphaBlendFactor), factor(b->dstAlphaBlendFactor)); glBlendEquationSeparate(equation(b->colorBlendOp), equation(b->alphaBlendOp)); const float* c = p->dyn_blend ? x.blendc : p->blendc; glBlendColor(c[0], c[1], c[2], c[3]); }
        VkColorComponentFlags m = x.no_color ? 0 : b->colorWriteMask; if (x.color) for (int k = x.color->n; k < 4; k++) m &= ~(1u << k); glColorMask(m & 1, m >> 1 & 1, m >> 2 & 1, m >> 3 & 1); able(GL_COLOR_LOGIC_OP, p->logic); if (p->logic) glLogicOp(p->logicop);
        able(GL_STENCIL_TEST, d.stencil != 0); if (d.stencil) for (int k = 0; k < 2; k++) { GLenum f = k ? GL_BACK : GL_FRONT; const VkStencilOpState* q = &d.sten[k]; glStencilFuncSeparate(f, compare(q->compareOp), (GLint)(p->dyn_ref ? x.ref[k] : q->reference), p->dyn_mask ? x.mask[k] : q->compareMask); glStencilOpSeparate(f, stencil_op(q->failOp), stencil_op(q->depthFailOp), stencil_op(q->passOp)); glStencilMaskSeparate(f, p->dyn_wmask ? x.wmask[k] : q->writeMask); }
        able(GL_PROGRAM_POINT_SIZE, 1); able(GL_PRIMITIVE_RESTART, p->restart); arrays_new = 1;
    }
    if (arrays_new) {
        arrays_new = 0; unsigned on = 0; for (int k = 0; k < p->ats; k++) { const Attrib* a = &p->at[k]; const Bound* b = &x.v[a->bind]; if (!b->b) { glDisableVertexAttribArray((GLuint)a->loc); continue; } on |= 1u << a->loc; uint32_t st = p->dyn_stride && x.vstride[a->bind] ? x.vstride[a->bind] : p->stride[a->bind]; glBindBuffer(GL_ARRAY_BUFFER, b->b->gl); const void* at = (const void*)(uintptr_t)(b->at + a->off); GLsizei step = (GLsizei)st; int bytes_ = a->size * (a->type == GL_FLOAT || a->type == GL_INT || a->type == GL_UNSIGNED_INT ? 4 : a->type == GL_BYTE || a->type == GL_UNSIGNED_BYTE ? 1 : 2); int div = (int)p->divisor[a->bind];
            if (!step) { step = bytes_; div = 0x7fffffff; }        /* every vertex the same */
            if (a->whole) glVertexAttribIPointer((GLuint)a->loc, a->size, a->type, step, at); else glVertexAttribPointer((GLuint)a->loc, a->size, a->type, a->one, step, at); glVertexAttribDivisor((GLuint)a->loc, (GLuint)div); glEnableVertexAttribArray((GLuint)a->loc); }
        for (int k = 0; k < 16; k++) if (!(on >> k & 1)) glDisableVertexAttribArray((GLuint)k); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, x.index.b ? x.index.b->gl : 0);
    }
    bind_things(p); return 1 + turned;
}
/* The number of a triangle's first vertex counts for "flat" in Vulkan, of its last in OpenGL. */
static void draw_flat(int n, GLenum type, size_t at, int base, int first, int k) {
    size_t size = type ? x.index.b->size : 0; const unsigned char* p = type ? bytes(x.index.b, 0, size) : 0; if (type && !p) return; int strip = x.d.mode == GL_TRIANGLE_STRIP, t = strip ? n - 2 : n / 3; if (t <= 0) return; uint32_t* o = malloc((size_t)t * 12); if (!o) return;
#define AT(i) (!type ? (uint32_t)at + (uint32_t)(i) : type == GL_UNSIGNED_SHORT ? at + (size_t)(i) * 2 + 2 <= size ? *(const uint16_t*)(p + at + (size_t)(i) * 2) : 0 : at + (size_t)(i) * 4 + 4 <= size ? *(const uint32_t*)(p + at + (size_t)(i) * 4) : 0)
    for (int i = 0; i < t; i++) { int a = strip ? i : i * 3, odd = strip && i & 1; o[i * 3] = AT(a + 1 + odd); o[i * 3 + 1] = AT(a + 2 - odd); o[i * 3 + 2] = AT(a); }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0); sdgl_draw(GL_TRIANGLES, t * 3, GL_UNSIGNED_INT, (size_t)o, type ? base : 0, first, k); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, x.index.b ? x.index.b->gl : 0); free(o);
}
static void draw(uint32_t n, uint32_t k, int64_t first, int32_t base, uint32_t from, int indexed, int number) {
    int r = n && k ? ready() : 0; if (!r || (indexed && !x.index.b)) return; const GLint* l = x.p->base[r - 1]; if (l[0] >= 0) glUniform1i(l[0], indexed ? base : (GLint)first); if (l[1] >= 0) glUniform1i(l[1], (GLint)from); if (l[2] >= 0) glUniform1i(l[2], number);
    GLenum type = indexed ? x.itype : 0; size_t at = indexed ? x.index.at + (size_t)first * (type == GL_UNSIGNED_SHORT ? 2 : 4) : (size_t)first; if (indexed && x.p->restart) glPrimitiveRestartIndex(type == GL_UNSIGNED_SHORT ? 0xffff : 0xffffffffu);
    if (occluding) {} if (x.p->flat && !x.p->restart && (x.d.mode == GL_TRIANGLES || x.d.mode == GL_TRIANGLE_STRIP)) draw_flat((int)n, type, at, base, (int)from, (int)k); else sdgl_draw(x.d.mode, (int)n, type, at, base, (int)from, (int)k);
}
typedef struct { uint32_t n, k; int64_t first; int32_t base; uint32_t from; int indexed; } CDraw;
static void r_draw(const void* p) { const CDraw* c = p; draw(c->n, c->k, c->first, c->base, c->from, c->indexed, 0); }
VKF void vkCmdDraw(VkCommandBuffer cb, uint32_t n, uint32_t k, uint32_t first, uint32_t from) { REC(CDraw, r_draw, 0); *c = (CDraw){n, k, first, 0, from, 0}; }
VKF void vkCmdDrawIndexed(VkCommandBuffer cb, uint32_t n, uint32_t k, uint32_t first, int32_t base, uint32_t from) { REC(CDraw, r_draw, 0); *c = (CDraw){n, k, first, base, from, 1}; }
typedef struct { Buffer *b, *many; VkDeviceSize at, many_at; uint32_t n, step; int indexed; } CIndirect;
static void r_indirect(const void* p) {
    const CIndirect* c = p; uint32_t n = c->n; if (c->many) { uint32_t m = 0; const void* q = bytes(c->many, c->many_at, 4); if (q) memcpy(&m, q, 4); if (m < n) n = m; }
    for (uint32_t i = 0; i < n; i++) { const unsigned char* q = bytes(c->b, c->at + (size_t)i * c->step, c->indexed ? 20 : 16); if (!q) return; if (c->indexed) { VkDrawIndexedIndirectCommand d; memcpy(&d, q, sizeof(d)); draw(d.indexCount, d.instanceCount, d.firstIndex, d.vertexOffset, d.firstInstance, 1, (int)i); } else { VkDrawIndirectCommand d; memcpy(&d, q, sizeof(d)); draw(d.vertexCount, d.instanceCount, d.firstVertex, 0, d.firstInstance, 0, (int)i); } }
}
VKF void vkCmdDrawIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, uint32_t n, uint32_t step) { REC(CIndirect, r_indirect, 0); *c = (CIndirect){P(Buffer, b), 0, at, 0, n, step, 0}; }
VKF void vkCmdDrawIndexedIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, uint32_t n, uint32_t step) { REC(CIndirect, r_indirect, 0); *c = (CIndirect){P(Buffer, b), 0, at, 0, n, step, 1}; }
VKF void vkCmdDrawIndirectCount(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, VkBuffer m, VkDeviceSize mat, uint32_t n, uint32_t step) { REC(CIndirect, r_indirect, 0); *c = (CIndirect){P(Buffer, b), P(Buffer, m), at, mat, n, step, 0}; }
VKF void vkCmdDrawIndexedIndirectCount(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, VkBuffer m, VkDeviceSize mat, uint32_t n, uint32_t step) { REC(CIndirect, r_indirect, 0); *c = (CIndirect){P(Buffer, b), P(Buffer, m), at, mat, n, step, 1}; }

/* ---- commands: state ---------------------------------------------------------------------------------------------------- */
static void r_pipeline(const void* p) { Pipeline* q = *(Pipeline* const*)p; if (q != x.p) { x.p = q; state_new = arrays_new = 1; } }
VKF void vkCmdBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint b, VkPipeline h) { if (b != VK_PIPELINE_BIND_POINT_GRAPHICS) return; REC(Pipeline*, r_pipeline, 0); *c = P(Pipeline, h); }
typedef struct { int first, n, dyns; Set* s[SETS]; uint32_t dyn[32]; } CSets;
static void r_sets(const void* p) { const CSets* c = p; int at = 0; for (int k = 0; k < c->n; k++) { Set* s = c->s[k]; int to = c->first + k; if (to >= SETS) break; x.set[to] = s; int m = 0; for (int b = 0; s && b < s->l->bindings; b++) if (s->l->b[b].type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC || s->l->b[b].type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC) for (int j = 0; j < s->l->b[b].n; j++) { if (m < 16 && at < c->dyns) x.dyn[to][m] = c->dyn[at]; m++; at++; } } }
VKF void vkCmdBindDescriptorSets(VkCommandBuffer cb, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t first, uint32_t n, const VkDescriptorSet* s, uint32_t m, const uint32_t* dyn) { (void)l; if (b != VK_PIPELINE_BIND_POINT_GRAPHICS) return; REC(CSets, r_sets, 0); c->first = (int)first; c->n = (int)(n < SETS ? n : SETS); c->dyns = (int)(m < 32 ? m : 32); for (int k = 0; k < c->n; k++) c->s[k] = P(Set, s[k]); for (int k = 0; k < c->dyns; k++) c->dyn[k] = dyn[k]; }
typedef struct { int first, n, strides; Bound b[SLOTS]; uint32_t st[SLOTS]; } CVertex;
static void r_vertex(const void* p) { const CVertex* c = p; for (int k = 0; k < c->n; k++) { x.v[c->first + k] = c->b[k]; x.vstride[c->first + k] = c->strides ? c->st[k] : 0; } arrays_new = 1; }
static void bind_vertex(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* at, const VkDeviceSize* st) { if (first + n > SLOTS) return; REC(CVertex, r_vertex, 0); c->first = (int)first; c->n = (int)n; c->strides = st != 0; for (uint32_t k = 0; k < n; k++) { c->b[k] = (Bound){P(Buffer, b[k]), at[k]}; if (st) c->st[k] = (uint32_t)st[k]; } }
VKF void vkCmdBindVertexBuffers(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* at) { bind_vertex(cb, first, n, b, at, 0); }
VKF void vkCmdBindVertexBuffers2(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkBuffer* b, const VkDeviceSize* at, const VkDeviceSize* sizes, const VkDeviceSize* st) { (void)sizes; bind_vertex(cb, first, n, b, at, st); }
typedef struct { Bound b; GLenum t; } CIndex;
static void r_index(const void* p) { const CIndex* c = p; x.index = c->b; x.itype = c->t; arrays_new = 1; }
VKF void vkCmdBindIndexBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, VkIndexType t) { REC(CIndex, r_index, 0); *c = (CIndex){{P(Buffer, b), at}, t == VK_INDEX_TYPE_UINT16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT}; }
typedef struct { uint32_t at, n; unsigned char d[]; } CPush;
static void r_push(const void* p) { const CPush* c = p; memcpy(push_mem + c->at, c->d, c->n); }
VKF void vkCmdPushConstants(VkCommandBuffer cb, VkPipelineLayout l, VkShaderStageFlags s, uint32_t at, uint32_t n, const void* d) { (void)l; (void)s; if (at + n > PUSH) return; REC(CPush, r_push, n); c->at = at; c->n = n; memcpy(c->d, d, n); }
static void r_view(const void* p) { x.view = *(const VkViewport*)p; state_new = 1; }
VKF void vkCmdSetViewport(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkViewport* v) { if (first || !n) return; REC(VkViewport, r_view, 0); *c = *v; }
VKF void vkCmdSetViewportWithCount(VkCommandBuffer cb, uint32_t n, const VkViewport* v) { vkCmdSetViewport(cb, 0, n, v); }
static void r_scissor(const void* p) { x.scissor = *(const VkRect2D*)p; state_new = 1; }
VKF void vkCmdSetScissor(VkCommandBuffer cb, uint32_t first, uint32_t n, const VkRect2D* r) { if (first || !n) return; REC(VkRect2D, r_scissor, 0); *c = *r; }
VKF void vkCmdSetScissorWithCount(VkCommandBuffer cb, uint32_t n, const VkRect2D* r) { vkCmdSetScissor(cb, 0, n, r); }
typedef struct { int what; uint32_t a, b, c, d, e; float f[4]; } CSet;
static void r_set(const void* p) {
    const CSet* c = p; state_new = 1; switch (c->what) { case 0: x.line = c->f[0]; break; case 1: memcpy(x.bias, c->f, 12); break; case 2: memcpy(x.blendc, c->f, 16); break; case 3: case 4: case 5: { uint32_t* t = c->what == 3 ? x.mask : c->what == 4 ? x.wmask : x.ref; for (int k = 0; k < 2; k++) if (c->a >> k & 1) t[k] = c->b; break; }
    case 6: x.d.cull_on = c->a != 0; x.d.cull = cull(c->a); break; case 7: x.d.front = front((VkFrontFace)c->a); break; case 8: x.d.mode = topology((VkPrimitiveTopology)c->a); break; case 9: x.d.on = c->a; break; case 10: x.d.write = c->a; break; case 11: x.d.func = compare((VkCompareOp)c->a); break; case 12: x.d.stencil = c->a; break;
    case 13: for (int k = 0; k < 2; k++) if (c->a >> k & 1) { x.d.sten[k].failOp = (VkStencilOp)c->b; x.d.sten[k].passOp = (VkStencilOp)c->c; x.d.sten[k].depthFailOp = (VkStencilOp)c->d; x.d.sten[k].compareOp = (VkCompareOp)c->e; } break; }
}
#define SET(...) REC(CSet, r_set, 0); *c = (CSet){__VA_ARGS__}
VKF void vkCmdSetLineWidth(VkCommandBuffer cb, float w) { SET(0, .f = {w}); } VKF void vkCmdSetDepthBias(VkCommandBuffer cb, float a, float b, float s) { SET(1, .f = {a, b, s}); } VKF void vkCmdSetBlendConstants(VkCommandBuffer cb, const float f[4]) { SET(2, .f = {f[0], f[1], f[2], f[3]}); } VKF void vkCmdSetDepthBounds(VkCommandBuffer cb, float a, float b) { (void)cb; (void)a; (void)b; }
VKF void vkCmdSetStencilCompareMask(VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t m) { SET(3, f, m); } VKF void vkCmdSetStencilWriteMask(VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t m) { SET(4, f, m); } VKF void vkCmdSetStencilReference(VkCommandBuffer cb, VkStencilFaceFlags f, uint32_t m) { SET(5, f, m); }
VKF void vkCmdSetCullMode(VkCommandBuffer cb, VkCullModeFlags m) { SET(6, m); } VKF void vkCmdSetFrontFace(VkCommandBuffer cb, VkFrontFace f) { SET(7, f); } VKF void vkCmdSetPrimitiveTopology(VkCommandBuffer cb, VkPrimitiveTopology t) { SET(8, t); } VKF void vkCmdSetDepthTestEnable(VkCommandBuffer cb, VkBool32 b) { SET(9, b); } VKF void vkCmdSetDepthWriteEnable(VkCommandBuffer cb, VkBool32 b) { SET(10, b); } VKF void vkCmdSetDepthCompareOp(VkCommandBuffer cb, VkCompareOp o) { SET(11, o); } VKF void vkCmdSetStencilTestEnable(VkCommandBuffer cb, VkBool32 b) { SET(12, b); } VKF void vkCmdSetStencilOp(VkCommandBuffer cb, VkStencilFaceFlags f, VkStencilOp a, VkStencilOp b, VkStencilOp z, VkCompareOp o) { SET(13, f, a, b, z, o); } VKF void vkCmdSetDepthBoundsTestEnable(VkCommandBuffer cb, VkBool32 b) { (void)cb; (void)b; }

/* ---- commands: passes ---------------------------------------------------------------------------------------------------- */
typedef struct { Pass* p; Frame* f; VkRect2D area; int n, views; VkClearValue c[16]; View* v[16]; } CBegin;
static void r_begin(const void* p) { const CBegin* c = p; x.pass = c->p; x.frame = c->f; x.area = c->area; x.nclear = c->n; memcpy(x.clear, c->c, sizeof(x.clear)); memset(x.cleared, 0, sizeof(x.cleared)); for (int k = 0; k < 16; k++) x.views[k] = c->views > k ? c->v[k] : k < c->f->n ? c->f->v[k] : 0; x.in_pass = 1; enter_sub(0); }
VKF void vkCmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo* i, VkSubpassContents s) {
    (void)s; REC(CBegin, r_begin, 0); memset(c, 0, sizeof(*c)); c->p = P(Pass, i->renderPass); c->f = P(Frame, i->framebuffer); c->area = i->renderArea; c->n = (int)(i->clearValueCount < 16 ? i->clearValueCount : 16); if (c->n) memcpy(c->c, i->pClearValues, (size_t)c->n * sizeof(VkClearValue));
    for (const VkBaseInStructure* q = i->pNext; q; q = q->pNext) if (q->sType == VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) { const VkRenderPassAttachmentBeginInfo* a = (const void*)q; c->views = (int)(a->attachmentCount < 16 ? a->attachmentCount : 16); for (int k = 0; k < c->views; k++) c->v[k] = P(View, a->pAttachments[k]); }
}
VKF void vkCmdBeginRenderPass2(VkCommandBuffer cb, const VkRenderPassBeginInfo* i, const VkSubpassBeginInfo* s) { (void)s; vkCmdBeginRenderPass(cb, i, VK_SUBPASS_CONTENTS_INLINE); }
static void r_next(const void* p) { (void)p; if (x.pass && x.sub + 1 < x.pass->subs) enter_sub(x.sub + 1); }
VKF void vkCmdNextSubpass(VkCommandBuffer cb, VkSubpassContents s) { (void)s; (void)record(cb, r_next, 0); }
VKF void vkCmdNextSubpass2(VkCommandBuffer cb, const VkSubpassBeginInfo* a, const VkSubpassEndInfo* b) { (void)a; (void)b; (void)record(cb, r_next, 0); }
static void r_end(const void* p) { (void)p; if (x.in_pass) leave_pass(); }
VKF void vkCmdEndRenderPass(VkCommandBuffer cb) { (void)record(cb, r_end, 0); }
VKF void vkCmdEndRenderPass2(VkCommandBuffer cb, const VkSubpassEndInfo* e) { (void)e; (void)record(cb, r_end, 0); }
typedef struct { View *c, *d; VkRect2D area; int what; VkClearValue cc, dc; } CRender;
static void r_render(const void* p) { const CRender* c = p; x.pass = 0; x.in_pass = 1; x.area = c->area; to_views(c->c, c->d); if (c->what & 1) clear_now(&x.area, 1, clear_color(x.color, &c->cc.color), 0, 0); if (c->what & 6) clear_now(&x.area, c->what & 6, 0, c->dc.depthStencil.depth, c->dc.depthStencil.stencil); }
VKF void vkCmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo* i) {
    REC(CRender, r_render, 0); memset(c, 0, sizeof(*c)); c->area = i->renderArea; const VkRenderingAttachmentInfo *a = i->colorAttachmentCount ? i->pColorAttachments : 0, *d = i->pDepthAttachment && i->pDepthAttachment->imageView ? i->pDepthAttachment : 0, *s = i->pStencilAttachment && i->pStencilAttachment->imageView ? i->pStencilAttachment : 0; if (i->colorAttachmentCount > 1) ONCE("only the first colour attachment is drawn to");
    int first = !(i->flags & VK_RENDERING_RESUMING_BIT); if (a) { c->c = P(View, a->imageView); c->cc = a->clearValue; if (c->c && first && a->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) c->what |= 1; } if (d) { c->d = P(View, d->imageView); c->dc.depthStencil.depth = d->clearValue.depthStencil.depth; if (first && d->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) c->what |= 2; } if (s) { if (!d) c->d = P(View, s->imageView); c->dc.depthStencil.stencil = s->clearValue.depthStencil.stencil; if (first && s->loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) c->what |= 4; }
}
VKF void vkCmdEndRendering(VkCommandBuffer cb) { (void)record(cb, r_end, 0); }
typedef struct { int n, m; VkClearAttachment a[8]; VkClearRect r[]; } CClearA;
static void r_clear_a(const void* p) { const CClearA* c = p; if (!x.in_pass) return; for (int k = 0; k < c->n; k++) for (int j = 0; j < c->m; j++) { const VkClearAttachment* a = &c->a[k]; if (a->aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) { if (x.color && !a->colorAttachment) clear_now(&c->r[j].rect, 1, clear_color(x.color, &a->clearValue.color), 0, 0); } else clear_now(&c->r[j].rect, (a->aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT ? 2 : 0) | (a->aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT ? 4 : 0), 0, a->clearValue.depthStencil.depth, a->clearValue.depthStencil.stencil); } }
VKF void vkCmdClearAttachments(VkCommandBuffer cb, uint32_t n, const VkClearAttachment* a, uint32_t m, const VkClearRect* r) { REC(CClearA, r_clear_a, m * sizeof(VkClearRect)); c->n = (int)(n < 8 ? n : 8); c->m = (int)m; memcpy(c->a, a, (size_t)c->n * sizeof(*a)); memcpy(c->r, r, m * sizeof(*r)); }

/* ---- commands: copies ------------------------------------------------------------------------------------------------------ */
typedef struct { Buffer *a, *b; int n; VkBufferCopy r[]; } CCopy;
static void r_copy(const void* p) { const CCopy* c = p; for (int k = 0; k < c->n; k++) { const VkBufferCopy* r = &c->r[k]; if (!bytes(c->b, r->dstOffset, r->size) || !bytes(c->a, r->srcOffset, r->size)) continue; memmove(bytes(c->b, r->dstOffset, r->size), bytes(c->a, r->srcOffset, r->size), (size_t)r->size); sdgl_buffer_wrote(c->b->gl, (size_t)r->dstOffset, (size_t)r->size); } }
VKF void vkCmdCopyBuffer(VkCommandBuffer cb, VkBuffer a, VkBuffer b, uint32_t n, const VkBufferCopy* r) { REC(CCopy, r_copy, n * sizeof(*r)); c->a = P(Buffer, a); c->b = P(Buffer, b); c->n = (int)n; memcpy(c->r, r, n * sizeof(*r)); }
typedef struct { Buffer* b; VkDeviceSize at, n; uint32_t v; int fill; unsigned char d[]; } CFill;
static void r_fill(const void* p) { const CFill* c = p; size_t n = (size_t)(c->n == VK_WHOLE_SIZE ? c->b->size - c->at : c->n); unsigned char* o = bytes(c->b, c->at, n); if (!o) return; if (!c->fill) memcpy(o, c->d, n); else { n /= 4; for (size_t k = 0; k < n; k++) memcpy(o + k * 4, &c->v, 4); } sdgl_buffer_wrote(c->b->gl, (size_t)c->at, (size_t)(c->n == VK_WHOLE_SIZE ? c->b->size - c->at : c->n)); }
VKF void vkCmdUpdateBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, VkDeviceSize n, const void* d) { REC(CFill, r_fill, (size_t)n); c->b = P(Buffer, b); c->at = at; c->n = n; c->fill = 0; memcpy(c->d, d, (size_t)n); }
VKF void vkCmdFillBuffer(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at, VkDeviceSize n, uint32_t v) { REC(CFill, r_fill, 0); c->b = P(Buffer, b); c->at = at; c->n = n; c->v = v; c->fill = 1; }
static uint32_t* pixels(const Image* i, int layer, int level, int change, int y, int h) { int face; GLuint t = tex_of(i, layer, &face); return sdgl_texels(t, face, level, change, y, h); }
typedef struct { Buffer* b; Image* i; int in, n; VkBufferImageCopy r[]; } CImage;
static void r_image(const void* p) {
    const CImage* c = p; const Form* f = form(c->i->f);
    for (int k = 0; k < c->n; k++) { const VkBufferImageCopy* r = &c->r[k]; int l = (int)r->imageSubresource.mipLevel, W = low(c->i->w, l), H = low(c->i->h, l), w = (int)r->imageExtent.width, h = (int)r->imageExtent.height; size_t row = (size_t)(r->bufferRowLength ? r->bufferRowLength : (uint32_t)w) * (size_t)f->bytes, slice = row * (size_t)(r->bufferImageHeight ? r->bufferImageHeight : (uint32_t)h); size_t planes = c->i->dim == 3 ? r->imageExtent.depth : r->imageSubresource.layerCount; if (!planes || !h) continue; unsigned char* q = bytes(c->b, r->bufferOffset, slice * (planes - 1) + row * (size_t)(h - 1) + (size_t)w * (size_t)f->bytes); if (!q) { ONCE("a copy leaves its buffer"); continue; }
        if (r->imageSubresource.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) { ONCE("the stencil cannot be copied"); continue; } int layers = c->i->dim == 3 ? (int)r->imageExtent.depth : (int)r->imageSubresource.layerCount; if (r->imageOffset.x < 0 || r->imageOffset.y < 0 || r->imageOffset.x + w > W || r->imageOffset.y + h > H) continue;
        for (int z = 0; z < layers; z++) { int d3 = c->i->dim == 3; uint32_t* t = pixels(c->i, d3 ? 0 : (int)r->imageSubresource.baseArrayLayer + z, l, c->in, r->imageOffset.y, h); if (!t) continue; if (d3) t += (size_t)(r->imageOffset.z + z) * (size_t)W * (size_t)H; for (int y = 0; y < h; y++) { unsigned char* b = q + (size_t)z * slice + (size_t)y * row; uint32_t* o = t + (size_t)(r->imageOffset.y + y) * (size_t)W + r->imageOffset.x; if (c->in) row_in(f, b, o, w); else row_out(f, o, b, w); } } }
    if (!c->in) sdgl_buffer_changed(c->b->gl);
}
static void image_copy(VkCommandBuffer cb, Buffer* b, Image* i, int in, uint32_t n, const VkBufferImageCopy* r) { REC(CImage, r_image, n * sizeof(*r)); c->b = b; c->i = i; c->in = in; c->n = (int)n; memcpy(c->r, r, n * sizeof(*r)); }
VKF void vkCmdCopyBufferToImage(VkCommandBuffer cb, VkBuffer b, VkImage i, VkImageLayout l, uint32_t n, const VkBufferImageCopy* r) { (void)l; image_copy(cb, P(Buffer, b), P(Image, i), 1, n, r); }
VKF void vkCmdCopyImageToBuffer(VkCommandBuffer cb, VkImage i, VkImageLayout l, VkBuffer b, uint32_t n, const VkBufferImageCopy* r) { (void)l; image_copy(cb, P(Buffer, b), P(Image, i), 0, n, r); }
/* A picture of a texture in what is bound, by OpenGL's oldest means: the card can do that. */
static void quad(const Image* i, int layer, int level, int w, int h, float x0, float y0, float x1, float y1, float s0, float t0, float s1, float t1, int linear) {
    View v = {(Image*)i, VK_IMAGE_VIEW_TYPE_2D, level, 1, layer, 1, 0}; Sampler s = plain_sampler; if (linear) s.i.minFilter = s.i.magFilter = VK_FILTER_LINEAR; int face, W = low(i->w, level), H_ = low(i->h, level); GLuint g = tex_of(i, layer, &face); glUseProgram(0); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND); glDisable(GL_STENCIL_TEST); glDisable(GL_COLOR_LOGIC_OP); glDisable(GL_SCISSOR_TEST); glDisable(GL_ALPHA_TEST); glDisable(GL_FOG); glDisable(GL_LIGHTING); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); glColorMask(1, 1, 1, 1); glDepthMask(0);
    for (int u = sdgl_units() - 1; u >= 0; u--) { glActiveTexture(GL_TEXTURE0 + (GLenum)u); if (u) glDisable(GL_TEXTURE_2D); } glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, g); glBindSampler(0, unit_sampler_[0]); set_sampler(unit_sampler_[0], &s, &v); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, w, 0, h, -1, 1); glMatrixMode(GL_MODELVIEW); glLoadIdentity(); glViewport(0, 0, w, h); glDepthRange(0, 1); glColor4f(1, 1, 1, 1);
    s0 /= (float)W; s1 /= (float)W; t0 /= (float)H_; t1 /= (float)H_; glBegin(GL_QUADS); glTexCoord2f(s0, t0); glVertex2f(x0, y0); glTexCoord2f(s1, t0); glVertex2f(x1, y0); glTexCoord2f(s1, t1); glVertex2f(x1, y1); glTexCoord2f(s0, t1); glVertex2f(x0, y1); glEnd(); glDisable(GL_TEXTURE_2D); forget_state();
}
static struct Target { uint64_t image; int layer, level; uint64_t serial; } targets[16]; static int next_target;
static View target_view(const Image* i, int layer, int level) { for (int k = 0; k < 16; k++) if (targets[k].image == i->serial && targets[k].layer == layer && targets[k].level == level) return (View){(Image*)i, VK_IMAGE_VIEW_TYPE_2D, level, 1, layer, 1, targets[k].serial}; struct Target* t = &targets[next_target++ & 15]; *t = (struct Target){i->serial, layer, level, ++serials}; return (View){(Image*)i, VK_IMAGE_VIEW_TYPE_2D, level, 1, layer, 1, t->serial}; }
typedef struct { Image *a, *b; int n, linear; VkImageBlit r[]; } CBlit;
static void r_blit(const void* p) {
    const CBlit* c = p; int fa = form(c->a->f)->depth, fb = form(c->b->f)->depth;
    for (int k = 0; k < c->n; k++) { const VkImageBlit* r = &c->r[k]; int la = (int)r->srcSubresource.mipLevel, lb = (int)r->dstSubresource.mipLevel, W = low(c->b->w, lb), H_ = low(c->b->h, lb), aw = low(c->a->w, la), ah = low(c->a->h, la);
        for (uint32_t z = 0; z < r->dstSubresource.layerCount; z++) { int sa = (int)(r->srcSubresource.baseArrayLayer + z), sb = (int)(r->dstSubresource.baseArrayLayer + z); const VkOffset3D *s = r->srcOffsets, *d = r->dstOffsets;
            if (!fa && !fb && !c->a->cube && c->a->dim == 2 && (c->a != c->b || la != lb) && form(c->a->f)->n == 4 && form(c->b->f)->n == 4) { View v = target_view(c->b, sb, lb); glBindFramebuffer(GL_FRAMEBUFFER, fbo_for(&v, 0)); quad(c->a, sa, la, W, H_, (float)d[0].x, (float)d[0].y, (float)d[1].x, (float)d[1].y, (float)s[0].x, (float)s[0].y, (float)s[1].x, (float)s[1].y, c->linear); glBindFramebuffer(GL_FRAMEBUFFER, 0); continue; }
            int x0 = d[0].x < d[1].x ? d[0].x : d[1].x, x1 = d[0].x + d[1].x - x0, y0 = d[0].y < d[1].y ? d[0].y : d[1].y, y1 = d[0].y + d[1].y - y0; const uint32_t* in = pixels(c->a, sa, la, 0, 0, 0); uint32_t* out = pixels(c->b, sb, lb, 1, y0 < 0 ? 0 : y0, (y1 > H_ ? H_ : y1) - (y0 < 0 ? 0 : y0)); if (!in || !out) continue;
            for (int y = y0 < 0 ? 0 : y0; y < y1 && y < H_; y++) for (int q = x0 < 0 ? 0 : x0; q < x1 && q < W; q++) { int u = (int)__builtin_floorf(((float)q + .5f - (float)d[0].x) * (float)(s[1].x - s[0].x) / (float)(d[1].x - d[0].x) + (float)s[0].x), v = (int)__builtin_floorf(((float)y + .5f - (float)d[0].y) * (float)(s[1].y - s[0].y) / (float)(d[1].y - d[0].y) + (float)s[0].y); u = u < 0 ? 0 : u >= aw ? aw - 1 : u; v = v < 0 ? 0 : v >= ah ? ah - 1 : v; out[(size_t)y * (size_t)W + (size_t)q] = in[(size_t)v * (size_t)aw + (size_t)u]; } } }
}
VKF void vkCmdBlitImage(VkCommandBuffer cb, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageBlit* r, VkFilter f) { (void)la; (void)lb; REC(CBlit, r_blit, n * sizeof(*r)); c->a = P(Image, a); c->b = P(Image, b); c->n = (int)n; c->linear = f == VK_FILTER_LINEAR; memcpy(c->r, r, n * sizeof(*r)); }
typedef struct { Image *a, *b; int n; VkImageCopy r[]; } CImages;
static void r_images(const void* p) {
    const CImages* c = p; const Form *fa = form(c->a->f), *fb = form(c->b->f); if (fa->bytes != fb->bytes || !fa->depth != !fb->depth) { ONCE("a copy between unlike formats is not there"); return; }
    for (int k = 0; k < c->n; k++) { const VkImageCopy* r = &c->r[k]; int la = (int)r->srcSubresource.mipLevel, lb = (int)r->dstSubresource.mipLevel, aw = low(c->a->w, la), ah = low(c->a->h, la), bw = low(c->b->w, lb), bh = low(c->b->h, lb), w = (int)r->extent.width, h = (int)r->extent.height, layers = c->a->dim == 3 || c->b->dim == 3 ? (int)r->extent.depth : (int)r->srcSubresource.layerCount;
        if (r->srcOffset.x + w > aw || r->srcOffset.y + h > ah || r->dstOffset.x + w > bw || r->dstOffset.y + h > bh) continue; int same = c->a->f == c->b->f || (fa->bgr == fb->bgr && fa->srgb == fb->srgb && fa->real == fb->real && fa->n == fb->n);
        for (int z = 0; z < layers; z++) {
            int sa = (int)r->srcSubresource.baseArrayLayer + (c->a->dim == 3 ? 0 : z), sb = (int)r->dstSubresource.baseArrayLayer + (c->b->dim == 3 ? 0 : z);
            if (same && !fa->depth && fa->n == 4 && !c->a->cube && c->a->dim == 2 && c->b->dim == 2 && (c->a != c->b || la != lb)) { View v = target_view(c->b, sb, lb); glBindFramebuffer(GL_FRAMEBUFFER, fbo_for(&v, 0)); float X = (float)r->dstOffset.x, Y = (float)r->dstOffset.y, S = (float)r->srcOffset.x, T = (float)r->srcOffset.y; quad(c->a, sa, la, bw, bh, X, Y, X + (float)w, Y + (float)h, S, T, S + (float)w, T + (float)h, 0); glBindFramebuffer(GL_FRAMEBUFFER, 0); continue; }
            const uint32_t* in = pixels(c->a, sa, la, 0, 0, 0); uint32_t* out = pixels(c->b, sb, lb, 1, r->dstOffset.y, h); if (!in || !out) continue; if (c->a->dim == 3) in += (size_t)(r->srcOffset.z + z) * (size_t)aw * (size_t)ah; if (c->b->dim == 3) out += (size_t)(r->dstOffset.z + z) * (size_t)bw * (size_t)bh;
            for (int y = 0; y < h; y++) { const uint32_t* i = in + (size_t)(r->srcOffset.y + y) * (size_t)aw + r->srcOffset.x; uint32_t* o = out + (size_t)(r->dstOffset.y + y) * (size_t)bw + r->dstOffset.x; if (same) memmove(o, i, (size_t)w * 4); else { uint32_t t[2048]; for (int q = 0; q < w; q += 512) { int m = w - q < 512 ? w - q : 512; row_out(fa, i + q, (unsigned char*)t, m); row_in(fb, (const unsigned char*)t, o + q, m); } } } } }
}
VKF void vkCmdCopyImage(VkCommandBuffer cb, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageCopy* r) { (void)la; (void)lb; REC(CImages, r_images, n * sizeof(*r)); c->a = P(Image, a); c->b = P(Image, b); c->n = (int)n; memcpy(c->r, r, n * sizeof(*r)); }
VKF void vkCmdResolveImage(VkCommandBuffer cb, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageResolve* r) { vkCmdCopyImage(cb, a, la, b, lb, n, (const VkImageCopy*)r); }
typedef struct { Image* i; uint32_t v; float d; uint32_t st; int n; VkImageSubresourceRange r[]; } CClear;
static void r_clear(const void* p) {
    const CClear* c = p; int depth = form(c->i->f)->depth; for (int k = 0; k < c->n; k++) { const VkImageSubresourceRange* r = &c->r[k]; int levels = r->levelCount == VK_REMAINING_MIP_LEVELS ? c->i->levels - (int)r->baseMipLevel : (int)r->levelCount, layers = r->layerCount == VK_REMAINING_ARRAY_LAYERS ? c->i->layers - (int)r->baseArrayLayer : (int)r->layerCount;
        for (int l = (int)r->baseMipLevel; l < (int)r->baseMipLevel + levels; l++) for (int z = (int)r->baseArrayLayer; z < (int)r->baseArrayLayer + layers; z++) { int w = low(c->i->w, l), h = low(c->i->h, l);
            if (c->i->dim == 2) { View v = target_view(c->i, z, l); glBindFramebuffer(GL_FRAMEBUFFER, depth ? fbo_for(0, &v) : fbo_for(&v, 0)); VkRect2D all = {{0, 0}, {(uint32_t)w, (uint32_t)h}}; clear_now(&all, depth ? 2 : 1, c->v, c->d, 0); glBindFramebuffer(GL_FRAMEBUFFER, 0); }
            else { uint32_t* t = pixels(c->i, 0, l, 1, 0, h); size_t n = (size_t)w * (size_t)h * (size_t)low(c->i->d, l); for (size_t q = 0; t && q < n; q++) t[q] = c->v; } } }
}
VKF void vkCmdClearColorImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearColorValue* v, uint32_t n, const VkImageSubresourceRange* r) { (void)l; REC(CClear, r_clear, n * sizeof(*r)); c->i = P(Image, i); c->v = clear_color(form(c->i->f), v); c->n = (int)n; memcpy(c->r, r, n * sizeof(*r)); }
VKF void vkCmdClearDepthStencilImage(VkCommandBuffer cb, VkImage i, VkImageLayout l, const VkClearDepthStencilValue* v, uint32_t n, const VkImageSubresourceRange* r) { (void)l; REC(CClear, r_clear, n * sizeof(*r)); c->i = P(Image, i); c->d = v->depth; c->st = v->stencil; c->n = (int)n; memcpy(c->r, r, n * sizeof(*r)); }
/* The same with larger structures (Vulkan 1.3). */
#define MANY(T, n) T few[16], *r = (n) <= 16 ? few : malloc((n) * sizeof(T)); if (!r) return
#define MANY_DONE if (r != few) free(r)
VKF void vkCmdCopyBuffer2(VkCommandBuffer cb, const VkCopyBufferInfo2* i) { MANY(VkBufferCopy, i->regionCount); for (uint32_t k = 0; k < i->regionCount; k++) r[k] = (VkBufferCopy){i->pRegions[k].srcOffset, i->pRegions[k].dstOffset, i->pRegions[k].size}; vkCmdCopyBuffer(cb, i->srcBuffer, i->dstBuffer, i->regionCount, r); MANY_DONE; }
VKF void vkCmdCopyImage2(VkCommandBuffer cb, const VkCopyImageInfo2* i) { MANY(VkImageCopy, i->regionCount); for (uint32_t k = 0; k < i->regionCount; k++) r[k] = (VkImageCopy){i->pRegions[k].srcSubresource, i->pRegions[k].srcOffset, i->pRegions[k].dstSubresource, i->pRegions[k].dstOffset, i->pRegions[k].extent}; vkCmdCopyImage(cb, i->srcImage, 0, i->dstImage, 0, i->regionCount, r); MANY_DONE; }
VKF void vkCmdCopyBufferToImage2(VkCommandBuffer cb, const VkCopyBufferToImageInfo2* i) { MANY(VkBufferImageCopy, i->regionCount); for (uint32_t k = 0; k < i->regionCount; k++) r[k] = (VkBufferImageCopy){i->pRegions[k].bufferOffset, i->pRegions[k].bufferRowLength, i->pRegions[k].bufferImageHeight, i->pRegions[k].imageSubresource, i->pRegions[k].imageOffset, i->pRegions[k].imageExtent}; vkCmdCopyBufferToImage(cb, i->srcBuffer, i->dstImage, 0, i->regionCount, r); MANY_DONE; }
VKF void vkCmdCopyImageToBuffer2(VkCommandBuffer cb, const VkCopyImageToBufferInfo2* i) { MANY(VkBufferImageCopy, i->regionCount); for (uint32_t k = 0; k < i->regionCount; k++) r[k] = (VkBufferImageCopy){i->pRegions[k].bufferOffset, i->pRegions[k].bufferRowLength, i->pRegions[k].bufferImageHeight, i->pRegions[k].imageSubresource, i->pRegions[k].imageOffset, i->pRegions[k].imageExtent}; vkCmdCopyImageToBuffer(cb, i->srcImage, 0, i->dstBuffer, i->regionCount, r); MANY_DONE; }
VKF void vkCmdBlitImage2(VkCommandBuffer cb, const VkBlitImageInfo2* i) { MANY(VkImageBlit, i->regionCount); for (uint32_t k = 0; k < i->regionCount; k++) { r[k].srcSubresource = i->pRegions[k].srcSubresource; r[k].dstSubresource = i->pRegions[k].dstSubresource; memcpy(r[k].srcOffsets, i->pRegions[k].srcOffsets, sizeof(r[k].srcOffsets)); memcpy(r[k].dstOffsets, i->pRegions[k].dstOffsets, sizeof(r[k].dstOffsets)); } vkCmdBlitImage(cb, i->srcImage, 0, i->dstImage, 0, i->regionCount, r, i->filter); MANY_DONE; }

/* ---- commands: the rest ------------------------------------------------------------------------------------------------------ */
/* Everything is done in order, so nothing has to wait. */
VKF void vkCmdPipelineBarrier(VkCommandBuffer cb, VkPipelineStageFlags a, VkPipelineStageFlags b, VkDependencyFlags f, uint32_t n, const VkMemoryBarrier* m, uint32_t o, const VkBufferMemoryBarrier* bm, uint32_t q, const VkImageMemoryBarrier* im) { (void)cb; (void)a; (void)b; (void)f; (void)n; (void)m; (void)o; (void)bm; (void)q; (void)im; }
VKF void vkCmdPipelineBarrier2(VkCommandBuffer cb, const VkDependencyInfo* d) { (void)cb; (void)d; }
typedef struct { int* e; int v; } CEvent; static void r_event(const void* p) { const CEvent* c = p; *c->e = c->v; }
VKF void vkCmdSetEvent(VkCommandBuffer cb, VkEvent e, VkPipelineStageFlags s) { (void)s; REC(CEvent, r_event, 0); *c = (CEvent){P(int, e), 1}; } VKF void vkCmdResetEvent(VkCommandBuffer cb, VkEvent e, VkPipelineStageFlags s) { (void)s; REC(CEvent, r_event, 0); *c = (CEvent){P(int, e), 0}; }
VKF void vkCmdSetEvent2(VkCommandBuffer cb, VkEvent e, const VkDependencyInfo* d) { (void)d; vkCmdSetEvent(cb, e, 0); } VKF void vkCmdResetEvent2(VkCommandBuffer cb, VkEvent e, VkPipelineStageFlags2 s) { (void)s; vkCmdResetEvent(cb, e, 0); }
VKF void vkCmdWaitEvents(VkCommandBuffer cb, uint32_t n, const VkEvent* e, VkPipelineStageFlags a, VkPipelineStageFlags b, uint32_t i, const VkMemoryBarrier* m, uint32_t j, const VkBufferMemoryBarrier* bm, uint32_t k, const VkImageMemoryBarrier* im) { (void)cb; (void)n; (void)e; (void)a; (void)b; (void)i; (void)m; (void)j; (void)bm; (void)k; (void)im; } VKF void vkCmdWaitEvents2(VkCommandBuffer cb, uint32_t n, const VkEvent* e, const VkDependencyInfo* d) { (void)cb; (void)n; (void)e; (void)d; }
VKF VkResult vkCreateEvent(VkDevice d, const VkEventCreateInfo* i, const VkAllocationCallbacks* a, VkEvent* out) { (void)d; (void)i; (void)a; int* e = calloc(1, 16); *out = (VkEvent)H(e); return e ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY; } VKF VkResult vkGetEventStatus(VkDevice d, VkEvent e) { (void)d; return *P(int, e) ? VK_EVENT_SET : VK_EVENT_RESET; } VKF VkResult vkSetEvent(VkDevice d, VkEvent e) { (void)d; *P(int, e) = 1; return VK_SUCCESS; } VKF VkResult vkResetEvent(VkDevice d, VkEvent e) { (void)d; *P(int, e) = 0; return VK_SUCCESS; }
VKF void vkCmdSetDeviceMask(VkCommandBuffer cb, uint32_t m) { (void)cb; (void)m; }
VKF void vkCmdDispatch(VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t d) { (void)cb; (void)a; (void)b; (void)d; ONCE("compute shaders are not there"); } VKF void vkCmdDispatchBase(VkCommandBuffer cb, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) { (void)a; (void)b; (void)c; vkCmdDispatch(cb, d, e, f); } VKF void vkCmdDispatchIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize at) { (void)b; (void)at; vkCmdDispatch(cb, 0, 0, 0); }
static void run(const CommandBuffer* c) { for (const Cmd* k = c->first; k; k = k->next) k->run(k->d); }
typedef struct { int n; CommandBuffer* c[]; } CExec; static void r_exec(const void* p) { const CExec* c = p; for (int k = 0; k < c->n; k++) run(c->c[k]); }
VKF void vkCmdExecuteCommands(VkCommandBuffer cb, uint32_t n, const VkCommandBuffer* l) { REC(CExec, r_exec, n * sizeof(void*)); c->n = (int)n; for (uint32_t k = 0; k < n; k++) c->c[k] = (CommandBuffer*)l[k]; }

static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
VKF VkResult vkCreateQueryPool(VkDevice d, const VkQueryPoolCreateInfo* i, const VkAllocationCallbacks* a, VkQueryPool* out) { (void)d; (void)a; if (i->queryType != VK_QUERY_TYPE_TIMESTAMP && i->queryType != VK_QUERY_TYPE_OCCLUSION) return VK_ERROR_FEATURE_NOT_PRESENT; Queries* q = NEW(Queries); if (!q) return VK_ERROR_OUT_OF_HOST_MEMORY; q->type = i->queryType; q->n = (int)i->queryCount; q->v = calloc((size_t)q->n + 1, 8); q->there = calloc((size_t)q->n + 1, 1); if (!q->v || !q->there) { free(q->v); free(q->there); free(q); return VK_ERROR_OUT_OF_HOST_MEMORY; } *out = (VkQueryPool)H(q); return VK_SUCCESS; }
VKF void vkDestroyQueryPool(VkDevice d, VkQueryPool h, const VkAllocationCallbacks* a) { (void)d; (void)a; Queries* q = P(Queries, h); if (q) { free(q->v); free(q->there); free(q); } }
VKF void vkResetQueryPool(VkDevice d, VkQueryPool h, uint32_t first, uint32_t n) { (void)d; Queries* q = P(Queries, h); for (uint32_t k = first; k < first + n && (int)k < q->n; k++) q->there[k] = 0; }
static int give_results(const Queries* q, uint32_t first, uint32_t n, unsigned char* out, VkDeviceSize step, VkQueryResultFlags f) { int all = 1; for (uint32_t k = 0; k < n && (int)(first + k) < q->n; k++, out += step) { int there = q->there[first + k]; uint64_t v[2] = {q->v[first + k], (uint64_t)there}; all &= there; int m = f & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT ? 2 : 1; for (int j = 0; j < m; j++) { if (!j && !there && !(f & VK_QUERY_RESULT_PARTIAL_BIT)) continue; if (f & VK_QUERY_RESULT_64_BIT) memcpy(out + j * 8, &v[j], 8); else { uint32_t w = (uint32_t)v[j]; memcpy(out + j * 4, &w, 4); } } } return all; }
VKF VkResult vkGetQueryPoolResults(VkDevice d, VkQueryPool h, uint32_t first, uint32_t n, size_t size, void* out, VkDeviceSize step, VkQueryResultFlags f) { (void)d; (void)size; return give_results(P(Queries, h), first, n, out, step, f) ? VK_SUCCESS : VK_NOT_READY; }
typedef struct { Queries* q; int first, n, what; Buffer* b; VkDeviceSize at, step; VkQueryResultFlags f; } CQuery; static GLuint counter;
static void r_query(const void* p) {
    const CQuery* c = p; Queries* q = c->q; switch (c->what) { case 0: for (int k = c->first; k < c->first + c->n && k < q->n; k++) q->there[k] = 0; break; case 1: if (c->first < q->n) { q->v[c->first] = now(); q->there[c->first] = 1; } break;
    case 2: if (!counter) glGenQueries(1, &counter); glBeginQuery(GL_SAMPLES_PASSED, counter); occluding = q; break; case 3: if (occluding) { GLuint v = 0; glEndQuery(GL_SAMPLES_PASSED); glGetQueryObjectuiv(counter, GL_QUERY_RESULT, &v); occluding = 0; if (c->first < q->n) { q->v[c->first] = v; q->there[c->first] = 1; } } break; case 4: { unsigned char* o = c->n ? bytes(c->b, c->at, (VkDeviceSize)(c->n - 1) * c->step + (c->f & VK_QUERY_RESULT_64_BIT ? 8 : 4) * (c->f & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT ? 2 : 1)) : 0; if (o) give_results(q, (uint32_t)c->first, (uint32_t)c->n, o, c->step, c->f); } sdgl_buffer_changed(c->b->gl); break; }
}
#define QUERY(...) REC(CQuery, r_query, 0); *c = (CQuery){__VA_ARGS__}
VKF void vkCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool h, uint32_t first, uint32_t n) { QUERY(P(Queries, h), (int)first, (int)n, 0); } VKF void vkCmdWriteTimestamp(VkCommandBuffer cb, VkPipelineStageFlagBits s, VkQueryPool h, uint32_t k) { (void)s; QUERY(P(Queries, h), (int)k, 1, 1); } VKF void vkCmdWriteTimestamp2(VkCommandBuffer cb, VkPipelineStageFlags2 s, VkQueryPool h, uint32_t k) { (void)s; QUERY(P(Queries, h), (int)k, 1, 1); }
VKF void vkCmdBeginQuery(VkCommandBuffer cb, VkQueryPool h, uint32_t k, VkQueryControlFlags f) { (void)f; QUERY(P(Queries, h), (int)k, 1, 2); } VKF void vkCmdEndQuery(VkCommandBuffer cb, VkQueryPool h, uint32_t k) { QUERY(P(Queries, h), (int)k, 1, 3); }
VKF void vkCmdCopyQueryPoolResults(VkCommandBuffer cb, VkQueryPool h, uint32_t first, uint32_t n, VkBuffer b, VkDeviceSize at, VkDeviceSize step, VkQueryResultFlags f) { QUERY(P(Queries, h), (int)first, (int)n, 4, P(Buffer, b), at, step, f); }

/* ---- the queue ------------------------------------------------------------------------------------------------------------------ */
typedef struct { Semaphore* s; uint64_t v; } Signal;
typedef struct Job { struct Job* next; int waits, runs, signals; Fence* fence; Signal *w, *s; CommandBuffer** c; } Job;
static Job *jobs, **last_job = &jobs;
static int may_run(const Job* j) { for (int k = 0; k < j->waits; k++) if (j->w[k].s->type == VK_SEMAPHORE_TYPE_TIMELINE && j->w[k].s->v < j->w[k].v) return 0; return 1; }
static void work(void) {
    static int busy; if (busy) return; busy = 1;
    while (jobs && may_run(jobs)) {
        Job* j = jobs; jobs = j->next; if (!jobs) last_job = &jobs; for (int k = 0; k < j->runs; k++) { x.p = 0; x.in_pass = 0; memset(x.set, 0, sizeof(x.set)); memset(x.v, 0, sizeof(x.v)); x.index.b = 0; forget_state(); run(j->c[k]); if (x.in_pass) leave_pass(); }
        static int show = -1; if (show < 0) show = getenv("SDVK_SHOW") != 0; GLenum e = glGetError(); if (e && show) { char t[32]; snprintf(t, sizeof(t), "0x%x", e); say("OpenGL reports ", t); }
        for (int k = 0; k < j->signals; k++) j->s[k].s->v = j->s[k].s->type == VK_SEMAPHORE_TYPE_TIMELINE ? j->s[k].v : 1; if (j->fence) j->fence->set = 1; free(j);
    }
    busy = 0;
}
static Job* new_job(uint32_t w, uint32_t c, uint32_t s) { Job* j = calloc(1, sizeof(Job) + (w + s) * sizeof(Signal) + c * sizeof(void*)); if (!j) return 0; j->w = (Signal*)(j + 1); j->s = j->w + w; j->c = (CommandBuffer**)(j->s + s); j->waits = (int)w; j->runs = (int)c; j->signals = (int)s; return j; }
static void put_job(Job* j) { *last_job = j; last_job = &j->next; }
static VkResult fence_job(VkFence f) { Job* j = new_job(0, 0, 0); if (!j) return VK_ERROR_OUT_OF_HOST_MEMORY; j->fence = P(Fence, f); put_job(j); return VK_SUCCESS; }
VKF VkResult vkQueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) {
    (void)q; LOCK; VkResult r = VK_SUCCESS;
    for (uint32_t k = 0; k < n && !r; k++) { const VkTimelineSemaphoreSubmitInfo* t = 0; for (const VkBaseInStructure* p = s[k].pNext; p; p = p->pNext) if (p->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) t = (const void*)p; Job* j = new_job(s[k].waitSemaphoreCount, s[k].commandBufferCount, s[k].signalSemaphoreCount); if (!j) { r = VK_ERROR_OUT_OF_HOST_MEMORY; break; }
        for (int i = 0; i < j->waits; i++) j->w[i] = (Signal){P(Semaphore, s[k].pWaitSemaphores[i]), t && i < (int)t->waitSemaphoreValueCount ? t->pWaitSemaphoreValues[i] : 0}; for (int i = 0; i < j->runs; i++) j->c[i] = (CommandBuffer*)s[k].pCommandBuffers[i]; for (int i = 0; i < j->signals; i++) j->s[i] = (Signal){P(Semaphore, s[k].pSignalSemaphores[i]), t && i < (int)t->signalSemaphoreValueCount ? t->pSignalSemaphoreValues[i] : 0}; put_job(j); }
    if (!r && f) r = fence_job(f); work(); UNLOCK; return r;
}
VKF VkResult vkQueueSubmit2(VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f) {
    (void)q; LOCK; VkResult r = VK_SUCCESS; for (uint32_t k = 0; k < n && !r; k++) { Job* j = new_job(s[k].waitSemaphoreInfoCount, s[k].commandBufferInfoCount, s[k].signalSemaphoreInfoCount); if (!j) { r = VK_ERROR_OUT_OF_HOST_MEMORY; break; }
        for (int i = 0; i < j->waits; i++) j->w[i] = (Signal){P(Semaphore, s[k].pWaitSemaphoreInfos[i].semaphore), s[k].pWaitSemaphoreInfos[i].value}; for (int i = 0; i < j->runs; i++) j->c[i] = (CommandBuffer*)s[k].pCommandBufferInfos[i].commandBuffer; for (int i = 0; i < j->signals; i++) j->s[i] = (Signal){P(Semaphore, s[k].pSignalSemaphoreInfos[i].semaphore), s[k].pSignalSemaphoreInfos[i].value}; put_job(j); }
    if (!r && f) r = fence_job(f); work(); UNLOCK; return r;
}
VKF VkResult vkQueueBindSparse(VkQueue q, uint32_t n, const VkBindSparseInfo* i, VkFence f) { (void)q; (void)n; (void)i; (void)f; return VK_ERROR_FEATURE_NOT_PRESENT; }
VKF VkResult vkQueueWaitIdle(VkQueue q) { (void)q; return VK_SUCCESS; }
VKF VkResult vkDeviceWaitIdle(VkDevice d) { (void)d; return VK_SUCCESS; }
VKF VkResult vkCreateFence(VkDevice d, const VkFenceCreateInfo* i, const VkAllocationCallbacks* a, VkFence* out) { (void)d; (void)a; Fence* f = NEW(Fence); *out = (VkFence)H(f); if (!f) return VK_ERROR_OUT_OF_HOST_MEMORY; f->set = i->flags & VK_FENCE_CREATE_SIGNALED_BIT; return VK_SUCCESS; }
VKF VkResult vkResetFences(VkDevice d, uint32_t n, const VkFence* f) { (void)d; for (uint32_t k = 0; k < n; k++) P(Fence, f[k])->set = 0; return VK_SUCCESS; }
VKF VkResult vkGetFenceStatus(VkDevice d, VkFence f) { (void)d; return P(Fence, f)->set ? VK_SUCCESS : VK_NOT_READY; }
static void nap(void) { struct timespec t = {0, 200000}; nanosleep(&t, 0); }
VKF VkResult vkWaitForFences(VkDevice d, uint32_t n, const VkFence* f, VkBool32 all, uint64_t limit) { (void)d; uint64_t start = now(); for (;;) { uint32_t set = 0; for (uint32_t k = 0; k < n; k++) set += __atomic_load_n(&P(Fence, f[k])->set, __ATOMIC_ACQUIRE) != 0; if (set == n || (set && !all)) return VK_SUCCESS; if (now() - start >= limit) return VK_TIMEOUT; nap(); } }
VKF VkResult vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo* i, const VkAllocationCallbacks* a, VkSemaphore* out) { (void)d; (void)a; Semaphore* s = NEW(Semaphore); *out = (VkSemaphore)H(s); if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY; for (const VkBaseInStructure* p = i->pNext; p; p = p->pNext) if (p->sType == VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO) { s->type = ((const VkSemaphoreTypeCreateInfo*)p)->semaphoreType; s->v = ((const VkSemaphoreTypeCreateInfo*)p)->initialValue; } return VK_SUCCESS; }
VKF VkResult vkGetSemaphoreCounterValue(VkDevice d, VkSemaphore s, uint64_t* v) { (void)d; *v = __atomic_load_n(&P(Semaphore, s)->v, __ATOMIC_ACQUIRE); return VK_SUCCESS; }
VKF VkResult vkSignalSemaphore(VkDevice d, const VkSemaphoreSignalInfo* i) { (void)d; LOCK; P(Semaphore, i->semaphore)->v = i->value; work(); UNLOCK; return VK_SUCCESS; }
VKF VkResult vkWaitSemaphores(VkDevice d, const VkSemaphoreWaitInfo* i, uint64_t limit) { (void)d; uint64_t start = now(); for (;;) { uint32_t set = 0; for (uint32_t k = 0; k < i->semaphoreCount; k++) set += __atomic_load_n(&P(Semaphore, i->pSemaphores[k])->v, __ATOMIC_ACQUIRE) >= i->pValues[k]; if (set == i->semaphoreCount || (set && i->flags & VK_SEMAPHORE_WAIT_ANY_BIT)) return VK_SUCCESS; if (now() - start >= limit) return VK_TIMEOUT; nap(); } }

/* ---- windows ----------------------------------------------------------------------------------------------------------------------- */
uint64_t sdvk_surface(void* window, void (*size)(void*, int*, int*), void (*show)(void*)) { Surface* s = NEW(Surface); if (s) { s->window = window; s->size = size; s->show = show; } return H(s); }
VKF VkResult vkGetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice d, uint32_t f, VkSurfaceKHR s, VkBool32* yes) { (void)d; (void)f; (void)s; *yes = 1; return VK_SUCCESS; }
VKF VkResult vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice d, VkSurfaceKHR h, VkSurfaceCapabilitiesKHR* c) { (void)d; Surface* s = P(Surface, h); int w, h_; s->size(s->window, &w, &h_); memset(c, 0, sizeof(*c)); c->minImageCount = 2; c->maxImageCount = 8; c->currentExtent = c->minImageExtent = c->maxImageExtent = (VkExtent2D){(uint32_t)w, (uint32_t)h_}; c->maxImageArrayLayers = 1; c->supportedTransforms = c->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; c->supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR; c->supportedUsageFlags = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; return VK_SUCCESS; }
VKF VkResult vkGetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice d, VkSurfaceKHR s, uint32_t* n, VkSurfaceFormatKHR* f) { (void)d; (void)s; static const VkSurfaceFormatKHR all[2] = {{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}, {VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}}; if (!f) { *n = 2; return VK_SUCCESS; } uint32_t k = *n < 2 ? *n : 2; memcpy(f, all, k * sizeof(*f)); *n = k; return k < 2 ? VK_INCOMPLETE : VK_SUCCESS; }
VKF VkResult vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice d, VkSurfaceKHR s, uint32_t* n, VkPresentModeKHR* m) { (void)d; (void)s; static const VkPresentModeKHR all[2] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}; if (!m) { *n = 2; return VK_SUCCESS; } uint32_t k = *n < 2 ? *n : 2; memcpy(m, all, k * sizeof(*m)); *n = k; return k < 2 ? VK_INCOMPLETE : VK_SUCCESS; }
VKF void vkDestroySwapchainKHR(VkDevice d, VkSwapchainKHR h, const VkAllocationCallbacks* a) { (void)d; (void)a; Swapchain* s = P(Swapchain, h); if (!s) return; LOCK; for (int k = 0; k < s->n; k++) free_image(s->i[k]); UNLOCK; free(s); }
VKF VkResult vkCreateSwapchainKHR(VkDevice d, const VkSwapchainCreateInfoKHR* i, const VkAllocationCallbacks* a, VkSwapchainKHR* out) {
    *out = 0; Swapchain* s = NEW(Swapchain); if (!s) return VK_ERROR_OUT_OF_HOST_MEMORY; s->s = P(Surface, i->surface); s->w = (int)i->imageExtent.width; s->h = (int)i->imageExtent.height; int n = i->minImageCount < 2 ? 2 : i->minImageCount > 8 ? 8 : (int)i->minImageCount; VkResult r = VK_SUCCESS;
    VkImageCreateInfo c = {.format = i->imageFormat, .imageType = VK_IMAGE_TYPE_2D, .extent = {i->imageExtent.width, i->imageExtent.height, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = 1, .usage = i->imageUsage}; LOCK; for (int k = 0; k < n && !r; k++) { r = make_image(&c, &s->i[k]); if (!r) s->n++; } UNLOCK; if (r) { vkDestroySwapchainKHR(d, (VkSwapchainKHR)H(s), a); return r; } *out = (VkSwapchainKHR)H(s); return VK_SUCCESS;
}
VKF VkResult vkGetSwapchainImagesKHR(VkDevice d, VkSwapchainKHR h, uint32_t* n, VkImage* out) { (void)d; const Swapchain* s = P(Swapchain, h); if (!out) { *n = (uint32_t)s->n; return VK_SUCCESS; } uint32_t k = *n < (uint32_t)s->n ? *n : (uint32_t)s->n; for (uint32_t j = 0; j < k; j++) out[j] = (VkImage)H(s->i[j]); *n = k; return k < (uint32_t)s->n ? VK_INCOMPLETE : VK_SUCCESS; }
static int outdated(const Swapchain* s) { int w, h; s->s->size(s->s->window, &w, &h); return w != s->w || h != s->h; }
VKF VkResult vkAcquireNextImageKHR(VkDevice d, VkSwapchainKHR h, uint64_t limit, VkSemaphore sem, VkFence f, uint32_t* i) { (void)d; (void)limit; Swapchain* s = P(Swapchain, h); if (outdated(s)) return VK_ERROR_OUT_OF_DATE_KHR; *i = (uint32_t)s->next; s->next = (s->next + 1) % s->n; if (sem) P(Semaphore, sem)->v = 1; if (f) P(Fence, f)->set = 1; return VK_SUCCESS; }
VKF VkResult vkAcquireNextImage2KHR(VkDevice d, const VkAcquireNextImageInfoKHR* a, uint32_t* i) { return vkAcquireNextImageKHR(d, a->swapchain, a->timeout, a->semaphore, a->fence, i); }
VKF VkResult vkQueuePresentKHR(VkQueue q, const VkPresentInfoKHR* i) {
    (void)q; VkResult all = VK_SUCCESS; LOCK; for (uint32_t k = 0; k < i->swapchainCount; k++) { Swapchain* s = P(Swapchain, i->pSwapchains[k]); VkResult r = VK_SUCCESS; if (outdated(s)) r = VK_ERROR_OUT_OF_DATE_KHR; else { int w, h; glBindFramebuffer(GL_FRAMEBUFFER, 0); if (!sdgl_pixels(&w, &h) || w != s->w || h != s->h) sdgl_resize(s->w, s->h); quad(s->i[i->pImageIndices[k]], 0, 0, s->w, s->h, 0, 0, (float)s->w, (float)s->h, 0, (float)s->h, (float)s->w, 0, 0); s->s->show(s->s->window); } if (i->pResults) i->pResults[k] = r; if (r) all = r; } UNLOCK; return all;
}

/* ---- names --------------------------------------------------------------------------------------------------------------------------- */
VKAPI_ATTR PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance i, const char* n); VKF PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice d, const char* n) { (void)d; return vkGetInstanceProcAddr(0, n); }
#define F(n) {#n, (PFN_vkVoidFunction)n}
#define G(n, s) {#n #s, (PFN_vkVoidFunction)n}
static const struct { const char* n; PFN_vkVoidFunction f; } names[] = {F(vkGetInstanceProcAddr), F(vkGetDeviceProcAddr), F(vkEnumerateInstanceVersion), F(vkEnumerateInstanceExtensionProperties), F(vkEnumerateInstanceLayerProperties), F(vkEnumerateDeviceLayerProperties), F(vkEnumerateDeviceExtensionProperties), F(vkCreateInstance), F(vkDestroyInstance), F(vkEnumeratePhysicalDevices), F(vkEnumeratePhysicalDeviceGroups), G(vkEnumeratePhysicalDeviceGroups, KHR),
    F(vkGetPhysicalDeviceFeatures), F(vkGetPhysicalDeviceFeatures2), G(vkGetPhysicalDeviceFeatures2, KHR), F(vkGetPhysicalDeviceProperties), F(vkGetPhysicalDeviceProperties2), G(vkGetPhysicalDeviceProperties2, KHR), F(vkGetPhysicalDeviceQueueFamilyProperties), F(vkGetPhysicalDeviceQueueFamilyProperties2), G(vkGetPhysicalDeviceQueueFamilyProperties2, KHR), F(vkGetPhysicalDeviceMemoryProperties), F(vkGetPhysicalDeviceMemoryProperties2), G(vkGetPhysicalDeviceMemoryProperties2, KHR),
    F(vkGetPhysicalDeviceFormatProperties), F(vkGetPhysicalDeviceFormatProperties2), G(vkGetPhysicalDeviceFormatProperties2, KHR), F(vkGetPhysicalDeviceImageFormatProperties), F(vkGetPhysicalDeviceImageFormatProperties2), G(vkGetPhysicalDeviceImageFormatProperties2, KHR), F(vkGetPhysicalDeviceSparseImageFormatProperties), F(vkGetPhysicalDeviceExternalSemaphoreProperties), G(vkGetPhysicalDeviceExternalSemaphoreProperties, KHR), F(vkGetPhysicalDeviceExternalFenceProperties), F(vkGetPhysicalDeviceExternalBufferProperties),
    F(vkCreateDevice), F(vkDestroyDevice), F(vkGetDeviceQueue), F(vkGetDeviceQueue2), F(vkAllocateMemory), F(vkFreeMemory), F(vkMapMemory), F(vkUnmapMemory), F(vkFlushMappedMemoryRanges), F(vkInvalidateMappedMemoryRanges), F(vkGetDeviceMemoryCommitment), F(vkCreateBuffer), F(vkDestroyBuffer), F(vkGetBufferMemoryRequirements), F(vkBindBufferMemory), F(vkGetImageMemoryRequirements), F(vkBindImageMemory),
    F(vkGetBufferMemoryRequirements2), G(vkGetBufferMemoryRequirements2, KHR), F(vkGetImageMemoryRequirements2), G(vkGetImageMemoryRequirements2, KHR), F(vkGetImageSparseMemoryRequirements), F(vkBindBufferMemory2), G(vkBindBufferMemory2, KHR), F(vkBindImageMemory2), G(vkBindImageMemory2, KHR), F(vkCreateBufferView), F(vkDestroyBufferView), F(vkCreateImage), F(vkDestroyImage), F(vkGetImageSubresourceLayout), F(vkCreateImageView), F(vkDestroyImageView), F(vkCreateSampler), F(vkDestroySampler),
    F(vkCreateDescriptorSetLayout), F(vkDestroyDescriptorSetLayout), F(vkGetDescriptorSetLayoutSupport), F(vkCreatePipelineLayout), F(vkDestroyPipelineLayout), F(vkCreateDescriptorPool), F(vkResetDescriptorPool), F(vkDestroyDescriptorPool), F(vkAllocateDescriptorSets), F(vkFreeDescriptorSets), F(vkUpdateDescriptorSets), F(vkCreateDescriptorUpdateTemplate), F(vkDestroyDescriptorUpdateTemplate), F(vkUpdateDescriptorSetWithTemplate),
    F(vkCreateRenderPass), F(vkCreateRenderPass2), G(vkCreateRenderPass2, KHR), F(vkDestroyRenderPass), F(vkCreateFramebuffer), F(vkDestroyFramebuffer), F(vkGetRenderAreaGranularity), F(vkCreateShaderModule), F(vkDestroyShaderModule), F(vkCreatePipelineCache), F(vkDestroyPipelineCache), F(vkGetPipelineCacheData), F(vkMergePipelineCaches), F(vkCreateGraphicsPipelines), F(vkCreateComputePipelines), F(vkDestroyPipeline),
    F(vkCreateCommandPool), F(vkDestroyCommandPool), F(vkResetCommandPool), F(vkTrimCommandPool), F(vkAllocateCommandBuffers), F(vkFreeCommandBuffers), F(vkBeginCommandBuffer), F(vkEndCommandBuffer), F(vkResetCommandBuffer), F(vkCmdDraw), F(vkCmdDrawIndexed), F(vkCmdDrawIndirect), F(vkCmdDrawIndexedIndirect), F(vkCmdDrawIndirectCount), F(vkCmdDrawIndexedIndirectCount), F(vkCmdBindPipeline), F(vkCmdBindDescriptorSets), F(vkCmdBindVertexBuffers), F(vkCmdBindVertexBuffers2), G(vkCmdBindVertexBuffers2, EXT), F(vkCmdBindIndexBuffer), F(vkCmdPushConstants),
    F(vkCmdSetViewport), F(vkCmdSetScissor), F(vkCmdSetViewportWithCount), G(vkCmdSetViewportWithCount, EXT), F(vkCmdSetScissorWithCount), G(vkCmdSetScissorWithCount, EXT), F(vkCmdSetLineWidth), F(vkCmdSetDepthBias), F(vkCmdSetBlendConstants), F(vkCmdSetDepthBounds), F(vkCmdSetStencilCompareMask), F(vkCmdSetStencilWriteMask), F(vkCmdSetStencilReference), F(vkCmdSetCullMode), G(vkCmdSetCullMode, EXT), F(vkCmdSetFrontFace), G(vkCmdSetFrontFace, EXT), F(vkCmdSetPrimitiveTopology), G(vkCmdSetPrimitiveTopology, EXT),
    F(vkCmdSetDepthTestEnable), G(vkCmdSetDepthTestEnable, EXT), F(vkCmdSetDepthWriteEnable), G(vkCmdSetDepthWriteEnable, EXT), F(vkCmdSetDepthCompareOp), G(vkCmdSetDepthCompareOp, EXT), F(vkCmdSetStencilTestEnable), G(vkCmdSetStencilTestEnable, EXT), F(vkCmdSetStencilOp), G(vkCmdSetStencilOp, EXT), F(vkCmdSetDepthBoundsTestEnable), G(vkCmdSetDepthBoundsTestEnable, EXT),
    F(vkCmdBeginRenderPass), F(vkCmdBeginRenderPass2), G(vkCmdBeginRenderPass2, KHR), F(vkCmdNextSubpass), F(vkCmdNextSubpass2), G(vkCmdNextSubpass2, KHR), F(vkCmdEndRenderPass), F(vkCmdEndRenderPass2), G(vkCmdEndRenderPass2, KHR), F(vkCmdBeginRendering), G(vkCmdBeginRendering, KHR), F(vkCmdEndRendering), G(vkCmdEndRendering, KHR), F(vkCmdClearAttachments), F(vkCmdCopyBuffer), F(vkCmdUpdateBuffer), F(vkCmdFillBuffer), F(vkCmdCopyBufferToImage), F(vkCmdCopyImageToBuffer), F(vkCmdBlitImage), F(vkCmdCopyImage), F(vkCmdResolveImage), F(vkCmdClearColorImage), F(vkCmdClearDepthStencilImage),
    F(vkCmdCopyBuffer2), G(vkCmdCopyBuffer2, KHR), F(vkCmdCopyImage2), G(vkCmdCopyImage2, KHR), F(vkCmdCopyBufferToImage2), G(vkCmdCopyBufferToImage2, KHR), F(vkCmdCopyImageToBuffer2), G(vkCmdCopyImageToBuffer2, KHR), F(vkCmdBlitImage2), G(vkCmdBlitImage2, KHR), F(vkCmdPipelineBarrier), F(vkCmdPipelineBarrier2), G(vkCmdPipelineBarrier2, KHR), F(vkCmdSetEvent), F(vkCmdResetEvent), F(vkCmdSetEvent2), G(vkCmdSetEvent2, KHR), F(vkCmdResetEvent2), G(vkCmdResetEvent2, KHR), F(vkCmdWaitEvents), F(vkCmdWaitEvents2), G(vkCmdWaitEvents2, KHR),
    F(vkCreateEvent), F(vkDestroyEvent), F(vkGetEventStatus), F(vkSetEvent), F(vkResetEvent), F(vkCmdSetDeviceMask), F(vkCmdDispatch), F(vkCmdDispatchBase), F(vkCmdDispatchIndirect), F(vkCmdExecuteCommands), F(vkCreateQueryPool), F(vkDestroyQueryPool), F(vkResetQueryPool), G(vkResetQueryPool, EXT), F(vkGetQueryPoolResults), F(vkCmdResetQueryPool), F(vkCmdWriteTimestamp), F(vkCmdWriteTimestamp2), G(vkCmdWriteTimestamp2, KHR), F(vkCmdBeginQuery), F(vkCmdEndQuery), F(vkCmdCopyQueryPoolResults),
    F(vkQueueSubmit), F(vkQueueSubmit2), G(vkQueueSubmit2, KHR), F(vkQueueBindSparse), F(vkQueueWaitIdle), F(vkDeviceWaitIdle), F(vkCreateFence), F(vkDestroyFence), F(vkResetFences), F(vkGetFenceStatus), F(vkWaitForFences), F(vkCreateSemaphore), F(vkDestroySemaphore), F(vkGetSemaphoreCounterValue), G(vkGetSemaphoreCounterValue, KHR), F(vkSignalSemaphore), G(vkSignalSemaphore, KHR), F(vkWaitSemaphores), G(vkWaitSemaphores, KHR),
    F(vkDestroySurfaceKHR), F(vkGetPhysicalDeviceSurfaceSupportKHR), F(vkGetPhysicalDeviceSurfaceCapabilitiesKHR), F(vkGetPhysicalDeviceSurfaceFormatsKHR), F(vkGetPhysicalDeviceSurfacePresentModesKHR), F(vkCreateSwapchainKHR), F(vkDestroySwapchainKHR), F(vkGetSwapchainImagesKHR), F(vkAcquireNextImageKHR), F(vkAcquireNextImage2KHR), F(vkQueuePresentKHR)};
__attribute__((visibility("default"))) VKAPI_ATTR PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance i, const char* n) { (void)i; pthread_once(&lock_made, make_lock); for (size_t k = 0; k < sizeof(names) / sizeof(names[0]); k++) if (!strcmp(names[k].n, n)) return names[k].f; return 0; }
SdvkFunction sdvk_get(const char* n) { return (SdvkFunction)vkGetInstanceProcAddr(0, n); }
