// La parte Java del motor de widgets (Widgets.java). Todo se llama desde el hilo de los widgets.
// (los textos van como bytes UTF-8: así llegan bien los emoji y cualquier otro carácter)
#include <jni.h>

#include <string>

#include "widgets.h"

namespace {

JNIEnv *g_env = nullptr;   // el del hilo de los widgets, mientras corre una llamada
jclass g_cls = nullptr;
jmethodID g_onShow = nullptr, g_onLog = nullptr;

std::string str(JNIEnv *env, jbyteArray a) {
    if (!a) return {};
    jsize n = env->GetArrayLength(a);
    std::string s((size_t)n, '\0');
    if (n) env->GetByteArrayRegion(a, 0, n, reinterpret_cast<jbyte *>(&s[0]));
    return s;
}

jbyteArray bytes(JNIEnv *env, const std::string &s) {
    jbyteArray a = env->NewByteArray((jsize)s.size());
    if (a && !s.empty()) env->SetByteArrayRegion(a, 0, (jsize)s.size(), reinterpret_cast<const jbyte *>(s.data()));
    return a;
}

void call(jmethodID m, int id, const std::string &s) {
    if (!g_env || !g_cls || !m) return;
    jbyteArray a = bytes(g_env, s);
    g_env->CallStaticVoidMethod(g_cls, m, (jint)id, a);
    if (g_env->ExceptionCheck()) g_env->ExceptionClear();
    g_env->DeleteLocalRef(a);
}

struct Scope {   // (cada llamada desde Java deja su JNIEnv para las respuestas)
    explicit Scope(JNIEnv *e) { g_env = e; }
    ~Scope() { g_env = nullptr; }
};

}  // namespace

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_Widgets_nativeInit(JNIEnv *env, jclass cls) {
    if (!g_cls) g_cls = (jclass)env->NewGlobalRef(cls);
    g_onShow = env->GetStaticMethodID(cls, "onShow", "(I[B)V");
    g_onLog = env->GetStaticMethodID(cls, "onLog", "(I[B)V");
    wgt::setHost({[](int id, const std::string &t) { call(g_onShow, id, t); },
                  [](int id, const std::string &m) { call(g_onLog, id, m); }});
}

/// Devuelve "" si arrancó, o el motivo por el que no
extern "C" JNIEXPORT jbyteArray JNICALL
Java_org_questvrbridge_client_Widgets_nativeStart(JNIEnv *env, jclass, jint id, jbyteArray src, jbyteArray granted) {
    Scope s(env);
    std::string err;
    wgt::start(id, str(env, src), str(env, granted), err);
    return bytes(env, err);
}

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_Widgets_nativeStop(JNIEnv *env, jclass, jint id) { Scope s(env); wgt::stop(id); }

extern "C" JNIEXPORT jbyteArray JNICALL
Java_org_questvrbridge_client_Widgets_nativeMeta(JNIEnv *env, jclass, jint id) { Scope s(env); return bytes(env, wgt::meta(id)); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_Widgets_nativeData(JNIEnv *env, jclass, jbyteArray json) { Scope s(env); wgt::setData(str(env, json)); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_Widgets_nativeTick(JNIEnv *env, jclass) { Scope s(env); wgt::tick(); }

extern "C" JNIEXPORT void JNICALL
Java_org_questvrbridge_client_Widgets_nativeTap(JNIEnv *env, jclass, jint id, jint action) { Scope s(env); wgt::tap(id, action); }
