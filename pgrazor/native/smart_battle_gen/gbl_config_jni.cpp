// JNI registration for GblAutomationConfig. Registered with RegisterNatives so the
// version script keeps exporting only JNI_OnLoad and pgrazor_native_api. The Java
// method names are nativeSetPostMatchContinue and nativeGetPostMatchContinue.
// This repo ships the class as dev.pgrazor.GblAutomationConfig; the
// com.pgraz.GblAutomationConfig name from the design map is attempted as a best-effort
// alias for wrapper builds that provide it.
#include "smart_battle.hpp"

#include <jni.h>

#include <atomic>
#include <cstdio>

// Weak reference keeps focused host tests linkable without liblog.
extern "C" int __android_log_print(int, const char *, const char *, ...)
    __attribute__((weak, format(printf, 3, 4)));

namespace {

std::atomic<bool> g_jni_logged{false};

jboolean JNICALL native_get_post_match_continue(JNIEnv *, jclass) {
    return pgr_sbg::get_post_match_continue() ? JNI_TRUE : JNI_FALSE;
}

void JNICALL native_set_post_match_continue(JNIEnv *, jclass, jboolean enabled) {
    pgr_sbg::set_post_match_continue(enabled == JNI_TRUE);
}

const JNINativeMethod kMethods[] = {
    {const_cast<char *>("nativeSetPostMatchContinue"), const_cast<char *>("(Z)V"),
     reinterpret_cast<void *>(&native_set_post_match_continue)},
    {const_cast<char *>("nativeGetPostMatchContinue"), const_cast<char *>("()Z"),
     reinterpret_cast<void *>(&native_get_post_match_continue)},
};

bool register_for_class(JNIEnv *env, const char *name) {
    jclass klass = env->FindClass(name);
    if (!klass) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return false;
    }
    const jint rc = env->RegisterNatives(klass, kMethods,
                                         static_cast<jint>(sizeof(kMethods) / sizeof(kMethods[0])));
    env->DeleteLocalRef(klass);
    if (rc != JNI_OK) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return false;
    }
    return true;
}

}  // namespace

int pgrazor_register_smart_battle_gen_jni(void *vm, void *env_ptr) noexcept {
    if (!vm || !env_ptr) return -1;
    JNIEnv *env = static_cast<JNIEnv *>(env_ptr);
    const bool dev_registered = register_for_class(env, "dev/pgrazor/GblAutomationConfig");
    // Best-effort alias; a missing class is expected and cleared above.
    const bool alias_registered = register_for_class(env, "com/pgraz/GblAutomationConfig");
    if (!g_jni_logged.exchange(true, std::memory_order_acq_rel) && __android_log_print) {
        const char *chosen = dev_registered ? "dev/pgrazor/GblAutomationConfig"
                            : alias_registered ? "com/pgraz/GblAutomationConfig"
                                               : "none";
        char line[256];
        std::snprintf(line, sizeof(line),
                      "GBL_CONFIG_JNI class=%s dev/pgrazor/GblAutomationConfig=%d "
                      "com/pgraz/GblAutomationConfig=%d registered=%d",
                      chosen, dev_registered ? 1 : 0, alias_registered ? 1 : 0,
                      (dev_registered || alias_registered) ? 1 : 0);
        __android_log_print(4, "PGRazorGBL", "%s", line);
    }
    return (dev_registered || alias_registered) ? 0 : -1;
}
