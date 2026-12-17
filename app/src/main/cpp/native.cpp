#include <jni.h>
#include <android/native_window_jni.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <thread>

#include "renderer.h"

namespace {

struct Controller {
    std::mutex mutex;
    std::thread thread;
    std::shared_ptr<SharedState> state = std::make_shared<SharedState>();

    void stopLocked() {
        state->stop.store(true);
        state->paused.store(false);
        if (thread.joinable()) {
            thread.join();
        }
        state->stop.store(false);
        state->paused.store(false);
    }
};

Controller& controller() {
    static Controller instance;
    return instance;
}

}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_faceship_probe_MainActivity_nativeSetSurface(JNIEnv* env, jobject /*thiz*/,
                                                      jobject surface, jfloat refreshRate) {
    ANativeWindow* window = surface != nullptr ? ANativeWindow_fromSurface(env, surface) : nullptr;
    Controller& c = controller();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.stopLocked();
    if (window == nullptr) {
        c.state->setInfo("ERROR surface unavailable");
        return;
    }
    c.state->setStats(0.0f, 0.0f, 0.0f);
    c.state->setInfo("Initializing Vulkan...");
    c.thread = std::thread([window, refreshRate, state = c.state]() {
        runProbe(window, refreshRate, state.get());
    });
}

extern "C" JNIEXPORT void JNICALL
Java_com_faceship_probe_MainActivity_nativeStop(JNIEnv* /*env*/, jobject /*thiz*/) {
    Controller& c = controller();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.stopLocked();
    c.state->setStats(0.0f, 0.0f, 0.0f);
}

extern "C" JNIEXPORT void JNICALL
Java_com_faceship_probe_MainActivity_nativeSetPaused(JNIEnv* /*env*/, jobject /*thiz*/,
                                                     jboolean paused) {
    Controller& c = controller();
    c.state->paused.store(paused == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_com_faceship_probe_MainActivity_nativeSetFrameGen(JNIEnv* /*env*/, jobject /*thiz*/,
                                                       jint multiplier) {
    Controller& c = controller();
    const int clamped = std::max(1, std::min(4, static_cast<int>(multiplier)));
    c.state->multiplier.store(clamped);
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_faceship_probe_MainActivity_nativeGetStats(JNIEnv* env, jobject /*thiz*/) {
    Controller& c = controller();
    float stats[3] = {0.0f, 0.0f, 0.0f};
    c.state->getStats(stats);
    jfloatArray result = env->NewFloatArray(3);
    if (result != nullptr) {
        env->SetFloatArrayRegion(result, 0, 3, stats);
    }
    return result;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_faceship_probe_MainActivity_nativeGetInfo(JNIEnv* env, jobject /*thiz*/) {
    Controller& c = controller();
    const std::string info = c.state->getInfo();
    return env->NewStringUTF(info.c_str());
}
