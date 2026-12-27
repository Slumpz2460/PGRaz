#include "gbl_jni.h"

#include "batch_gbl.h"
#include "gbl_autopvp.h"

#include <android/log.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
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
// GetStringUTFChars is NUL-terminated; the copy is still capped so a bad/huge string
// cannot exhaust memory or run past a reasonable option length.
std::string jstring_utf(JNIEnv *env, jstring value, size_t max_bytes = 4096) {
    if (!value || !env) return {};
    clear_pending(env);
    const char *chars = env->GetStringUTFChars(value, nullptr);
    if (!chars) {
        clear_pending(env);
        return {};
    }
    size_t len = 0;
    while (len <= max_bytes && chars[len]) ++len;
    std::string out;
    if (len <= max_bytes) out.assign(chars, len);
    env->ReleaseStringUTFChars(value, chars);
    clear_pending(env);
    return out;
}

// Bounded GetStringUTFRegion copy for fixed buffers. Checks the UTF-16 region length and
// the modified-UTF-8 byte count first, so the region never writes past `cap`.
[[maybe_unused]] bool jstring_utf_into(JNIEnv *env, jstring value, char *out, size_t cap) {
    if (!env || !value || !out || cap == 0) return false;
    out[0] = '\0';
    clear_pending(env);
    const jsize chars = env->GetStringLength(value);
    const jsize bytes = env->GetStringUTFLength(value);
    if (env->ExceptionCheck()) {
        clear_pending(env);
        return false;
    }
    if (chars <= 0 || bytes <= 0 || static_cast<size_t>(bytes) + 1 > cap) return false;
    env->GetStringUTFRegion(value, 0, chars, out);
    if (env->ExceptionCheck()) {
        clear_pending(env);
        out[0] = '\0';
        return false;
    }
    out[cap - 1] = '\0';
    return true;
}

void log_error(const char *message) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message ? message : "error");
}

void log_info(const char *message) {
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", message ? message : "");
}

// JNI entry-point guard: log a PGRazorGBL fault and disarm instead of crossing the JNI
// boundary with a C++ exception (which terminates the process).
void disarm_after_fault(const char *where, const char *detail) noexcept {
    try { pgr_gbl_stop(); } catch (...) {}
    try { pgr_gbl::set_mode(pgr_gbl::Mode::OFF, 0); } catch (...) {}
    g_mode.store(0, std::memory_order_release);
    g_token.store(0, std::memory_order_release);
    char line[320];
    std::snprintf(line, sizeof(line), "op=Fault where=%s detail=%s",
                  where ? where : "unknown", detail ? detail : "unknown");
    log_error(line);
}

int json_int(const std::string &json, const char *key, int fallback) {
    const std::string needle = std::string("\"") + key + "\":";
    size_t at = json.find(needle);
    if (at == std::string::npos) return fallback;
    at += needle.size();
    while (at < json.size() && (json[at] == ' ' || json[at] == '\t')) ++at;
    bool negative = false;
    if (at < json.size() && json[at] == '-') { negative = true; ++at; }
    int value = 0;
    bool digits = false;
    while (at < json.size() && json[at] >= '0' && json[at] <= '9' && value < 1000000) {
        value = value * 10 + (json[at] - '0');
        ++at;
        digits = true;
    }
    if (!digits) return fallback;
    return negative ? -value : value;
}

void gbl_status_day_set(int &day, int &set) {
    const std::string status = pgr_gbl_status_json();
    day = json_int(status, "day", 0);
    set = json_int(status, "set", 0);
}

// Optional reader labels from gbl_autopvp.cpp; focused JNI tests link without it.
extern "C" const char *pgraz_gbl_combat_state_reader_label() __attribute__((weak));
extern "C" const char *pgraz_gbl_challenge_service_reader_label() __attribute__((weak));

void log_gbl_entry(const char *op, int mode, int day, int set, uint64_t session_token,
                   const char *guard_reason, unsigned busy_flags = 0,
                   const char *runtime_enabled = "unknown",
                   const char *foreground_gate = "unknown") {
    const char *cs = pgraz_gbl_combat_state_reader_label ? pgraz_gbl_combat_state_reader_label() : "n/a";
    const char *ic = pgraz_gbl_challenge_service_reader_label ? pgraz_gbl_challenge_service_reader_label() : "n/a";
    if (!cs || !*cs) cs = "n/a";
    if (!ic || !*ic) ic = "n/a";
    char line[512];
    std::snprintf(line, sizeof(line),
                  "op=%s mode=%d day=%d set=%d sessionToken=%llu runtimeEnabled=%s "
                  "foregroundGate=%s busyFlags=0x%x guardReason=%s CombatStateV2=%s "
                  "ICombatChallengeService=%s",
                  op ? op : "GBL", mode, day, set,
                  static_cast<unsigned long long>(session_token),
                  runtime_enabled ? runtime_enabled : "unknown",
                  foreground_gate ? foreground_gate : "unknown",
                  busy_flags, guard_reason ? guard_reason : "none", cs, ic);
    log_info(line);
}

// C++ ActionCallback trampoline. Token is checked before any JNI work. No bridge
// lock is held while dispatchAction runs, so a Java callback that calls back into
// native code cannot deadlock. A daemon thread is attached only for this call.
void dispatch_trampoline_impl(pgr_gbl::Action action, uint64_t session_token, void *) {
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

void dispatch_trampoline(pgr_gbl::Action action, uint64_t session_token, void *user) {
    try {
        dispatch_trampoline_impl(action, session_token, user);
    } catch (const std::exception &error) {
        disarm_after_fault("dispatch_action", error.what());
    } catch (...) {
        disarm_after_fault("dispatch_action", "unknown exception");
    }
}

jint JNICALL native_set_gbl_bridge_impl(JNIEnv *env, jobject bridge) {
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

jint JNICALL native_set_gbl_bridge(JNIEnv *env, jclass, jobject bridge) {
    try {
        return native_set_gbl_bridge_impl(env, bridge);
    } catch (const std::exception &error) {
        disarm_after_fault("set_bridge", error.what());
    } catch (...) {
        disarm_after_fault("set_bridge", "unknown exception");
    }
    return 0;
}

void native_set_gbl_mode_impl(jint mode, jlong session_token) {
    const int requested = int(mode);
    int day = 0, set = 0;
    gbl_status_day_set(day, set);
    log_gbl_entry("ModeChange", requested, day, set, uint64_t(session_token), "entry");
    if (mode < 0 || mode > 3) mode = 0;
    g_mode.store(int(mode), std::memory_order_release);
    g_token.store(uint64_t(session_token), std::memory_order_release);
    pgr_gbl::set_mode(static_cast<pgr_gbl::Mode>(mode), uint64_t(session_token));
    if (requested < 0 || requested > 3)
        log_gbl_entry("ModeChange", int(mode), day, set, uint64_t(session_token),
                      "early_return:invalid_mode_coerced_to_0");
    else
        log_gbl_entry("ModeChange", int(mode), day, set, uint64_t(session_token), "mode_applied",
                      mode == 0 ? 0u : 1u);
}

void JNICALL native_set_gbl_mode(JNIEnv *, jclass, jint mode, jlong session_token) {
    try {
        native_set_gbl_mode_impl(mode, session_token);
    } catch (const std::exception &error) {
        disarm_after_fault("mode_change", error.what());
    } catch (...) {
        disarm_after_fault("mode_change", "unknown exception");
    }
}

jboolean native_start_gbl_batch_impl(JNIEnv *env, jstring data_dir,
                                        jstring account_id, jstring day_key,
                                        jint start_day, jint start_set, jint mode,
                                        jlong session_token, jstring options) {
    log_gbl_entry("Start", int(mode), int(start_day), int(start_set), uint64_t(session_token),
                  "entry");
    if (!env) {
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "early_return:null_jni_env");
        return JNI_FALSE;
    }
    clear_pending(env);
    const std::string dir = jstring_utf(env, data_dir);
    const std::string account = jstring_utf(env, account_id);
    const std::string day = jstring_utf(env, day_key);
    const std::string opts = jstring_utf(env, options);
    if (session_token <= 0) {
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "early_return:invalid_sessionToken");
        return JNI_FALSE;
    }
    if (mode < 0 || mode > 3) {
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "early_return:invalid_mode");
        return JNI_FALSE;
    }
    if (start_day < 1 || start_day > 6 || start_set < 1 || start_set > 5) {
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "early_return:invalid_day_or_set");
        return JNI_FALSE;
    }
    if (dir.empty()) {
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "early_return:empty_data_dir");
        return JNI_FALSE;
    }
    const bool ok = pgr_gbl_start(dir, account, day, int(start_day), int(start_set),
                                  int(mode), uint64_t(session_token), opts);
    clear_pending(env);
    if (ok) {
        g_mode.store(int(mode), std::memory_order_release);
        g_token.store(uint64_t(session_token), std::memory_order_release);
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "started", 1u);
    } else {
        log_gbl_entry("Start", int(mode), int(start_day), int(start_set),
                      uint64_t(session_token), "pgr_gbl_start_rejected");
    }
    return ok ? JNI_TRUE : JNI_FALSE;
}

jboolean JNICALL native_start_gbl_batch(JNIEnv *env, jclass, jstring data_dir,
                                        jstring account_id, jstring day_key,
                                        jint start_day, jint start_set, jint mode,
                                        jlong session_token, jstring options) {
    try {
        return native_start_gbl_batch_impl(env, data_dir, account_id, day_key,
                                           start_day, start_set, mode, session_token, options);
    } catch (const std::exception &error) {
        disarm_after_fault("start_batch", error.what());
    } catch (...) {
        disarm_after_fault("start_batch", "unknown exception");
    }
    if (env) clear_pending(env);
    return JNI_FALSE;
}

void native_stop_gbl_batch_impl(JNIEnv *env) {
    int day = 0, set = 0;
    gbl_status_day_set(day, set);
    const uint64_t token = g_token.load(std::memory_order_acquire);
    log_gbl_entry("Stop", 0, day, set, token, "entry",
                  token ? 1u : 0u);
    pgr_gbl_stop();
    g_mode.store(0, std::memory_order_release);
    g_token.store(0, std::memory_order_release);
    if (env) clear_pending(env);
    log_gbl_entry("Stop", 0, day, set, token, "stopped");
}

void JNICALL native_stop_gbl_batch(JNIEnv *env, jclass) {
    try {
        native_stop_gbl_batch_impl(env);
    } catch (const std::exception &error) {
        disarm_after_fault("stop_batch", error.what());
    } catch (...) {
        disarm_after_fault("stop_batch", "unknown exception");
    }
}

jstring native_get_gbl_status_json_impl(JNIEnv *env) {
    if (!env) return nullptr;
    clear_pending(env);
    const std::string status = pgr_gbl_status_json();
    jstring out = env->NewStringUTF(status.c_str());
    if (!out) clear_pending(env);
    return out;
}

jstring JNICALL native_get_gbl_status_json(JNIEnv *env, jclass) {
    try {
        return native_get_gbl_status_json_impl(env);
    } catch (const std::exception &error) {
        disarm_after_fault("status_json", error.what());
    } catch (...) {
        disarm_after_fault("status_json", "unknown exception");
    }
    if (env) clear_pending(env);
    return nullptr;
}

jstring native_get_gbl_matchup_json_impl(JNIEnv *env) {
    if (!env) return nullptr;
    clear_pending(env);
    const char *raw = pgr_gbl::matchup_json();
    const std::string out_text = raw ? raw : "{}";
    jstring out = env->NewStringUTF(out_text.c_str());
    if (!out) clear_pending(env);
    return out;
}

jstring JNICALL native_get_gbl_matchup_json(JNIEnv *env, jclass) {
    try {
        return native_get_gbl_matchup_json_impl(env);
    } catch (const std::exception &error) {
        disarm_after_fault("matchup_json", error.what());
    } catch (...) {
        disarm_after_fault("matchup_json", "unknown exception");
    }
    if (env) clear_pending(env);
    return nullptr;
}

// Live CombatStateV2 / ICombatChallengeService reader availability for Java audit logs.
jstring JNICALL native_get_gbl_reader_labels(JNIEnv *env, jclass) {
    if (!env) return nullptr;
    try {
        clear_pending(env);
        const char *cs = pgraz_gbl_combat_state_reader_label
            ? pgraz_gbl_combat_state_reader_label() : "n/a";
        const char *ic = pgraz_gbl_challenge_service_reader_label
            ? pgraz_gbl_challenge_service_reader_label() : "n/a";
        if (!cs || !*cs) cs = "n/a";
        if (!ic || !*ic) ic = "n/a";
        char out[96];
        std::snprintf(out, sizeof(out), "CombatStateV2=%s ICombatChallengeService=%s", cs, ic);
        return env->NewStringUTF(out);
    } catch (...) {
        clear_pending(env);
        return nullptr;
    }
}

void native_set_gbl_shield_policy_impl(jboolean enabled) {
    pgr_gbl::set_shield_policy(enabled == JNI_TRUE);
}

void JNICALL native_set_gbl_shield_policy(JNIEnv *env, jclass, jboolean enabled) {
    try {
        if (env) clear_pending(env);
        native_set_gbl_shield_policy_impl(enabled);
    } catch (const std::exception &error) {
        disarm_after_fault("shield_policy", error.what());
    } catch (...) {
        disarm_after_fault("shield_policy", "unknown exception");
    }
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
    {const_cast<char *>("nativeGetGblMatchupJson"), const_cast<char *>("()Ljava/lang/String;"),
     reinterpret_cast<void *>(&native_get_gbl_matchup_json)},
    {const_cast<char *>("nativeGetGblReaderLabels"), const_cast<char *>("()Ljava/lang/String;"),
     reinterpret_cast<void *>(&native_get_gbl_reader_labels)},
    {const_cast<char *>("nativeSetGblShieldPolicy"), const_cast<char *>("(Z)V"),
     reinterpret_cast<void *>(&native_set_gbl_shield_policy)},
};

}  // namespace

int pgrazor_register_gbl_jni_impl(JavaVM *vm, JNIEnv *env) {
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

int pgrazor_register_gbl_jni(JavaVM *vm, JNIEnv *env) {
    try {
        return pgrazor_register_gbl_jni_impl(vm, env);
    } catch (const std::exception &error) {
        disarm_after_fault("register_jni", error.what());
    } catch (...) {
        disarm_after_fault("register_jni", "unknown exception");
    }
    return -1;
}
