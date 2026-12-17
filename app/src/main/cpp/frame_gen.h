#pragma once

#include <volk.h>

#include <cstdint>
#include <string>
#include <vector>

struct AHardwareBuffer;

// Loads libbloodframe.so at runtime and drives its AHardwareBuffer frame-generation API.
// Input/output buffers live in AHardwareBuffers shared with Bloodframe's own Vulkan device.
class BloodframeFg {
public:
    BloodframeFg() = default;
    ~BloodframeFg();

    BloodframeFg(const BloodframeFg&) = delete;
    BloodframeFg& operator=(const BloodframeFg&) = delete;

    bool initialize(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue,
                    uint32_t queueFamily, const VkPhysicalDeviceProperties& properties,
                    const uint8_t deviceUUID[16], const uint8_t driverUUID[16],
                    PFN_vkGetInstanceProcAddr gipa, int backend, int multiplier, float flowScale,
                    bool performance, bool fp16, const std::string& modelDir,
                    const std::string& dllPath, std::string& error);
    void shutdown();

    // Copies sourceImage into the next input AHB and asks Bloodframe for generated frames.
    // Returns the number of valid outputs (0 during warmup) or -1 on failure.
    int generate(VkImage sourceImage, VkImageLayout sourceLayout, uint32_t width, uint32_t height,
                 std::string& error);

    bool active() const { return started_; }
    int multiplier() const { return multiplier_; }
    VkImage outputImage(int index) const;
    VkImageView outputView(int index) const;
    std::string diagnostics() const;
    const std::string& backendName() const { return backendName_; }

private:
    struct SharedImage {
        AHardwareBuffer* ahb = nullptr;
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };

    bool ensureContext(uint32_t width, uint32_t height, std::string& error);
    bool createSharedImage(SharedImage& out, uint32_t width, uint32_t height, uint64_t usage,
                           bool output, std::string& error);
    void destroySharedImage(SharedImage& image);
    void destroyContext();

    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    VkPhysicalDeviceMemoryProperties memoryProps_{};

    void* library_ = nullptr;
    using InitFn = int (*)(const void*, void*, char*, size_t);
    using CreateContextFn = int (*)(AHardwareBuffer*, AHardwareBuffer*, AHardwareBuffer* const*,
                                    uint32_t, uint32_t, uint32_t, int32_t, char*, size_t);
    using PresentFn = int (*)(int, int, uint32_t, void*, char*, size_t);
    using WaitFn = int (*)(int, uint64_t);
    using DestroyContextFn = void (*)(int);
    using ShutdownFn = void (*)();
    using ShaderSetFn = int (*)(char*, size_t);
    using DiagnosticsFn = int (*)(char*, size_t);

    InitFn initV1_ = nullptr;
    InitFn initV2_ = nullptr;
    CreateContextFn createContext_ = nullptr;
    PresentFn present_ = nullptr;
    WaitFn wait_ = nullptr;
    DestroyContextFn destroyContextFn_ = nullptr;
    ShutdownFn shutdownFn_ = nullptr;
    ShaderSetFn shaderSetFn_ = nullptr;
    DiagnosticsFn diagnosticsFn_ = nullptr;

    bool started_ = false;
    bool failed_ = false;
    bool inputUsed_[2] = {false, false};
    int backend_ = 0;
    int multiplier_ = 2;
    int context_ = -1;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t frame_ = 0;
    int lastGenerated_ = 0;
    std::string backendName_ = "MAKO-FG";

    uint64_t inputUsage_ = 0;
    uint64_t outputUsage_ = 0;
    int32_t syncFdOk_ = 0;
    int32_t inputCopy_ = 0;
    int32_t outputCopy_ = 0;

    std::vector<SharedImage> inputs_;
    std::vector<SharedImage> outputs_;

    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkFence fence_ = VK_NULL_HANDLE;
};
