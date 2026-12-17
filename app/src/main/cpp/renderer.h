#pragma once

#include <android/native_window.h>

#include <atomic>
#include <mutex>
#include <string>

struct SharedState {
    std::atomic<int> multiplier{2};
    std::atomic<bool> paused{false};
    std::atomic<bool> stop{false};

    std::mutex mutex;
    std::string info = "Initializing Vulkan...";
    float realFps = 0.0f;
    float presentedFps = 0.0f;
    float generatedPct = 0.0f;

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
};

// Owns the render thread's window reference and releases it when run() returns.
void runProbe(ANativeWindow* window, float refreshRate, SharedState* state);
