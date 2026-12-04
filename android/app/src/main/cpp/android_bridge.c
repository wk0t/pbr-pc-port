/* Pont JNI Android : transmet les boutons tactiles Wiimote, le pointeur IR et le repertoire de donnees au runtime C. */
#ifdef __ANDROID__
#include <jni.h>
#include <stdint.h>
#include <unistd.h>
#include <android/log.h>

extern void platform_android_set_buttons(uint32_t mask);
extern void platform_android_set_pointer(int valid, float nx, float ny);
extern void menu_toggle(void);

JNIEXPORT void JNICALL
Java_com_wk0t_pbr_MainActivity_nativeSetDataDir(JNIEnv* env, jclass cls, jstring jdir) {
    (void)cls;
    if (!jdir) return;
    const char* dir = (*env)->GetStringUTFChars(env, jdir, NULL);
    if (dir) {
        if (chdir(dir) == 0) {
            __android_log_print(ANDROID_LOG_INFO, "PBR", "Working directory set to %s", dir);
        }
        (*env)->ReleaseStringUTFChars(env, jdir, dir);
    }
}

JNIEXPORT void JNICALL
Java_com_wk0t_pbr_MainActivity_nativeSetTouchButtons(JNIEnv* env, jclass cls, jint mask) {
    (void)env; (void)cls;
    platform_android_set_buttons((uint32_t)mask);
}

JNIEXPORT void JNICALL
Java_com_wk0t_pbr_MainActivity_nativeSetTouchPointer(JNIEnv* env, jclass cls, jboolean valid, jfloat nx, jfloat ny) {
    (void)env; (void)cls;
    platform_android_set_pointer(valid ? 1 : 0, (float)nx, (float)ny);
}

JNIEXPORT void JNICALL
Java_com_wk0t_pbr_MainActivity_nativeToggleMenu(JNIEnv* env, jclass cls) {
    (void)env; (void)cls;
    menu_toggle();
}
#endif
