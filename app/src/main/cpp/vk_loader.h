#pragma once

#include <volk.h>

#include <string>

struct DriverSelection {
    bool custom = false;
    std::string driverDir;
    std::string driverName;
    std::string hookDir;
};

struct LoadedDriver {
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    std::string label = "system";
    std::string error;
    void* library = nullptr;
    bool usingCustom = false;
};

// Loads the platform Vulkan loader with the requested custom driver behind it. When the
// custom driver cannot be opened, falls back to the system loader and records the reason.
LoadedDriver loadVulkanDriver(const DriverSelection& selection);
