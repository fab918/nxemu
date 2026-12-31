// The companion screen on the device's second screen (CompanionScreen.kt). Every call comes from the main thread.
#include "emulation_session.h"
#include <algorithm>
#include <android/native_window_jni.h>
#include <jni.h>
#include <vector>

namespace
{
ANativeWindow * g_window = nullptr;
uint32_t g_windowWidth = 0;
uint32_t g_windowHeight = 0;
std::vector<uint32_t> g_pixels;

// 0xAARRGGBB words to the window's R, G, B, A bytes
void Copy(const ANativeWindow_Buffer & buffer, uint32_t width, uint32_t height)
{
    for (uint32_t y = 0; y < height; ++y)
    {
        const uint32_t * source = g_pixels.data() + static_cast<size_t>(y) * width;
        uint32_t * target = static_cast<uint32_t *>(buffer.bits) + static_cast<size_t>(y) * buffer.stride;
        for (uint32_t x = 0; x < width; ++x)
        {
            const uint32_t pixel = source[x];
            target[x] = (pixel & 0xFF00FF00u) | ((pixel >> 16) & 0xFFu) | ((pixel & 0xFFu) << 16);
        }
    }
}
} // namespace

extern "C" JNIEXPORT jint JNICALL
Java_org_nxemu_ui_emulation_CompanionNative_state(JNIEnv *, jclass)
{
    CompanionState state = CompanionState::Off;
    EmulationSession::GetInstance().WithCompanion([&state](ICompanionScreen & companion) { state = companion.State(); });
    return static_cast<jint>(state);
}

extern "C" JNIEXPORT void JNICALL
Java_org_nxemu_ui_emulation_CompanionNative_setSurface(JNIEnv * env, jclass, jobject surface)
{
    if (g_window != nullptr)
    {
        ANativeWindow_release(g_window);
    }
    g_window = surface != nullptr ? ANativeWindow_fromSurface(env, surface) : nullptr;
    g_windowWidth = g_windowHeight = 0;
}

// Shows the latest page, when there is a new one
extern "C" JNIEXPORT jboolean JNICALL
Java_org_nxemu_ui_emulation_CompanionNative_draw(JNIEnv *, jclass)
{
    if (g_window == nullptr)
    {
        return JNI_FALSE;
    }
    uint32_t width = 0;
    uint32_t height = 0;
    bool fresh = false;
    EmulationSession::GetInstance().WithCompanion([&](ICompanionScreen & companion) {
        fresh = companion.Frame(width, height, g_pixels.data(), static_cast<uint32_t>(g_pixels.size()));
        if (!fresh && static_cast<uint64_t>(width) * height > g_pixels.size())
        {
            g_pixels.resize(static_cast<size_t>(width) * height);
            fresh = companion.Frame(width, height, g_pixels.data(), static_cast<uint32_t>(g_pixels.size()));
        }
    });
    if (!fresh)
    {
        return JNI_FALSE;
    }
    if (width != g_windowWidth || height != g_windowHeight)
    {
        ANativeWindow_setBuffersGeometry(g_window, static_cast<int32_t>(width), static_cast<int32_t>(height), WINDOW_FORMAT_RGBA_8888);
        g_windowWidth = width;
        g_windowHeight = height;
    }
    ANativeWindow_Buffer buffer;
    if (ANativeWindow_lock(g_window, &buffer, nullptr) != 0)
    {
        return JNI_FALSE;
    }
    Copy(buffer, std::min(width, static_cast<uint32_t>(buffer.width)), std::min(height, static_cast<uint32_t>(buffer.height)));
    ANativeWindow_unlockAndPost(g_window);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_org_nxemu_ui_emulation_CompanionNative_touch(JNIEnv *, jclass, jint finger, jfloat x, jfloat y, jboolean down)
{
    EmulationSession::GetInstance().WithCompanion([=](ICompanionScreen & companion) { companion.Touch(static_cast<uint32_t>(finger), x, y, down == JNI_TRUE); });
}

extern "C" JNIEXPORT void JNICALL
Java_org_nxemu_ui_emulation_CompanionNative_setPanel(JNIEnv *, jclass, jint width, jint height)
{
    if (width > 0 && height > 0)
    {
        EmulationSession::GetInstance().WithCompanion([=](ICompanionScreen & companion) { companion.SetPanelSize(static_cast<uint32_t>(width), static_cast<uint32_t>(height)); });
    }
}

extern "C" JNIEXPORT void JNICALL
Java_org_nxemu_ui_emulation_CompanionNative_setShown(JNIEnv *, jclass, jboolean shown)
{
    EmulationSession::GetInstance().WithCompanion([=](ICompanionScreen & companion) { companion.SetShown(shown == JNI_TRUE); });
}
