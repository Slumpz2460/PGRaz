#include "gbl_jni.h"

#include "batch_gbl.h"
#include "gbl_autopvp.h"

#include <android/log.h>
#include <atomic>
#include <mutex>
#include <string>

namespace {

constexpr const char *kTag = "PGRazorGBL";
JavaVM *g_vm = nullptr;
std::mutex g_bridge_mu;
jobject g_bridge = nullptr;
std::atomic<uint64_t> g_token{0};
std::atomic<int> g_mode{0};

void clear_pending(JNIEnv *env) {
    if (env && env->ExceptionCheck()) env->ExceptionClear();
}

// Every string argument may be null: null and JNI failures become an empty string.
std::string jstring_utf(JNIEnv *env, jstring value) {
    if (!value || !env) return {};
    clear_pending(env);
    const char *chars = env->GetStringUTFChars(value, nullptr);
    if (!chars) {
        clear_pending(env);
        return {};
    }
    std::string out(chars);
    env->ReleaseStringUTFChars(value, chars);
    clear_pending(env);
    return out;
}

void log_error(const char *message) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message ? message : "error");
}

void log_info(const char *message) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", message ? message : "");
}

// C++ ActionCallback trampoline. Token is checked before any JNI work. No bridge
// lock is held while dispatchAction runs, so a Java callback that calls back into
// native code cannot deadlock. A daemon thread is attached only for this call.
void dispatch_trampoline(pgr_gbl::Action action, uint64_t session_token, void *) {
    if (!pgr_gbl::token_current(session_token)) return;
    if (!g_vm) {
        log_error("JavaVM unavailable; action dropped");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_bridge_mu);
        if (!g_bridge) {
            log_error("GblActionBridge is null; action dropped");
            return;
        }
    }
    JNIEnv *env = nullptr;
    bool attached = false;
    const jint env_status = g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
    if (env_status == JNI_EDETACHED) {
#if defined(__ANDROID__)
        const jint attach_status = g_vm->AttachCurrentThread(&env, nullptr);
#else
        const jint attach_status = g_vm->AttachCurrentThread(reinterpret_cast<void **>(&env), nullptr);
#endif
        if (attach_status != JNI_OK || !env) {
            log_error("AttachCurrentThread failed; action dropped");
            return;
        }
        attached = true;
    } else if (env_status != JNI_OK || !env) {
        log_error("GetEnv failed; action dropped");
        return;
    }

    jobject local = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_bridge_mu);
        if (g_bridge) local = env->NewLocalRef(g_bridge);
    }
    if (!local) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        log_error("GblActionBridge is null; action dropped");
        if (attached) g_vm->DetachCurrentThread();
        return;
    }

    jclass klass = env->GetObjectClass(local);
    if (!klass) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        log_error("GblActionBridge class unavailable; action dropped");
        env->DeleteLocalRef(local);
        if (attached) g_vm->DetachCurrentThread();
        return;
    }
    // Resolve on each dispatch instead of caching a raw jmethodID: a classloader
    // reload or unload can invalidate cached IDs.
    jmethodID method = env->GetMethodID(klass, "dispatchAction", "(IJ)V");
    env->DeleteLocalRef(klass);
    if (!method) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        log_error("GblActionBridge.dispatchAction(IJ)V missing; action dropped");
        env->DeleteLocalRef(local);
        if (attached) g_vm->DetachCurrentThread();
        return;
    }
    env->CallVoidMethod(local, method, static_cast<jint>(action), static_cast<jlong>(session_token));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        log_error("GblActionBridge.dispatchAction threw; exception cleared");
    }
    env->DeleteLocalRef(local);
    if (attached) g_vm->DetachCurrentThread();
}

jint JNICALL native_set_gbl_bridge(JNIEnv *env, jclass, jobject bridge) {
    if (!env) return 0;
    clear_pending(env);
    jobject old = nullptr;
    jobject global = nullptr;
    if (bridge) {
        global = env->NewGlobalRef(bridge);
        if (!global) {
            clear_pending(env);
            log_error("NewGlobalRef failed for GblActionBridge");
            return 0;
        }
        // Verify the method signature before accepting the bridge.
        jclass local_class = env->GetObjectClass(bridge);
        jmethodID method = local_class ? env->GetMethodID(local_class, "dispatchAction", "(IJ)V") : nullptr;
        if (local_class) env->DeleteLocalRef(local_class);
        if (!method) {
            clear_pending(env);
            if (global) env->DeleteGlobalRef(global);
            log_error("GblActionBridge.dispatchAction(IJ)V missing; bridge rejected");
            return 0;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_bridge_mu);
        old = g_bridge;
        g_bridge = global;
    }
    if (old) env->DeleteGlobalRef(old);
    return 1;
}

void JNICALL native_set_gbl_mode(JNIEnv *, jclass, jint mode, jlong session_token) {
    if (mode < 0 || mode > 3) mode = 0;
    g_mode.store(int(mode), std::memory_order_release);
    g_token.store(uint64_t(session_token), std::memory_order_release);
    pgr_gbl::set_mode(static_cast<pgr_gbl::Mode>(mode), uint64_t(session_token));
}

jboolean JNICALL native_start_gbl_batch(JNIEnv *env, jclass, jstring data_dir,
                                        jstring account_id, jstring day_key,
                                        jint start_day, jint start_set, jint mode,
                                        jlong session_token, jstring options) {
    if (!env) return JNI_FALSE;
    clear_pending(env);
    const std::string dir = jstring_utf(env, data_dir);
    const std::string account = jstring_utf(env, account_id);
    const std::string day = jstring_utf(env, day_key);
    const std::string opts = jstring_utf(env, options);
    if (session_token <= 0) return JNI_FALSE;
    if (mode < 0 || mode > 3) return JNI_FALSE;
    if (start_day < 1 || start_day > 6 || start_set < 1 || start_set > 5) return JNI_FALSE;
    if (dir.empty()) return JNI_FALSE;
    const bool ok = pgr_gbl_start(dir, account, day, int(start_day), int(start_set),
                                  int(mode), uint64_t(session_token), opts);
    clear_pending(env);
    if (ok) {
        g_mode.store(int(mode), std::memory_order_release);
        g_token.store(uint64_t(session_token), std::memory_order_release);
    }
    return ok ? JNI_TRUE : JNI_FALSE;
}

void JNICALL native_stop_gbl_batch(JNIEnv *env, jclass) {
    pgr_gbl_stop();
    g_mode.store(0, std::memory_order_release);
    g_token.store(0, std::memory_order_release);
    clear_pending(env);
}

jstring JNICALL native_get_gbl_status_json(JNIEnv *env, jclass) {
    if (!env) return nullptr;
    clear_pending(env);
    const std::string status = pgr_gbl_status_json();
    jstring out = env->NewStringUTF(status.c_str());
    if (!out) clear_pending(env);
    return out;
}

const JNINativeMethod kMethods[] = {
    {const_cast<char *>("nativeSetGblBridge"), const_cast<char *>("(Ldev/pgrazor/GblActionBridge;)V"),
     reinterpret_cast<void *>(&native_set_gbl_bridge)},
    {const_cast<char *>("nativeSetGblMode"), const_cast<char *>("(IJ)V"),
     reinterpret_cast<void *>(&native_set_gbl_mode)},
    {const_cast<char *>("nativeStartGblBatch"),
     const_cast<char *>("(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;IIIJLjava/lang/String;)Z"),
     reinterpret_cast<void *>(&native_start_gbl_batch)},
    {const_cast<char *>("nativeStopGblBatch"), const_cast<char *>("()V"),
     reinterpret_cast<void *>(&native_stop_gbl_batch)},
    {const_cast<char *>("nativeGetGblStatusJson"), const_cast<char *>("()Ljava/lang/String;"),
     reinterpret_cast<void *>(&native_get_gbl_status_json)},
};

}  // namespace

int pgrazor_register_gbl_jni(JavaVM *vm, JNIEnv *env) {
    if (!vm || !env) return -1;
    g_vm = vm;
    jclass klass = env->FindClass("dev/pgrazor/GblActionBridge");
    if (!klass) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return -1;
    }
    const jint rc = env->RegisterNatives(klass, kMethods, static_cast<jint>(sizeof(kMethods) / sizeof(kMethods[0])));
    env->DeleteLocalRef(klass);
    if (rc != JNI_OK) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        return -1;
    }
    pgr_gbl::set_action_callback(&dispatch_trampoline, nullptr);
    log_info("GBL JNI bridge registered");
    return 0;
}
