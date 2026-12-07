#ifdef __ANDROID__

#include "pch-il2cpp.h"
#include "main.h"
#include "android_crashlog.h"
#include <jni.h>
#include <dlfcn.h>
#include <thread>
#include <chrono>
#include <atomic>
#include <cstring>
#include <android/log.h>

namespace {

std::atomic<bool> g_started { false };

void AndroidInitThread() {
    __android_log_print(ANDROID_LOG_INFO, "CoreTools", "Waiting for libil2cpp.so to load...");

    void* il2cppHandle = nullptr;
    for (int attempt = 0; attempt < 300; ++attempt) { // wait up to ~30 seconds
        il2cppHandle = dlopen("libil2cpp.so", RTLD_NOW | RTLD_NOLOAD);
        if (il2cppHandle && dlsym(il2cppHandle, "il2cpp_domain_get") != nullptr) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (!il2cppHandle) {
        __android_log_print(ANDROID_LOG_ERROR, "CoreTools", "Timed out waiting for libil2cpp.so!");
        return;
    }

    // Give Unity time to run il2cpp_init() before touching any IL2CPP runtime API.
    // Calling il2cpp_domain_get() before il2cpp_init() crashes inside libil2cpp.so.
    std::this_thread::sleep_for(std::chrono::seconds(4));

    using GetCorlibFn = const void* (*)();
    using DomainGetFn = void* (*)();
    using DomainGetAssembliesFn = const void** (*)(const void*, size_t*);
    using AssemblyGetImageFn = const void* (*)(const void*);
    using ImageGetNameFn = const char* (*)(const void*);
    using ThreadAttachFn = void* (*)(void*);

    auto getCorlib = reinterpret_cast<GetCorlibFn>(dlsym(il2cppHandle, "il2cpp_get_corlib"));
    auto domainGet = reinterpret_cast<DomainGetFn>(dlsym(il2cppHandle, "il2cpp_domain_get"));
    auto domainGetAssemblies = reinterpret_cast<DomainGetAssembliesFn>(dlsym(il2cppHandle, "il2cpp_domain_get_assemblies"));
    auto assemblyGetImage = reinterpret_cast<AssemblyGetImageFn>(dlsym(il2cppHandle, "il2cpp_assembly_get_image"));
    auto imageGetName = reinterpret_cast<ImageGetNameFn>(dlsym(il2cppHandle, "il2cpp_image_get_name"));
    auto threadAttach = reinterpret_cast<ThreadAttachFn>(dlsym(il2cppHandle, "il2cpp_thread_attach"));

    // Wait safely until il2cpp_init() has populated corlib (safe global getter, nullptr before init)
    if (getCorlib) {
        for (int attempt = 0; attempt < 240; ++attempt) { // up to ~60s on slower devices
            if (getCorlib() != nullptr) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }

    void* domain = nullptr;
    bool assemblyCSharpReady = false;
    for (int attempt = 0; attempt < 120; ++attempt) { // up to ~30s for Assembly-CSharp.dll
        if (domainGet) {
            domain = domainGet();
            if (domain && domainGetAssemblies && assemblyGetImage && imageGetName) {
                size_t count = 0;
                const void** assemblies = domainGetAssemblies(domain, &count);
                if (assemblies && count > 0) {
                    for (size_t i = 0; i < count; ++i) {
                        const void* img = assemblies[i] ? assemblyGetImage(assemblies[i]) : nullptr;
                        const char* name = img ? imageGetName(img) : nullptr;
                        if (name && std::strcmp(name, "Assembly-CSharp.dll") == 0) {
                            assemblyCSharpReady = true;
                            break;
                        }
                    }
                }
            }
        }
        if (assemblyCSharpReady) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }

    if (assemblyCSharpReady) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }

    // Attach this native thread to the IL2CPP domain before calling any IL2CPP reflection APIs
    // (prevents SIGABRT inside il2cpp_type_get_name / metadata lookups on unattached threads)
    if (domain && threadAttach) {
        threadAttach(domain);
        __android_log_print(ANDROID_LOG_INFO, "CoreTools", "Attached AndroidInitThread to IL2CPP domain (%p)", domain);
    }

    // Refresh cached module base addresses (now that libil2cpp.so / libunity.so are loaded)
    // and export any pending crash logs from a previous crash into Downloads/Sicko Crash Logs
    AndroidCrashLog::RefreshModuleBases();
    AndroidCrashLog::FlushPendingToDownloads();

    __android_log_print(ANDROID_LOG_INFO, "CoreTools", "libil2cpp.so detected (%p), starting CoreTools...", il2cppHandle);

    Run(il2cppHandle);
}

} // namespace

void StartCoreToolsOnce() {
    AndroidCrashLog::Install();
    bool expected = false;
    if (g_started.compare_exchange_strong(expected, true)) {
        std::thread(AndroidInitThread).detach();
    }
}

JavaVM* g_androidJvm = nullptr;
jclass g_activityClass = nullptr;
jmethodID g_showKeyboardMid = nullptr;
jmethodID g_openUrlMid = nullptr;
jmethodID g_getClipboardTextMid = nullptr;
jmethodID g_restartAppMid = nullptr;

jclass g_microGClass = nullptr;
jmethodID g_microGIsInstalledMid = nullptr;
jmethodID g_microGGetPkgMid = nullptr;
jmethodID g_microGOpenAppMid = nullptr;
jmethodID g_microGFetchTokenMid = nullptr;
jmethodID g_microGGetEmailMid = nullptr;
jmethodID g_microGGetErrorMid = nullptr;

jclass g_imgPickerClass = nullptr;
jmethodID g_imgPickerLaunchMid = nullptr;
jmethodID g_imgPickerGetPathMid = nullptr;
jmethodID g_imgPickerGetErrorMid = nullptr;

// Entry point for runtime injection (Zygisk, Frida, dlopen, LD_PRELOAD)
__attribute__((constructor))
static void CoreTools_OnLoad() {
    std::thread([]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (g_androidJvm == nullptr) {
            StartCoreToolsOnce();
        }
    }).detach();
}

// Entry point for Java/Smali APK injection (System.loadLibrary("CoreTools"))
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_androidJvm = vm;
    JNIEnv* env = nullptr;
    if (vm && vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK && env) {
        jclass localCls = env->FindClass("com/innersloth/spacemafia/EosUnityPlayerActivity");
        if (localCls) {
            g_activityClass = reinterpret_cast<jclass>(env->NewGlobalRef(localCls));
            g_showKeyboardMid = env->GetStaticMethodID(g_activityClass, "showKeyboard", "(Z)V");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_openUrlMid = env->GetStaticMethodID(g_activityClass, "openUrl", "(Ljava/lang/String;)V");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_getClipboardTextMid = env->GetStaticMethodID(g_activityClass, "getClipboardText", "()Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_restartAppMid = env->GetStaticMethodID(g_activityClass, "restartApp", "()V");
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(localCls);
            __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                                "JNI_OnLoad cached EosUnityPlayerActivity=%p showKeyboard=%p openUrl=%p clipboard=%p restart=%p",
                                g_activityClass, g_showKeyboardMid, g_openUrlMid, g_getClipboardTextMid, g_restartAppMid);
        } else {
            __android_log_print(ANDROID_LOG_WARN, "CoreTools", "JNI_OnLoad: EosUnityPlayerActivity not found");
        }
        if (env->ExceptionCheck()) env->ExceptionClear();

        jclass mgCls = env->FindClass("com/sickomenu/MicroGAuth");
        if (mgCls) {
            g_microGClass = reinterpret_cast<jclass>(env->NewGlobalRef(mgCls));
            g_microGIsInstalledMid = env->GetStaticMethodID(g_microGClass, "isMicroGInstalled", "()Z");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_microGGetPkgMid = env->GetStaticMethodID(g_microGClass, "getDetectedMicroGPackage", "()Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_microGOpenAppMid = env->GetStaticMethodID(g_microGClass, "openMicroGApp", "()Z");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_microGFetchTokenMid = env->GetStaticMethodID(g_microGClass, "fetchGoogleIdToken", "(Z)Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_microGGetEmailMid = env->GetStaticMethodID(g_microGClass, "getLastEmail", "()Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_microGGetErrorMid = env->GetStaticMethodID(g_microGClass, "getLastError", "()Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(mgCls);
            __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                                "JNI_OnLoad cached MicroGAuth=%p fetchToken=%p",
                                g_microGClass, g_microGFetchTokenMid);
        } else {
            __android_log_print(ANDROID_LOG_WARN, "CoreTools", "JNI_OnLoad: com/sickomenu/MicroGAuth not found");
        }
        if (env->ExceptionCheck()) env->ExceptionClear();

        jclass ipCls = env->FindClass("com/sickomenu/ImagePickerActivity");
        if (ipCls) {
            g_imgPickerClass = reinterpret_cast<jclass>(env->NewGlobalRef(ipCls));
            g_imgPickerLaunchMid = env->GetStaticMethodID(g_imgPickerClass, "launchPicker", "()Z");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_imgPickerGetPathMid = env->GetStaticMethodID(g_imgPickerClass, "getSavedImagePath", "()Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            g_imgPickerGetErrorMid = env->GetStaticMethodID(g_imgPickerClass, "getLastError", "()Ljava/lang/String;");
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(ipCls);
            __android_log_print(ANDROID_LOG_INFO, "CoreTools",
                                "JNI_OnLoad cached ImagePickerActivity=%p launch=%p",
                                g_imgPickerClass, g_imgPickerLaunchMid);
        }
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    StartCoreToolsOnce();
    return JNI_VERSION_1_6;
}

#endif // __ANDROID__
