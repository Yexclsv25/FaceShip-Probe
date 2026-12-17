#pragma once

#include <android/native_window.h>

#include <atomic>
#include <mutex>
#include <string>

#include "vk_loader.h"

constexpr int kFgBackendMako = 0;
constexpr int kFgBackendLossless = 1;
constexpr int kFgBackendBuiltin = 2;

struct FrameGenConfig {
    int backend = kFgBackendMako;
    float flowScale = 0.5f;
    bool performance = true;
    bool fp16 = true;
    std::string modelDir;
    std::string dllPath;
};

struct SharedState {
    std::atomic<int> multiplier{2};
    std::atomic<bool> paused{false};
    std::atomic<bool> stop{false};

    std::mutex mutex;
    std::string info = "Initializing Vulkan...";
    float realFps = 0.0f;
    float presentedFps = 0.0f;
    float generatedPct = 0.0f;

    FrameGenConfig config;
    DriverSelection driver;

    void setInfo(const std::string& value) {
        std::lock_guard<std::mutex> lock(mutex);
        info = value;
    }

    std::string getInfo() {
        std::lock_guard<std::mutex> lock(mutex);
        return info;
    }

    void setStats(float real, float presented, float generated) {
        std::lock_guard<std::mutex> lock(mutex);
        realFps = real;
        presentedFps = presented;
        generatedPct = generated;
    }

    void getStats(float out[3]) {
        std::lock_guard<std::mutex> lock(mutex);
        out[0] = realFps;
        out[1] = presentedFps;
        out[2] = generatedPct;
    }

    void setFrameGenConfig(const FrameGenConfig& value) {
        std::lock_guard<std::mutex> lock(mutex);
        config = value;
    }

    FrameGenConfig getFrameGenConfig() {
        std::lock_guard<std::mutex> lock(mutex);
        return config;
    }

    void setDriverSelection(const DriverSelection& value) {
        std::lock_guard<std::mutex> lock(mutex);
        driver = value;
    }

    DriverSelection getDriverSelection() {
        std::lock_guard<std::mutex> lock(mutex);
        return driver;
    }
};

// Owns the render thread's window reference and releases it when run() returns.
void runProbe(ANativeWindow* window, float refreshRate, SharedState* state);
