// Android's local dlopen groups do not share weak RTTI by default. This tiny
// root DSO loads BiBi first and the plugin second in ONE lookup group. Keep
// C++ type definitions out of the root so the host's RTTI wins. Provide our
// own JNI_OnLoad so ART does not invoke the dependency's JNI_OnLoad twice.
#include <jni.h>

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* reserved) {
  return JNI_VERSION_1_6;
}

extern int echo_load_components(void);
extern void echo_set_editor_allowed(int allowed);

JNIEXPORT void JNICALL
Java_com_osfans_trime_core_Rime_setEchoEditorAllowed(JNIEnv* env, jclass cls, jboolean allowed) {
  echo_set_editor_allowed(allowed == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_com_osfans_trime_core_Rime_loadEchoModule(JNIEnv* env, jclass cls) {
  return echo_load_components() ? JNI_TRUE : JNI_FALSE;
}
