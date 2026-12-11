// JNI surface for com.aero.framegen.NativeBridge. One Presenter per capture session.
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>

#include <vector>

#include <memory>
#include <mutex>
#include <string>

#include "presenter.hpp"

namespace {
std::mutex g_errMu;
std::string g_lastError;

void set_error(const std::string& e) {
    std::lock_guard<std::mutex> lk(g_errMu);
    g_lastError = e;
    __android_log_print(ANDROID_LOG_ERROR, "AeroFG", "%s", e.c_str());
}

aero::Presenter* P(jlong h) { return reinterpret_cast<aero::Presenter*>(h); }

jlong nCreate(JNIEnv*, jclass, jint w, jint h) {
    auto p = std::make_unique<aero::Presenter>();
    std::string err;
    if (!p->init(w, h, &err)) {
        set_error("init: " + err);
        return 0;
    }
    return reinterpret_cast<jlong>(p.release());
}

jobject nInputSurface(JNIEnv* env, jclass, jlong h) {
    if (!h || !P(h)->input_window()) return nullptr;
    return ANativeWindow_toSurface(env, P(h)->input_window());
}

jboolean nSetOutput(JNIEnv* env, jclass, jlong h, jobject surface) {
    if (!h) return JNI_FALSE;
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    std::string err;
    if (!P(h)->set_output(win, &err)) {
        set_error("output: " + err);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

jintArray nPostPreview(JNIEnv* env, jclass, jintArray argb, jint w, jint h, jint look, jint upscaler, jfloat strength,
                       jfloat sharpen, jfloat neural) {
    if (!argb || w <= 0 || h <= 0 || env->GetArrayLength(argb) < w * h) return nullptr;
    afg::ImageRGBA8 img(w, h);
    std::vector<jint> px(size_t(w) * h);
    env->GetIntArrayRegion(argb, 0, w * h, px.data());
    for (size_t i = 0; i < px.size(); ++i) {
        const uint32_t c = uint32_t(px[i]);
        img.px[4 * i] = uint8_t(c >> 16), img.px[4 * i + 1] = uint8_t(c >> 8), img.px[4 * i + 2] = uint8_t(c),
        img.px[4 * i + 3] = 255;
    }
    aero::Options o;
    o.look = look, o.upscaler = upscaler, o.look_strength = strength, o.sharpen = sharpen, o.neural = neural;
    const afg::ImageRGBA8 out = afg::post_process(img, w, h, aero::post_for(o));
    for (size_t i = 0; i < px.size(); ++i)
        px[i] = jint(0xFF000000u | uint32_t(out.px[4 * i]) << 16 | uint32_t(out.px[4 * i + 1]) << 8 | out.px[4 * i + 2]);
    jintArray res = env->NewIntArray(w * h);
    env->SetIntArrayRegion(res, 0, w * h, px.data());
    return res;
}

void nSetOptions(JNIEnv*, jclass, jlong h, jboolean enabled, jboolean tint, jfloat hz, jint antiGhost, jint quality,
                 jint upscaler, jint look, jfloat strength, jfloat sharpen, jfloat neural) {
    if (!h) return;
    aero::Options o;
    o.enabled = enabled;
    o.debug_tint = tint;
    o.refresh_hz = hz;
    o.anti_ghost = antiGhost;
    o.quality = quality;
    o.upscaler = upscaler;
    o.look = look;
    o.look_strength = strength;
    o.sharpen = sharpen;
    o.neural = neural;
    P(h)->set_options(o);
}

// [gameFps, outFps, panelHz, genPct, realPct, passPct, pausedPct, ingestMs, lagMs, lock, enabled, valid]
jfloatArray nMetrics(JNIEnv* env, jclass, jlong h) {
    static aero::MetricsState st;  // the app screen's own interval state
    aero::Metrics m;
    if (h) m = P(h)->metrics(st);
    const jfloat v[13] = {m.game_fps, m.out_fps,  m.panel_hz,       m.gen_pct,          m.real_pct,      m.pass_pct,
                          m.paused_pct, m.ingest_ms, m.lag_ms, float(m.lock), m.enabled ? 1.f : 0.f, m.valid ? 1.f : 0.f,
                          m.feedback ? 1.f : 0.f};
    jfloatArray a = env->NewFloatArray(13);
    if (a) env->SetFloatArrayRegion(a, 0, 13, v);
    return a;
}

jstring nStats(JNIEnv* env, jclass, jlong h) { return env->NewStringUTF(h ? P(h)->stats().c_str() : "stopped"); }

void nDestroy(JNIEnv*, jclass, jlong h) { delete P(h); }

jstring nLastError(JNIEnv* env, jclass) {
    std::lock_guard<std::mutex> lk(g_errMu);
    return env->NewStringUTF(g_lastError.c_str());
}
}  // namespace

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass cls = env->FindClass("com/aero/framegen/NativeBridge");
    if (!cls) return JNI_ERR;
    static const JNINativeMethod methods[] = {
        {"nativeCreate", "(II)J", reinterpret_cast<void*>(nCreate)},
        {"nativeInputSurface", "(J)Landroid/view/Surface;", reinterpret_cast<void*>(nInputSurface)},
        {"nativeSetOutput", "(JLandroid/view/Surface;)Z", reinterpret_cast<void*>(nSetOutput)},
        {"nativePostPreview", "([IIIIIFFF)[I", reinterpret_cast<void*>(nPostPreview)},
        {"nativeSetOptions", "(JZZFIIIIFFF)V", reinterpret_cast<void*>(nSetOptions)},
        {"nativeStats", "(J)Ljava/lang/String;", reinterpret_cast<void*>(nStats)},
        {"nativeMetrics", "(J)[F", reinterpret_cast<void*>(nMetrics)},
        {"nativeDestroy", "(J)V", reinterpret_cast<void*>(nDestroy)},
        {"nativeLastError", "()Ljava/lang/String;", reinterpret_cast<void*>(nLastError)},
    };
    if (env->RegisterNatives(cls, methods, sizeof(methods) / sizeof(methods[0])) != JNI_OK) return JNI_ERR;
    return JNI_VERSION_1_6;
}
