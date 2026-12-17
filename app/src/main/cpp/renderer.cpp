#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR 1
#endif

#include "renderer.h"
#include "frame_gen.h"
#include "scene.h"
#include "shaders_generated.h"
#include "vk_loader.h"

#include <android/log.h>
#include <volk.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#define LOG_TAG "FaceShipProbe"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#define VK_CHECK(expr)                                                          \
    do {                                                                        \
        const VkResult vkResult_ = (expr);                                      \
        if (vkResult_ != VK_SUCCESS) {                                          \
            throw std::runtime_error(std::string(#expr) + " failed (" +         \
                                     std::to_string(static_cast<int>(vkResult_)) + ")"); \
        }                                                                       \
    } while (0)

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxFrames = 3;
constexpr int kMaxVertices = 4096;
constexpr float kFovY = 56.0f * 3.14159265358979323846f / 180.0f;

int clampMultiplier(int value) {
    return std::max(1, std::min(4, value));
}

struct FrameSync {
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore imageAvailable = VK_NULL_HANDLE;
    VkSemaphore renderDone = VK_NULL_HANDLE;
    bool inUse = false;

    VkBuffer ubo = VK_NULL_HANDLE;
    VkDeviceMemory uboMem = VK_NULL_HANDLE;
    void* uboMap = nullptr;
    VkBuffer vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory vertexMem = VK_NULL_HANDLE;
    void* vertexMap = nullptr;
    VkDescriptorSet uboSet = VK_NULL_HANDLE;
};

struct OffscreenSlot {
    VkImage color = VK_NULL_HANDLE;
    VkDeviceMemory colorMem = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE;

    VkImage motion = VK_NULL_HANDLE;
    VkDeviceMemory motionMem = VK_NULL_HANDLE;
    VkImageView motionView = VK_NULL_HANDLE;

    VkImage depth = VK_NULL_HANDLE;
    VkDeviceMemory depthMem = VK_NULL_HANDLE;
    VkImageView depthView = VK_NULL_HANDLE;

    VkFramebuffer framebuffer = VK_NULL_HANDLE;
};

class Renderer {
public:
    Renderer(ANativeWindow* window, float refreshRate, SharedState* state)
        : window_(window), refreshRate_(refreshRate), state_(state) {}

    void run();

private:
    void createInstanceAndSurface();
    void pickDevice();
    void createDeviceAndQueue();
    void chooseAuxFormats();
    void createSwapchain();
    void createRenderPasses();
    void createGraphicsPipelines();
    void createCommandsAndSync();
    void createBuffers();
    void createOffscreenTargets();
    void createSwapchainFramebuffers();
    void createSamplerAndDescriptors();
    void transitionOffscreenToReadable();

    void loop();
    void recordFrame(int ring, uint32_t imageIndex, bool renderNewReal,
                     int currSlot, int prevSlot, float alpha, uint32_t vertexCount);
    void recordOffscreenOnly(int ring, int currSlot, uint32_t vertexCount);
    void recordBlitPresent(int ring, uint32_t imageIndex, VkImage source, bool sourceExternal);
    bool presentBlit(int& ring, VkImage source, bool sourceExternal, bool realFrame,
                     Clock::time_point& nextPresent, double presentDt,
                     Clock::time_point& windowStart, int& windowPresented, int& windowReal);
    bool ensureBloodframe(int multiplier);
    void stopBloodframe();
    bool hasDeviceExtension(const char* name) const;
    std::string buildInfo() const;
    void updateInfo();
    void cleanup();

    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const;
    void createImageResources(uint32_t width, uint32_t height, VkFormat format,
                              VkImageUsageFlags usage, VkImageAspectFlags aspect,
                              VkImage* image, VkDeviceMemory* memory, VkImageView* view);
    void createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                          VkBuffer* buffer, VkDeviceMemory* memory, void** mapped);
    VkShaderModule createShaderModule(const uint32_t* code, size_t byteSize) const;

    ANativeWindow* window_;
    float refreshRate_;
    SharedState* state_;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa_ = nullptr;
    std::string driverLabel_ = "system";
    std::string driverWarning_;
    std::vector<std::string> availableDeviceExtensions_;
    bool hasAhbExtension_ = false;
    bool blitFormatOk_ = false;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties deviceProps_{};
    VkPhysicalDeviceMemoryProperties memoryProps_{};
    uint8_t deviceUUID_[16] = {};
    uint8_t driverUUID_[16] = {};
    uint32_t queueFamily_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;

    FrameGenConfig config_;
    BloodframeFg bloodframe_;
    bool bloodframeActive_ = false;
    bool bloodframeFailed_ = false;
    bool fgDiagRefreshed_ = false;
    int fgMultiplier_ = 0;
    std::string fgStatus_ = "Starting...";
    std::string fgDiag_;

    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{0, 0};
    std::vector<VkImage> swapImages_;
    std::vector<VkImageView> swapViews_;
    std::vector<VkFramebuffer> swapFramebuffers_;

    VkFormat motionFormat_ = VK_FORMAT_UNDEFINED;
    VkFormat depthFormat_ = VK_FORMAT_UNDEFINED;

    VkRenderPass offscreenPass_ = VK_NULL_HANDLE;
    VkRenderPass compositePass_ = VK_NULL_HANDLE;

    VkDescriptorSetLayout uboSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout texSetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout sceneLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout compositeLayout_ = VK_NULL_HANDLE;
    VkPipeline bgPipeline_ = VK_NULL_HANDLE;
    VkPipeline objPipeline_ = VK_NULL_HANDLE;
    VkPipeline compositePipeline_ = VK_NULL_HANDLE;

    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 2> compositeSets_{};
    std::array<FrameSync, kMaxFrames> frames_{};
    std::array<OffscreenSlot, 2> slots_{};
};

// ------------------------------------------------------------------ init A

void Renderer::createInstanceAndSurface() {
    const DriverSelection selection = state_->getDriverSelection();
    const LoadedDriver loaded = loadVulkanDriver(selection);
    gipa_ = loaded.gipa;
    if (gipa_ == nullptr) {
        throw std::runtime_error("Vulkan loader unavailable: " + loaded.error);
    }
    const VkResult volkResult = volkInitializeCustom(gipa_);
    if (volkResult != VK_SUCCESS) {
        throw std::runtime_error("volkInitializeCustom failed (" +
                                 std::to_string(static_cast<int>(volkResult)) + ")");
    }
    driverLabel_ = loaded.label;
    driverWarning_ = loaded.usingCustom ? std::string() : loaded.error;
    if (loaded.usingCustom) {
        LOGI("Using custom Vulkan driver: %s", driverLabel_.c_str());
    } else if (!driverWarning_.empty()) {
        LOGE("Custom driver unavailable, using system: %s", driverWarning_.c_str());
    }

    uint32_t loaderVersion = VK_API_VERSION_1_0;
    auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        gipa_(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    if (enumerateVersion != nullptr) {
        enumerateVersion(&loaderVersion);
    }

    uint32_t instanceVersion = VK_API_VERSION_1_1;
    if (loaderVersion >= VK_API_VERSION_1_3) {
        instanceVersion = VK_API_VERSION_1_3;
    } else if (loaderVersion >= VK_API_VERSION_1_2) {
        instanceVersion = VK_API_VERSION_1_2;
    } else if (loaderVersion >= VK_API_VERSION_1_1) {
        instanceVersion = VK_API_VERSION_1_1;
    } else {
        instanceVersion = loaderVersion;
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "FaceShip Probe";
    app.applicationVersion = 1;
    app.pEngineName = "FaceShip Probe";
    app.engineVersion = 1;
    app.apiVersion = instanceVersion;

    const char* extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };

    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = 2;
    ci.ppEnabledExtensionNames = extensions;
    VK_CHECK(vkCreateInstance(&ci, nullptr, &instance_));
    volkLoadInstance(instance_);

    VkAndroidSurfaceCreateInfoKHR surfaceInfo{};
    surfaceInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    surfaceInfo.window = window_;
    VK_CHECK(vkCreateAndroidSurfaceKHR(instance_, &surfaceInfo, nullptr, &surface_));
}

void Renderer::pickDevice() {
    uint32_t deviceCount = 0;
    VK_CHECK(vkEnumeratePhysicalDevices(instance_, &deviceCount, nullptr));
    if (deviceCount == 0) {
        throw std::runtime_error("No Vulkan physical device");
    }
    std::vector<VkPhysicalDevice> devices(deviceCount);
    VK_CHECK(vkEnumeratePhysicalDevices(instance_, &deviceCount, devices.data()));

    for (VkPhysicalDevice candidate : devices) {
        uint32_t extensionCount = 0;
        VK_CHECK(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, nullptr));
        std::vector<VkExtensionProperties> extensions(extensionCount);
        VK_CHECK(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, extensions.data()));
        bool hasSwapchain = false;
        std::vector<std::string> names;
        for (const VkExtensionProperties& ext : extensions) {
            names.emplace_back(ext.extensionName);
            if (std::strcmp(ext.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
                hasSwapchain = true;
            }
        }
        if (!hasSwapchain) {
            continue;
        }

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        for (uint32_t i = 0; i < familyCount; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
                continue;
            }
            VkBool32 present = VK_FALSE;
            VK_CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &present));
            if (present == VK_TRUE) {
                physicalDevice_ = candidate;
                queueFamily_ = i;
                availableDeviceExtensions_ = std::move(names);
                break;
            }
        }
        if (physicalDevice_ != VK_NULL_HANDLE) {
            break;
        }
    }

    if (physicalDevice_ == VK_NULL_HANDLE) {
        throw std::runtime_error("No Vulkan device with graphics + present support");
    }
    vkGetPhysicalDeviceProperties(physicalDevice_, &deviceProps_);
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memoryProps_);

    VkPhysicalDeviceIDProperties idProps{};
    idProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &idProps;
    if (deviceProps_.apiVersion >= VK_API_VERSION_1_1 && vkGetPhysicalDeviceProperties2 != nullptr) {
        vkGetPhysicalDeviceProperties2(physicalDevice_, &props2);
        std::memcpy(deviceUUID_, idProps.deviceUUID, 16);
        std::memcpy(driverUUID_, idProps.driverUUID, 16);
    }

    LOGI("Picked GPU: %s (Vulkan %u.%u.%u)", deviceProps_.deviceName,
         VK_API_VERSION_MAJOR(deviceProps_.apiVersion),
         VK_API_VERSION_MINOR(deviceProps_.apiVersion),
         VK_API_VERSION_PATCH(deviceProps_.apiVersion));
}

bool Renderer::hasDeviceExtension(const char* name) const {
    for (const std::string& ext : availableDeviceExtensions_) {
        if (ext == name) {
            return true;
        }
    }
    return false;
}

void Renderer::createDeviceAndQueue() {
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = queueFamily_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    std::vector<const char*> extensions;
    extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    const char* optionalExtensions[] = {
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
    };
    for (const char* name : optionalExtensions) {
        if (hasDeviceExtension(name)) {
            extensions.push_back(name);
        }
    }
    hasAhbExtension_ = hasDeviceExtension(
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME);

    VkPhysicalDeviceFeatures enabledFeatures{};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext = nullptr;
    // Setting pEnabledFeatures to non-null keeps validation happy on API 1.0/1.1 devices.
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    dci.ppEnabledExtensionNames = extensions.data();
    dci.pEnabledFeatures = &enabledFeatures;
    VK_CHECK(vkCreateDevice(physicalDevice_, &dci, nullptr, &device_));
    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);
}

void Renderer::chooseAuxFormats() {
    auto supports = [this](VkFormat format, VkFormatFeatureFlags required) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice_, format, &props);
        return (props.optimalTilingFeatures & required) == required;
    };

    const VkFormatFeatureFlags motionNeed =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    const VkFormat motionCandidates[] = {
        VK_FORMAT_R16G16_SFLOAT,
        VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_FORMAT_R32G32_SFLOAT,
    };
    motionFormat_ = VK_FORMAT_UNDEFINED;
    for (VkFormat format : motionCandidates) {
        if (supports(format, motionNeed)) {
            motionFormat_ = format;
            break;
        }
    }
    if (motionFormat_ == VK_FORMAT_UNDEFINED) {
        throw std::runtime_error("No renderable RG motion-vector format");
    }

    const VkFormat depthCandidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM,
    };
    depthFormat_ = VK_FORMAT_UNDEFINED;
    for (VkFormat format : depthCandidates) {
        if (supports(format, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
            depthFormat_ = format;
            break;
        }
    }
    if (depthFormat_ == VK_FORMAT_UNDEFINED) {
        throw std::runtime_error("No depth attachment format");
    }
}

void Renderer::createSwapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps));

    uint32_t formatCount = 0;
    VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, nullptr));
    if (formatCount == 0) {
        throw std::runtime_error("Surface has no formats");
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, formats.data()));

    VkSurfaceFormatKHR chosen = formats[0];
    bool foundPreferred = false;
    const VkFormat preferredFormats[] = {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM};
    for (VkFormat preferred : preferredFormats) {
        for (const VkSurfaceFormatKHR& f : formats) {
            if (f.format == preferred) {
                chosen = f;
                foundPreferred = true;
                break;
            }
        }
        if (foundPreferred) {
            break;
        }
    }
    swapchainFormat_ = chosen.format;
    VkFormatProperties swapFormatProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice_, swapchainFormat_, &swapFormatProps);
    const VkFormatFeatureFlags swapFeatures = swapFormatProps.optimalTilingFeatures;
    const VkFormatFeatureFlags blitNeed = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                          VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
                                          VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                                          VK_FORMAT_FEATURE_BLIT_DST_BIT;
    blitFormatOk_ = (swapFeatures & blitNeed) == blitNeed;

    uint32_t modeCount = 0;
    VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, nullptr));
    std::vector<VkPresentModeKHR> modes(modeCount);
    if (modeCount > 0) {
        VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, modes.data()));
    }
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    for (VkPresentModeKHR mode : modes) {
        if (mode == VK_PRESENT_MODE_FIFO_KHR) {
            presentMode = mode;
            break;
        }
    }

    if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0 && caps.currentExtent.height > 0) {
        extent_ = caps.currentExtent;
    } else {
        const int winW = ANativeWindow_getWidth(window_);
        const int winH = ANativeWindow_getHeight(window_);
        if (winW <= 0 || winH <= 0) {
            throw std::runtime_error("Surface has zero size");
        }
        extent_.width = static_cast<uint32_t>(winW);
        extent_.height = static_cast<uint32_t>(winH);
        extent_.width = std::max(caps.minImageExtent.width, std::min(caps.maxImageExtent.width, extent_.width));
        extent_.height = std::max(caps.minImageExtent.height, std::min(caps.maxImageExtent.height, extent_.height));
    }

    uint32_t imageCount = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) == 0) {
        const VkCompositeAlphaFlagBitsKHR fallbacks[] = {
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        };
        for (VkCompositeAlphaFlagBitsKHR flag : fallbacks) {
            if ((caps.supportedCompositeAlpha & flag) != 0) {
                compositeAlpha = flag;
                break;
            }
        }
    }

    VkSwapchainCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.surface = surface_;
    ci.minImageCount = imageCount;
    ci.imageFormat = chosen.format;
    ci.imageColorSpace = chosen.colorSpace;
    ci.imageExtent = extent_;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                    (blitFormatOk_ ? VK_IMAGE_USAGE_TRANSFER_DST_BIT : 0);
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = compositeAlpha;
    ci.presentMode = presentMode;
    ci.clipped = VK_TRUE;
    VK_CHECK(vkCreateSwapchainKHR(device_, &ci, nullptr, &swapchain_));

    uint32_t actualImages = 0;
    VK_CHECK(vkGetSwapchainImagesKHR(device_, swapchain_, &actualImages, nullptr));
    swapImages_.resize(actualImages);
    VK_CHECK(vkGetSwapchainImagesKHR(device_, swapchain_, &actualImages, swapImages_.data()));

    swapViews_.resize(actualImages, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < actualImages; ++i) {
        VkImageViewCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vi.image = swapImages_[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = swapchainFormat_;
        vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vi.subresourceRange.baseMipLevel = 0;
        vi.subresourceRange.levelCount = 1;
        vi.subresourceRange.baseArrayLayer = 0;
        vi.subresourceRange.layerCount = 1;
        VK_CHECK(vkCreateImageView(device_, &vi, nullptr, &swapViews_[i]));
    }
    LOGI("Swapchain: %ux%u, format %d, images %u", extent_.width, extent_.height,
         static_cast<int>(swapchainFormat_), actualImages);
}

// ------------------------------------------------------------------ init B

void Renderer::createRenderPasses() {
    // Offscreen pass: HDR-ish color (swapchain format), motion vectors, depth.
    VkAttachmentDescription att[3]{};
    att[0].format = swapchainFormat_;
    att[0].samples = VK_SAMPLE_COUNT_1_BIT;
    att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[0].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    att[1].format = motionFormat_;
    att[1].samples = VK_SAMPLE_COUNT_1_BIT;
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att[1].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    att[2].format = depthFormat_;
    att[2].samples = VK_SAMPLE_COUNT_1_BIT;
    att[2].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att[2].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[2].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[2].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[2].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    att[2].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRefs[2] = {
        {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
    };
    VkAttachmentReference depthRef{2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 2;
    sub.pColorAttachments = colorRefs;
    sub.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency deps[2]{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = 0;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rp.attachmentCount = 3;
    rp.pAttachments = att;
    rp.subpassCount = 1;
    rp.pSubpasses = &sub;
    rp.dependencyCount = 2;
    rp.pDependencies = deps;
    VK_CHECK(vkCreateRenderPass(device_, &rp, nullptr, &offscreenPass_));

    // Composite pass: draws to a swapchain image and hands it to the compositor.
    VkAttachmentDescription color{};
    color.format = swapchainFormat_;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription compSub{};
    compSub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    compSub.colorAttachmentCount = 1;
    compSub.pColorAttachments = &colorRef;

    VkSubpassDependency compDep{};
    compDep.srcSubpass = VK_SUBPASS_EXTERNAL;
    compDep.dstSubpass = 0;
    compDep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    compDep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    compDep.srcAccessMask = 0;
    compDep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo compRp{};
    compRp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    compRp.attachmentCount = 1;
    compRp.pAttachments = &color;
    compRp.subpassCount = 1;
    compRp.pSubpasses = &compSub;
    compRp.dependencyCount = 1;
    compRp.pDependencies = &compDep;
    VK_CHECK(vkCreateRenderPass(device_, &compRp, nullptr, &compositePass_));
}

VkShaderModule Renderer::createShaderModule(const uint32_t* code, size_t byteSize) const {
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = byteSize;
    ci.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    VK_CHECK(vkCreateShaderModule(device_, &ci, nullptr, &module));
    return module;
}

void Renderer::createGraphicsPipelines() {
    // Descriptor layouts.
    VkDescriptorSetLayoutBinding uboBinding{};
    uboBinding.binding = 0;
    uboBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboBinding.descriptorCount = 1;
    uboBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo uboCi{};
    uboCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    uboCi.bindingCount = 1;
    uboCi.pBindings = &uboBinding;
    VK_CHECK(vkCreateDescriptorSetLayout(device_, &uboCi, nullptr, &uboSetLayout_));

    VkDescriptorSetLayoutBinding texBindings[4]{};
    for (int i = 0; i < 4; ++i) {
        texBindings[i].binding = static_cast<uint32_t>(i);
        texBindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        texBindings[i].descriptorCount = 1;
        texBindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo texCi{};
    texCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    texCi.bindingCount = 4;
    texCi.pBindings = texBindings;
    VK_CHECK(vkCreateDescriptorSetLayout(device_, &texCi, nullptr, &texSetLayout_));

    VkPipelineLayoutCreateInfo sceneLayoutCi{};
    sceneLayoutCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    sceneLayoutCi.setLayoutCount = 1;
    sceneLayoutCi.pSetLayouts = &uboSetLayout_;
    VK_CHECK(vkCreatePipelineLayout(device_, &sceneLayoutCi, nullptr, &sceneLayout_));

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset = 0;
    pushRange.size = 16;
    VkPipelineLayoutCreateInfo compLayoutCi{};
    compLayoutCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    compLayoutCi.setLayoutCount = 1;
    compLayoutCi.pSetLayouts = &texSetLayout_;
    compLayoutCi.pushConstantRangeCount = 1;
    compLayoutCi.pPushConstantRanges = &pushRange;
    VK_CHECK(vkCreatePipelineLayout(device_, &compLayoutCi, nullptr, &compositeLayout_));

    const VkShaderModule bgVert = createShaderModule(kBgVertSpv, sizeof(kBgVertSpv));
    const VkShaderModule bgFrag = createShaderModule(kBgFragSpv, sizeof(kBgFragSpv));
    const VkShaderModule sceneVert = createShaderModule(kSceneVertSpv, sizeof(kSceneVertSpv));
    const VkShaderModule sceneFrag = createShaderModule(kSceneFragSpv, sizeof(kSceneFragSpv));
    const VkShaderModule compVert = createShaderModule(kCompVertSpv, sizeof(kCompVertSpv));
    const VkShaderModule compFrag = createShaderModule(kCompFragSpv, sizeof(kCompFragSpv));

    auto buildScenePipeline = [this](bool background, VkShaderModule vs, VkShaderModule fs,
                                     VkPipeline* output) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vs;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fs;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(fs::Vertex);
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        VkVertexInputAttributeDescription attrs[4]{};
        attrs[0].location = 0; attrs[0].binding = 0; attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT; attrs[0].offset = 0;
        attrs[1].location = 1; attrs[1].binding = 0; attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT; attrs[1].offset = 12;
        attrs[2].location = 2; attrs[2].binding = 0; attrs[2].format = VK_FORMAT_R32G32B32_SFLOAT; attrs[2].offset = 24;
        attrs[3].location = 3; attrs[3].binding = 0; attrs[3].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[3].offset = 36;

        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        if (!background) {
            vi.vertexBindingDescriptionCount = 1;
            vi.pVertexBindingDescriptions = &binding;
            vi.vertexAttributeDescriptionCount = 4;
            vi.pVertexAttributeDescriptions = attrs;
        }

        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        ia.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.depthClampEnable = VK_FALSE;
        rs.rasterizerDiscardEnable = VK_FALSE;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.depthBiasEnable = VK_FALSE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ms.sampleShadingEnable = VK_FALSE;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = background ? VK_FALSE : VK_TRUE;
        ds.depthWriteEnable = background ? VK_FALSE : VK_TRUE;
        ds.depthCompareOp = background ? VK_COMPARE_OP_ALWAYS : VK_COMPARE_OP_LESS_OR_EQUAL;
        ds.depthBoundsTestEnable = VK_FALSE;
        ds.stencilTestEnable = VK_FALSE;

        VkPipelineColorBlendAttachmentState blend[2]{};
        blend[0].blendEnable = VK_FALSE;
        blend[0].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                  VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        blend[1].blendEnable = VK_FALSE;
        blend[1].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.logicOpEnable = VK_FALSE;
        cb.attachmentCount = 2;
        cb.pAttachments = blend;

        const VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = 2;
        dyn.pDynamicStates = dynStates;

        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dyn;
        gp.layout = sceneLayout_;
        gp.renderPass = offscreenPass_;
        gp.subpass = 0;
        VK_CHECK(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp, nullptr, output));
    };

    buildScenePipeline(true, bgVert, bgFrag, &bgPipeline_);
    buildScenePipeline(false, sceneVert, sceneFrag, &objPipeline_);

    // Composite pipeline (single color attachment, no depth, no vertex buffer).
    {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = compVert;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = compFrag;
        stages[1].pName = "main";

        VkPipelineVertexInputStateCreateInfo vi{};
        vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        VkPipelineInputAssemblyStateCreateInfo ia{};
        ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        ia.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo vp{};
        vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount = 1;
        vp.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.depthClampEnable = VK_FALSE;
        rs.rasterizerDiscardEnable = VK_FALSE;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.depthBiasEnable = VK_FALSE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        ms.sampleShadingEnable = VK_FALSE;

        VkPipelineDepthStencilStateCreateInfo ds{};
        ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        ds.depthTestEnable = VK_FALSE;
        ds.depthWriteEnable = VK_FALSE;
        ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
        ds.depthBoundsTestEnable = VK_FALSE;
        ds.stencilTestEnable = VK_FALSE;

        VkPipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_FALSE;
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cb{};
        cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.logicOpEnable = VK_FALSE;
        cb.attachmentCount = 1;
        cb.pAttachments = &blend;

        const VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dyn{};
        dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount = 2;
        dyn.pDynamicStates = dynStates;

        VkGraphicsPipelineCreateInfo gp{};
        gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gp.stageCount = 2;
        gp.pStages = stages;
        gp.pVertexInputState = &vi;
        gp.pInputAssemblyState = &ia;
        gp.pViewportState = &vp;
        gp.pRasterizationState = &rs;
        gp.pMultisampleState = &ms;
        gp.pDepthStencilState = &ds;
        gp.pColorBlendState = &cb;
        gp.pDynamicState = &dyn;
        gp.layout = compositeLayout_;
        gp.renderPass = compositePass_;
        gp.subpass = 0;
        VK_CHECK(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gp, nullptr, &compositePipeline_));
    }

    vkDestroyShaderModule(device_, bgVert, nullptr);
    vkDestroyShaderModule(device_, bgFrag, nullptr);
    vkDestroyShaderModule(device_, sceneVert, nullptr);
    vkDestroyShaderModule(device_, sceneFrag, nullptr);
    vkDestroyShaderModule(device_, compVert, nullptr);
    vkDestroyShaderModule(device_, compFrag, nullptr);
}

void Renderer::createCommandsAndSync() {
    for (int i = 0; i < kMaxFrames; ++i) {
        FrameSync& f = frames_[i];
        VkCommandPoolCreateInfo poolCi{};
        poolCi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolCi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolCi.queueFamilyIndex = queueFamily_;
        VK_CHECK(vkCreateCommandPool(device_, &poolCi, nullptr, &f.commandPool));

        VkCommandBufferAllocateInfo allocCi{};
        allocCi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocCi.commandPool = f.commandPool;
        allocCi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocCi.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device_, &allocCi, &f.cmd));

        VkFenceCreateInfo fenceCi{};
        fenceCi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceCi.flags = 0;
        VK_CHECK(vkCreateFence(device_, &fenceCi, nullptr, &f.fence));

        VkSemaphoreCreateInfo semCi{};
        semCi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VK_CHECK(vkCreateSemaphore(device_, &semCi, nullptr, &f.imageAvailable));
        VK_CHECK(vkCreateSemaphore(device_, &semCi, nullptr, &f.renderDone));
        f.inUse = false;
    }
}

uint32_t Renderer::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const {
    for (uint32_t i = 0; i < memoryProps_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 &&
            (memoryProps_.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    throw std::runtime_error("No suitable Vulkan memory type");
}

void Renderer::createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                VkBuffer* buffer, VkDeviceMemory* memory, void** mapped) {
    VkBufferCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    ci.size = size;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK_CHECK(vkCreateBuffer(device_, &ci, nullptr, buffer));

    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, *buffer, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits,
                                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK_CHECK(vkAllocateMemory(device_, &alloc, nullptr, memory));
    VK_CHECK(vkBindBufferMemory(device_, *buffer, *memory, 0));
    VK_CHECK(vkMapMemory(device_, *memory, 0, size, 0, mapped));
}

void Renderer::createBuffers() {
    for (int i = 0; i < kMaxFrames; ++i) {
        FrameSync& f = frames_[i];
        createHostBuffer(sizeof(fs::SceneUbo), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                         &f.ubo, &f.uboMem, &f.uboMap);
        createHostBuffer(static_cast<VkDeviceSize>(kMaxVertices) * sizeof(fs::Vertex),
                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                         &f.vertexBuffer, &f.vertexMem, &f.vertexMap);
    }
}

// ------------------------------------------------------------------ init C

void Renderer::createImageResources(uint32_t width, uint32_t height, VkFormat format,
                                    VkImageUsageFlags usage, VkImageAspectFlags aspect,
                                    VkImage* image, VkDeviceMemory* memory, VkImageView* view) {
    VkImageCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {width, height, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(device_, &ci, nullptr, image));

    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, *image, &req);
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(device_, &alloc, nullptr, memory));
    VK_CHECK(vkBindImageMemory(device_, *image, *memory, 0));

    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = *image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = format;
    vi.subresourceRange.aspectMask = aspect;
    vi.subresourceRange.baseMipLevel = 0;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.baseArrayLayer = 0;
    vi.subresourceRange.layerCount = 1;
    VK_CHECK(vkCreateImageView(device_, &vi, nullptr, view));
}

void Renderer::createOffscreenTargets() {
    for (int s = 0; s < 2; ++s) {
        OffscreenSlot& slot = slots_[s];
        createImageResources(extent_.width, extent_.height, swapchainFormat_,
                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                 (blitFormatOk_ ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
                             VK_IMAGE_ASPECT_COLOR_BIT, &slot.color, &slot.colorMem, &slot.colorView);
        createImageResources(extent_.width, extent_.height, motionFormat_,
                             VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                             VK_IMAGE_ASPECT_COLOR_BIT, &slot.motion, &slot.motionMem, &slot.motionView);
        createImageResources(extent_.width, extent_.height, depthFormat_,
                             VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                             VK_IMAGE_ASPECT_DEPTH_BIT, &slot.depth, &slot.depthMem, &slot.depthView);

        const VkImageView attachments[3] = {slot.colorView, slot.motionView, slot.depthView};
        VkFramebufferCreateInfo fb{};
        fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb.renderPass = offscreenPass_;
        fb.attachmentCount = 3;
        fb.pAttachments = attachments;
        fb.width = extent_.width;
        fb.height = extent_.height;
        fb.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &fb, nullptr, &slot.framebuffer));
    }
}

void Renderer::createSwapchainFramebuffers() {
    swapFramebuffers_.resize(swapViews_.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < swapViews_.size(); ++i) {
        VkFramebufferCreateInfo fb{};
        fb.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fb.renderPass = compositePass_;
        fb.attachmentCount = 1;
        fb.pAttachments = &swapViews_[i];
        fb.width = extent_.width;
        fb.height = extent_.height;
        fb.layers = 1;
        VK_CHECK(vkCreateFramebuffer(device_, &fb, nullptr, &swapFramebuffers_[i]));
    }
}

void Renderer::createSamplerAndDescriptors() {
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.anisotropyEnable = VK_FALSE;
    si.compareEnable = VK_FALSE;
    si.compareOp = VK_COMPARE_OP_ALWAYS;
    si.minLod = 0.0f;
    si.maxLod = 0.0f;
    si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    si.unnormalizedCoordinates = VK_FALSE;
    VK_CHECK(vkCreateSampler(device_, &si, nullptr, &sampler_));

    VkDescriptorPoolSize sizes[2]{};
    sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    sizes[0].descriptorCount = kMaxFrames;
    sizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    sizes[1].descriptorCount = 8;
    VkDescriptorPoolCreateInfo poolCi{};
    poolCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolCi.maxSets = kMaxFrames + 2;
    poolCi.poolSizeCount = 2;
    poolCi.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(device_, &poolCi, nullptr, &descriptorPool_));

    for (int i = 0; i < kMaxFrames; ++i) {
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = descriptorPool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &uboSetLayout_;
        VK_CHECK(vkAllocateDescriptorSets(device_, &ai, &frames_[i].uboSet));

        VkDescriptorBufferInfo bi{};
        bi.buffer = frames_[i].ubo;
        bi.offset = 0;
        bi.range = sizeof(fs::SceneUbo);
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = frames_[i].uboSet;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        write.pBufferInfo = &bi;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }

    for (int prev = 0; prev < 2; ++prev) {
        const int curr = prev ^ 1;
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = descriptorPool_;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &texSetLayout_;
        VK_CHECK(vkAllocateDescriptorSets(device_, &ai, &compositeSets_[prev]));

        VkDescriptorImageInfo infos[4]{};
        infos[0].sampler = sampler_;
        infos[0].imageView = slots_[prev].colorView;
        infos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        infos[1].sampler = sampler_;
        infos[1].imageView = slots_[prev].motionView;
        infos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        infos[2].sampler = sampler_;
        infos[2].imageView = slots_[curr].colorView;
        infos[2].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        infos[3].sampler = sampler_;
        infos[3].imageView = slots_[curr].motionView;
        infos[3].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkWriteDescriptorSet writes[4]{};
        for (int b = 0; b < 4; ++b) {
            writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[b].dstSet = compositeSets_[prev];
            writes[b].dstBinding = static_cast<uint32_t>(b);
            writes[b].descriptorCount = 1;
            writes[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[b].pImageInfo = &infos[b];
        }
        vkUpdateDescriptorSets(device_, 4, writes, 0, nullptr);
    }
}

void Renderer::transitionOffscreenToReadable() {
    VkCommandBufferAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    ai.commandPool = frames_[0].commandPool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VK_CHECK(vkAllocateCommandBuffers(device_, &ai, &cmd));

    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkImageMemoryBarrier readBarriers[4]{};
    for (int s = 0; s < 2; ++s) {
        VkImageMemoryBarrier& cb = readBarriers[s * 2];
        cb.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        cb.srcAccessMask = 0;
        cb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        cb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        cb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        cb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        cb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        cb.image = slots_[s].color;
        cb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        VkImageMemoryBarrier& mb = readBarriers[s * 2 + 1];
        mb.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        mb.srcAccessMask = 0;
        mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        mb.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        mb.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        mb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        mb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        mb.image = slots_[s].motion;
        mb.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 4, readBarriers);

    VkImageMemoryBarrier depthBarriers[2]{};
    for (int s = 0; s < 2; ++s) {
        VkImageMemoryBarrier& db = depthBarriers[s];
        db.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        db.srcAccessMask = 0;
        db.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        db.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        db.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        db.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        db.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        db.image = slots_[s].depth;
        db.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
                         0, 0, nullptr, 0, nullptr, 2, depthBarriers);

    VK_CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VK_CHECK(vkQueueSubmit(queue_, 1, &submit, VK_NULL_HANDLE));
    VK_CHECK(vkQueueWaitIdle(queue_));
    vkFreeCommandBuffers(device_, frames_[0].commandPool, 1, &cmd);
}

// ----------------------------------------------------------------- runtime

namespace {

bool waitUntil(Clock::time_point deadline, const std::atomic<bool>& stop,
               const std::atomic<bool>& paused) {
    bool pausedDuringWait = false;
    for (;;) {
        if (stop.load()) {
            return false;
        }
        if (paused.load()) {
            pausedDuringWait = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
            continue;
        }
        if (pausedDuringWait) {
            return true;
        }
        const Clock::time_point now = Clock::now();
        if (now >= deadline) {
            return true;
        }
        const auto remaining = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now);
        if (remaining > std::chrono::microseconds(1500)) {
            const auto slice = std::min(remaining - std::chrono::microseconds(500),
                                        std::chrono::microseconds(3000));
            std::this_thread::sleep_for(slice);
        } else {
            std::this_thread::sleep_for(remaining);
        }
    }
}

}  // namespace

void Renderer::loop() {
    const double refreshHz =
        (refreshRate_ >= 30.0f && refreshRate_ <= 165.0f) ? static_cast<double>(refreshRate_) : 60.0;
    const double presentDt = 1.0 / refreshHz;
    const float aspect = static_cast<float>(extent_.width) / static_cast<float>(extent_.height);

    config_ = state_->getFrameGenConfig();
    int mult = clampMultiplier(state_->multiplier.load());
    double realDt = presentDt * static_cast<double>(mult);
    double simTime = 0.0;
    double prevSimTime = 0.0;
    bool firstTick = true;
    int prevSlot = 1;
    int currSlot = 0;
    int ring = 0;

    Clock::time_point nextPresent = Clock::now();
    Clock::time_point windowStart = Clock::now();
    int windowPresented = 0;
    int windowReal = 0;

    fs::SceneUbo ubo{};
    std::vector<fs::Vertex> vertices;
    vertices.reserve(1536);

    const auto configChanged = [](const FrameGenConfig& a, const FrameGenConfig& b) {
        return a.backend != b.backend || a.flowScale != b.flowScale ||
               a.performance != b.performance || a.fp16 != b.fp16 ||
               a.modelDir != b.modelDir || a.dllPath != b.dllPath;
    };

    while (!state_->stop.load()) {
        if (state_->paused.load()) {
            state_->setStats(0.0f, 0.0f, 0.0f);
            while (state_->paused.load() && !state_->stop.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(8));
            }
            if (state_->stop.load()) {
                break;
            }
            nextPresent = Clock::now();
            windowStart = Clock::now();
            windowPresented = 0;
            windowReal = 0;
        }

        const FrameGenConfig latestConfig = state_->getFrameGenConfig();
        if (configChanged(latestConfig, config_)) {
            stopBloodframe();
            bloodframeFailed_ = false;
            config_ = latestConfig;
            fgStatus_ = "Starting...";
            fgDiag_.clear();
            updateInfo();
        }

        const int requested = clampMultiplier(state_->multiplier.load());
        if (requested != mult) {
            mult = requested;
            realDt = presentDt * static_cast<double>(mult);
            nextPresent = Clock::now();
            stopBloodframe();
            bloodframeFailed_ = false;
            if (mult <= 1) {
                fgStatus_ = config_.backend == kFgBackendBuiltin ? "built-in only" : "off";
                fgDiag_.clear();
                updateInfo();
            } else {
                fgStatus_ = "Starting...";
                fgDiag_.clear();
                updateInfo();
            }
        }

        const bool wantBloodframe =
            config_.backend != kFgBackendBuiltin && mult > 1 && !bloodframeFailed_;
        if (wantBloodframe && ensureBloodframe(mult)) {
            for (FrameSync& f : frames_) {
                if (f.inUse) {
                    VK_CHECK(vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX));
                    f.inUse = false;
                }
            }
            if (!waitUntil(nextPresent, state_->stop, state_->paused)) {
                return;
            }

            fs::buildSceneFrame(static_cast<float>(simTime), static_cast<float>(prevSimTime),
                                aspect, kFovY, ubo, vertices);
            if (vertices.size() > static_cast<size_t>(kMaxVertices)) {
                throw std::runtime_error("Scene exceeded vertex buffer capacity");
            }
            const uint32_t vertexCount = static_cast<uint32_t>(vertices.size());

            FrameSync& renderSync = frames_[0];
            std::memcpy(renderSync.uboMap, &ubo, sizeof(fs::SceneUbo));
            std::memcpy(renderSync.vertexMap, vertices.data(), vertices.size() * sizeof(fs::Vertex));
            recordOffscreenOnly(0, currSlot, vertexCount);
            vkResetFences(device_, 1, &renderSync.fence);
            VkSubmitInfo offscreenSubmit{};
            offscreenSubmit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            offscreenSubmit.commandBufferCount = 1;
            offscreenSubmit.pCommandBuffers = &renderSync.cmd;
            VK_CHECK(vkQueueSubmit(queue_, 1, &offscreenSubmit, renderSync.fence));
            VK_CHECK(vkWaitForFences(device_, 1, &renderSync.fence, VK_TRUE, UINT64_MAX));

            std::string fgError;
            const int generated = bloodframe_.generate(
                slots_[currSlot].color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                extent_.width, extent_.height, fgError);
            if (generated < 0) {
                stopBloodframe();
                bloodframeFailed_ = true;
                fgStatus_ = "Built-in fallback: " + (fgError.empty() ? "generation failed" : fgError);
                fgDiag_.clear();
                LOGE("Bloodframe failed: %s", fgStatus_.c_str());
                updateInfo();
                continue;
            }

            for (int i = 0; i < generated; ++i) {
                if (!presentBlit(ring, bloodframe_.outputImage(i), true, false, nextPresent,
                                 presentDt, windowStart, windowPresented, windowReal)) {
                    return;
                }
            }
            if (!presentBlit(ring, slots_[currSlot].color, false, true, nextPresent, presentDt,
                             windowStart, windowPresented, windowReal)) {
                return;
            }
            fgDiag_ = bloodframe_.diagnostics();

            firstTick = false;
            prevSimTime = simTime;
            simTime += realDt;
            std::swap(prevSlot, currSlot);
            continue;
        }

        if (mult <= 1 && bloodframeActive_) {
            stopBloodframe();
        }
        if (config_.backend == kFgBackendBuiltin && fgStatus_ != "built-in only") {
            fgStatus_ = "built-in only";
            fgDiag_.clear();
            updateInfo();
        }

        fs::buildSceneFrame(static_cast<float>(simTime), static_cast<float>(prevSimTime),
                            aspect, kFovY, ubo, vertices);
        if (vertices.size() > static_cast<size_t>(kMaxVertices)) {
            throw std::runtime_error("Scene exceeded vertex buffer capacity");
        }
        const uint32_t vertexCount = static_cast<uint32_t>(vertices.size());
        const int steps = firstTick ? 1 : mult;

        for (int step = 0; step < steps; ++step) {
            if (!waitUntil(nextPresent, state_->stop, state_->paused)) {
                return;
            }
            const float alpha = firstTick ? 1.0f : static_cast<float>(step + 1) / static_cast<float>(mult);
            const bool renderNewReal = (step == 0);
            FrameSync& f = frames_[ring];

            if (f.inUse) {
                VK_CHECK(vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX));
                f.inUse = false;
            }
            VK_CHECK(vkResetFences(device_, 1, &f.fence));

            uint32_t imageIndex = 0;
            const VkResult acquire = vkAcquireNextImageKHR(
                device_, swapchain_, UINT64_MAX, f.imageAvailable, VK_NULL_HANDLE, &imageIndex);
            if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
                throw std::runtime_error("Swapchain out of date");
            }
            if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
                VK_CHECK(acquire);
            }

            if (renderNewReal) {
                std::memcpy(f.uboMap, &ubo, sizeof(fs::SceneUbo));
                std::memcpy(f.vertexMap, vertices.data(),
                            vertices.size() * sizeof(fs::Vertex));
            }
            recordFrame(ring, imageIndex, renderNewReal, currSlot, prevSlot, alpha, vertexCount);

            const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            VkSubmitInfo submit{};
            submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submit.waitSemaphoreCount = 1;
            submit.pWaitSemaphores = &f.imageAvailable;
            submit.pWaitDstStageMask = &waitStage;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &f.cmd;
            submit.signalSemaphoreCount = 1;
            submit.pSignalSemaphores = &f.renderDone;
            VK_CHECK(vkQueueSubmit(queue_, 1, &submit, f.fence));
            f.inUse = true;

            VkPresentInfoKHR present{};
            present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
            present.waitSemaphoreCount = 1;
            present.pWaitSemaphores = &f.renderDone;
            present.swapchainCount = 1;
            present.pSwapchains = &swapchain_;
            present.pImageIndices = &imageIndex;
            const VkResult presented = vkQueuePresentKHR(queue_, &present);
            if (presented == VK_ERROR_OUT_OF_DATE_KHR) {
                throw std::runtime_error("Swapchain out of date");
            }
            if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) {
                VK_CHECK(presented);
            }

            ring = (ring + 1) % kMaxFrames;
            const Clock::time_point now = Clock::now();
            nextPresent += std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(presentDt));
            if (now > nextPresent + std::chrono::duration_cast<Clock::duration>(
                                           std::chrono::duration<double>(presentDt * 3.0))) {
                nextPresent = now;
            }

            ++windowPresented;
            if (alpha >= 0.9995f) {
                ++windowReal;
            }
            const double elapsed = std::chrono::duration<double>(now - windowStart).count();
            if (elapsed >= 0.4) {
                const float presentedFps = static_cast<float>(windowPresented / elapsed);
                const float realFps = static_cast<float>(windowReal / elapsed);
                const float generatedPct = windowPresented > 0
                    ? 100.0f * static_cast<float>(windowPresented - windowReal) /
                          static_cast<float>(windowPresented)
                    : 0.0f;
                state_->setStats(realFps, presentedFps, generatedPct);
                windowPresented = 0;
                windowReal = 0;
                windowStart = now;
            }
        }

        firstTick = false;
        prevSimTime = simTime;
        simTime += realDt;
        std::swap(prevSlot, currSlot);
    }
}

void Renderer::recordFrame(int ring, uint32_t imageIndex, bool renderNewReal,
                           int currSlot, int prevSlot, float alpha, uint32_t vertexCount) {
    FrameSync& f = frames_[ring];
    VkCommandBuffer cmd = f.cmd;
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent_.width),
                              static_cast<float>(extent_.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent_};

    OffscreenSlot& slot = slots_[currSlot];
    if (renderNewReal) {
        VkImageMemoryBarrier barriers[2]{};
        for (int i = 0; i < 2; ++i) {
            barriers[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barriers[i].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barriers[i].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barriers[i].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barriers[i].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barriers[i].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barriers[i].image = (i == 0) ? slot.color : slot.motion;
            barriers[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                             0, nullptr, 0, nullptr, 2, barriers);

        VkClearValue clears[3]{};
        clears[0].color.float32[0] = 0.012f;
        clears[0].color.float32[1] = 0.016f;
        clears[0].color.float32[2] = 0.040f;
        clears[0].color.float32[3] = 1.0f;
        clears[1].color.float32[0] = 0.0f;
        clears[1].color.float32[1] = 0.0f;
        clears[1].color.float32[2] = 0.0f;
        clears[1].color.float32[3] = 0.0f;
        clears[2].depthStencil.depth = 1.0f;
        clears[2].depthStencil.stencil = 0;

        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = offscreenPass_;
        rp.framebuffer = slot.framebuffer;
        rp.renderArea.offset = {0, 0};
        rp.renderArea.extent = extent_;
        rp.clearValueCount = 3;
        rp.pClearValues = clears;
        vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bgPipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout_,
                                0, 1, &f.uboSet, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, objPipeline_);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout_,
                                0, 1, &f.uboSet, 0, nullptr);
        const VkDeviceSize vertexOffset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &f.vertexBuffer, &vertexOffset);
        vkCmdDraw(cmd, vertexCount, 1, 0, 0);
        vkCmdEndRenderPass(cmd);

        for (int i = 0; i < 2; ++i) {
            barriers[i].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barriers[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            barriers[i].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            barriers[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                             0, nullptr, 0, nullptr, 2, barriers);
    }

    VkClearValue black{};
    black.color.float32[0] = 0.0f;
    black.color.float32[1] = 0.0f;
    black.color.float32[2] = 0.0f;
    black.color.float32[3] = 1.0f;
    VkRenderPassBeginInfo compRp{};
    compRp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    compRp.renderPass = compositePass_;
    compRp.framebuffer = swapFramebuffers_[imageIndex];
    compRp.renderArea.offset = {0, 0};
    compRp.renderArea.extent = extent_;
    compRp.clearValueCount = 1;
    compRp.pClearValues = &black;
    vkCmdBeginRenderPass(cmd, &compRp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, compositePipeline_);
    const uint32_t compIndex = static_cast<uint32_t>(prevSlot & 1);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, compositeLayout_,
                            0, 1, &compositeSets_[compIndex], 0, nullptr);
    const float push[4] = {alpha, 0.0f, 0.0f, 0.0f};
    vkCmdPushConstants(cmd, compositeLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       static_cast<uint32_t>(sizeof(push)), push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    VK_CHECK(vkEndCommandBuffer(cmd));
}

void Renderer::recordOffscreenOnly(int ring, int currSlot, uint32_t vertexCount) {
    FrameSync& f = frames_[ring];
    VkCommandBuffer cmd = f.cmd;
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    const VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent_.width),
                              static_cast<float>(extent_.height), 0.0f, 1.0f};
    const VkRect2D scissor{{0, 0}, extent_};

    OffscreenSlot& slot = slots_[currSlot];
    VkImageMemoryBarrier barriers[2]{};
    for (int i = 0; i < 2; ++i) {
        barriers[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barriers[i].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barriers[i].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[i].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[i].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[i].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barriers[i].image = (i == 0) ? slot.color : slot.motion;
        barriers[i].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                         0, nullptr, 0, nullptr, 2, barriers);

    VkClearValue clears[3]{};
    clears[0].color.float32[0] = 0.012f;
    clears[0].color.float32[1] = 0.016f;
    clears[0].color.float32[2] = 0.040f;
    clears[0].color.float32[3] = 1.0f;
    clears[1].color.float32[0] = 0.0f;
    clears[1].color.float32[1] = 0.0f;
    clears[1].color.float32[2] = 0.0f;
    clears[1].color.float32[3] = 0.0f;
    clears[2].depthStencil.depth = 1.0f;
    clears[2].depthStencil.stencil = 0;

    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = offscreenPass_;
    rp.framebuffer = slot.framebuffer;
    rp.renderArea.offset = {0, 0};
    rp.renderArea.extent = extent_;
    rp.clearValueCount = 3;
    rp.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bgPipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout_,
                            0, 1, &f.uboSet, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, objPipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout_,
                            0, 1, &f.uboSet, 0, nullptr);
    const VkDeviceSize vertexOffset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &f.vertexBuffer, &vertexOffset);
    vkCmdDraw(cmd, vertexCount, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    for (int i = 0; i < 2; ++i) {
        barriers[i].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barriers[i].oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, nullptr, 0, nullptr, 2, barriers);
    VK_CHECK(vkEndCommandBuffer(cmd));
}

void Renderer::recordBlitPresent(int ring, uint32_t imageIndex, VkImage source,
                                 bool sourceExternal) {
    FrameSync& f = frames_[ring];
    VkCommandBuffer cmd = f.cmd;
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkImage swapImage = swapImages_[imageIndex];
    VkImageMemoryBarrier pre[2]{};
    pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[0].srcAccessMask = 0;
    pre[0].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    pre[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].image = swapImage;
    pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[1].srcAccessMask = sourceExternal ? 0 : VK_ACCESS_SHADER_READ_BIT;
    pre[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    pre[1].oldLayout = sourceExternal ? VK_IMAGE_LAYOUT_GENERAL
                                      : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    pre[1].srcQueueFamilyIndex = sourceExternal ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED;
    pre[1].dstQueueFamilyIndex = sourceExternal ? queueFamily_ : VK_QUEUE_FAMILY_IGNORED;
    pre[1].image = source;
    pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0,
                         nullptr, 0, nullptr, 2, pre);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {static_cast<int32_t>(extent_.width),
                          static_cast<int32_t>(extent_.height), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = {static_cast<int32_t>(extent_.width),
                          static_cast<int32_t>(extent_.height), 1};
    vkCmdBlitImage(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, swapImage,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

    VkImageMemoryBarrier post[2]{};
    post[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    post[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    post[0].dstAccessMask = 0;
    post[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    post[0].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    post[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post[0].image = swapImage;
    post[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    post[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    post[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    post[1].dstAccessMask = sourceExternal ? 0 : VK_ACCESS_SHADER_READ_BIT;
    post[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    post[1].newLayout = sourceExternal ? VK_IMAGE_LAYOUT_GENERAL
                                       : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    post[1].srcQueueFamilyIndex = sourceExternal ? queueFamily_ : VK_QUEUE_FAMILY_IGNORED;
    post[1].dstQueueFamilyIndex = sourceExternal ? VK_QUEUE_FAMILY_EXTERNAL : VK_QUEUE_FAMILY_IGNORED;
    post[1].image = source;
    post[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0,
                         nullptr, 0, nullptr, 2, post);
    VK_CHECK(vkEndCommandBuffer(cmd));
}

bool Renderer::presentBlit(int& ring, VkImage source, bool sourceExternal, bool realFrame,
                           Clock::time_point& nextPresent, double presentDt,
                           Clock::time_point& windowStart, int& windowPresented,
                           int& windowReal) {
    if (!waitUntil(nextPresent, state_->stop, state_->paused)) {
        return false;
    }
    FrameSync& f = frames_[ring];
    if (f.inUse) {
        VK_CHECK(vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX));
        f.inUse = false;
    }
    VK_CHECK(vkResetFences(device_, 1, &f.fence));

    uint32_t imageIndex = 0;
    const VkResult acquire = vkAcquireNextImageKHR(
        device_, swapchain_, UINT64_MAX, f.imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        throw std::runtime_error("Swapchain out of date");
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
        VK_CHECK(acquire);
    }

    recordBlitPresent(ring, imageIndex, source, sourceExternal);
    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &f.imageAvailable;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &f.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &f.renderDone;
    VK_CHECK(vkQueueSubmit(queue_, 1, &submit, f.fence));
    f.inUse = true;

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &f.renderDone;
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &imageIndex;
    const VkResult presented = vkQueuePresentKHR(queue_, &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR) {
        throw std::runtime_error("Swapchain out of date");
    }
    if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR) {
        VK_CHECK(presented);
    }

    ring = (ring + 1) % kMaxFrames;
    const Clock::time_point now = Clock::now();
    nextPresent += std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(presentDt));
    if (now > nextPresent + std::chrono::duration_cast<Clock::duration>(
                                   std::chrono::duration<double>(presentDt * 3.0))) {
        nextPresent = now;
    }
    ++windowPresented;
    if (realFrame) {
        ++windowReal;
    }
    const double elapsed = std::chrono::duration<double>(now - windowStart).count();
    if (elapsed >= 0.4) {
        const float presentedFps = static_cast<float>(windowPresented / elapsed);
        const float realFps = static_cast<float>(windowReal / elapsed);
        const float generatedPct = windowPresented > 0
            ? 100.0f * static_cast<float>(windowPresented - windowReal) /
                  static_cast<float>(windowPresented)
            : 0.0f;
        state_->setStats(realFps, presentedFps, generatedPct);
        windowPresented = 0;
        windowReal = 0;
        windowStart = now;
    }
    return true;
}

bool Renderer::ensureBloodframe(int multiplier) {
    if (bloodframeActive_ && fgMultiplier_ == multiplier) {
        return true;
    }
    if (multiplier <= 1 || config_.backend == kFgBackendBuiltin) {
        return false;
    }
    const auto fail = [this](const std::string& reason) {
        bloodframeFailed_ = true;
        bloodframeActive_ = false;
        fgMultiplier_ = 0;
        fgStatus_ = "Built-in fallback: " + reason;
        fgDiag_.clear();
        LOGE("Bloodframe disabled: %s", reason.c_str());
        updateInfo();
        return false;
    };
    if (!hasAhbExtension_ || vkGetAndroidHardwareBufferPropertiesANDROID == nullptr) {
        return fail("driver lacks AHardwareBuffer Vulkan extension");
    }
    if (!blitFormatOk_) {
        return fail("swapchain format does not support transfer blits");
    }
    std::string error;
    const bool ok = bloodframe_.initialize(
        physicalDevice_, device_, queue_, queueFamily_, deviceProps_, deviceUUID_, driverUUID_,
        gipa_, config_.backend, multiplier, config_.flowScale, config_.performance, config_.fp16,
        config_.modelDir, config_.dllPath, error);
    if (!ok) {
        return fail(error.empty() ? "bb_lsfg initialization failed" : error);
    }
    bloodframeActive_ = true;
    fgMultiplier_ = multiplier;
    fgDiagRefreshed_ = false;
    fgStatus_ = bloodframe_.backendName() + " active (Bloodframe)";
    fgDiag_ = bloodframe_.diagnostics();
    LOGI("Frame generation: %s", fgStatus_.c_str());
    updateInfo();
    return true;
}

void Renderer::stopBloodframe() {
    if (bloodframeActive_ || fgMultiplier_ != 0) {
        bloodframe_.shutdown();
    }
    bloodframeActive_ = false;
    fgMultiplier_ = 0;
    fgDiag_.clear();
    fgDiagRefreshed_ = false;
}

void Renderer::updateInfo() {
    state_->setInfo(buildInfo());
}

std::string Renderer::buildInfo() const {
    const uint32_t api = deviceProps_.apiVersion;
    std::string info(deviceProps_.deviceName);
    info += " | Vulkan ";
    info += std::to_string(VK_API_VERSION_MAJOR(api));
    info += ".";
    info += std::to_string(VK_API_VERSION_MINOR(api));
    info += ".";
    info += std::to_string(VK_API_VERSION_PATCH(api));
    info += "\n";
    info += std::to_string(extent_.width);
    info += "x";
    info += std::to_string(extent_.height);
    info += " @ ";
    info += std::to_string(static_cast<int>(refreshRate_ + 0.5f));
    info += "Hz | FG x";
    info += std::to_string(clampMultiplier(state_->multiplier.load()));
    info += "\nDriver: ";
    info += driverLabel_;
    if (!driverWarning_.empty()) {
        info += " (fallback: ";
        info += driverWarning_.substr(0, 110);
        info += ")";
    }
    info += "\nFG: ";
    info += fgStatus_;
    if (!fgDiag_.empty()) {
        info += "\n";
        info += fgDiag_.substr(0, 260);
    }
    return info;
}

void Renderer::cleanup() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        stopBloodframe();
        if (sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(device_, sampler_, nullptr);
        }
        if (descriptorPool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
        }
        for (FrameSync& f : frames_) {
            if (f.uboMap != nullptr && f.uboMem != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, f.uboMem);
            }
            if (f.vertexMap != nullptr && f.vertexMem != VK_NULL_HANDLE) {
                vkUnmapMemory(device_, f.vertexMem);
            }
            if (f.ubo != VK_NULL_HANDLE) vkDestroyBuffer(device_, f.ubo, nullptr);
            if (f.vertexBuffer != VK_NULL_HANDLE) vkDestroyBuffer(device_, f.vertexBuffer, nullptr);
            if (f.uboMem != VK_NULL_HANDLE) vkFreeMemory(device_, f.uboMem, nullptr);
            if (f.vertexMem != VK_NULL_HANDLE) vkFreeMemory(device_, f.vertexMem, nullptr);
            if (f.fence != VK_NULL_HANDLE) vkDestroyFence(device_, f.fence, nullptr);
            if (f.imageAvailable != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.imageAvailable, nullptr);
            if (f.renderDone != VK_NULL_HANDLE) vkDestroySemaphore(device_, f.renderDone, nullptr);
            if (f.commandPool != VK_NULL_HANDLE) vkDestroyCommandPool(device_, f.commandPool, nullptr);
        }
        if (bgPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(device_, bgPipeline_, nullptr);
        if (objPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(device_, objPipeline_, nullptr);
        if (compositePipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(device_, compositePipeline_, nullptr);
        if (sceneLayout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, sceneLayout_, nullptr);
        if (compositeLayout_ != VK_NULL_HANDLE) vkDestroyPipelineLayout(device_, compositeLayout_, nullptr);
        if (uboSetLayout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, uboSetLayout_, nullptr);
        if (texSetLayout_ != VK_NULL_HANDLE) vkDestroyDescriptorSetLayout(device_, texSetLayout_, nullptr);
        for (VkFramebuffer fb : swapFramebuffers_) {
            if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, fb, nullptr);
        }
        for (OffscreenSlot& slot : slots_) {
            if (slot.framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(device_, slot.framebuffer, nullptr);
            if (slot.colorView != VK_NULL_HANDLE) vkDestroyImageView(device_, slot.colorView, nullptr);
            if (slot.motionView != VK_NULL_HANDLE) vkDestroyImageView(device_, slot.motionView, nullptr);
            if (slot.depthView != VK_NULL_HANDLE) vkDestroyImageView(device_, slot.depthView, nullptr);
            if (slot.color != VK_NULL_HANDLE) vkDestroyImage(device_, slot.color, nullptr);
            if (slot.motion != VK_NULL_HANDLE) vkDestroyImage(device_, slot.motion, nullptr);
            if (slot.depth != VK_NULL_HANDLE) vkDestroyImage(device_, slot.depth, nullptr);
            if (slot.colorMem != VK_NULL_HANDLE) vkFreeMemory(device_, slot.colorMem, nullptr);
            if (slot.motionMem != VK_NULL_HANDLE) vkFreeMemory(device_, slot.motionMem, nullptr);
            if (slot.depthMem != VK_NULL_HANDLE) vkFreeMemory(device_, slot.depthMem, nullptr);
        }
        for (VkImageView view : swapViews_) {
            if (view != VK_NULL_HANDLE) vkDestroyImageView(device_, view, nullptr);
        }
        if (swapchain_ != VK_NULL_HANDLE) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        if (offscreenPass_ != VK_NULL_HANDLE) vkDestroyRenderPass(device_, offscreenPass_, nullptr);
        if (compositePass_ != VK_NULL_HANDLE) vkDestroyRenderPass(device_, compositePass_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
}

void Renderer::run() {
    try {
        createInstanceAndSurface();
        pickDevice();
        createDeviceAndQueue();
        chooseAuxFormats();
        createSwapchain();
        createRenderPasses();
        createGraphicsPipelines();
        createCommandsAndSync();
        createBuffers();
        createOffscreenTargets();
        createSwapchainFramebuffers();
        createSamplerAndDescriptors();
        transitionOffscreenToReadable();

        const std::string info = buildInfo();
        LOGI("Renderer ready: %s", info.c_str());
        state_->setInfo(info);
        loop();
    } catch (const std::exception& e) {
        LOGE("Renderer error: %s", e.what());
        state_->setInfo(std::string("ERROR ") + e.what());
    } catch (...) {
        LOGE("Renderer error: unknown exception");
        state_->setInfo("ERROR unknown renderer failure");
    }
    cleanup();
}

}  // namespace

void runProbe(ANativeWindow* window, float refreshRate, SharedState* state) {
    Renderer renderer(window, refreshRate, state);
    renderer.run();
    ANativeWindow_release(window);
}
