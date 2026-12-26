#include "pch.h"
#if defined(_WIN32) && defined(CHI_VULKAN) && defined(CHI_PREVIEW_BUILD)
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include "ChihayaVulkan.h"
#include "Settings.h"
#include <iostream>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace chihaya {
namespace {
RECT chihayaBlitBounds(int w, int h, int sw, int sh, float ratio) {
    float k = fitScale(float(sw), float(sh), float(w), float(h), ratio);
    int dw = std::max(1, int(w * k)), dh = std::max(1, int(h * k));
    int x = (sw - dw) / 2, y = (sh - dh) / 2;
    return {x, y, x + dw, y + dh};
}
void rtVkCheck(VkResult r) {
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("Chihaya Vulkan " + std::to_string(r));
    }
}
}
int chihayaVulkanLayoutProbe() {
    for (float ratio : {0.f, 1.f, 1.5f, 2.f, -1.f}) {
        auto r = chihayaBlitBounds(1280, 720, 1920, 1080, ratio);
        RECT expected{0, 0, 1920, 1080};
        if (ratio == 1 || ratio == -1) {
            expected = {320, 180, 1600, 900};
        }
        if (!EqualRect(&r, &expected)) {
            throw std::runtime_error("Chihaya Vulkan scale limit");
        }
    }
    auto down = chihayaBlitBounds(2560, 1440, 1920, 1080, -1);
    RECT expected{0, 0, 1920, 1080};
    if (!EqualRect(&down, &expected)) {
        throw std::runtime_error("Chihaya Vulkan integer downscale");
    }
    std::cout << Json{{"ok", true}, {"scope", "Chihaya Vulkan blit bounds"}, {"cases", 6},
        {"cuda_model_execution", false}, {"vulkan_device_execution", false}}.dump() << std::endl;
    return 0;
}
struct ChihayaVulkan::Data {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkSurfaceKHR surface{};
    VkQueue queue{};
    VkSwapchainKHR swap{};
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkSemaphore acquired{}, ready{}, consumed{};
    HANDLE readyHandle{}, consumedHandle{};
    VkBuffer buffers[4]{};
    VkDeviceMemory memory[4]{};
    HANDLE handles[4]{};
    VkDeviceSize bytes[4]{};
    std::vector<VkImage> targets;
    std::vector<VkSemaphore> presented;
    VkImage image{};
    VkDeviceMemory imageMemory{};
    VkExtent2D size{};
    uint32_t family{};
    int w{}, h{};
    float ratio{};
    bool pending{}, previous{};
    bool nearest{};
    std::string name;
    ~Data() {
        if (device) {
            vkDeviceWaitIdle(device);
            for (int i = 0; i < 4; ++i) {
                if (handles[i]) {
                    CloseHandle(handles[i]);
                }
                vkDestroyBuffer(device, buffers[i], nullptr);
                vkFreeMemory(device, memory[i], nullptr);
            }
            for (auto s : presented) {
                vkDestroySemaphore(device, s, nullptr);
            }
            if (readyHandle) {
                CloseHandle(readyHandle);
            }
            if (consumedHandle) {
                CloseHandle(consumedHandle);
            }
            vkDestroySemaphore(device, acquired, nullptr);
            vkDestroySemaphore(device, ready, nullptr);
            vkDestroySemaphore(device, consumed, nullptr);
            vkDestroyFence(device, fence, nullptr);
            vkDestroyCommandPool(device, pool, nullptr);
            vkDestroyImage(device, image, nullptr);
            vkFreeMemory(device, imageMemory, nullptr);
            vkDestroySwapchainKHR(device, swap, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) {
            vkDestroySurfaceKHR(instance, surface, nullptr);
        }
        if (instance) {
            vkDestroyInstance(instance, nullptr);
        }
    }
    uint32_t type(uint32_t bits) {
        VkPhysicalDeviceMemoryProperties p{};
        vkGetPhysicalDeviceMemoryProperties(physical, &p);
        for (uint32_t i = 0; i < p.memoryTypeCount; ++i) {
            if ((bits & (1u << i)) && (p.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                return i;
            }
        }
        throw std::runtime_error("Chihaya Vulkan device memory unavailable");
    }
};
ChihayaVulkan::ChihayaVulkan(void *window, const std::array<char, 8> &luid, int w, int h, bool vsync, float ratio, bool nearest)
    : data(std::make_unique<Data>()) {
    auto &a = *data;
    a.w = w;
    a.h = h;
    a.ratio = ratio;
    a.nearest = nearest;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    const char *ext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ic{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ic.pApplicationInfo = &app;
    ic.enabledExtensionCount = 2;
    ic.ppEnabledExtensionNames = ext;
    rtVkCheck(vkCreateInstance(&ic, nullptr, &a.instance));
    VkWin32SurfaceCreateInfoKHR sc{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    sc.hinstance = GetModuleHandleW(nullptr);
    sc.hwnd = static_cast<HWND>(window);
    rtVkCheck(vkCreateWin32SurfaceKHR(a.instance, &sc, nullptr, &a.surface));
    uint32_t n = 0, family = 0;
    rtVkCheck(vkEnumeratePhysicalDevices(a.instance, &n, nullptr));
    std::vector<VkPhysicalDevice> devices(n);
    rtVkCheck(vkEnumeratePhysicalDevices(a.instance, &n, devices.data()));
    for (auto d : devices) {
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
        vkGetPhysicalDeviceProperties2(d, &p);
        if (!id.deviceLUIDValid || std::memcmp(id.deviceLUID, luid.data(), 8)) {
            continue;
        }
        vkGetPhysicalDeviceQueueFamilyProperties(d, &n, nullptr);
        std::vector<VkQueueFamilyProperties> q(n);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &n, q.data());
        for (uint32_t i = 0; i < n; ++i) {
            VkBool32 supported{};
            rtVkCheck(vkGetPhysicalDeviceSurfaceSupportKHR(d, i, a.surface, &supported));
            if (supported && (q[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                a.physical = d;
                a.name = p.properties.deviceName;
                family = i;
                a.family = i;
                break;
            }
        }
        if (a.physical) {
            break;
        }
    }
    if (!a.physical) {
        throw std::runtime_error("Chihaya Vulkan/CUDA adapter LUID mismatch");
    }
    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME};
    rtVkCheck(vkEnumerateDeviceExtensionProperties(a.physical, nullptr, &n, nullptr));
    std::vector<VkExtensionProperties> supported(n);
    rtVkCheck(vkEnumerateDeviceExtensionProperties(a.physical, nullptr, &n, supported.data()));
    for (auto e : extensions) {
        if (!std::ranges::any_of(supported, [&](auto &x) { return std::strcmp(x.extensionName, e) == 0; })) {
            throw std::runtime_error(std::string("Chihaya Vulkan extension unavailable ") + e);
        }
    }
    float priority = 1;
    VkDeviceQueueCreateInfo qc{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qc.queueFamilyIndex = family;
    qc.queueCount = 1;
    qc.pQueuePriorities = &priority;
    VkDeviceCreateInfo dc{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dc.queueCreateInfoCount = 1;
    dc.pQueueCreateInfos = &qc;
    dc.enabledExtensionCount = 3;
    dc.ppEnabledExtensionNames = extensions;
    rtVkCheck(vkCreateDevice(a.physical, &dc, nullptr, &a.device));
    vkGetDeviceQueue(a.device, family, 0, &a.queue);
    auto getMemory = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(vkGetDeviceProcAddr(a.device, "vkGetMemoryWin32HandleKHR"));
    auto getSemaphore = reinterpret_cast<PFN_vkGetSemaphoreWin32HandleKHR>(vkGetDeviceProcAddr(a.device, "vkGetSemaphoreWin32HandleKHR"));
    if (!getMemory || !getSemaphore) {
        throw std::runtime_error("Chihaya Vulkan Win32 export unavailable");
    }
    VkPhysicalDeviceExternalBufferInfo eb{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
    eb.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    eb.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkExternalBufferProperties ep{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    vkGetPhysicalDeviceExternalBufferProperties(a.physical, &eb, &ep);
    if (!(ep.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)) {
        throw std::runtime_error("Chihaya Vulkan buffer export unsupported");
    }
    VkPhysicalDeviceExternalSemaphoreInfo es{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
    es.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkExternalSemaphoreProperties sp{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    vkGetPhysicalDeviceExternalSemaphoreProperties(a.physical, &es, &sp);
    if (!(sp.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT)) {
        throw std::runtime_error("Chihaya Vulkan semaphore export unsupported");
    }
    for (int i = 0; i < 4; ++i) {
        VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
        external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, &external};
        bc.size = VkDeviceSize(w) * h * 4;
        bc.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        rtVkCheck(vkCreateBuffer(a.device, &bc, nullptr, &a.buffers[i]));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(a.device, a.buffers[i], &req);
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.buffer = a.buffers[i];
        VkExportMemoryAllocateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &dedicated};
        exportInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exportInfo};
        alloc.allocationSize = a.bytes[i] = req.size;
        alloc.memoryTypeIndex = a.type(req.memoryTypeBits);
        rtVkCheck(vkAllocateMemory(a.device, &alloc, nullptr, &a.memory[i]));
        rtVkCheck(vkBindBufferMemory(a.device, a.buffers[i], a.memory[i], 0));
        VkMemoryGetWin32HandleInfoKHR hi{VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR};
        hi.memory = a.memory[i];
        hi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        rtVkCheck(getMemory(a.device, &hi, &a.handles[i]));
    }
    VkExportSemaphoreCreateInfo exportSemaphore{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    exportSemaphore.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &exportSemaphore};
    rtVkCheck(vkCreateSemaphore(a.device, &sem, nullptr, &a.ready));
    rtVkCheck(vkCreateSemaphore(a.device, &sem, nullptr, &a.consumed));
    VkSemaphoreGetWin32HandleInfoKHR hi{VK_STRUCTURE_TYPE_SEMAPHORE_GET_WIN32_HANDLE_INFO_KHR};
    hi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
    hi.semaphore = a.ready;
    rtVkCheck(getSemaphore(a.device, &hi, &a.readyHandle));
    hi.semaphore = a.consumed;
    rtVkCheck(getSemaphore(a.device, &hi, &a.consumedHandle));
    sem.pNext = nullptr;
    rtVkCheck(vkCreateSemaphore(a.device, &sem, nullptr, &a.acquired));
    VkSurfaceCapabilitiesKHR caps{};
    rtVkCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(a.physical, a.surface, &caps));
    rtVkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(a.physical, a.surface, &n, nullptr));
    std::vector<VkSurfaceFormatKHR> formats(n);
    rtVkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(a.physical, a.surface, &n, formats.data()));
    auto f = std::ranges::find_if(formats, [](auto x) { return x.format == VK_FORMAT_B8G8R8A8_UNORM; });
    if (f == formats.end() || !(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        throw std::runtime_error("Chihaya Vulkan BGRA presentation unsupported");
    }
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(a.physical, f->format, &fp);
    auto features = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((fp.optimalTilingFeatures & features) != features) {
        throw std::runtime_error("Chihaya Vulkan BGRA blit unsupported");
    }
    VkSwapchainCreateInfoKHR swap{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    swap.surface = a.surface;
    swap.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount) {
        swap.minImageCount = std::min(swap.minImageCount, caps.maxImageCount);
    }
    swap.imageFormat = f->format;
    swap.imageColorSpace = f->colorSpace;
    swap.imageExtent = a.size = caps.currentExtent;
    swap.imageArrayLayers = 1;
    swap.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    swap.preTransform = caps.currentTransform;
    swap.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swap.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        rtVkCheck(vkGetPhysicalDeviceSurfacePresentModesKHR(a.physical, a.surface, &n, nullptr));
        std::vector<VkPresentModeKHR> modes(n);
        rtVkCheck(vkGetPhysicalDeviceSurfacePresentModesKHR(a.physical, a.surface, &n, modes.data()));
        if (std::ranges::find(modes, VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end()) {
            swap.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }
    rtVkCheck(vkCreateSwapchainKHR(a.device, &swap, nullptr, &a.swap));
    rtVkCheck(vkGetSwapchainImagesKHR(a.device, a.swap, &n, nullptr));
    a.targets.resize(n);
    a.presented.resize(n);
    rtVkCheck(vkGetSwapchainImagesKHR(a.device, a.swap, &n, a.targets.data()));
    for (auto &s : a.presented) {
        rtVkCheck(vkCreateSemaphore(a.device, &sem, nullptr, &s));
    }
    VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pc.queueFamilyIndex = family;
    rtVkCheck(vkCreateCommandPool(a.device, &pc, nullptr, &a.pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = a.pool;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ca.commandBufferCount = 1;
    rtVkCheck(vkAllocateCommandBuffers(a.device, &ca, &a.cmd));
    VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fc.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    rtVkCheck(vkCreateFence(a.device, &fc, nullptr, &a.fence));
    // 首次交给 CUDA 前，显式释放所有缓冲的 Vulkan 队列所有权。
    VkCommandBufferBeginInfo first{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    rtVkCheck(vkBeginCommandBuffer(a.cmd, &first));
    for (int i = 0; i < 4; ++i) {
        VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = family;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        b.buffer = a.buffers[i];
        b.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(a.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            0, 0, nullptr, 1, &b, 0, nullptr);
    }
    rtVkCheck(vkEndCommandBuffer(a.cmd));
    VkSubmitInfo init{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    init.commandBufferCount = 1;
    init.pCommandBuffers = &a.cmd;
    rtVkCheck(vkResetFences(a.device, 1, &a.fence));
    rtVkCheck(vkQueueSubmit(a.queue, 1, &init, a.fence));
    rtVkCheck(vkWaitForFences(a.device, 1, &a.fence, VK_TRUE, 5000000000ULL));
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_B8G8R8A8_UNORM;
    image.extent = {unsigned(w), unsigned(h), 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    rtVkCheck(vkCreateImage(a.device, &image, nullptr, &a.image));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(a.device, a.image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = a.type(req.memoryTypeBits);
    rtVkCheck(vkAllocateMemory(a.device, &alloc, nullptr, &a.imageMemory));
    rtVkCheck(vkBindImageMemory(a.device, a.image, a.imageMemory, 0));
}
ChihayaVulkan::~ChihayaVulkan() = default;
std::array<ChihayaCudaImage, 4> ChihayaVulkan::outputs() const {
    std::array<ChihayaCudaImage, 4> out{};
    for (int i = 0; i < 4; ++i) {
        out[i].storage = 1;
        out[i].handle = data->handles[i];
        out[i].allocationBytes = data->bytes[i];
        out[i].pitch = std::uint64_t(data->w) * 4;
        out[i].width = data->w;
        out[i].height = data->h;
        out[i].dedicated = true;
    }
    return out;
}
ChihayaCudaSync ChihayaVulkan::beginGroup() {
    ChihayaCudaSync s;
    if (data->previous) {
        s.wait[s.waitCount++] = {data->consumedHandle, 2, 0};
    }
    s.signal[s.signalCount++] = {data->readyHandle, 2, 0};
    data->pending = true;
    return s;
}
void ChihayaVulkan::present(int slot) {
    auto &a = *data;
    if (slot < 0 || slot >= 4) {
        throw std::runtime_error("Chihaya Vulkan output slot");
    }
    rtVkCheck(vkWaitForFences(a.device, 1, &a.fence, VK_TRUE, 5000000000ULL));
    uint32_t index = 0;
    rtVkCheck(vkAcquireNextImageKHR(a.device, a.swap, 1000000000ULL, a.acquired, VK_NULL_HANDLE, &index));
    rtVkCheck(vkResetCommandBuffer(a.cmd, 0));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    rtVkCheck(vkBeginCommandBuffer(a.cmd, &begin));
    auto transition = [&](VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = src;
        b.dstAccessMask = dst;
        b.oldLayout = from;
        b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(a.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
            0, nullptr, 0, nullptr, 1, &b);
    };
    VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    b.srcAccessMask = 0;
    b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    b.dstQueueFamilyIndex = a.family;
    b.buffer = a.buffers[slot];
    b.size = VK_WHOLE_SIZE;
    // OPAQUE_WIN32 内存由 CUDA 写入，信号量建立外部写入到传输读取的可见性。
    vkCmdPipelineBarrier(a.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
        0, nullptr, 1, &b, 0, nullptr);
    transition(a.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {unsigned(a.w), unsigned(a.h), 1};
    vkCmdCopyBufferToImage(a.cmd, a.buffers[slot], a.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.dstAccessMask = 0;
    b.srcQueueFamilyIndex = a.family;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    vkCmdPipelineBarrier(a.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0, 0, nullptr, 1, &b, 0, nullptr);
    transition(a.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    auto target = a.targets[index];
    transition(target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkClearColorValue black{{0, 0, 0, 1}};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(a.cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    transition(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    auto rect = chihayaBlitBounds(a.w, a.h, int(a.size.width), int(a.size.height), a.ratio);
    VkImageBlit blit{};
    blit.srcSubresource = blit.dstSubresource = copy.imageSubresource;
    blit.srcOffsets[1] = {a.w, a.h, 1};
    blit.dstOffsets[0] = {rect.left, rect.top, 0};
    blit.dstOffsets[1] = {rect.right, rect.bottom, 1};
    VkFilter filter = VK_FILTER_LINEAR;
    if (a.nearest) {
        filter = VK_FILTER_NEAREST;
    }
    vkCmdBlitImage(a.cmd, a.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
    transition(target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        VK_ACCESS_TRANSFER_WRITE_BIT, 0);
    rtVkCheck(vkEndCommandBuffer(a.cmd));
    VkSemaphore waits[] = {a.acquired, a.ready};
    VkPipelineStageFlags stages[] = {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT};
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    if (a.pending) {
        submit.waitSemaphoreCount = 2;
    }
    submit.pWaitSemaphores = waits;
    submit.pWaitDstStageMask = stages;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &a.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &a.presented[index];
    rtVkCheck(vkResetFences(a.device, 1, &a.fence));
    rtVkCheck(vkQueueSubmit(a.queue, 1, &submit, a.fence));
    a.pending = false;
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &a.presented[index];
    present.swapchainCount = 1;
    present.pSwapchains = &a.swap;
    present.pImageIndices = &index;
    rtVkCheck(vkQueuePresentKHR(a.queue, &present));
}
void ChihayaVulkan::finishGroup() {
    auto &a = *data;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    if (a.pending) {
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &a.ready;
        submit.pWaitDstStageMask = &stage;
    }
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &a.consumed;
    rtVkCheck(vkQueueSubmit(a.queue, 1, &submit, VK_NULL_HANDLE));
    a.pending = false;
    a.previous = true;
}
const char *ChihayaVulkan::deviceName() const {
    return data->name.c_str();
}
}
#endif
