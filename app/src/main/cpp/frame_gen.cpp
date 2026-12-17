#ifndef VK_USE_PLATFORM_ANDROID_KHR
#define VK_USE_PLATFORM_ANDROID_KHR 1
#endif

#include "frame_gen.h"

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <type_traits>

#include "bb_lsfg.h"

#define LOG_TAG "FaceShipProbe"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

constexpr int32_t kFormatRgba8 = 37;  // VK_FORMAT_R8G8B8A8_UNORM
constexpr uint64_t kWaitNs = 5000000000ull;
constexpr uint32_t kWarmupFrames = 4;

}  // namespace

BloodframeFg::~BloodframeFg() {
    shutdown();
}

bool BloodframeFg::initialize(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue queue,
                              uint32_t queueFamily, const VkPhysicalDeviceProperties& properties,
                              const uint8_t deviceUUID[16], const uint8_t driverUUID[16],
                              PFN_vkGetInstanceProcAddr gipa, int backend, int multiplier,
                              float flowScale, bool performance, bool fp16,
                              const std::string& modelDir, const std::string& dllPath,
                              std::string& error) {
    shutdown();
    if (gipa == nullptr) {
        error = "Vulkan vkGetInstanceProcAddr is unavailable";
        return false;
    }
    physicalDevice_ = physicalDevice;
    device_ = device;
    queue_ = queue;
    queueFamily_ = queueFamily;
    backend_ = backend;
    multiplier_ = std::clamp(multiplier, 2, 4);
    backendName_ = backend == BB_LSFG_BACKEND_MAKO_EXPERIMENTAL ? "MAKO-FG" : "Lossless.dll";
    (void)properties;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memoryProps_);

    if (library_ == nullptr) {
        library_ = dlopen("libbloodframe.so", RTLD_NOW | RTLD_LOCAL);
    }
    if (library_ == nullptr) {
        const char* reason = dlerror();
        error = std::string("cannot load libbloodframe.so: ") + (reason ? reason : "unknown");
        return false;
    }
    const auto load = [this](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(library_, name));
        return fn != nullptr;
    };
    if (!load(initV1_, "bb_lsfg_init") || !load(initV2_, "bb_lsfg_init_v2") ||
        !load(createContext_, "bb_lsfg_create_context") || !load(present_, "bb_lsfg_present") ||
        !load(wait_, "bb_lsfg_wait") || !load(destroyContextFn_, "bb_lsfg_destroy_context") ||
        !load(shutdownFn_, "bb_lsfg_shutdown") || !load(shaderSetFn_, "bb_lsfg_shader_set") ||
        !load(diagnosticsFn_, "bb_lsfg_diagnostics")) {
        error = "libbloodframe.so lacks the bb_lsfg API";
        shutdown();
        return false;
    }

    BbLsfgConfig config{};
    config.vk_get_instance_proc_addr = reinterpret_cast<void*>(gipa);
    config.dll_path = backend == BB_LSFG_BACKEND_LSFG ? dllPath.c_str() : nullptr;
    std::memcpy(config.device_uuid, deviceUUID, 16);
    std::memcpy(config.driver_uuid, driverUUID, 16);
    config.flow_scale = std::clamp(flowScale, 0.25f, 1.0f);
    config.performance = performance ? 1 : 0;
    config.generation_count = multiplier_ - 1;
    config.shared_format = kFormatRgba8;
    config.hdr = 0;
    config.fp16 = fp16 ? 1 : 0;

    char err[512] = {};
    BbLsfgInfo info{};
    int result = -1;
    if (backend == BB_LSFG_BACKEND_MAKO_EXPERIMENTAL) {
        BbLsfgConfigV2 v2{};
        v2.struct_size = sizeof(v2);
        v2.version = BB_LSFG_CONFIG_VERSION;
        v2.backend = static_cast<int32_t>(backend);
        v2.reserved = 0;
        v2.config = config;
        v2.model_path = modelDir.c_str();
        result = initV2_(&v2, &info, err, sizeof(err));
    } else {
        result = initV1_(&config, &info, err, sizeof(err));
    }
    if (result != 0) {
        error = err[0] ? std::string(err) : "bb_lsfg_init failed";
        shutdown();
        return false;
    }
    started_ = true;
    failed_ = false;
    inputUsed_[0] = false;
    inputUsed_[1] = false;
    frame_ = 0;
    lastGenerated_ = 0;
    context_ = -1;
    inputUsage_ = info.input_ahb_usage;
    outputUsage_ = info.output_ahb_usage;
    syncFdOk_ = info.sync_fd_ok;
    inputCopy_ = info.input_copy;
    outputCopy_ = info.output_copy;

    VkCommandPoolCreateInfo poolCi{};
    poolCi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolCi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolCi.queueFamilyIndex = queueFamily_;
    if (vkCreateCommandPool(device_, &poolCi, nullptr, &commandPool_) != VK_SUCCESS) {
        error = "cannot create frame generation command pool";
        shutdown();
        return false;
    }
    VkCommandBufferAllocateInfo allocCi{};
    allocCi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocCi.commandPool = commandPool_;
    allocCi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocCi.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &allocCi, &commandBuffer_) != VK_SUCCESS) {
        error = "cannot allocate frame generation command buffer";
        shutdown();
        return false;
    }
    VkFenceCreateInfo fenceCi{};
    fenceCi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (vkCreateFence(device_, &fenceCi, nullptr, &fence_) != VK_SUCCESS) {
        error = "cannot create frame generation fence";
        shutdown();
        return false;
    }

    char reason[256] = {};
    const int set = shaderSetFn_(reason, sizeof(reason));
    char diag[768] = {};
    diagnosticsFn_(diag, sizeof(diag));
    LOGI("Bloodframe initialised: backend=%s x%d flow=%.2f perf=%d fp16=%d set=%d (%s) %s",
         backendName_.c_str(), multiplier_, static_cast<double>(config.flow_scale),
         config.performance, config.fp16, set, reason, diag);
    return true;
}

void BloodframeFg::destroySharedImage(SharedImage& image) {
    if (device_ != VK_NULL_HANDLE) {
        if (image.view != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, image.view, nullptr);
        }
        if (image.image != VK_NULL_HANDLE) {
            vkDestroyImage(device_, image.image, nullptr);
        }
        if (image.memory != VK_NULL_HANDLE) {
            vkFreeMemory(device_, image.memory, nullptr);
        }
    }
    if (image.ahb != nullptr) {
        AHardwareBuffer_release(image.ahb);
    }
    image = {};
}

void BloodframeFg::destroyContext() {
    if (context_ >= 0 && started_ && destroyContextFn_ != nullptr) {
        if (wait_ != nullptr) {
            wait_(context_, kWaitNs);
        }
        destroyContextFn_(context_);
    }
    context_ = -1;
    for (SharedImage& image : inputs_) {
        destroySharedImage(image);
    }
    for (SharedImage& image : outputs_) {
        destroySharedImage(image);
    }
    inputs_.clear();
    outputs_.clear();
    inputUsed_[0] = false;
    inputUsed_[1] = false;
    frame_ = 0;
    lastGenerated_ = 0;
    width_ = 0;
    height_ = 0;
}

void BloodframeFg::shutdown() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }
    destroyContext();
    if (device_ != VK_NULL_HANDLE) {
        if (fence_ != VK_NULL_HANDLE) {
            vkDestroyFence(device_, fence_, nullptr);
            fence_ = VK_NULL_HANDLE;
        }
        if (commandPool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, commandPool_, nullptr);
            commandPool_ = VK_NULL_HANDLE;
            commandBuffer_ = VK_NULL_HANDLE;
        }
    }
    if (started_ && shutdownFn_ != nullptr) {
        shutdownFn_();
    }
    started_ = false;
    failed_ = false;
    physicalDevice_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
    queue_ = VK_NULL_HANDLE;
    // Keep libbloodframe.so loaded: reloading it would find the same process-global state.
}

bool BloodframeFg::createSharedImage(SharedImage& out, uint32_t width, uint32_t height,
                                     uint64_t usage, bool output, std::string& error) {
    AHardwareBuffer_Desc desc{};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = usage;
    if (AHardwareBuffer_allocate(&desc, &out.ahb) != 0 || out.ahb == nullptr) {
        error = "AHardwareBuffer_allocate failed";
        return false;
    }

    VkAndroidHardwareBufferFormatPropertiesANDROID formatProps{};
    formatProps.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID;
    VkAndroidHardwareBufferPropertiesANDROID props{};
    props.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    props.pNext = &formatProps;
    if (vkGetAndroidHardwareBufferPropertiesANDROID == nullptr ||
        vkGetAndroidHardwareBufferPropertiesANDROID(device_, out.ahb, &props) != VK_SUCCESS) {
        error = "vkGetAndroidHardwareBufferPropertiesANDROID failed";
        destroySharedImage(out);
        return false;
    }
    if (formatProps.format != VK_FORMAT_R8G8B8A8_UNORM) {
        error = "AHardwareBuffer maps to an unexpected VkFormat";
        destroySharedImage(out);
        return false;
    }
    const VkFormatFeatureFlags required =
        output ? (VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_BLIT_SRC_BIT)
               : (VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT);
    if ((formatProps.formatFeatures & required) != required) {
        error = output ? "driver cannot blit from the shared output buffer"
                       : "driver cannot blit into the shared input buffer";
        destroySharedImage(out);
        return false;
    }

    VkExternalMemoryImageCreateInfo external{};
    external.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkImageCreateInfo imageCi{};
    imageCi.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageCi.pNext = &external;
    imageCi.imageType = VK_IMAGE_TYPE_2D;
    imageCi.format = formatProps.format;
    imageCi.extent = {width, height, 1};
    imageCi.mipLevels = 1;
    imageCi.arrayLayers = 1;
    imageCi.samples = VK_SAMPLE_COUNT_1_BIT;
    imageCi.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageCi.usage = output ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageCi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageCi.initialLayout = output ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &imageCi, nullptr, &out.image) != VK_SUCCESS) {
        error = "vkCreateImage for AHardwareBuffer failed";
        destroySharedImage(out);
        return false;
    }

    uint32_t memoryType = ~0u;
    for (uint32_t i = 0; i < memoryProps_.memoryTypeCount; ++i) {
        if ((props.memoryTypeBits & (1u << i)) == 0) {
            continue;
        }
        if (memoryType == ~0u) {
            memoryType = i;
        }
        if ((memoryProps_.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
            memoryType = i;
            break;
        }
    }
    if (memoryType == ~0u) {
        error = "no memory type for AHardwareBuffer import";
        destroySharedImage(out);
        return false;
    }
    VkMemoryDedicatedAllocateInfo dedicated{};
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedicated.image = out.image;
    VkImportAndroidHardwareBufferInfoANDROID import{};
    import.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
    import.pNext = &dedicated;
    import.buffer = out.ahb;
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.pNext = &import;
    alloc.allocationSize = props.allocationSize;
    alloc.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(device_, &alloc, nullptr, &out.memory) != VK_SUCCESS) {
        error = "vkAllocateMemory for AHardwareBuffer failed";
        destroySharedImage(out);
        return false;
    }
    if (vkBindImageMemory(device_, out.image, out.memory, 0) != VK_SUCCESS) {
        error = "vkBindImageMemory for AHardwareBuffer failed";
        destroySharedImage(out);
        return false;
    }
    VkImageViewCreateInfo viewCi{};
    viewCi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewCi.image = out.image;
    viewCi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewCi.format = formatProps.format;
    viewCi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewCi.subresourceRange.baseMipLevel = 0;
    viewCi.subresourceRange.levelCount = 1;
    viewCi.subresourceRange.baseArrayLayer = 0;
    viewCi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(device_, &viewCi, nullptr, &out.view) != VK_SUCCESS) {
        error = "vkCreateImageView for AHardwareBuffer failed";
        destroySharedImage(out);
        return false;
    }
    return true;
}

bool BloodframeFg::ensureContext(uint32_t width, uint32_t height, std::string& error) {
    if (context_ >= 0 && width_ == width && height_ == height) {
        return true;
    }
    vkDeviceWaitIdle(device_);
    destroyContext();

    width_ = width;
    height_ = height;
    inputs_.resize(2);
    outputs_.resize(static_cast<size_t>(multiplier_ - 1));
    for (int i = 0; i < 2; ++i) {
        if (!createSharedImage(inputs_[i], width, height, inputUsage_, false, error)) {
            destroyContext();
            return false;
        }
    }
    std::array<AHardwareBuffer*, 3> outs{};
    for (int i = 0; i < multiplier_ - 1; ++i) {
        if (!createSharedImage(outputs_[i], width, height, outputUsage_, true, error)) {
            destroyContext();
            return false;
        }
        outs[i] = outputs_[i].ahb;
    }

    char err[512] = {};
    context_ = createContext_(inputs_[0].ahb, inputs_[1].ahb, outs.data(),
                              static_cast<uint32_t>(multiplier_ - 1), width, height, kFormatRgba8,
                              err, sizeof(err));
    if (context_ < 0) {
        error = err[0] ? std::string(err) : "bb_lsfg_create_context failed";
        destroyContext();
        return false;
    }
    LOGI("Bloodframe context created %ux%u x%d", width, height, multiplier_);
    return true;
}

int BloodframeFg::generate(VkImage sourceImage, VkImageLayout sourceLayout, uint32_t width,
                           uint32_t height, std::string& error) {
    if (!started_ || failed_) {
        error = "frame generation is not initialised";
        return -1;
    }
    if (!ensureContext(width, height, error)) {
        failed_ = true;
        return -1;
    }
    const int count = frame_ < kWarmupFrames ? 0 : multiplier_ - 1;
    const int inputIndex = static_cast<int>(frame_ & 1);
    SharedImage& input = inputs_[static_cast<size_t>(inputIndex)];

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkResetCommandBuffer(commandBuffer_, 0);
    if (vkBeginCommandBuffer(commandBuffer_, &begin) != VK_SUCCESS) {
        error = "cannot begin frame copy commands";
        return -1;
    }

    VkImageMemoryBarrier pre[2]{};
    pre[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    pre[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    pre[0].oldLayout = sourceLayout;
    pre[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    pre[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    pre[0].image = sourceImage;
    pre[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    pre[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    pre[1].srcAccessMask = 0;
    pre[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    pre[1].oldLayout = inputUsed_[inputIndex] ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    pre[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    pre[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    pre[1].dstQueueFamilyIndex = queueFamily_;
    pre[1].image = input.image;
    pre[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0, nullptr,
                         0, nullptr, 2, pre);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {static_cast<int32_t>(width), static_cast<int32_t>(height), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[0] = {0, 0, 0};
    blit.dstOffsets[1] = {static_cast<int32_t>(width), static_cast<int32_t>(height), 1};
    vkCmdBlitImage(commandBuffer_, sourceImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, input.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);

    VkImageMemoryBarrier post[2]{};
    post[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    post[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    post[0].dstAccessMask = 0;
    post[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    post[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
    post[0].srcQueueFamilyIndex = queueFamily_;
    post[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
    post[0].image = input.image;
    post[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    post[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    post[1].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    post[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    post[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    post[1].newLayout = sourceLayout;
    post[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post[1].image = sourceImage;
    post[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(commandBuffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_DEPENDENCY_BY_REGION_BIT, 0,
                         nullptr, 0, nullptr, 2, post);
    vkEndCommandBuffer(commandBuffer_);

    vkResetFences(device_, 1, &fence_);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commandBuffer_;
    if (vkQueueSubmit(queue_, 1, &submit, fence_) != VK_SUCCESS ||
        vkWaitForFences(device_, 1, &fence_, VK_TRUE, kWaitNs) != VK_SUCCESS) {
        error = "input copy submission failed";
        failed_ = true;
        return -1;
    }
    inputUsed_[inputIndex] = true;

    BbLsfgPresent out{};
    for (int& fd : out.out_ready_fd) {
        fd = -1;
    }
    out.batch_complete_fd = -1;
    char err[512] = {};
    if (present_(context_, -1, static_cast<uint32_t>(count), &out, err, sizeof(err)) != 0) {
        error = err[0] ? std::string(err) : "bb_lsfg_present failed";
        failed_ = true;
        return -1;
    }
    bool waitOk = true;
    if (out.gpu_synced) {
        if (wait_(context_, kWaitNs) != 0) {
            error = "frame generation batch timed out";
            waitOk = false;
        }
    }
    for (int fd : out.out_ready_fd) {
        if (fd >= 0) {
            close(fd);
        }
    }
    if (out.batch_complete_fd >= 0) {
        close(out.batch_complete_fd);
    }
    if (!waitOk) {
        failed_ = true;
        return -1;
    }
    ++frame_;
    lastGenerated_ = count;
    return count;
}

VkImage BloodframeFg::outputImage(int index) const {
    if (index < 0 || index >= static_cast<int>(outputs_.size())) {
        return VK_NULL_HANDLE;
    }
    return outputs_[static_cast<size_t>(index)].image;
}

VkImageView BloodframeFg::outputView(int index) const {
    if (index < 0 || index >= static_cast<int>(outputs_.size())) {
        return VK_NULL_HANDLE;
    }
    return outputs_[static_cast<size_t>(index)].view;
}

std::string BloodframeFg::diagnostics() const {
    if (!started_) {
        return "off";
    }
    char buf[768] = {};
    if (diagnosticsFn_ != nullptr) {
        diagnosticsFn_(buf, sizeof(buf));
    }
    char reason[256] = {};
    const int set = shaderSetFn_ ? shaderSetFn_(reason, sizeof(reason)) : -1;
    std::string text = backendName_;
    text += " | set ";
    text += std::to_string(set);
    text += " | ";
    text += buf;
    text += " | sync-fd=";
    text += std::to_string(syncFdOk_);
    return text;
}
