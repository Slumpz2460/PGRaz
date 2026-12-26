#include "team_leader_train_jni.h"

#include "team_leader_train.h"

#include <cstddef>
#include <cstring>

namespace {

bool copy_jstring(JNIEnv *env, jstring value, char *out, size_t cap) {
  if (!out || cap == 0) return false;
  out[0] = '\0';
  if (!env || !value) return false;
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return false;
  }
  const jsize chars = env->GetStringLength(value);
  const jsize bytes = env->GetStringUTFLength(value);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return false;
  }
  if (chars <= 0 || bytes <= 0 || static_cast<size_t>(bytes) + 1 > cap) return false;
  env->GetStringUTFRegion(value, 0, chars, out);
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    out[0] = '\0';
    return false;
  }
  out[bytes] = '\0';
  return true;
}

jboolean JNICALL jni_start_round(JNIEnv *env, jclass, jstring npc_template_id, jint completed,
                                 jint target, jint cooldown_ms, jint backoff_ms) {
  char npc[64] = {0};
  if (!copy_jstring(env, npc_template_id, npc, sizeof(npc))) return JNI_FALSE;
  return pgr_team_leader_start_round(npc, completed, target, cooldown_ms, backoff_ms)
      ? JNI_TRUE : JNI_FALSE;
}

void JNICALL jni_stop_round(JNIEnv *, jclass) {
  pgr_team_leader_stop_round();
}

jstring JNICALL jni_poll_result(JNIEnv *env, jclass) {
  if (!env) return nullptr;
  char json[1024] = {0};
  if (!pgr_team_leader_status_json(json, sizeof(json))) return nullptr;
  return env->NewStringUTF(json);
}

const JNINativeMethod kMethods[] = {
    {"nativeStartRound", "(Ljava/lang/String;IIII)Z", reinterpret_cast<void *>(jni_start_round)},
    {"nativeStopRound", "()V", reinterpret_cast<void *>(jni_stop_round)},
    {"nativePollResult", "()Ljava/lang/String;", reinterpret_cast<void *>(jni_poll_result)},
};

}  // namespace

int pgrazor_register_team_leader_jni(JavaVM *vm, JNIEnv *env) {
  (void)vm;
  if (!env) return -1;
  jclass clazz = env->FindClass("dev/pgrazor/TeamLeaderTrain");
  if (!clazz) {
    if (env->ExceptionCheck()) env->ExceptionClear();
    return -1;
  }
  const int rc = env->RegisterNatives(clazz, kMethods,
                                      static_cast<jint>(sizeof(kMethods) / sizeof(kMethods[0])));
  if (rc != 0 && env->ExceptionCheck()) env->ExceptionClear();
  env->DeleteLocalRef(clazz);
  return rc == 0 ? 0 : -1;
}
