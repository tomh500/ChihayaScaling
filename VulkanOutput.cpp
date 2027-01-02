#ifdef _WIN32
#define VK_USE_PLATFORM_WIN32_KHR
#define NOMINMAX
#else
#define VK_USE_PLATFORM_XLIB_KHR
#endif
#include "VulkanOutput.h"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#ifdef CHI_FILTERS
#include "VulkanFilters.h"
#endif
#ifdef _WIN32
#include "VulkanGraph.h"
#include "Frayxel.h"
#include <format>
#include "build/frayxel081-src/native/frayxel_rt_vk.h"
#ifdef _WIN64
static_assert(sizeof(FxRtInputVk) == 104);
#endif
#endif

namespace chihaya {
static void checkVk(VkResult result) {
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("Vulkan " + std::to_string(result));
    }
}
#ifdef _WIN32
// 在本机 RTX 5070 上，单独反复创建和销毁逻辑设备也会每次多出 5 个句柄。
// 仅缓存宿主独占的实例和设备。窗口、交换链、图和所有帧资源仍按会话销毁。
struct VulkanDevice {
    VkInstance instance{};
    VkDevice device{};
    VkPhysicalDevice physical{};
    uint32_t family{};
    ~VulkanDevice() {
        if (device) {
            vkDestroyDevice(device, nullptr);
        }
        if (instance) {
            vkDestroyInstance(instance, nullptr);
        }
    }
};
struct FrayxelVk : Frayxel {
    VkDevice device{};
    FxRtApiVk api{};
    FxRtRecordPhasesVkFn recordPhases{};
    FxRtStreamVk* stream{};
    VkImage images[FX_MAX_OUTPUTS + 1]{};
    VkDeviceMemory memory[FX_MAX_OUTPUTS + 1]{};
    ~FrayxelVk() {
        if (stream) {
            api.destroy(stream);
        }
        for (unsigned i = 0; i < factor; ++i) {
            vkDestroyImage(device,images[i],nullptr);
            vkFreeMemory(device,memory[i],nullptr);
        }
    }
};
#endif
struct VulkanOutput::State {
    VkInstance instance{};
    VkSurfaceKHR surface{};
    VkDevice device{};
    VkQueue queue{};
    VkSwapchainKHR swap{};
    VkExtent2D size{}, input{};
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    unsigned pixelBytes = 4;
    std::string gpuId;
    VkRect2D content{};
    std::vector<VkImage> targets;
    std::vector<VkSemaphore> ready;
    VkSemaphore acquired{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkImage image{};
    VkBuffer upload{};
    VkDeviceMemory gpu{}, host{};
    void* mapped{};
    VkPhysicalDeviceMemoryProperties memory{};
    std::string name;
#ifdef _WIN32
    std::shared_ptr<VulkanDevice> owner;
    VkPhysicalDevice physical{};
    std::unique_ptr<VulkanGraph> graph;
    std::unique_ptr<FrayxelVk> fx;
    const void* previous{};
    int phase{},factor{};
#endif
#ifdef CHI_FILTERS
    std::unique_ptr<VulkanFilters> filters;
#endif
    ~State() {
        if (device) {
            vkDeviceWaitIdle(device);
#ifdef _WIN32
            graph.reset();
            fx.reset();
#endif
#ifdef CHI_FILTERS
            filters.reset();
#endif
            if (mapped) {
                vkUnmapMemory(device,host);
            }
            vkDestroyCommandPool(device,pool,nullptr);
            vkDestroyFence(device,fence,nullptr);
            vkDestroySemaphore(device,acquired,nullptr);
            for (auto s : ready) vkDestroySemaphore(device,s,nullptr);
            vkDestroyBuffer(device,upload,nullptr);
            vkDestroyImage(device,image,nullptr);
            vkFreeMemory(device,gpu,nullptr);
            vkFreeMemory(device,host,nullptr);
            vkDestroySwapchainKHR(device,swap,nullptr);
#ifndef _WIN32
            vkDestroyDevice(device,nullptr);
#endif
        }
        if (surface) {
            vkDestroySurfaceKHR(instance,surface,nullptr);
        }
#ifndef _WIN32
        if (instance) {
            vkDestroyInstance(instance,nullptr);
        }
#endif
    }
    void allocate(VkMemoryRequirements req,VkMemoryPropertyFlags flags,VkDeviceMemory& out) {
        for (uint32_t i=0;i<memory.memoryTypeCount;++i) {
            if ((req.memoryTypeBits & (1u<<i)) && (memory.memoryTypes[i].propertyFlags & flags)==flags) {
                VkMemoryAllocateInfo a{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,req.size,i};
                checkVk(vkAllocateMemory(device,&a,nullptr,&out));
                return;
            }
        }
        throw std::runtime_error("Vulkan memory type unavailable");
    }
};

VulkanOutput::~VulkanOutput() = default;
const char* VulkanOutput::deviceName() const {return state->name.c_str();}
#ifdef _WIN32
const char* VulkanOutput::deviceId() const {
    return state->gpuId.c_str();
}
void VulkanOutput::prepareMode(ScaleFilter filter) {
    if (filter >= ScaleFilter::Enhance) {
        state->filters->pipeline(unsigned(filter) - unsigned(ScaleFilter::Enhance));
    }
}
void VulkanOutput::model(Network& net,const Config& cfg) {
    state->graph=std::make_unique<VulkanGraph>();
    state->graph->init(*state,net,cfg);
}
void VulkanOutput::interpolate(const void* previous,int phase,int factor) {
    state->previous=previous;
    state->phase=phase;
    state->factor=factor;
}
double VulkanOutput::pairMs() const {
    if (state->fx) {
        return state->fx->pair;
    }
    if (state->graph) {
        return state->graph->pair;
    }
    return 0;
}
double VulkanOutput::midMs() const {
    if (state->fx) {
        return state->fx->mid;
    }
    if (state->graph) {
        return state->graph->mid;
    }
    return 0;
}
double VulkanOutput::extraMs() const {
    if (state->graph) {
        return state->graph->extra;
    }
    return 0;
}
void VulkanOutput::selectPhase(int phase) {state->phase=phase;}
uint64_t VulkanOutput::frayxelBytes() const {
    auto& f=*state->fx;
    if (f.api.imageBytes) {
        return f.api.imageBytes(f.stream);
    }
    return 0;
}
bool VulkanOutput::frayxelBalancedActive() const {
    return state->fx->balancedActive;
}
void VulkanOutput::openFrayxel(const Config& c) {
    auto& s=*state;
    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(s.physical,&features);
    if (!features.shaderStorageImageWriteWithoutFormat) {
        throw std::runtime_error("engine.frayxelMode");
    }
    auto& f=*(s.fx=std::make_unique<FrayxelVk>());
    f.device=s.device;
    f.sdk = Frayxel::sdkFor(c.implementationStandard);
    f.load(L"frayxel_vk.dll","fxGetRealtimeApiVulkan",f.api);
    FxRtCaps caps{sizeof caps};
    f.check(f.api.getCaps(s.physical,s.device,s.owner->family,&caps));
    auto cfg=f.options(c,caps,s.input.width,s.input.height);
    f.phaseFunction("fxRecordPhasesVulkan",f.recordPhases);
    int rc = f.api.create(s.physical,s.device,s.owner->family,&cfg,0,&f.stream);
    if (f.retryStandard(rc, cfg, "Frayxel Balanced unsupported on Vulkan GPU; falling back to Standard\n")) {
        rc = f.api.create(s.physical,s.device,s.owner->family,&cfg,0,&f.stream);
    }
    f.created(rc, cfg, f.stream);
    uint32_t flags{};
    auto format = VK_FORMAT_R8G8B8A8_UNORM;
    if (c.nativeHdr) {
        format = VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    f.check(f.api.queryFormat(f.stream,format,&flags));
    if ((flags & 3) != 3) {
        throw std::runtime_error("engine.frayxelMode");
    }
    for (unsigned i = 0; i < f.factor; ++i) {
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType=VK_IMAGE_TYPE_2D;
        ic.format=format;
        ic.extent={s.input.width,s.input.height,1};
        ic.mipLevels=ic.arrayLayers=1;
        ic.samples=VK_SAMPLE_COUNT_1_BIT;
        ic.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (i == 0) {
            ic.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        } else {
            ic.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        }
        if (i == 0) {
            ic.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        }
        checkVk(vkCreateImage(s.device,&ic,nullptr,&f.images[i]));
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(s.device,f.images[i],&req);
        s.allocate(req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,f.memory[i]);
        checkVk(vkBindImageMemory(s.device,f.images[i],f.memory[i],0));
    }
}
unsigned VulkanOutput::frayxel(const void* pixels,double pts,bool reset,double target) {
    auto& s=*state;
    auto& f=*s.fx;
    f.schedule(pts,reset,target);
    checkVk(vkWaitForFences(s.device,1,&s.fence,VK_TRUE,5000000000ULL));
    auto dst=static_cast<uint32_t*>(s.mapped);
    auto src=static_cast<const uint32_t*>(pixels);
    // Windows DIB 给出 BGRA，SDK 的同格式输入和输出统一使用 RGBA8。
    if (s.pixelBytes == 8) {
        std::memcpy(s.mapped,pixels,size_t(s.input.width)*s.input.height*s.pixelBytes);
    } else {
        for (size_t i = 0; i < size_t(s.input.width) * s.input.height; ++i) {
            dst[i] = 0xff000000u | (src[i] & 0xff00u) | ((src[i] & 255) << 16) | ((src[i] >> 16) & 255);
        }
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    checkVk(vkBeginCommandBuffer(s.cmd,&begin));
    auto barrier=[&](unsigned i,VkImageLayout from,VkImageLayout to,VkAccessFlags before,VkAccessFlags after) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.image=f.images[i];
        b.oldLayout=from;
        b.newLayout=to;
        b.srcAccessMask=before;
        b.dstAccessMask=after;
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        vkCmdPipelineBarrier(s.cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             0,0,nullptr,0,nullptr,1,&b);
    };
    constexpr auto write=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier(0,VK_IMAGE_LAYOUT_UNDEFINED,write,0,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    copy.imageExtent={s.input.width,s.input.height,1};
    vkCmdCopyBufferToImage(s.cmd,s.upload,f.images[0],write,1,&copy);
    barrier(0,write,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
    FxRtInputVk in{};
    f.input(in,pts,reset);
    in.width=s.input.width;
    in.height=s.input.height;
    in.format=VK_FORMAT_R8G8B8A8_UNORM;
    if (s.pixelBytes == 8) {
        in.format=VK_FORMAT_R16G16B16A16_SFLOAT;
    }
    in.commands=s.cmd;
    in.current=f.images[0];
    for (unsigned i = 1; i <= f.outputs(); ++i) {
        in.outputs[i-1]=f.images[i];
        barrier(i,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,0,VK_ACCESS_SHADER_WRITE_BIT);
    }
    FxRtResult out{sizeof out};
    int rc=FXRT_OK;
    if (f.adaptive) {
        rc=f.recordPhases(f.stream,&in,&f.phases,&out);
    } else {
        rc=f.api.record(f.stream,&in,&out);
    }
    if (rc < 0) {
        f.check(rc);
    }
    if (rc == FXRT_NOT_READY) {
        checkVk(vkEndCommandBuffer(s.cmd));
        return 0;
    }
    for (unsigned i = 1; i <= f.outputs(); ++i) {
        barrier(i, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                VK_ACCESS_TRANSFER_READ_BIT);
    }
    try {
        checkVk(vkEndCommandBuffer(s.cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=1;
        submit.pCommandBuffers=&s.cmd;
        checkVk(vkResetFences(s.device,1,&s.fence));
        checkVk(vkQueueSubmit(s.queue,1,&submit,s.fence));
    } catch (...) {
        f.api.cancel(f.stream,0);
        throw;
    }
    f.check(f.api.submitted(f.stream,0,s.fence));
    // 呈现也复用这条围栏。先等 GPU 写完并归还 SDK 的槽，才能重置围栏。
    checkVk(vkWaitForFences(s.device,1,&s.fence,VK_TRUE,5000000000ULL));
    f.check(f.api.retire(f.stream,0));
    f.timing(f.api,f.stream);
    return out.validMask & f.mask();
}
const PhasePlan& VulkanOutput::frayxelPlan() const {
    return state->fx->plan;
}
#endif
#ifdef _WIN32
VulkanOutput::VulkanOutput(std::shared_ptr<VulkanDevice>& cache,uintptr_t window,unsigned width,unsigned height,
                           bool vsync,float scale,bool hdr,std::string_view gpu)
#else
VulkanOutput::VulkanOutput(void* display,uintptr_t window,unsigned width,unsigned height,bool vsync,float scale)
#endif
    : state(std::make_unique<State>()) {
    auto& s=*state;
    s.input={width,height};
#ifdef _WIN32
    if (hdr) {
        s.format=VK_FORMAT_R16G16B16A16_SFLOAT;
        s.pixelBytes=8;
    }
#endif
#ifdef _WIN32
    const char* platform=VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#else
    const char* platform=VK_KHR_XLIB_SURFACE_EXTENSION_NAME;
#endif
    const char* extensions[]={VK_KHR_SURFACE_EXTENSION_NAME,platform,VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME};
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
#ifdef _WIN32
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion=VK_API_VERSION_1_1;
    ci.pApplicationInfo=&app;
#endif
    ci.enabledExtensionCount=2;
    ci.ppEnabledExtensionNames=extensions;
#ifdef _WIN32
    uint32_t extensionCount = 0;
    checkVk(vkEnumerateInstanceExtensionProperties(nullptr,&extensionCount,nullptr));
    std::vector<VkExtensionProperties> available(extensionCount);
    checkVk(vkEnumerateInstanceExtensionProperties(nullptr,&extensionCount,available.data()));
    bool colorSpace = std::ranges::any_of(available,[](const auto& extension) {
        return std::strcmp(extension.extensionName,VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME) == 0;
    });
    if (colorSpace) {
        ci.enabledExtensionCount=3;
    } else if (hdr) {
        throw std::runtime_error("engine.frayxelMode");
    }
    if (cache && cache->device && vkDeviceWaitIdle(cache->device) != VK_SUCCESS) {
        cache.reset();
    }
    if (!cache) {
        auto next=std::make_shared<VulkanDevice>();
        checkVk(vkCreateInstance(&ci,nullptr,&next->instance));
        cache=std::move(next);
    }
    s.owner=cache;
    s.instance=cache->instance;
    VkWin32SurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surface.hinstance=GetModuleHandleW(nullptr);
    surface.hwnd=reinterpret_cast<HWND>(window);
    checkVk(vkCreateWin32SurfaceKHR(s.instance,&surface,nullptr,&s.surface));
#else
    checkVk(vkCreateInstance(&ci,nullptr,&s.instance));
    VkXlibSurfaceCreateInfoKHR surface{VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR};
    surface.dpy=static_cast<Display*>(display);
    surface.window=window;
    checkVk(vkCreateXlibSurfaceKHR(s.instance,&surface,nullptr,&s.surface));
#endif
    uint32_t n=0, family=0;
    checkVk(vkEnumeratePhysicalDevices(s.instance,&n,nullptr));
    std::vector<VkPhysicalDevice> devices(n);
    checkVk(vkEnumeratePhysicalDevices(s.instance,&n,devices.data()));
    VkPhysicalDevice physical{};
    int best=-1;
    for (auto candidate:devices) {
#ifdef _WIN32
        if (!gpu.empty() && gpu != "high-performance" && gpu != "low-power") {
            VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
            VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&id};
            vkGetPhysicalDeviceProperties2(candidate,&properties);
            uint64_t luid = 0;
            if (id.deviceLUIDValid) {
                std::memcpy(&luid,id.deviceLUID,sizeof luid);
            }
            if (gpu != std::format("luid:{:016x}",luid) &&
                gpu != std::format("{:04x}:{:04x}",properties.properties.vendorID,properties.properties.deviceID)) {
                continue;
            }
        }
#endif
        vkGetPhysicalDeviceQueueFamilyProperties(candidate,&n,nullptr);
        std::vector<VkQueueFamilyProperties> queues(n);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate,&n,queues.data());
        for (uint32_t i=0;i<n;++i) {
            VkBool32 supported{};
            checkVk(vkGetPhysicalDeviceSurfaceSupportKHR(candidate,i,s.surface,&supported));
            if (!supported || !(queues[i].queueFlags&VK_QUEUE_GRAPHICS_BIT)) {
                continue;
            }
#ifdef _WIN32
            if (!(queues[i].queueFlags&VK_QUEUE_COMPUTE_BIT) || !queues[i].timestampValidBits) {
                continue;
            }
#endif
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(candidate,&props);
            int rank=1;
            if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                rank=3;
            } else if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                rank=2;
            } else if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU) {
                rank=0;
            }
#ifdef _WIN32
            if (gpu == "low-power") {
                if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
                    rank=3;
                } else if (props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                    rank=1;
                }
            }
#endif
            if (rank<=best) {
                break;
            }
            best=rank;
#ifdef _WIN32
            s.physical=candidate;
#endif
            physical=candidate;
            family=i;
            s.name=props.deviceName;
            break;
        }
    }
    if (!physical) {
        throw std::runtime_error("No Vulkan presentation queue");
    }
#ifdef _WIN32
    VkPhysicalDeviceIDProperties selectedId{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 selected{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&selectedId};
    vkGetPhysicalDeviceProperties2(physical,&selected);
    s.gpuId=std::format("{:04x}:{:04x}",selected.properties.vendorID,selected.properties.deviceID);
    if (selectedId.deviceLUIDValid) {
        uint64_t luid=0;
        std::memcpy(&luid,selectedId.deviceLUID,sizeof luid);
        s.gpuId=std::format("luid:{:016x}",luid);
    }
#endif
    vkGetPhysicalDeviceMemoryProperties(physical,&s.memory);
    float priority=1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,nullptr,0,family,1,&priority};
    const char* ext=VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dc.queueCreateInfoCount=dc.enabledExtensionCount=1;
    dc.pQueueCreateInfos=&q;
    dc.ppEnabledExtensionNames=&ext;
#ifdef _WIN32
    // 新窗口可能位于另一块卡上。先照常查询呈现能力，再决定能否复用原队列。
    VkPhysicalDeviceFeatures supported{},enabled{};
    vkGetPhysicalDeviceFeatures(physical,&supported);
    enabled.shaderStorageImageWriteWithoutFormat=supported.shaderStorageImageWriteWithoutFormat;
    dc.pEnabledFeatures=&enabled;
    if (!cache->device || cache->physical != physical || cache->family != family) {
        VkDevice next{};
        checkVk(vkCreateDevice(physical,&dc,nullptr,&next));
        if (cache->device) {
            vkDestroyDevice(cache->device, nullptr);
        }
        cache->device=next;
        cache->physical=physical;
        cache->family=family;
    }
    s.device=cache->device;
#else
    checkVk(vkCreateDevice(physical,&dc,nullptr,&s.device));
#endif
    vkGetDeviceQueue(s.device,family,0,&s.queue);
    VkSurfaceCapabilitiesKHR caps{};
    checkVk(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical,s.surface,&caps));
    checkVk(vkGetPhysicalDeviceSurfaceFormatsKHR(physical,s.surface,&n,nullptr));
    std::vector<VkSurfaceFormatKHR> formats(n);
    checkVk(vkGetPhysicalDeviceSurfaceFormatsKHR(physical,s.surface,&n,formats.data()));
    auto format=s.format;
    auto match=std::find_if(formats.begin(),formats.end(),[&](auto f) {
        if (f.format != format) {
            return false;
        }
        if (s.pixelBytes == 8) {
            return f.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
        }
        return true;
    });
    VkFormatProperties props{};
    vkGetPhysicalDeviceFormatProperties(physical,format,&props);
    constexpr auto blit=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if (match==formats.end() || !(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_DST_BIT) ||
        (props.optimalTilingFeatures&blit)!=blit) {
        throw std::runtime_error("engine.surface");
    }
    VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sc.surface=s.surface;
    sc.minImageCount=caps.minImageCount+1;
    if (caps.maxImageCount) {
        sc.minImageCount=std::min(sc.minImageCount,caps.maxImageCount);
    }
    sc.imageFormat=format;
    sc.imageColorSpace=match->colorSpace;
    sc.imageExtent=s.size=caps.currentExtent;
    auto& area=s.content;
    area.extent=s.size;
    if (scale>0) {
        area.extent.width=std::clamp(uint32_t(width*scale+.5f),1u,s.size.width);
        area.extent.height=std::clamp(uint32_t(height*scale+.5f),1u,s.size.height);
        area.offset={int((s.size.width-area.extent.width)/2),int((s.size.height-area.extent.height)/2)};
    }
    sc.imageArrayLayers=1;
    sc.imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
#ifdef CHI_FILTERS
    sc.imageUsage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
#endif
    sc.preTransform=caps.currentTransform;
    sc.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sc.presentMode=VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        checkVk(vkGetPhysicalDeviceSurfacePresentModesKHR(physical,s.surface,&n,nullptr));
        std::vector<VkPresentModeKHR> modes(n);
        checkVk(vkGetPhysicalDeviceSurfacePresentModesKHR(physical,s.surface,&n,modes.data()));
        if (std::find(modes.begin(),modes.end(),VK_PRESENT_MODE_IMMEDIATE_KHR)!=modes.end()) {
            sc.presentMode=VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }
    checkVk(vkCreateSwapchainKHR(s.device,&sc,nullptr,&s.swap));
    checkVk(vkGetSwapchainImagesKHR(s.device,s.swap,&n,nullptr));
    s.targets.resize(n);
    checkVk(vkGetSwapchainImagesKHR(s.device,s.swap,&n,s.targets.data()));
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    checkVk(vkCreateSemaphore(s.device,&sem,nullptr,&s.acquired));
    s.ready.resize(n);
    for (auto& r:s.ready) checkVk(vkCreateSemaphore(s.device,&sem,nullptr,&r));
    VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,nullptr,VK_FENCE_CREATE_SIGNALED_BIT};
    checkVk(vkCreateFence(s.device,&fc,nullptr,&s.fence));
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,family};
    checkVk(vkCreateCommandPool(s.device,&pc,nullptr,&s.pool));
    VkCommandBufferAllocateInfo ac{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,s.pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    checkVk(vkAllocateCommandBuffers(s.device,&ac,&s.cmd));
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bc.size=VkDeviceSize(width)*height*s.pixelBytes;
    bc.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    checkVk(vkCreateBuffer(s.device,&bc,nullptr,&s.upload));
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(s.device,s.upload,&req);
    s.allocate(req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,s.host);
    checkVk(vkBindBufferMemory(s.device,s.upload,s.host,0));
    checkVk(vkMapMemory(s.device,s.host,0,bc.size,0,&s.mapped));
    VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ic.imageType=VK_IMAGE_TYPE_2D;
    ic.format=format;
    ic.extent={width,height,1};
    ic.mipLevels=ic.arrayLayers=1;
    ic.samples=VK_SAMPLE_COUNT_1_BIT;
    ic.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
#ifdef CHI_FILTERS
    ic.usage|=VK_IMAGE_USAGE_SAMPLED_BIT;
#endif
    checkVk(vkCreateImage(s.device,&ic,nullptr,&s.image));
    vkGetImageMemoryRequirements(s.device,s.image,&req);
    s.allocate(req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,s.gpu);
    checkVk(vkBindImageMemory(s.device,s.image,s.gpu,0));
#ifdef CHI_FILTERS
    s.filters=std::make_unique<VulkanFilters>();
    s.filters->format=s.format;
    s.filters->init(s,physical);
#endif
}

void VulkanOutput::present(const void* bgra,unsigned pitch,ScaleFilter filter,float strength) {
    auto& s=*state;
    bool shader=filter>=ScaleFilter::Enhance;
#ifdef CHI_FILTERS
    if (filter > ScaleFilter::Lanczos) {
        throw std::runtime_error("Invalid Vulkan filter");
    }
#else
    if (shader) {
        throw std::runtime_error("Vulkan filters unavailable");
    }
#endif
    const unsigned row=s.input.width*s.pixelBytes;
    if (!bgra || pitch<row) {
        throw std::runtime_error("Invalid BGRA input");
    }
    checkVk(vkWaitForFences(s.device,1,&s.fence,VK_TRUE,1000000000));
    uint32_t index{};
    checkVk(vkAcquireNextImageKHR(s.device,s.swap,1000000000,s.acquired,VK_NULL_HANDLE,&index));
    if (pitch==row) {
        std::memcpy(s.mapped,bgra,size_t(row)*s.input.height);
    } else {
        for (unsigned y=0;y<s.input.height;++y) {
            std::memcpy(static_cast<char*>(s.mapped)+size_t(row)*y,static_cast<const char*>(bgra)+size_t(pitch)*y,row);
        }
    }
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    checkVk(vkBeginCommandBuffer(s.cmd,&begin));
    auto transition=[&](VkImage image,VkImageLayout from,VkImageLayout to,VkAccessFlags src,VkAccessFlags dst) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.image=image;
        b.srcAccessMask=src;
        b.dstAccessMask=dst;
        b.oldLayout=from;
        b.newLayout=to;
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        VkPipelineStageFlags stage=VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        if (dst==VK_ACCESS_SHADER_READ_BIT) {
            stage=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        } else if (dst) {
            stage=VK_PIPELINE_STAGE_TRANSFER_BIT;
        }
        vkCmdPipelineBarrier(s.cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,stage,0,0,nullptr,0,nullptr,1,&b);
    };
    auto target=s.targets[index];
    constexpr auto write=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,read=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    transition(s.image,VK_IMAGE_LAYOUT_UNDEFINED,write,0,VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    copy.imageExtent={s.input.width,s.input.height,1};
    auto source=s.upload;
#ifdef _WIN32
    if (s.graph) {
        s.graph->timing();
        if (s.previous) {
            source=s.graph->run(s.cmd,s.upload,s.previous,s.phase,s.factor);
            s.previous=nullptr;
        }
    }
#endif
#ifdef _WIN32
    if (s.fx && s.phase) {
        VkImageBlit region{};
        region.srcSubresource=region.dstSubresource=copy.imageSubresource;
        region.srcOffsets[1]=region.dstOffsets[1]={int(s.input.width),int(s.input.height),1};
        vkCmdBlitImage(s.cmd,s.fx->images[s.phase],VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       s.image,write,1,&region,VK_FILTER_NEAREST);
        s.phase=0;
    } else {
#endif
        vkCmdCopyBufferToImage(s.cmd,source,s.image,write,1,&copy);
#ifdef _WIN32
    }
#endif
#ifdef CHI_FILTERS
    if (shader) {
        transition(s.image,write,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT);
        s.filters->draw(s.cmd,index,target,filter,strength);
    } else {
#else
    {
#endif
        transition(s.image,write,read,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        transition(target,VK_IMAGE_LAYOUT_UNDEFINED,write,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit region{};
        region.srcSubresource=region.dstSubresource=copy.imageSubresource;
        region.srcOffsets[1]={int(s.input.width),int(s.input.height),1};
        auto area=s.content;
        if (area.extent.width!=s.size.width || area.extent.height!=s.size.height) {
            VkClearColorValue black{{0,0,0,1}};
            VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            vkCmdClearColorImage(s.cmd,target,write,&black,1,&range);
            transition(target,write,write,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
        }
        region.dstOffsets[0]={area.offset.x,area.offset.y,0};
        region.dstOffsets[1]={area.offset.x+int(area.extent.width),area.offset.y+int(area.extent.height),1};
        VkFilter sample=VK_FILTER_NEAREST;
        if (filter==ScaleFilter::Linear) {
            sample=VK_FILTER_LINEAR;
        }
        vkCmdBlitImage(s.cmd,s.image,read,target,write,1,&region,sample);
        transition(target,write,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0);
    }
    checkVk(vkEndCommandBuffer(s.cmd));
    VkPipelineStageFlags stage=VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (shader) {
        stage=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    }
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO,nullptr,1,&s.acquired,&stage,1,&s.cmd,1,&s.ready[index]};
    checkVk(vkResetFences(s.device,1,&s.fence));
    checkVk(vkQueueSubmit(s.queue,1,&submit,s.fence));
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,nullptr,1,&s.ready[index],1,&s.swap,&index};
    checkVk(vkQueuePresentKHR(s.queue,&present));
}
}
