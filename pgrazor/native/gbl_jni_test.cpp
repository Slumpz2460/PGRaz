// Focused JNI bridge tests: token check, null bridge, throwing callback and
// attach/detach lifecycle, using a fake JNIEnv/JavaVM function table.
#include <jni.h>

#include "batch_gbl.h"
#include "gbl_autopvp.h"

#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "gbl_jni.cpp"

namespace {
int call_count = 0, clear_count = 0, attach_count = 0, detach_count = 0;
int global_refs = 0, global_deletes = 0, local_deletes = 0;
bool pending_exception = false, throw_on_call = false, fail_method = false;
bool detached = true;
uint64_t stub_token = 77;
bool stub_mode_on = true;

JNIEnv fake_env_obj{};

jint JNICALL fake_get_env(JavaVM *, void **penv, jint) {
    if (detached) {
        if (penv) *penv = nullptr;
        return JNI_EDETACHED;
    }
    if (penv) *penv = &fake_env_obj;
    return JNI_OK;
}
#if defined(__ANDROID__)
jint JNICALL fake_attach(JavaVM *, JNIEnv **penv, void *) {
#else
jint JNICALL fake_attach(JavaVM *, void **penv, void *) {
#endif
    ++attach_count;
    detached = false;
    if (penv) *penv = &fake_env_obj;
    return JNI_OK;
}
jint JNICALL fake_detach(JavaVM *) {
    ++detach_count;
    detached = true;
    return JNI_OK;
}
jobject JNICALL fake_new_global_ref(JNIEnv *, jobject obj) {
    ++global_refs;
    return obj;
}
void JNICALL fake_delete_global_ref(JNIEnv *, jobject) { ++global_deletes; }
jobject JNICALL fake_new_local_ref(JNIEnv *, jobject obj) { return obj; }
void JNICALL fake_delete_local_ref(JNIEnv *, jobject) { ++local_deletes; }
jclass JNICALL fake_get_object_class(JNIEnv *, jobject) { return reinterpret_cast<jclass>(uintptr_t(0x2002)); }
jmethodID JNICALL fake_get_method_id(JNIEnv *, jclass, const char *name, const char *sig) {
    if (fail_method || std::strcmp(name, "dispatchAction") != 0 || std::strcmp(sig, "(IJ)V") != 0) {
        pending_exception = true;
        return nullptr;
    }
    return reinterpret_cast<jmethodID>(uintptr_t(0x3003));
}
void JNICALL fake_call_void_method_v(JNIEnv *, jobject, jmethodID, va_list) {
    ++call_count;
    if (throw_on_call) pending_exception = true;
}
jboolean JNICALL fake_exception_check(JNIEnv *) { return pending_exception ? JNI_TRUE : JNI_FALSE; }
void JNICALL fake_exception_clear(JNIEnv *) {
    if (pending_exception) {
        pending_exception = false;
        ++clear_count;
    }
}
jclass JNICALL fake_find_class(JNIEnv *, const char *) { return reinterpret_cast<jclass>(uintptr_t(0x4004)); }
jint JNICALL fake_register_natives(JNIEnv *, jclass, const JNINativeMethod *, jint) { return JNI_OK; }
jstring JNICALL fake_new_string_utf(JNIEnv *, const char *) { return reinterpret_cast<jstring>(uintptr_t(0x5005)); }
jthrowable JNICALL fake_exception_occurred(JNIEnv *) { return nullptr; }
void JNICALL fake_exception_describe(JNIEnv *) {}
void JNICALL fake_fatal_error(JNIEnv *, const char *) {}
const char *JNICALL fake_get_utf_chars(JNIEnv *, jstring, jboolean *) { return ""; }
void JNICALL fake_release_utf_chars(JNIEnv *, jstring, const char *) {}
}  // namespace

extern "C" int __android_log_print(int, const char *, const char *, ...) { return 0; }

namespace pgr_gbl {
bool token_current(uint64_t token) { return stub_mode_on && token == stub_token; }
void set_mode(Mode, uint64_t) noexcept {}
void set_shield_policy(bool) {}
void set_action_callback(ActionCallback, void *) {}
const char *matchup_json() { return "{}"; }
}  // namespace pgr_gbl

bool pgr_gbl_start(const std::string &, const std::string &, const std::string &, int, int, int, uint64_t,
                   const std::string &) noexcept { return false; }
void pgr_gbl_stop() noexcept {}
std::string pgr_gbl_status_json() noexcept { return "{}"; }

int main() {
#if defined(__ANDROID__)
    using InvokeTable = JNIInvokeInterface;
    using NativeTable = JNINativeInterface;
#else
    using InvokeTable = JNIInvokeInterface_;
    using NativeTable = JNINativeInterface_;
#endif
    InvokeTable invoke{};
    invoke.AttachCurrentThread = &fake_attach;
    invoke.DetachCurrentThread = &fake_detach;
    invoke.GetEnv = &fake_get_env;
    JNIEnv env{};
    NativeTable table{};
    table.NewGlobalRef = &fake_new_global_ref;
    table.DeleteGlobalRef = &fake_delete_global_ref;
    table.NewLocalRef = &fake_new_local_ref;
    table.DeleteLocalRef = &fake_delete_local_ref;
    table.GetObjectClass = &fake_get_object_class;
    table.GetMethodID = &fake_get_method_id;
    table.CallVoidMethodV = &fake_call_void_method_v;
    table.ExceptionCheck = &fake_exception_check;
    table.ExceptionClear = &fake_exception_clear;
    table.ExceptionOccurred = &fake_exception_occurred;
    table.ExceptionDescribe = &fake_exception_describe;
    table.FatalError = &fake_fatal_error;
    table.FindClass = &fake_find_class;
    table.RegisterNatives = &fake_register_natives;
    table.NewStringUTF = &fake_new_string_utf;
    table.GetStringUTFChars = &fake_get_utf_chars;
    table.ReleaseStringUTFChars = &fake_release_utf_chars;
    env.functions = &table;
    fake_env_obj = env;
    JavaVM vm{};
    vm.functions = &invoke;
    g_vm = &vm;
    assert(pgrazor_register_gbl_jni(&vm, &fake_env_obj) == 0);

    // Null bridge: dispatch returns cleanly without invoking Java and without attaching.
    dispatch_trampoline(pgr_gbl::Action::SHIELD_YES, stub_token, nullptr);
    assert(call_count == 0 && clear_count == 0 && attach_count == 0 && detach_count == 0);

    // Install a bridge. A daemon thread is attached for the call and detached only because
    // this fake reports JNI_EDETACHED.
    jobject bridge = reinterpret_cast<jobject>(uintptr_t(0x1001));
    assert(native_set_gbl_bridge(&fake_env_obj, nullptr, bridge) == 1);
    assert(g_bridge != nullptr && global_refs == 1);
    throw_on_call = true;
    detached = true;
    dispatch_trampoline(pgr_gbl::Action::TAP_FAST, stub_token, nullptr);
    assert(call_count == 1);
    assert(clear_count == 1 && !pending_exception);
    assert(attach_count == 1 && detach_count == 1);

    // Already attached: detach must NOT be called.
    throw_on_call = false;
    detached = false;
    dispatch_trampoline(pgr_gbl::Action::TAP_FAST, stub_token, nullptr);
    assert(call_count == 2 && attach_count == 1 && detach_count == 1 && clear_count == 1);

    // Missing method: exception is cleared and call is skipped.
    fail_method = true;
    pending_exception = false;
    dispatch_trampoline(pgr_gbl::Action::CHARGE_1, stub_token, nullptr);
    assert(call_count == 2 && clear_count == 2 && !pending_exception);
    fail_method = false;

    // Throwing callback while already attached clears the exception and does not detach.
    throw_on_call = true;
    detached = false;
    dispatch_trampoline(pgr_gbl::Action::TAP_FAST, stub_token, nullptr);
    assert(call_count == 3 && clear_count == 3 && !pending_exception);
    assert(attach_count == 1 && detach_count == 1);
    throw_on_call = false;

    // Stale token: dropped before touching JNI.
    stub_token = 78;
    dispatch_trampoline(pgr_gbl::Action::QUIT_MATCH, 77, nullptr);
    assert(call_count == 3);

    // Clearing the bridge deletes the old global ref; subsequent dispatch is a clean no-op.
    assert(native_set_gbl_bridge(&fake_env_obj, nullptr, nullptr) == 1);
    assert(g_bridge == nullptr && global_deletes == 1);
    detached = false;
    stub_token = 77;
    dispatch_trampoline(pgr_gbl::Action::CLAIM_REWARD, 77, nullptr);
    assert(call_count == 3 && !pending_exception);

    std::puts("PASS gbl_jni token, null bridge, exception clear and attach/detach lifecycle");
    return 0;
}
