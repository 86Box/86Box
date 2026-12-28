/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          NVIDIA NV15 GeForce2: optional Vulkan compute backend.
 *
 * Authors: xp5-org
 *
 *          Copyright 2026 xp5-org
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <86box/86box.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/vid_nv15_gpu.h>

int
nv15_gpu_mode(int cfg)
{
    const char *env = getenv("NV15_GPU");

    if (env && env[0]) {
        if (!strcmp(env, "0"))
            return NV15_GPU_OFF;
        return !strcmp(env, "verify") ? NV15_GPU_VERIFY : NV15_GPU_ON;
    }
    return cfg ? NV15_GPU_ON : NV15_GPU_OFF;
}

#if defined(R128_GPU_HAVE_VULKAN) && defined(NV15_GPU_HAVE_SPV)
#    define NV15_GPU_REAL 1
#endif

#ifdef NV15_GPU_REAL

#    define VK_NO_PROTOTYPES
#    include <vulkan/vulkan.h>
#    ifdef _WIN32
#        include <windows.h>
#        define nv_dl_open(p)      ((void *) LoadLibraryA(p))
#        define nv_dl_sym(h, n)    ((void *) (uintptr_t) GetProcAddress((HMODULE) (h), (n)))
#        define nv_aligned_free(p) _aligned_free(p)
static void *
nv_aligned_alloc(size_t align, size_t sz)
{
    return _aligned_malloc(sz, align);
}
static void
nv_setenv(const char *k, const char *v)
{
    if (!getenv(k))
        _putenv_s(k, v);
}
#    else
#        include <dlfcn.h>
#        define nv_dl_open(p)      dlopen((p), RTLD_NOW | RTLD_LOCAL)
#        define nv_dl_sym(h, n)    dlsym((h), (n))
#        define nv_aligned_free(p) free(p)
static void *
nv_aligned_alloc(size_t align, size_t sz)
{
    void *p = NULL;

    return posix_memalign(&p, align, sz) ? NULL : p;
}
static void
nv_setenv(const char *k, const char *v)
{
    setenv(k, v, 0);
}
#    endif

#    include <86box/vid_nv15_gpu_spv.h>

#    define NV_VK_FNS(X)                            \
        X(vkEnumeratePhysicalDevices)               \
        X(vkGetPhysicalDeviceProperties)            \
        X(vkGetPhysicalDeviceProperties2)           \
        X(vkGetPhysicalDeviceFeatures)              \
        X(vkGetPhysicalDeviceQueueFamilyProperties) \
        X(vkEnumerateDeviceExtensionProperties)     \
        X(vkGetPhysicalDeviceMemoryProperties)      \
        X(vkCreateDevice)                           \
        X(vkGetDeviceQueue)                         \
        X(vkGetDeviceProcAddr)                      \
        X(vkCreateBuffer)                           \
        X(vkGetBufferMemoryRequirements)            \
        X(vkAllocateMemory)                         \
        X(vkBindBufferMemory)                       \
        X(vkMapMemory)                              \
        X(vkCreateDescriptorSetLayout)              \
        X(vkCreatePipelineLayout)                   \
        X(vkCreateShaderModule)                     \
        X(vkCreateComputePipelines)                 \
        X(vkDestroyShaderModule)                    \
        X(vkCreateDescriptorPool)                   \
        X(vkAllocateDescriptorSets)                 \
        X(vkUpdateDescriptorSets)                   \
        X(vkCreateCommandPool)                      \
        X(vkAllocateCommandBuffers)                 \
        X(vkResetCommandBuffer)                     \
        X(vkCreateFence)                            \
        X(vkBeginCommandBuffer)                     \
        X(vkCmdBindPipeline)                        \
        X(vkCmdBindDescriptorSets)                  \
        X(vkCmdPushConstants)                       \
        X(vkCmdDispatch)                            \
        X(vkCmdPipelineBarrier)                     \
        X(vkEndCommandBuffer)                       \
        X(vkQueueSubmit)                            \
        X(vkWaitForFences)                          \
        X(vkGetFenceStatus)                         \
        X(vkResetFences)                            \
        X(vkDeviceWaitIdle)                         \
        X(vkCreateQueryPool)                        \
        X(vkDestroyQueryPool)                       \
        X(vkCmdResetQueryPool)                      \
        X(vkCmdWriteTimestamp)                      \
        X(vkGetQueryPoolResults)                    \
        X(vkDestroyFence)                           \
        X(vkDestroyCommandPool)                     \
        X(vkDestroyDescriptorPool)                  \
        X(vkDestroyPipeline)                        \
        X(vkDestroyPipelineLayout)                  \
        X(vkDestroyDescriptorSetLayout)             \
        X(vkDestroyBuffer)                          \
        X(vkFreeMemory)                             \
        X(vkDestroyDevice)                          \
        X(vkDestroyInstance)

static struct {
    void                     *lib;
    PFN_vkGetInstanceProcAddr gipa;
    PFN_vkCreateInstance      vkCreateInstance;
#    define NV_VK_DECL(name) PFN_##name name;
    NV_VK_FNS(NV_VK_DECL)
#    undef NV_VK_DECL
} nvk;

/* Tile lists of a triangle dispatch: offsets, then each tile's triangle indices. VULKAN_BACKEND: tile lists */
#define NV_BIN_MAX_TILES 65536
#define NV_BIN_WORDS     (1u << 20)

/* One slice of the wait for a triangle dispatch */
#define NV_FENCE_SLICE_NS 2000000000ull

/* Path counters of the triangle kernel, NST in vid_nv15_gpu_tri.comp, kept in counts after the records */
#define NV_NST 16
static const char *const nv_st_name[NV_NST] = { "test",  "in",    "wbuf",  "zrej", "gour", "texu", "lod",   "twf",
                                                "twff",  "twd",   "texel", "dxt",  "fog",  "arej", "blend", "write" };

struct nv15_gpu_t {
    int             mode;
    nv15_gpu_log_fn log;
    uint8_t        *vram;
    uint32_t        vram_size, map_size;

    VkInstance            inst;
    VkPhysicalDevice      phys;
    VkDevice              dev;
    VkQueue               queue;
    uint32_t              qfam;
    VkBuffer              vbuf, rbuf, tbuf[NV15_GPU_SLOTS], sbuf[NV15_GPU_SLOTS], cbuf[NV15_GPU_SLOTS];
    VkDeviceMemory        vmem, rmem, tmem[NV15_GPU_SLOTS], smem[NV15_GPU_SLOTS], cmem[NV15_GPU_SLOTS];
    int                   bin_mode; /* NV15_GPU_BIN: 0 every tile walks every triangle, 1 and 2 tile lists */
    int                   host_uncached; /* host buffers that fell back to a memory type without HOST_CACHED */
    int                   stats;         /* NV15_GPU_STATS: the triangle kernel sums its path counters */
    VkBuffer              bbuf[NV15_GPU_SLOTS];
    VkDeviceMemory        bmem[NV15_GPU_SLOTS];
    uint32_t             *bmap[NV15_GPU_SLOTS];
    nv15_gpu_rect_t      *rmap;
    nv15_gpu_tri_t       *tmap[NV15_GPU_SLOTS];
    nv15_gpu_state_t     *smap[NV15_GPU_SLOTS];
    uint32_t              sub_ny[NV15_GPU_SLOTS];
    uint32_t              sub_pc[NV15_GPU_SLOTS][7]; /* push constants of the slot's dispatch */
    int                   stuck;                     /* stuck dispatch written to a file */
    uint32_t             *cmap[NV15_GPU_SLOTS];
    uint32_t              t_nrec[NV15_GPU_SLOTS];
    int                   has_i64, has_f64;
    int                   safe_math; /* the triangle kernel's safe-math build, for MoltenVK */
    VkDescriptorSetLayout dsl;
    VkPipelineLayout      pl;
    VkPipeline            rect_pipe, tri_pipe;
    VkPipeline            tri_pipe_ns;              /* the triangle kernel with STENCIL_ON false */
    int                   t_sten[NV15_GPU_SLOTS];   /* the slot's next batch tests stencil */
    VkDescriptorPool      dpool;
    /* index NV15_GPU_SLOTS is the rect kernel's, the others one per triangle slot */
    VkDescriptorSet       ds[NV15_GPU_SLOTS + 1];
    VkCommandPool         cpool;
    VkCommandBuffer       cb[NV15_GPU_SLOTS + 1];
    VkFence               fence[NV15_GPU_SLOTS + 1];

    uint64_t batches, rects, bytes, v_bytes, v_bad, fallbacks;
    uint64_t t_batches, t_tris, t_px, t_fallbacks, tv_bytes, tv_bad;
    uint64_t p_tris, p_px, p_tiles; /* triangle dispatches since the perf reset: triangles, pixels, 8 by 8 tiles */
    uint64_t p_bin_n, p_bin_ent;    /* of those, dispatches with tile lists and their tile-triangle entries */
    uint64_t p_st[NV_NST];          /* of those, the kernel's path counters when stats is on */

    /* Per-slot dispatch timing for nv15_gpu_perf_text; index NV15_GPU_SLOTS is the rect kernel's. */
    VkQueryPool qpool;
    double      ts_ns;          /* device ns per timestamp tick */
    uint64_t    ts_mask;        /* the queue's timestampValidBits as a mask */
    uint64_t    sub_ns[NV15_GPU_SLOTS + 1];
    uint64_t    dev_last[NV15_GPU_SLOTS + 1]; /* device ns of each slot's last dispatch, 0 unmeasured */
    uint64_t    p_n[2], p_lat[2], p_lat_max[2], p_wait[2], p_dev[2], p_dev_max[2], p_dev_n[2];
};

/* Host clock for the timing, ns. */
static uint64_t
nv_now(void)
{
    struct timespec ts;

    timespec_get(&ts, TIME_UTC);
    return (uint64_t) ts.tv_sec * 1000000000u + (uint64_t) ts.tv_nsec;
}

/* The first library of the list that opens, and vkCreateInstance from it. 1 = ready. */
static int
nv_vk_load(const char *const *c, int n, nv15_gpu_log_fn log)
{
    for (int i = 0; i < n && !nvk.lib; i++)
        if ((nvk.lib = nv_dl_open(c[i])))
            log("NV15 GPU: loaded Vulkan library %s\n", c[i]);
    if (!nvk.lib)
        return 0;
    nvk.gipa = (PFN_vkGetInstanceProcAddr) nv_dl_sym(nvk.lib, "vkGetInstanceProcAddr");
    if (!nvk.gipa)
        return 0;
    nvk.vkCreateInstance = (PFN_vkCreateInstance) nvk.gipa(NULL, "vkCreateInstance");
    return nvk.vkCreateInstance != NULL;
}

static int
nv_vk_open(nv15_gpu_log_fn log)
{
    static const char *const direct[] = {
#    ifdef __APPLE__
        "@executable_path/../Frameworks/libMoltenVK.dylib",
        "libMoltenVK.dylib",
        "/opt/homebrew/lib/libMoltenVK.dylib",
        "/usr/local/lib/libMoltenVK.dylib",
#    endif
        NULL
    };
    static const char *const loader[] = {
#    if defined(_WIN32)
        "vulkan-1.dll",
#    elif defined(__APPLE__)
        "libvulkan.1.dylib",
        "/opt/homebrew/lib/libvulkan.1.dylib",
#    else
        "libvulkan.so.1",
        "libvulkan.so",
#    endif
    };

    if (nvk.lib)
        return nvk.vkCreateInstance != NULL;
    /* MoltenVK reads this when it loads: the kernels must not use fast math */
    nv_setenv("MVK_CONFIG_FAST_MATH_ENABLED", "0");
    if (direct[0] && nv_vk_load(direct, (int) (sizeof(direct) / sizeof(direct[0])) - 1, log))
        return 1;
    return nv_vk_load(loader, (int) (sizeof(loader) / sizeof(loader[0])), log);
}

static const char *
nv_instance(nv15_gpu_t *g)
{
    const char          *ext[] = { VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME };
    VkApplicationInfo    ai    = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo ici   = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };

    ai.pApplicationName         = "86Box-nv15-gpu";
    ai.apiVersion               = VK_API_VERSION_1_1;
    ici.pApplicationInfo        = &ai;
    ici.flags                   = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    ici.enabledExtensionCount   = 1;
    ici.ppEnabledExtensionNames = ext;
    /* a driver opened without the loader may refuse portability enumeration */
    if (nvk.vkCreateInstance(&ici, NULL, &g->inst) != VK_SUCCESS) {
        ici.flags                 = 0;
        ici.enabledExtensionCount = 0;
        if (nvk.vkCreateInstance(&ici, NULL, &g->inst) != VK_SUCCESS)
            return "vkCreateInstance failed";
    }
#    define NV_VK_LOAD(name)                                \
        nvk.name = (PFN_##name) nvk.gipa(g->inst, #name); \
        if (!nvk.name)                                      \
            return "entry point " #name " missing";
    NV_VK_FNS(NV_VK_LOAD)
#    undef NV_VK_LOAD
    return NULL;
}

/* Discrete over integrated over the rest; NV15_GPU_DEVICE forces an index. Every device is logged. */
static const char *
nv_device_pick(nv15_gpu_t *g)
{
    static const char *const tn[] = { "other", "integrated", "discrete", "virtual", "cpu" };
    uint32_t                 n    = 0;
    VkPhysicalDevice         pd[16];
    int                      pick = -1, best = -1, force = -1;
    const char              *fe   = getenv("NV15_GPU_DEVICE");

    if (nvk.vkEnumeratePhysicalDevices(g->inst, &n, NULL) != VK_SUCCESS || !n)
        return "no Vulkan device";
    if (n > 16)
        n = 16;
    if (nvk.vkEnumeratePhysicalDevices(g->inst, &n, pd) < 0 || !n)
        return "no Vulkan device";
    if (fe && fe[0])
        force = atoi(fe);
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        int                        r;

        nvk.vkGetPhysicalDeviceProperties(pd[i], &p);
        r = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3
            : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
            : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU    ? 1
                                                                     : 0;
        if ((int) i == force)
            r = 100;
        if (r > best) {
            best = r;
            pick = (int) i;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;

        nvk.vkGetPhysicalDeviceProperties(pd[i], &p);
        g->log("NV15 GPU: device %u/%u \"%s\" vendor %04x type %s api %u.%u, %s\n", i + 1, n, p.deviceName,
               p.vendorID, (unsigned) p.deviceType < 5 ? tn[p.deviceType] : "unknown",
               VK_VERSION_MAJOR(p.apiVersion), VK_VERSION_MINOR(p.apiVersion),
               (int) i == pick ? "chosen" : "passed over");
    }
    g->phys = pd[pick];
    return NULL;
}

static const char *
nv_device_create(nv15_gpu_t *g)
{
    uint32_t                 nq = 0, ne = 0;
    VkQueueFamilyProperties  qf[16];
    VkExtensionProperties   *ep;
    const char              *ext[2];
    uint32_t                 next = 0;
    int                      emh  = 0;
    float                    prio = 1.0f;
    VkDeviceQueueCreateInfo  qci  = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    VkDeviceCreateInfo       dci  = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };

    nvk.vkGetPhysicalDeviceQueueFamilyProperties(g->phys, &nq, NULL);
    if (nq > 16)
        nq = 16;
    nvk.vkGetPhysicalDeviceQueueFamilyProperties(g->phys, &nq, qf);
    g->qfam = ~0u;
    for (uint32_t i = 0; i < nq && g->qfam == ~0u; i++)
        if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT)
            g->qfam = i;
    if (g->qfam == ~0u)
        return "no compute queue";
    {
        VkPhysicalDeviceProperties pp;
        uint32_t                   bits = qf[g->qfam].timestampValidBits;

        nvk.vkGetPhysicalDeviceProperties(g->phys, &pp);
        g->ts_ns   = (double) pp.limits.timestampPeriod;
        g->ts_mask = !bits ? 0 : (bits >= 64) ? ~0ull : ((1ull << bits) - 1);
    }

    nvk.vkEnumerateDeviceExtensionProperties(g->phys, NULL, &ne, NULL);
    ep = (VkExtensionProperties *) calloc(ne ? ne : 1, sizeof(*ep));
    nvk.vkEnumerateDeviceExtensionProperties(g->phys, NULL, &ne, ep);
    for (uint32_t i = 0; i < ne; i++) {
        if (!strcmp(ep[i].extensionName, "VK_KHR_portability_subset")) {
            ext[next++]  = "VK_KHR_portability_subset";
            g->safe_math = 1;
        }
        if (!strcmp(ep[i].extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME))
            emh = 1;
    }
    free(ep);
    if (!emh)
        return "VK_EXT_external_memory_host unsupported";
    ext[next++] = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;

    {
        VkPhysicalDeviceFeatures   have;
        const char                *fe = getenv("NV15_GPU_F64");
        static VkPhysicalDeviceFeatures want;

        memset(&want, 0, sizeof(want));
        nvk.vkGetPhysicalDeviceFeatures(g->phys, &have);
        g->has_i64 = have.shaderInt64 == VK_TRUE;
        g->has_f64 = g->has_i64 && have.shaderFloat64 == VK_TRUE && !(fe && !strcmp(fe, "0"));
        /* a portability device is MoltenVK, whose precise operations are calls; NV15_GPU_SAFE_MATH 0 or 1 overrides */
        fe = getenv("NV15_GPU_SAFE_MATH");
        if (fe && fe[0])
            g->safe_math = atoi(fe) != 0;
        want.shaderInt64   = g->has_i64 ? VK_TRUE : VK_FALSE;
        want.shaderFloat64 = g->has_f64 ? VK_TRUE : VK_FALSE;
        dci.pEnabledFeatures = &want;
    }
    qci.queueFamilyIndex        = g->qfam;
    qci.queueCount              = 1;
    qci.pQueuePriorities        = &prio;
    dci.queueCreateInfoCount    = 1;
    dci.pQueueCreateInfos       = &qci;
    dci.enabledExtensionCount   = next;
    dci.ppEnabledExtensionNames = ext;
    if (nvk.vkCreateDevice(g->phys, &dci, NULL, &g->dev) != VK_SUCCESS)
        return "vkCreateDevice failed";
    nvk.vkGetDeviceQueue(g->dev, g->qfam, 0, &g->queue);
    return NULL;
}

static uint32_t
nv_mem_type(nv15_gpu_t *g, uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties mp;

    nvk.vkGetPhysicalDeviceMemoryProperties(g->phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    return ~0u;
}

/* VRAM imported in place: host visible and coherent, so guest writes need no copy and kernel writes are seen
   after the fence */
static const char *
nv_import_vram(nv15_gpu_t *g)
{
    PFN_vkGetMemoryHostPointerPropertiesEXT gp = (PFN_vkGetMemoryHostPointerPropertiesEXT)
        nvk.vkGetDeviceProcAddr(g->dev, "vkGetMemoryHostPointerPropertiesEXT");
    VkMemoryHostPointerPropertiesEXT hp  = { VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT };
    VkExternalMemoryBufferCreateInfo eb  = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO };
    VkBufferCreateInfo               bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    VkImportMemoryHostPointerInfoEXT im  = { VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT };
    VkMemoryAllocateInfo             mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    VkMemoryRequirements             mr;
    uint32_t                         mt;

    if (!gp || gp(g->dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, g->vram, &hp) != VK_SUCCESS)
        return "host pointer import query failed";
    eb.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    bci.pNext      = &eb;
    bci.size       = g->vram_size;
    bci.usage      = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (nvk.vkCreateBuffer(g->dev, &bci, NULL, &g->vbuf) != VK_SUCCESS)
        return "VRAM buffer create failed";
    nvk.vkGetBufferMemoryRequirements(g->dev, g->vbuf, &mr);
    mt = nv_mem_type(g, hp.memoryTypeBits & mr.memoryTypeBits,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt == ~0u)
        return "no coherent import memory type";
    im.handleType       = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT;
    im.pHostPointer     = g->vram;
    mai.pNext           = &im;
    mai.allocationSize  = g->map_size;
    mai.memoryTypeIndex = mt;
    if (nvk.vkAllocateMemory(g->dev, &mai, NULL, &g->vmem) != VK_SUCCESS)
        return "VRAM import failed";
    if (nvk.vkBindBufferMemory(g->dev, g->vbuf, g->vmem, 0) != VK_SUCCESS)
        return "VRAM bind failed";
    return NULL;
}

/* Host visible, coherent, mapped storage buffer of size bytes, host cached memory first. */
static int
nv_host_buffer(nv15_gpu_t *g, VkDeviceSize size, VkBuffer *buf, VkDeviceMemory *mem, void **map)
{
    VkBufferCreateInfo   bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    VkMemoryRequirements mr;

    bci.size  = size;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (nvk.vkCreateBuffer(g->dev, &bci, NULL, buf) != VK_SUCCESS)
        return 0;
    nvk.vkGetBufferMemoryRequirements(g->dev, *buf, &mr);
    mai.allocationSize  = mr.size;
    mai.memoryTypeIndex = nv_mem_type(g, mr.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                          | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (mai.memoryTypeIndex == ~0u) {
        mai.memoryTypeIndex = nv_mem_type(g, mr.memoryTypeBits,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        g->host_uncached++;
    }
    if (mai.memoryTypeIndex == ~0u || nvk.vkAllocateMemory(g->dev, &mai, NULL, mem) != VK_SUCCESS)
        return 0;
    return nvk.vkBindBufferMemory(g->dev, *buf, *mem, 0) == VK_SUCCESS
        && nvk.vkMapMemory(g->dev, *mem, 0, VK_WHOLE_SIZE, 0, map) == VK_SUCCESS;
}

static const char *
nv_rect_buffer(nv15_gpu_t *g)
{
    if (!nv_host_buffer(g, sizeof(nv15_gpu_rect_t) * NV15_GPU_MAX_RECTS, &g->rbuf, &g->rmem, (void **) &g->rmap))
        return "rect buffer failed";
    /* the triangle buffers are bound whether or not the triangle kernel comes up */
    for (int k = 0; k < NV15_GPU_SLOTS; k++)
        if (!nv_host_buffer(g, sizeof(nv15_gpu_tri_t) * NV15_GPU_MAX_TRIS, &g->tbuf[k], &g->tmem[k],
                            (void **) &g->tmap[k])
            || !nv_host_buffer(g, sizeof(nv15_gpu_state_t) * NV15_GPU_MAX_STATES, &g->sbuf[k], &g->smem[k],
                               (void **) &g->smap[k])
            || !nv_host_buffer(g, sizeof(uint32_t) * (NV15_GPU_MAX_RECS + NV_NST), &g->cbuf[k], &g->cmem[k],
                               (void **) &g->cmap[k])
            || !nv_host_buffer(g, sizeof(uint32_t) * NV_BIN_WORDS, &g->bbuf[k], &g->bmem[k], (void **) &g->bmap[k]))
            return "triangle buffers failed";
    return NULL;
}

static const char *
nv_pipeline(nv15_gpu_t *g)
{
    VkDescriptorSetLayoutBinding b[6];
    VkDescriptorSetLayoutCreateInfo dl  = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    VkPushConstantRange             pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 28 };
    VkPipelineLayoutCreateInfo      pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkShaderModuleCreateInfo        smi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    VkComputePipelineCreateInfo     cpi = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    VkDescriptorPoolSize            ps  = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6 * (NV15_GPU_SLOTS + 1) };
    VkDescriptorPoolCreateInfo      dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    VkDescriptorSetAllocateInfo     dai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    VkDescriptorBufferInfo          bi[6];
    VkWriteDescriptorSet            wr[6];
    VkDescriptorSetLayout           dsls[NV15_GPU_SLOTS + 1];
    VkShaderModule                  sm;
    VkResult                        vr;

    memset(b, 0, sizeof(b));
    for (int i = 0; i < 6; i++) {
        b[i].binding         = (uint32_t) i;
        b[i].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        b[i].descriptorCount = 1;
        b[i].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    dl.bindingCount = 6;
    dl.pBindings    = b;
    if (nvk.vkCreateDescriptorSetLayout(g->dev, &dl, NULL, &g->dsl) != VK_SUCCESS)
        return "descriptor layout failed";
    pli.setLayoutCount         = 1;
    pli.pSetLayouts            = &g->dsl;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges    = &pcr;
    if (nvk.vkCreatePipelineLayout(g->dev, &pli, NULL, &g->pl) != VK_SUCCESS)
        return "pipeline layout failed";
    smi.codeSize = sizeof(nv15_gpu_rect_spv);
    smi.pCode    = nv15_gpu_rect_spv;
    if (nvk.vkCreateShaderModule(g->dev, &smi, NULL, &sm) != VK_SUCCESS)
        return "shader module failed";
    cpi.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = sm;
    cpi.stage.pName  = "main";
    cpi.layout       = g->pl;
    vr               = nvk.vkCreateComputePipelines(g->dev, VK_NULL_HANDLE, 1, &cpi, NULL, &g->rect_pipe);
    nvk.vkDestroyShaderModule(g->dev, sm, NULL);
    if (vr != VK_SUCCESS)
        return "rect pipeline failed";
    if (g->has_i64) {
        smi.codeSize = g->has_f64     ? sizeof(nv15_gpu_tri64_spv)
                       : g->safe_math ? sizeof(nv15_gpu_trisafe_spv)
                                      : sizeof(nv15_gpu_tri_spv);
        smi.pCode    = g->has_f64 ? nv15_gpu_tri64_spv : g->safe_math ? nv15_gpu_trisafe_spv : nv15_gpu_tri_spv;
        /* TEST_DEBUG: NV15_GPU_SPV=FILE takes the triangle kernel from a SPIR-V file */
        if (getenv("NV15_GPU_SPV")) {
            static uint32_t words[1 << 17];
            FILE           *sf = fopen(getenv("NV15_GPU_SPV"), "rb");
            size_t          nw = sf ? fread(words, 4, sizeof(words) / 4, sf) : 0;

            if (sf)
                fclose(sf);
            if (nw > 5 && nw < sizeof(words) / 4 && words[0] == 0x07230203u) {
                smi.codeSize = nw * 4;
                smi.pCode    = words;
            }
            g->log("NV15 GPU: triangle kernel file %s: %u words\n", getenv("NV15_GPU_SPV"), (unsigned) nw);
        }
        if (nvk.vkCreateShaderModule(g->dev, &smi, NULL, &sm) == VK_SUCCESS) {
            cpi.stage.module = sm;
            if (nvk.vkCreateComputePipelines(g->dev, VK_NULL_HANDLE, 1, &cpi, NULL, &g->tri_pipe) != VK_SUCCESS)
                g->tri_pipe = VK_NULL_HANDLE;
            else {
                /* the same kernel with specialisation constant 0, STENCIL_ON, false */
                VkSpecializationMapEntry me  = { 0, 0, sizeof(VkBool32) };
                VkBool32                 off = VK_FALSE;
                VkSpecializationInfo     spi = { 1, &me, sizeof(off), &off };

                cpi.stage.pSpecializationInfo = &spi;
                if (nvk.vkCreateComputePipelines(g->dev, VK_NULL_HANDLE, 1, &cpi, NULL, &g->tri_pipe_ns) != VK_SUCCESS)
                    g->tri_pipe_ns = VK_NULL_HANDLE;
                cpi.stage.pSpecializationInfo = NULL;
            }
            nvk.vkDestroyShaderModule(g->dev, sm, NULL);
        }
        if (!g->tri_pipe)
            g->log("NV15 GPU: triangle pipeline failed; triangles stay on the render workers\n");
    } else
        g->log("NV15 GPU: device has no shaderInt64; triangles stay on the render workers\n");

    dpi.maxSets       = NV15_GPU_SLOTS + 1;
    dpi.poolSizeCount = 1;
    dpi.pPoolSizes    = &ps;
    if (nvk.vkCreateDescriptorPool(g->dev, &dpi, NULL, &g->dpool) != VK_SUCCESS)
        return "descriptor pool failed";
    for (int k = 0; k <= NV15_GPU_SLOTS; k++)
        dsls[k] = g->dsl;
    dai.descriptorPool     = g->dpool;
    dai.descriptorSetCount = NV15_GPU_SLOTS + 1;
    dai.pSetLayouts        = dsls;
    if (nvk.vkAllocateDescriptorSets(g->dev, &dai, g->ds) != VK_SUCCESS)
        return "descriptor set failed";
    for (int k = 0; k <= NV15_GPU_SLOTS; k++) {
        /* the rect kernel's set binds slot 0's triangle buffers, which it never reads */
        int      t       = (k == NV15_GPU_SLOTS) ? 0 : k;
        VkBuffer bufs[6] = { g->vbuf, g->rbuf, g->tbuf[t], g->sbuf[t], g->cbuf[t], g->bbuf[t] };

        memset(wr, 0, sizeof(wr));
        for (int i = 0; i < 6; i++) {
            bi[i].buffer          = bufs[i];
            bi[i].offset          = 0;
            bi[i].range           = VK_WHOLE_SIZE;
            wr[i].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wr[i].dstSet          = g->ds[k];
            wr[i].dstBinding      = (uint32_t) i;
            wr[i].descriptorCount = 1;
            wr[i].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            wr[i].pBufferInfo     = &bi[i];
        }
        nvk.vkUpdateDescriptorSets(g->dev, 6, wr, 0, NULL);
    }
    return NULL;
}

static const char *
nv_commands(nv15_gpu_t *g)
{
    VkCommandPoolCreateInfo     cpi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    VkFenceCreateInfo           fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };

    cpi.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpi.queueFamilyIndex = g->qfam;
    if (nvk.vkCreateCommandPool(g->dev, &cpi, NULL, &g->cpool) != VK_SUCCESS)
        return "command pool failed";
    cai.commandPool        = g->cpool;
    cai.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = NV15_GPU_SLOTS + 1;
    if (nvk.vkAllocateCommandBuffers(g->dev, &cai, g->cb) != VK_SUCCESS)
        return "command buffer failed";
    for (int k = 0; k <= NV15_GPU_SLOTS; k++)
        if (nvk.vkCreateFence(g->dev, &fci, NULL, &g->fence[k]) != VK_SUCCESS)
            return "fence failed";
    /* two timestamps a slot; without them the timing has host times only */
    if (g->ts_mask && g->ts_ns > 0.0) {
        VkQueryPoolCreateInfo qpi = { VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };

        qpi.queryType  = VK_QUERY_TYPE_TIMESTAMP;
        qpi.queryCount = 2 * (NV15_GPU_SLOTS + 1);
        if (nvk.vkCreateQueryPool(g->dev, &qpi, NULL, &g->qpool) != VK_SUCCESS)
            g->qpool = VK_NULL_HANDLE;
    }
    return NULL;
}

/* Timestamp before the dispatch of slot k; NV15_GPU_SLOTS is the rect kernel's. */
static void
nv_ts_begin(nv15_gpu_t *g, VkCommandBuffer cb, int k)
{
    if (!g->qpool)
        return;
    nvk.vkCmdResetQueryPool(cb, g->qpool, 2 * k, 2);
    nvk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g->qpool, 2 * k);
}

static void
nv_ts_end(nv15_gpu_t *g, VkCommandBuffer cb, int k)
{
    if (g->qpool)
        nvk.vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g->qpool, 2 * k + 1);
}

/* After the fence of slot k: count one dispatch of kind w, 0 triangles or 1 rects, that waited t_wait ns. */
static void
nv_ts_done(nv15_gpu_t *g, int k, int w, uint64_t t_wait)
{
    uint64_t now = nv_now(), lat = now - g->sub_ns[k], ts[2];

    g->p_n[w]++;
    g->p_lat[w] += lat;
    if (lat > g->p_lat_max[w])
        g->p_lat_max[w] = lat;
    g->p_wait[w] += t_wait;
    g->dev_last[k] = 0;
    if (g->qpool
        && nvk.vkGetQueryPoolResults(g->dev, g->qpool, 2 * k, 2, sizeof(ts), ts, sizeof(ts[0]), VK_QUERY_RESULT_64_BIT)
               == VK_SUCCESS) {
        uint64_t d = (uint64_t) ((double) ((ts[1] - ts[0]) & g->ts_mask) * g->ts_ns);

        g->dev_last[k] = d;
        g->p_dev[w] += d;
        g->p_dev_n[w]++;
        if (d > g->p_dev_max[w])
            g->p_dev_max[w] = d;
    }
}

static void
nv_destroy(nv15_gpu_t *g)
{
    if (g->dev) {
        nvk.vkDeviceWaitIdle(g->dev);
        for (int k = 0; k <= NV15_GPU_SLOTS; k++)
            if (g->fence[k])
                nvk.vkDestroyFence(g->dev, g->fence[k], NULL);
        if (g->cpool)
            nvk.vkDestroyCommandPool(g->dev, g->cpool, NULL);
        if (g->qpool)
            nvk.vkDestroyQueryPool(g->dev, g->qpool, NULL);
        if (g->dpool)
            nvk.vkDestroyDescriptorPool(g->dev, g->dpool, NULL);
        if (g->rect_pipe)
            nvk.vkDestroyPipeline(g->dev, g->rect_pipe, NULL);
        if (g->tri_pipe)
            nvk.vkDestroyPipeline(g->dev, g->tri_pipe, NULL);
        if (g->tri_pipe_ns)
            nvk.vkDestroyPipeline(g->dev, g->tri_pipe_ns, NULL);
        for (int k = 0; k < NV15_GPU_SLOTS; k++) {
            if (g->tbuf[k])
                nvk.vkDestroyBuffer(g->dev, g->tbuf[k], NULL);
            if (g->tmem[k])
                nvk.vkFreeMemory(g->dev, g->tmem[k], NULL);
            if (g->sbuf[k])
                nvk.vkDestroyBuffer(g->dev, g->sbuf[k], NULL);
            if (g->smem[k])
                nvk.vkFreeMemory(g->dev, g->smem[k], NULL);
            if (g->cbuf[k])
                nvk.vkDestroyBuffer(g->dev, g->cbuf[k], NULL);
            if (g->cmem[k])
                nvk.vkFreeMemory(g->dev, g->cmem[k], NULL);
            if (g->bbuf[k])
                nvk.vkDestroyBuffer(g->dev, g->bbuf[k], NULL);
            if (g->bmem[k])
                nvk.vkFreeMemory(g->dev, g->bmem[k], NULL);
        }
        if (g->pl)
            nvk.vkDestroyPipelineLayout(g->dev, g->pl, NULL);
        if (g->dsl)
            nvk.vkDestroyDescriptorSetLayout(g->dev, g->dsl, NULL);
        if (g->rbuf)
            nvk.vkDestroyBuffer(g->dev, g->rbuf, NULL);
        if (g->rmem)
            nvk.vkFreeMemory(g->dev, g->rmem, NULL);
        if (g->vbuf)
            nvk.vkDestroyBuffer(g->dev, g->vbuf, NULL);
        if (g->vmem)
            nvk.vkFreeMemory(g->dev, g->vmem, NULL);
        nvk.vkDestroyDevice(g->dev, NULL);
    }
    if (g->inst && nvk.vkDestroyInstance)
        nvk.vkDestroyInstance(g->inst, NULL);
}

/* VRAM back in a malloc block, so svga_close can free it */
static void
nv_unseat(nv15_gpu_t *g, uint8_t **vram, uint32_t vram_size)
{
    uint8_t *p;

    if (!g->vram || *vram != g->vram)
        return;
    p = (uint8_t *) malloc((size_t) vram_size + 4096);
    if (p) {
        memcpy(p, g->vram, vram_size);
        memset(p + vram_size, 0, 4096);
    }
    *vram = p;
    nv_aligned_free(g->vram);
    g->vram = NULL;
}

static void nv_replay(nv15_gpu_t *g, const char *file);

nv15_gpu_t *
nv15_gpu_init(int mode, uint8_t **vram, uint32_t vram_size, nv15_gpu_log_fn log)
{
    nv15_gpu_t *g;
    const char *why = NULL;

    if (mode == NV15_GPU_OFF)
        return NULL;
    if (!nv_vk_open(log)) {
        log("NV15 GPU: off: no Vulkan library; the render workers draw\n");
        return NULL;
    }
    g       = (nv15_gpu_t *) calloc(1, sizeof(*g));
    g->mode = mode;
    g->log  = log;
    for (int k = 0; k < NV15_GPU_SLOTS; k++)
        g->t_sten[k] = 1;
    /* tile lists for the triangle kernel: NV15_GPU_BIN 0 has every tile walk every triangle, 1, the default, walks
       each tile's list in every lane, 2 in chunks of 64 */
    g->bin_mode = getenv("NV15_GPU_BIN") ? atoi(getenv("NV15_GPU_BIN")) : 1;
    g->bin_mode = (g->bin_mode == 1 || g->bin_mode == 2) ? g->bin_mode : 0;
    g->stats    = getenv("NV15_GPU_STATS") ? (atoi(getenv("NV15_GPU_STATS")) != 0) : 0;
    /* 16 KB pages on Apple silicon; the svga core reads 4 KB past the end */
    g->vram_size = vram_size;
    g->map_size  = (vram_size + 4096 + 16383) & ~16383u;
    g->vram      = (uint8_t *) nv_aligned_alloc(16384, g->map_size);
    if (!g->vram) {
        free(g);
        log("NV15 GPU: off: aligned VRAM allocation failed\n");
        return NULL;
    }
    memcpy(g->vram, *vram, vram_size);
    memset(g->vram + vram_size, 0, g->map_size - vram_size);
    if (!(why = nv_instance(g)) && !(why = nv_device_pick(g)) && !(why = nv_device_create(g))
        && !(why = nv_import_vram(g)) && !(why = nv_rect_buffer(g)) && !(why = nv_pipeline(g)))
        why = nv_commands(g);
    if (why) {
        log("NV15 GPU: off: %s; the render workers draw\n", why);
        nv_destroy(g);
        nv_aligned_free(g->vram);
        free(g);
        return NULL;
    }
    if (getenv("NV15_GPU_REPLAY")) {
        /* the device may be stuck now, so nothing of it is freed */
        nv_replay(g, getenv("NV15_GPU_REPLAY"));
        log("NV15 GPU: off: replay run; the render workers draw\n");
        return NULL;
    }
    free(*vram);
    *vram = g->vram;
    log("NV15 GPU: on%s: solid rects%s run as compute dispatches, VRAM imported in place, %u KB, tile lists %d, "
        "path counters %d, host buffers %s\n",
        mode == NV15_GPU_VERIFY ? ", verify" : "",
        !g->tri_pipe     ? ""
        : g->has_f64     ? " and triangles, native doubles,"
        : g->safe_math   ? " and triangles, integer doubles, safe math,"
                         : " and triangles, integer doubles,",
        g->map_size >> 10, g->bin_mode, g->stats, g->host_uncached ? "uncached" : "cached");
    return g;
}

/* Start command buffer cb; each dispatch waits for the shader writes of every earlier one. */
static void
nv_begin(VkCommandBuffer cb)
{
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkMemoryBarrier          mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };

    nvk.vkResetCommandBuffer(cb, 0);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    nvk.vkBeginCommandBuffer(cb, &bi);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    nvk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb,
                             0, NULL, 0, NULL);
}

int
nv15_gpu_rects(nv15_gpu_t *g, const nv15_gpu_rect_t *r, uint32_t n)
{
    VkSubmitInfo             si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkMemoryBarrier          mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    uint32_t                 pc[2];
    uint64_t                 bytes = 0;

    if (!g || !n || n > NV15_GPU_MAX_RECTS)
        return 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t end = (uint64_t) r[i].base + (uint64_t) (r[i].y1 ? r[i].y1 - 1 : 0) * r[i].pitch + r[i].x1b;

        if (r[i].x1b <= r[i].x0b || r[i].y1 <= r[i].y0 || end > g->vram_size
            || (r[i].y1 - r[i].y0 > 1 && r[i].pitch < r[i].x1b)) {
            g->fallbacks++;
            return 0;
        }
        bytes += (uint64_t) (r[i].x1b - r[i].x0b) * (r[i].y1 - r[i].y0);
    }
    memcpy(g->rmap, r, sizeof(*r) * n);
    pc[0] = n;
    pc[1] = g->vram_size >> 2;
    {
        VkCommandBuffer cb = g->cb[NV15_GPU_SLOTS];

        nv_begin(cb);
        nv_ts_begin(g, cb, NV15_GPU_SLOTS);
        nvk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->rect_pipe);
        nvk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->pl, 0, 1, &g->ds[NV15_GPU_SLOTS], 0, NULL);
        nvk.vkCmdPushConstants(cb, g->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
        nvk.vkCmdDispatch(cb, n, 1, 1);
        nv_ts_end(g, cb, NV15_GPU_SLOTS);
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        nvk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0,
                                 NULL, 0, NULL);
        nvk.vkEndCommandBuffer(cb);
        si.commandBufferCount = 1;
        si.pCommandBuffers    = &cb;
        g->sub_ns[NV15_GPU_SLOTS] = nv_now();
        if (nvk.vkQueueSubmit(g->queue, 1, &si, g->fence[NV15_GPU_SLOTS]) != VK_SUCCESS) {
            g->fallbacks++;
            return 0;
        }
        {
            uint64_t t = nv_now();

            nvk.vkWaitForFences(g->dev, 1, &g->fence[NV15_GPU_SLOTS], VK_TRUE, UINT64_MAX);
            nv_ts_done(g, NV15_GPU_SLOTS, 1, nv_now() - t);
        }
        nvk.vkResetFences(g->dev, 1, &g->fence[NV15_GPU_SLOTS]);
    }
    g->batches++;
    g->rects += n;
    g->bytes += bytes;
    if (g->mode == NV15_GPU_VERIFY) {
        /* every byte must hold its pattern byte; the caller then fills on the CPU */
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t y = r[i].y0; y < r[i].y1; y++) {
                uint32_t a = r[i].base + y * r[i].pitch;

                for (uint32_t x = r[i].x0b; x < r[i].x1b; x++) {
                    uint8_t want = (uint8_t) (r[i].pat >> (((a + x) & 3) * 8));

                    if (g->vram[a + x] != want && g->v_bad++ < 8)
                        g->log("NV15 GPU: verify: rect %u row %u byte %u is %02x, want %02x\n", i, y, x,
                               g->vram[a + x], want);
                }
            }
        g->v_bytes += bytes;
        return 0;
    }
    return 1;
}

nv15_gpu_tri_t *
nv15_gpu_tri_buf(nv15_gpu_t *g, int slot)
{
    return (g && g->tri_pipe && slot >= 0 && slot < NV15_GPU_SLOTS) ? g->tmap[slot] : NULL;
}

nv15_gpu_state_t *
nv15_gpu_state_buf(nv15_gpu_t *g, int slot)
{
    return (g && g->tri_pipe && slot >= 0 && slot < NV15_GPU_SLOTS) ? g->smap[slot] : NULL;
}

/* Counting sort of slot's triangles into tile lists; returns the entries, 0 when they do not fit. */
static uint32_t
nv_bin(nv15_gpu_t *g, int slot, uint32_t n, int x0, int y0, uint32_t nx, uint32_t ny)
{
    const nv15_gpu_tri_t *t   = g->tmap[slot];
    uint32_t             *w   = g->bmap[slot];
    uint32_t              nt  = nx * ny, at;
    uint64_t              sum = 0;

    if (!w || nt > NV_BIN_MAX_TILES)
        return 0;
    memset(w, 0, sizeof(uint32_t) * (nt + 1));
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < n; i++) {
            int a = (t[i].x0 - x0) >> 3, b = (t[i].x1 - x0) >> 3, c = (t[i].y0 - y0) >> 3, d = (t[i].y1 - y0) >> 3;

            if (t[i].x1 < t[i].x0 || t[i].y1 < t[i].y0)
                continue;
            a = (a < 0) ? 0 : a, c = (c < 0) ? 0 : c;
            b = (b >= (int) nx) ? (int) nx - 1 : b, d = (d >= (int) ny) ? (int) ny - 1 : d;
            if (b < a || d < c)
                continue;
            if (!pass) {
                sum += (uint64_t) (b - a + 1) * (uint64_t) (d - c + 1);
                if (sum + nt + 1 > NV_BIN_WORDS)
                    return 0;
            }
            for (int ty = c; ty <= d; ty++)
                for (int tx = a; tx <= b; tx++) {
                    if (pass)
                        w[w[ty * nx + tx]++] = i;
                    else
                        w[ty * nx + tx]++;
                }
        }
        if (pass)
            break;
        /* counts to start offsets, the entries right after the offsets */
        at = nt + 1;
        for (uint32_t k = 0; k < nt; k++) {
            uint32_t c = w[k];

            w[k] = at;
            at += c;
        }
        w[nt] = at;
    }
    /* each offset has run to the next tile's start: shift them back by one tile */
    for (uint32_t k = nt; k > 0; k--)
        w[k] = w[k - 1];
    w[0] = nt + 1;
    return sum ? (uint32_t) sum : 1;
}

void
nv15_gpu_tri_stencil(nv15_gpu_t *g, int slot, int on)
{
    if (g && slot >= 0 && slot < NV15_GPU_SLOTS)
        g->t_sten[slot] = on;
}

int
nv15_gpu_tris_submit(nv15_gpu_t *g, int slot, uint32_t n, uint32_t nrec, int x0, int y0, int x1, int y1)
{
    VkSubmitInfo    si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkMemoryBarrier mb = { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
    VkCommandBuffer cb;
    uint32_t        pc[7], nx, ny, ent;

    if (!g || !g->tri_pipe || slot < 0 || slot >= NV15_GPU_SLOTS || !n || n > NV15_GPU_MAX_TRIS
        || nrec > NV15_GPU_MAX_RECS || x1 < x0 || y1 < y0) {
        if (g)
            g->t_fallbacks++;
        return 0;
    }
    cb = g->cb[slot];
    memset(g->cmap[slot], 0, sizeof(uint32_t) * (nrec ? nrec : 1));
    if (g->stats)
        memset(g->cmap[slot] + NV15_GPU_MAX_RECS, 0, sizeof(uint32_t) * NV_NST);
    pc[0] = n;
    pc[1] = g->vram_size - 1;
    pc[2] = (uint32_t) x0;
    pc[3] = (uint32_t) y0;
    nx    = (uint32_t) (x1 - x0 + 8) / 8;
    ny    = (uint32_t) (y1 - y0 + 8) / 8;
    ent   = g->bin_mode ? nv_bin(g, slot, n, x0, y0, nx, ny) : 0;
    pc[4] = nx;
    pc[5] = ent ? (uint32_t) g->bin_mode : 0u;
    pc[6] = g->stats ? (uint32_t) NV15_GPU_MAX_RECS : 0u;
    if (ent) {
        g->p_bin_n++;
        g->p_bin_ent += ent;
    }
    nv_begin(cb);
    nv_ts_begin(g, cb, slot);
    nvk.vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE,
                          (!g->t_sten[slot] && g->tri_pipe_ns) ? g->tri_pipe_ns : g->tri_pipe);
    g->t_sten[slot] = 1;
    nvk.vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, g->pl, 0, 1, &g->ds[slot], 0, NULL);
    nvk.vkCmdPushConstants(cb, g->pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), pc);
    nvk.vkCmdDispatch(cb, nx, ny, 1);
    nv_ts_end(g, cb, slot);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    nvk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL,
                             0, NULL);
    nvk.vkEndCommandBuffer(cb);
    si.commandBufferCount = 1;
    si.pCommandBuffers    = &cb;
    memcpy(g->sub_pc[slot], pc, sizeof(pc));
    g->sub_ny[slot]       = ny;
    g->sub_ns[slot]       = nv_now();
    if (nvk.vkQueueSubmit(g->queue, 1, &si, g->fence[slot]) != VK_SUCCESS) {
        g->t_fallbacks++;
        return 0;
    }
    g->t_nrec[slot] = nrec;
    g->t_batches++;
    g->t_tris += n;
    g->p_tris += n;
    g->p_tiles += (uint64_t) nx * (uint64_t) ny;
    return 1;
}

/* TEST_DEBUG: writes a dispatch that does not finish to nv15_gpu_stuck.bin. */
static void
nv_stuck_dump(nv15_gpu_t *g, int slot)
{
    const uint32_t *pc = g->sub_pc[slot];
    uint32_t        nt = pc[4] * g->sub_ny[slot];
    uint32_t        h[13] = { 0x3531564eu };
    char            path[1024];
    FILE           *f;

    if (g->stuck)
        return;
    path_append_filename(path, usr_path, "nv15_gpu_stuck.bin");
    if (!(f = plat_fopen(path, "wb")))
        return;
    g->stuck = 1;
    memcpy(&h[1], pc, sizeof(g->sub_pc[slot]));
    h[8]  = g->sub_ny[slot];
    h[9]  = (uint32_t) (sizeof(nv15_gpu_tri_t) * pc[0]);
    h[10] = (uint32_t) (sizeof(nv15_gpu_state_t) * NV15_GPU_MAX_STATES);
    h[11] = (pc[5] && g->bmap[slot]) ? 4u * g->bmap[slot][nt] : 0u;
    h[12] = g->vram_size;
    fwrite(h, sizeof(h), 1, f);
    fwrite(g->tmap[slot], h[9], 1, f);
    fwrite(g->smap[slot], h[10], 1, f);
    if (h[11] && h[11] <= 4u * NV_BIN_WORDS)
        fwrite(g->bmap[slot], h[11], 1, f);
    fwrite(g->vram, h[12], 1, f);
    fclose(f);
    g->log("NV15 GPU: slot %d stuck dispatch written: %u triangles, %u x %u tiles from %d,%d, tile lists %u, %u words\n",
           slot, pc[0], pc[4], h[8], (int) pc[2], (int) pc[3], pc[5], h[11] / 4);
}

/* Pixels the slot's dispatch has counted so far: it grows while the kernel runs. */
static uint64_t
nv_slot_px(const nv15_gpu_t *g, int slot)
{
    uint64_t n = 0;

    for (uint32_t i = 0; i < g->t_nrec[slot]; i++)
        n += ((const volatile uint32_t *) g->cmap[slot])[i];
    return n;
}

/* Waits for a submitted fence in slices, logging its state after each slice. Returns early on a lost device. */
static void
nv_fence_wait(nv15_gpu_t *g, int slot)
{
    for (unsigned n = 1;; n++) {
        VkResult r = nvk.vkWaitForFences(g->dev, 1, &g->fence[slot], VK_TRUE, NV_FENCE_SLICE_NS);

        if (r == VK_SUCCESS) {
            if (n > 1)
                g->log("NV15 GPU: slot %d fence done after %u slices\n", slot, n);
            return;
        }
        if (!(n & (n - 1)))
            g->log("NV15 GPU: slot %d fence not done after %u slices of 2 s, wait %d, status %d, %llu pixels counted\n",
                   slot, n, (int) r, (int) nvk.vkGetFenceStatus(g->dev, g->fence[slot]),
                   (unsigned long long) nv_slot_px(g, slot));
        if (n == 2)
            nv_stuck_dump(g, slot);
        if (r != VK_TIMEOUT)
            return;
    }
}

const uint32_t *
nv15_gpu_tris_wait(nv15_gpu_t *g, int slot)
{
    const uint32_t *c = g->cmap[slot];
    uint64_t        t = nv_now();

    nv_fence_wait(g, slot);
    nv_ts_done(g, slot, 0, nv_now() - t);
    nvk.vkResetFences(g->dev, 1, &g->fence[slot]);
    for (uint32_t i = 0; i < g->t_nrec[slot]; i++) {
        g->t_px += c[i];
        g->p_px += c[i];
    }
    if (g->stats)
        for (int i = 0; i < NV_NST; i++)
            g->p_st[i] += c[NV15_GPU_MAX_RECS + i];
    return c;
}

/* TEST_DEBUG: one replay dispatch of n triangles in slot 0, logged after; 0 when it is not done in 8 s. */
static int
nv_replay_one(nv15_gpu_t *g, const char *what, uint32_t i, const nv15_gpu_tri_t *t, uint32_t n, int x0, int y0, int x1,
              int y1)
{
    uint64_t t0 = nv_now();
    VkResult r;

    memcpy(g->tmap[0], t, sizeof(*t) * n);
    if (!nv15_gpu_tris_submit(g, 0, n, NV15_GPU_MAX_RECS, x0, y0, x1, y1)) {
        g->log("NV15 GPU: replay: %s %u not submitted\n", what, i);
        return 1;
    }
    r = nvk.vkWaitForFences(g->dev, 1, &g->fence[0], VK_TRUE, 8000000000ull);
    g->log("NV15 GPU: replay: %s %u, box %d,%d to %d,%d: %s, wait %d, %.1f ms, %llu pixels\n", what, i, x0, y0, x1, y1,
           (r == VK_SUCCESS) ? "done" : "STUCK", (int) r, (double) (nv_now() - t0) / 1e6,
           (unsigned long long) nv_slot_px(g, 0));
    if (r != VK_SUCCESS)
        return 0;
    nvk.vkResetFences(g->dev, 1, &g->fence[0]);
    return 1;
}

/* TEST_DEBUG: NV15_GPU_REPLAY=FILE replays the dispatch nv_stuck_dump wrote, in the way NV15_GPU_REPLAY_HOW names. */
static void
nv_replay(nv15_gpu_t *g, const char *file)
{
    const char     *how = getenv("NV15_GPU_REPLAY_HOW") ? getenv("NV15_GPU_REPLAY_HOW") : "each";
    FILE           *f   = fopen(file, "rb");
    uint32_t        h[13], n;
    nv15_gpu_tri_t *t = NULL;
    int             x0, y0, x1, y1, ok = 1;

    if (!f || !g->tri_pipe || fread(h, sizeof(h), 1, f) != 1 || h[0] != 0x3531564eu || !h[1] || h[1] > NV15_GPU_MAX_TRIS
        || h[9] != sizeof(*t) * h[1] || h[10] != sizeof(nv15_gpu_state_t) * NV15_GPU_MAX_STATES || h[12] != g->vram_size
        || !(t = (nv15_gpu_tri_t *) malloc(h[9])) || fread(t, h[9], 1, f) != 1 || fread(g->smap[0], h[10], 1, f) != 1
        || fseek(f, (long) h[11], SEEK_CUR) || fread(g->vram, h[12], 1, f) != 1) {
        g->log("NV15 GPU: replay: %s is not a stuck dispatch of this build\n", file);
        if (f)
            fclose(f);
        free(t);
        return;
    }
    fclose(f);
    n  = h[1];
    x0 = (int) h[3], y0 = (int) h[4], x1 = x0 + (int) h[5] * 8 - 1, y1 = y0 + (int) h[8] * 8 - 1;
    g->log("NV15 GPU: replay: %u triangles, tile lists %d, %s\n", n, g->bin_mode, how);
    if (!strcmp(how, "each"))
        for (uint32_t i = 0; ok && i < n; i++)
            if (t[i].x1 >= t[i].x0 && t[i].y1 >= t[i].y0)
                ok = nv_replay_one(g, "triangle", i, &t[i], 1, t[i].x0, t[i].y0, t[i].x1, t[i].y1);
    if (!strcmp(how, "grow"))
        for (uint32_t i = 1; ok && i <= n; i++)
            ok = nv_replay_one(g, "first", i, t, i, x0, y0, x1, y1);
    for (uint32_t i = 0; ok && i < (strcmp(how, "all") ? 1u : 5u); i++)
        ok = nv_replay_one(g, "whole batch", i, t, n, x0, y0, x1, y1);
    g->log("NV15 GPU: replay: %s\n", ok ? "every dispatch ended" : "a dispatch did not end");
    free(t);
}

uint64_t
nv15_gpu_device_ns(nv15_gpu_t *g, int slot)
{
    return (g && slot >= 0 && slot <= NV15_GPU_SLOTS) ? g->dev_last[slot] : 0;
}

int
nv15_gpu_tris(nv15_gpu_t *g, int slot, uint32_t n, uint32_t nrec, int x0, int y0, int x1, int y1,
              const uint32_t **counts)
{
    if (!nv15_gpu_tris_submit(g, slot, n, nrec, x0, y0, x1, y1))
        return 0;
    *counts = nv15_gpu_tris_wait(g, slot);
    return 1;
}

void
nv15_gpu_tri_verified(nv15_gpu_t *g, uint64_t bytes, uint64_t bad)
{
    if (!g)
        return;
    g->tv_bytes += bytes;
    g->tv_bad += bad;
}

void
nv15_gpu_stats(nv15_gpu_t *g)
{
    if (!g)
        return;
    g->log("NV15 GPU: %llu rect batches, %llu rects, %llu bytes, %llu fallbacks; verify %llu bytes, %llu bad\n",
           (unsigned long long) g->batches, (unsigned long long) g->rects, (unsigned long long) g->bytes,
           (unsigned long long) g->fallbacks, (unsigned long long) g->v_bytes, (unsigned long long) g->v_bad);
    if (g->tri_pipe)
        g->log("NV15 GPU: %llu triangle batches, %llu triangles, %llu pixels, %llu fallbacks; triangle verify %llu "
               "bytes, %llu bad\n",
               (unsigned long long) g->t_batches, (unsigned long long) g->t_tris, (unsigned long long) g->t_px,
               (unsigned long long) g->t_fallbacks, (unsigned long long) g->tv_bytes, (unsigned long long) g->tv_bad);
}

int
nv15_gpu_perf_text(nv15_gpu_t *g, char *buf, int size)
{
    static const char *const kind[2] = { "tri", "rect" };
    int                      n       = 0;

    if (!g || size <= 0)
        return 0;
    n += snprintf(buf + n, size - n, "gpu.timestamps=%d\n", g->qpool != VK_NULL_HANDLE);
    for (int w = 0; w < 2 && n < size; w++)
        n += snprintf(buf + n, size - n,
                      "gpu.%s.n=%llu\ngpu.%s.submit_to_done_ns=%llu\ngpu.%s.submit_to_done_max_ns=%llu\n"
                      "gpu.%s.fence_wait_ns=%llu\ngpu.%s.device_n=%llu\ngpu.%s.device_ns=%llu\n"
                      "gpu.%s.device_max_ns=%llu\n",
                      kind[w], (unsigned long long) g->p_n[w], kind[w], (unsigned long long) g->p_lat[w], kind[w],
                      (unsigned long long) g->p_lat_max[w], kind[w], (unsigned long long) g->p_wait[w], kind[w],
                      (unsigned long long) g->p_dev_n[w], kind[w], (unsigned long long) g->p_dev[w], kind[w],
                      (unsigned long long) g->p_dev_max[w]);
    if (n < size)
        n += snprintf(buf + n, size - n,
                      "gpu.tri.tris=%llu\ngpu.tri.px=%llu\ngpu.tri.tiles=%llu\ngpu.tri.bin_n=%llu\n"
                      "gpu.tri.bin_entries=%llu\n",
                      (unsigned long long) g->p_tris, (unsigned long long) g->p_px, (unsigned long long) g->p_tiles,
                      (unsigned long long) g->p_bin_n, (unsigned long long) g->p_bin_ent);
    for (int i = 0; g->stats && i < NV_NST && n < size; i++)
        n += snprintf(buf + n, size - n, "gpu.tri.st.%s=%llu\n", nv_st_name[i], (unsigned long long) g->p_st[i]);
    return (n < size) ? n : size - 1;
}

void
nv15_gpu_perf_reset(nv15_gpu_t *g)
{
    if (!g)
        return;
    for (int w = 0; w < 2; w++)
        g->p_n[w] = g->p_lat[w] = g->p_lat_max[w] = g->p_wait[w] = g->p_dev[w] = g->p_dev_max[w] = g->p_dev_n[w] = 0;
    g->p_tris = g->p_px = g->p_tiles = g->p_bin_n = g->p_bin_ent = 0;
    memset(g->p_st, 0, sizeof(g->p_st));
}

void
nv15_gpu_close(nv15_gpu_t *g, uint8_t **vram, uint32_t vram_size)
{
    if (!g)
        return;
    nv15_gpu_stats(g);
    nv_destroy(g);
    nv_unseat(g, vram, vram_size);
    free(g);
}

#else /* no Vulkan headers or no SPIR-V header: the render workers draw */

nv15_gpu_t *
nv15_gpu_init(int mode, uint8_t **vram, uint32_t vram_size, nv15_gpu_log_fn log)
{
    (void) vram;
    (void) vram_size;
    if (mode != NV15_GPU_OFF)
        log("NV15 GPU: off: built without Vulkan headers or the SPIR-V header\n");
    return NULL;
}

int
nv15_gpu_rects(nv15_gpu_t *g, const nv15_gpu_rect_t *r, uint32_t n)
{
    (void) g;
    (void) r;
    (void) n;
    return 0;
}

nv15_gpu_tri_t *
nv15_gpu_tri_buf(nv15_gpu_t *g, int slot)
{
    (void) g;
    (void) slot;
    return NULL;
}

nv15_gpu_state_t *
nv15_gpu_state_buf(nv15_gpu_t *g, int slot)
{
    (void) g;
    (void) slot;
    return NULL;
}

void
nv15_gpu_tri_stencil(nv15_gpu_t *g, int slot, int on)
{
    (void) g;
    (void) slot;
    (void) on;
}

int
nv15_gpu_tris_submit(nv15_gpu_t *g, int slot, uint32_t n, uint32_t nrec, int x0, int y0, int x1, int y1)
{
    (void) g;
    (void) slot;
    (void) n;
    (void) nrec;
    (void) x0;
    (void) y0;
    (void) x1;
    (void) y1;
    return 0;
}

const uint32_t *
nv15_gpu_tris_wait(nv15_gpu_t *g, int slot)
{
    (void) g;
    (void) slot;
    return NULL;
}

uint64_t
nv15_gpu_device_ns(nv15_gpu_t *g, int slot)
{
    (void) g;
    (void) slot;
    return 0;
}

int
nv15_gpu_tris(nv15_gpu_t *g, int slot, uint32_t n, uint32_t nrec, int x0, int y0, int x1, int y1,
              const uint32_t **counts)
{
    (void) g;
    (void) slot;
    (void) n;
    (void) nrec;
    (void) x0;
    (void) y0;
    (void) x1;
    (void) y1;
    (void) counts;
    return 0;
}

void
nv15_gpu_tri_verified(nv15_gpu_t *g, uint64_t bytes, uint64_t bad)
{
    (void) g;
    (void) bytes;
    (void) bad;
}

void
nv15_gpu_stats(nv15_gpu_t *g)
{
    (void) g;
}

int
nv15_gpu_perf_text(nv15_gpu_t *g, char *buf, int size)
{
    (void) g;
    (void) buf;
    (void) size;
    return 0;
}

void
nv15_gpu_perf_reset(nv15_gpu_t *g)
{
    (void) g;
}

void
nv15_gpu_close(nv15_gpu_t *g, uint8_t **vram, uint32_t vram_size)
{
    (void) g;
    (void) vram;
    (void) vram_size;
}

#endif
