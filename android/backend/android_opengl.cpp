#ifdef __ANDROID__

#include "pch-il2cpp.h"
#include "DirectX.h"
#include "Renderer.hpp"
#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"
#include "imgui_impl_opengl3.h"
#include "android_input.h"
#include "keybinds.h"
#include "menu.hpp"
#include "radar.hpp"
#include "replay.hpp"
#include "esp.hpp"
#include "toasts.hpp"
#include "state.hpp"
#include "theme.hpp"
#include "logger.h"
#include "resource_data.h"
#include "game.h"
#include "console.hpp"
#include "profiler.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <pthread.h>
#include <string>
#include <unistd.h>

HWND DirectX::window = nullptr;
HANDLE DirectX::hRenderSemaphore = nullptr;
constexpr DWORD MAX_RENDER_THREAD_COUNT = 5;

std::vector<MapTexture> maps = std::vector<MapTexture>();
std::unordered_map<ICON_TYPES, IconTexture> icons;

using EglSwapBuffersFn = EGLBoolean (*)(EGLDisplay dpy, EGLSurface surface);
using EglSwapBuffersWithDamageFn = EGLBoolean (*)(EGLDisplay dpy, EGLSurface surface, const EGLint* rects, EGLint n_rects);
static EglSwapBuffersFn oEglSwapBuffers = nullptr;
static EglSwapBuffersWithDamageFn oEglSwapBuffersWithDamage = nullptr;
static int g_surfaceWidth = 1920;
static int g_surfaceHeight = 1080;
static std::chrono::steady_clock::time_point g_lastFrameTime;
static std::string g_imguiIniPath;

typedef struct Cache {
    ImGuiWindow* Window = nullptr;
    ImVec2 Winsize;
} cache_t;
static cache_t s_Cache;

ImVec2 DirectX::GetWindowSize(bool /*fullScreenCheck*/) {
    // Always return the actual OpenGL ES surface dimensions matching ImGui's DisplaySize
    if (g_surfaceWidth > 0 && g_surfaceHeight > 0) {
        return { static_cast<float>(g_surfaceWidth), static_cast<float>(g_surfaceHeight) };
    }
    if (app::Screen_get_width != nullptr && app::Screen_get_height != nullptr) {
        int w = app::Screen_get_width(nullptr);
        int h = app::Screen_get_height(nullptr);
        if (w > 0 && h > 0) {
            return { static_cast<float>(w), static_cast<float>(h) };
        }
    }
    return { 1145.0f, 540.0f };
}

static bool CanDrawEsp() {
    return (!State.PanicMode && IsInGame() || IsInLobby()) && State.ShowEsp &&
           ((!State.InMeeting && !State.InExileUI) || !State.HideEsp_During_Meetings);
}

static bool CanDrawRadar() {
    return !State.PanicMode && IsInGame() && State.ShowRadar &&
           (!State.InMeeting || !State.HideRadar_During_Meetings);
}

static bool CanDrawReplay() {
    return !State.PanicMode && IsInGame() && State.ShowReplay;
}

static void RebuildFontAndroid() {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    const char* candidateFonts[] = {
        "/system/fonts/Roboto-Regular.ttf",
        "/system/fonts/NotoSans-Regular.ttf",
        "/system/fonts/DroidSans.ttf"
    };

    // Rasterize at custom MenuFontDpi supersampling (1.0x in Low-End Mode to cut font VRAM by 75%)
    float supersample = State.LowEndMode ? 1.0f : std::clamp(State.MenuFontDpi, 1.0f, 3.0f);
    float rawFontSize = 16.0f * State.dpiScale * supersample;
    float fontSize = std::round(std::clamp(rawFontSize, 16.0f, State.LowEndMode ? 48.0f : 128.0f));
    float effectiveScale = (16.0f * State.dpiScale) / fontSize;

    ImFontConfig cfg;
    cfg.OversampleH = State.LowEndMode ? 1 : 2;
    cfg.OversampleV = State.LowEndMode ? 1 : 2;
    cfg.PixelSnapH = true;

    bool loaded = false;
    for (const char* fontPath : candidateFonts) {
        if (std::filesystem::exists(fontPath)) {
            if (io.Fonts->AddFontFromFileTTF(fontPath, fontSize, &cfg) != nullptr) {
                loaded = true;
                break;
            }
        }
    }
    if (!loaded) {
        cfg.SizePixels = fontSize;
        io.Fonts->AddFontDefault(&cfg);
    }

    io.FontGlobalScale = effectiveScale;
    io.Fonts->Build();
    ImGui_ImplOpenGL3_DestroyFontsTexture();
    ImGui_ImplOpenGL3_CreateFontsTexture();
}

static bool g_mapTexturesLoaded = false;
static void EnsureMapTexturesLoaded() {
    if (g_mapTexturesLoaded) return;
    g_mapTexturesLoaded = true;

    maps.clear();
    maps.push_back({ D3D11Image(Resource(IDB_PNG1), nullptr), 277.F, 77.F, 11.5F });
    maps.push_back({ D3D11Image(Resource(IDB_PNG2), nullptr), 115.F, 240.F, 9.25F });
    maps.push_back({ D3D11Image(Resource(IDB_PNG3), nullptr), 8.F, 21.F, 10.F });
    maps.push_back({ D3D11Image(Resource(IDB_PNG4), nullptr), 162.F, 107.F, 6.F });
    maps.push_back({ D3D11Image(Resource(IDB_PNG15), nullptr), 237.F, 140.F, 8.5F });

    icons.clear();
    icons.insert({ ICON_TYPES::VENT_IN, { D3D11Image(Resource(IDB_PNG5), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::VENT_OUT, { D3D11Image(Resource(IDB_PNG6), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::KILL, { D3D11Image(Resource(IDB_PNG7), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::REPORT, { D3D11Image(Resource(IDB_PNG8), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::TASK, { D3D11Image(Resource(IDB_PNG9), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::PLAYER, { D3D11Image(Resource(IDB_PNG10), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::CROSS, { D3D11Image(Resource(IDB_PNG11), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::DEAD, { D3D11Image(Resource(IDB_PNG12), nullptr), 0.02f } });
    icons.insert({ ICON_TYPES::PLAY, { D3D11Image(Resource(IDB_PNG13), nullptr), 0.55f } });
    icons.insert({ ICON_TYPES::PAUSE, { D3D11Image(Resource(IDB_PNG14), nullptr), 0.55f } });
    icons.insert({ ICON_TYPES::PLAYERVISOR, { D3D11Image(Resource(IDB_PNG16), nullptr), 0.02f } });
}

static bool InitImGuiAndroid() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    g_imguiIniPath = std::string(Android_GetAppDataDir()) + "/CoreTools/imgui.ini";
    io.IniFilename = g_imguiIniPath.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_IsTouchScreen;
    io.ConfigWindowsMoveFromTitleBarOnly = true;

    io.KeyMap[ImGuiKey_Tab] = VK_TAB;
    io.KeyMap[ImGuiKey_LeftArrow] = VK_LEFT;
    io.KeyMap[ImGuiKey_RightArrow] = VK_RIGHT;
    io.KeyMap[ImGuiKey_UpArrow] = VK_UP;
    io.KeyMap[ImGuiKey_DownArrow] = VK_DOWN;
    io.KeyMap[ImGuiKey_Home] = VK_HOME;
    io.KeyMap[ImGuiKey_End] = VK_END;
    io.KeyMap[ImGuiKey_Delete] = VK_DELETE;
    io.KeyMap[ImGuiKey_Backspace] = VK_BACK;
    io.KeyMap[ImGuiKey_Space] = VK_SPACE;
    io.KeyMap[ImGuiKey_Enter] = VK_RETURN;
    io.KeyMap[ImGuiKey_Escape] = VK_ESCAPE;

    // Auto-scale ImGui layout to fit the GL surface height comfortably on mobile
    float autoScale = static_cast<float>(g_surfaceHeight) / 620.0f;
    if (autoScale < 0.75f) autoScale = 0.75f;
    if (autoScale > 1.5f) autoScale = 1.5f;
    State.dpiScale = autoScale;

    ImGui_ImplOpenGL3_Init("#version 300 es");
    RebuildFontAndroid();

    // Map & icon PNGs are lazy-loaded in EnsureMapTexturesLoaded() only when Radar/Replay opens (saves VRAM on low-end devices)

    DirectX::hRenderSemaphore = CreateSemaphore(
        nullptr,
        MAX_RENDER_THREAD_COUNT,
        MAX_RENDER_THREAD_COUNT,
        nullptr);

    g_lastFrameTime = std::chrono::steady_clock::now();
    return true;
}

static void RenderImGuiFrameAndroid(EGLDisplay dpy, EGLSurface surface) {
    static thread_local bool s_il2cppAttached = false;
    if (!s_il2cppAttached && il2cpp_domain_get && il2cpp_thread_attach) {
        Il2CppDomain* dom = il2cpp_domain_get();
        if (dom) {
            il2cpp_thread_attach(dom);
            s_il2cppAttached = true;
            __android_log_print(ANDROID_LOG_INFO, "CoreTools", "RenderThread attached to IL2CPP domain");
        }
    }

    eglQuerySurface(dpy, surface, EGL_WIDTH, &g_surfaceWidth);
    eglQuerySurface(dpy, surface, EGL_HEIGHT, &g_surfaceHeight);
    if (g_surfaceWidth <= 0 || g_surfaceHeight <= 0) return;

    if (!State.ImGuiInitialized) {
        if (InitImGuiAndroid()) {
            State.ImGuiInitialized = true;
            __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                                "OpenGL ES 3 ImGui initialized! Surface: %dx%d",
                                g_surfaceWidth, g_surfaceHeight);
        } else {
            return;
        }
    }

    if (!Profiler::HasInitialized) {
        Profiler::InitProfiling();
    }

    WaitForSingleObject(DirectX::hRenderSemaphore, INFINITE);

    if (State.dpiChanged) {
        State.dpiChanged = false;
        RebuildFontAndroid();
    }

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(g_surfaceWidth), static_cast<float>(g_surfaceHeight));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - g_lastFrameTime).count();
    g_lastFrameTime = now;
    io.DeltaTime = (dt > 0.0f && dt < 0.5f) ? dt : (1.0f / 60.0f);

    AndroidInput::PollUnityTouch(io.DisplaySize.x, io.DisplaySize.y);

    ApplyTheme();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    if (State.PanicMode && State.TempPanicMode && Game::pAmongUsClient && *Game::pAmongUsClient == nullptr) {
        State.PanicMode = false;
        State.TempPanicMode = false;
    }

    if (!State.InnerslothAccountVerified) {
        State.PanicMode = false;
        State.ShowMenu = true;
    }

    if (!State.PanicMode && State.ShowMenu) {
        ImGuiRenderer::Submit([]() { Menu::Render(); });
    }

    if (!State.PanicMode && State.ShowConsole) {
        ImGuiRenderer::Submit([]() { ConsoleGui::Render(); });
    }

    if (!State.PanicMode) {
        ImGuiRenderer::Submit([]() { Toasts::Render(); });
    }

    if (CanDrawEsp()) {
        ImGuiRenderer::Submit([&]() {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f * State.dpiScale);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, { 0.0f, 0.0f, 0.0f, 0.0f });
            ImGui::Begin("BackBuffer", reinterpret_cast<bool*>(true),
                         ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoScrollbar);

            s_Cache.Winsize = DirectX::GetWindowSize();
            s_Cache.Window = ImGui::GetCurrentWindow();
            ImGui::SetWindowPos({ 0.f, 0.f }, ImGuiCond_Always);
            ImGui::SetWindowSize(s_Cache.Winsize, ImGuiCond_Always);

            Esp::Render();
            s_Cache.Window->DrawList->PushClipRectFullScreen();

            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
            ImGui::End();
        });
    }

    if (CanDrawRadar()) {
        EnsureMapTexturesLoaded();
        ImGuiRenderer::Submit([]() { Radar::Render(); });
    }
    State.HoveringOverAnyWindowButRadar = false;

    if (CanDrawReplay()) {
        EnsureMapTexturesLoaded();
        ImGuiRenderer::Submit([]() { Replay::Render(); });
    }

    ImGuiRenderer::ExecuteQueue();

    // Render customizable floating HUD buttons and the draggable circle toggle on top
    AndroidInput::RenderHudButtons();
    AndroidInput::RenderFloatingToggle();

    ImGui::EndFrame();
    AndroidInput::UpdateInteractiveRects(io.DisplaySize.x, io.DisplaySize.y);
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

    ReleaseSemaphore(DirectX::hRenderSemaphore, 1, nullptr);
}

static thread_local bool g_inSwap = false;
static EGLContext g_unityEglContext = EGL_NO_CONTEXT;
static pid_t g_unityRenderTid = 0;

static bool IsUnityRenderThreadAndContext(EGLDisplay dpy, EGLSurface surface) {
    // 1) Never render ImGui on Android HWUI's RenderThread (libhwui.so) or non-Unity helper threads.
    //    Injecting GL commands into HWUI's Skia EGLContext corrupts HWUI state and causes SIGABRT on Xiaomi/Android 14+.
    static thread_local int s_threadAllowed = -1; // -1 = unchecked, 0 = blocked, 1 = allowed
    if (s_threadAllowed == -1) {
        char tname[32] = {};
        if (pthread_getname_np(pthread_self(), tname, sizeof(tname)) == 0) {
            if (std::strcmp(tname, "RenderThread") == 0 ||
                std::strncmp(tname, "hwui", 4) == 0 ||
                std::strncmp(tname, "Hwui", 4) == 0 ||
                std::strncmp(tname, "Chromium", 8) == 0 ||
                std::strncmp(tname, "Chrome_", 7) == 0 ||
                std::strncmp(tname, "Binder:", 7) == 0) {
                s_threadAllowed = 0;
                __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                                    "Skipping eglSwapBuffers on non-Unity thread: %s", tname);
            } else {
                s_threadAllowed = 1;
            }
        } else {
            s_threadAllowed = 1;
        }
    }
    if (s_threadAllowed == 0) return false;

    // 2) Must have a valid EGLContext and a real full-screen game surface (ignore tiny offscreen/ad surfaces)
    EGLContext curCtx = eglGetCurrentContext();
    if (curCtx == EGL_NO_CONTEXT || dpy == EGL_NO_DISPLAY || surface == EGL_NO_SURFACE) return false;

    EGLint sw = 0, sh = 0;
    eglQuerySurface(dpy, surface, EGL_WIDTH, &sw);
    eglQuerySurface(dpy, surface, EGL_HEIGHT, &sh);
    if (sw < 300 || sh < 200) return false;

    pid_t curTid = gettid();
    if (g_unityEglContext == EGL_NO_CONTEXT) {
        g_unityEglContext = curCtx;
        g_unityRenderTid = curTid;
        char tname[32] = {};
        pthread_getname_np(pthread_self(), tname, sizeof(tname));
        __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                            "Bound ImGui to Unity EGLContext=%p thread=%s (tid=%d) surface=%dx%d",
                            curCtx, tname, static_cast<int>(curTid), sw, sh);
        return true;
    }

    if (curCtx != g_unityEglContext) {
        // Only allow context rebind if Unity itself recreated its context on the same Unity render thread
        if (curTid == g_unityRenderTid) {
            __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                                "Unity EGLContext changed %p -> %p on same thread, recreating ImGui GL objects",
                                g_unityEglContext, curCtx);
            g_unityEglContext = curCtx;
            if (State.ImGuiInitialized) {
                ImGui_ImplOpenGL3_DestroyDeviceObjects();
                ImGui_ImplOpenGL3_CreateDeviceObjects();
            }
            return true;
        }
        return false;
    }
    return true;
}

static EGLBoolean dEglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    if (!g_inSwap) {
        g_inSwap = true;
        if (IsUnityRenderThreadAndContext(dpy, surface)) {
            RenderImGuiFrameAndroid(dpy, surface);
        }
        EGLBoolean res = oEglSwapBuffers(dpy, surface);
        g_inSwap = false;
        return res;
    }
    return oEglSwapBuffers(dpy, surface);
}

static EGLBoolean dEglSwapBuffersWithDamage(EGLDisplay dpy, EGLSurface surface, const EGLint* rects, EGLint n_rects) {
    if (!g_inSwap) {
        g_inSwap = true;
        if (IsUnityRenderThreadAndContext(dpy, surface)) {
            RenderImGuiFrameAndroid(dpy, surface);
        }
        EGLBoolean res = oEglSwapBuffersWithDamage(dpy, surface, rects, n_rects);
        g_inSwap = false;
        return res;
    }
    return oEglSwapBuffersWithDamage(dpy, surface, rects, n_rects);
}

// Exported hooks used by hooks/_hooks.cpp on Android
void* Android_GetEglSwapBuffersTarget() {
    void* libEgl = dlopen("libEGL.so", RTLD_NOW | RTLD_NOLOAD);
    if (!libEgl) libEgl = dlopen("libEGL.so", RTLD_NOW);
    if (!libEgl) return nullptr;
    oEglSwapBuffers = reinterpret_cast<EglSwapBuffersFn>(dlsym(libEgl, "eglSwapBuffers"));
    __android_log_print(ANDROID_LOG_INFO, "CoreTools", "eglSwapBuffers = %p", reinterpret_cast<void*>(oEglSwapBuffers));
    return reinterpret_cast<void*>(oEglSwapBuffers);
}

void** Android_GetEglSwapBuffersOriginalPtr() {
    return reinterpret_cast<void**>(&oEglSwapBuffers);
}

void* Android_GetEglSwapBuffersDetour() {
    return reinterpret_cast<void*>(&dEglSwapBuffers);
}

void* Android_GetEglSwapBuffersWithDamageTarget() {
    void* libEgl = dlopen("libEGL.so", RTLD_NOW | RTLD_NOLOAD);
    if (!libEgl) libEgl = dlopen("libEGL.so", RTLD_NOW);
    if (!libEgl) return nullptr;
    void* fn = dlsym(libEgl, "eglSwapBuffersWithDamageKHR");
    if (!fn) fn = reinterpret_cast<void*>(eglGetProcAddress("eglSwapBuffersWithDamageKHR"));
    oEglSwapBuffersWithDamage = reinterpret_cast<EglSwapBuffersWithDamageFn>(fn);
    __android_log_print(ANDROID_LOG_INFO, "CoreTools", "eglSwapBuffersWithDamageKHR = %p", fn);
    return fn;
}

void** Android_GetEglSwapBuffersWithDamageOriginalPtr() {
    return reinterpret_cast<void**>(&oEglSwapBuffersWithDamage);
}

void* Android_GetEglSwapBuffersWithDamageDetour() {
    return reinterpret_cast<void*>(&dEglSwapBuffersWithDamage);
}

void DirectX::Shutdown() {
    if (!hRenderSemaphore) return;
    for (uint8_t i = 0; i < MAX_RENDER_THREAD_COUNT; i++) {
        WaitForSingleObject(hRenderSemaphore, INFINITE);
    }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    CloseHandle(hRenderSemaphore);
    hRenderSemaphore = nullptr;
}

#endif // __ANDROID__
