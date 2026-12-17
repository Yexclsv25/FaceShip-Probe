#include "vk_loader.h"

#include <adrenotools/driver.h>
#include <android/log.h>
#include <dlfcn.h>

#include <cstdio>
#include <string>

#define LOG_TAG "FaceShipProbe"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace {

std::string dirWithSlash(const std::string& path) {
    if (path.empty()) {
        return path;
    }
    return path.back() == '/' ? path : path + "/";
}

LoadedDriver openSystem() {
    LoadedDriver result;
    result.label = "system";
    result.library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (result.library == nullptr) {
        result.error = std::string("dlopen(libvulkan.so): ") + (dlerror() ? dlerror() : "unknown");
        return result;
    }
    result.gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(result.library, "vkGetInstanceProcAddr"));
    if (result.gipa == nullptr) {
        result.error = "system libvulkan.so has no vkGetInstanceProcAddr";
    }
    return result;
}

}  // namespace

LoadedDriver loadVulkanDriver(const DriverSelection& selection) {
    if (!selection.custom || selection.driverDir.empty() || selection.driverName.empty() ||
        selection.hookDir.empty()) {
        return openSystem();
    }

    const std::string driverDir = dirWithSlash(selection.driverDir);
    const std::string hookDir = dirWithSlash(selection.hookDir);
    std::string customError;
    void* handle = adrenotools_open_libvulkan(
        RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, hookDir.c_str(), driverDir.c_str(),
        selection.driverName.c_str(), nullptr, nullptr);
    if (handle != nullptr) {
        auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
            dlsym(handle, "vkGetInstanceProcAddr"));
        if (gipa != nullptr) {
            LoadedDriver result;
            result.gipa = gipa;
            result.label = "custom " + selection.driverName;
            result.library = handle;
            result.usingCustom = true;
            LOGI("Vulkan: loaded custom driver %s%s via adrenotools", driverDir.c_str(),
                 selection.driverName.c_str());
            return result;
        }
        customError = "custom Vulkan loader has no vkGetInstanceProcAddr";
    } else {
        const char* reason = dlerror();
        customError = std::string("adrenotools could not open driver: ") +
                      (reason != nullptr ? reason : "no reason given");
    }
    LOGE("Vulkan: %s (falling back to system driver)", customError.c_str());

    LoadedDriver system = openSystem();
    system.error = customError + "; " + system.error;
    system.usingCustom = false;
    return system;
}
