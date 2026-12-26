#pragma once
#include <jni.h>

// Registers dev.pgrazor.TeamLeaderTrain natives (best-effort; a missing class must not
// invalidate the rest of the core registration).
int pgrazor_register_team_leader_jni(JavaVM *vm, JNIEnv *env);
