#pragma once
#include <jni.h>

// Registers dev.pgrazor.GblActionBridge natives and installs the Auto PvP callback
// trampoline. Returns 0 only when the class and all native methods registered.
int pgrazor_register_gbl_jni(JavaVM *vm, JNIEnv *env);
