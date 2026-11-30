#include "ui_internal.h"

#if defined(__ANDROID__)

#include <jni.h>

#include <SDL3/SDL_system.h>

static jobject 取SDL文字视图(JNIEnv *环境)
{
    jclass 活动类 = (*环境)->FindClass(环境, "org/libsdl/app/SDLActivity");
    if (!活动类) {
        if ((*环境)->ExceptionCheck(环境)) {
            (*环境)->ExceptionClear(环境);
        }
        return NULL;
    }
    jfieldID 字段 = (*环境)->GetStaticFieldID(环境, 活动类, "mTextEdit",
                                             "Lorg/libsdl/app/SDLDummyEdit;");
    jobject 视图 = 字段 ? (*环境)->GetStaticObjectField(环境, 活动类, 字段) : NULL;
    (*环境)->DeleteLocalRef(环境, 活动类);
    return 视图;
}

static jobject 取输入法管理器(JNIEnv *环境, jobject 活动, jclass 活动类)
{
    jmethodID 取服务 = (*环境)->GetMethodID(
        环境, 活动类, "getSystemService",
        "(Ljava/lang/String;)Ljava/lang/Object;");
    if (!取服务) {
        return NULL;
    }
    jstring 名称 = (*环境)->NewStringUTF(环境, "input_method");
    jobject 管理器 = (*环境)->CallObjectMethod(环境, 活动, 取服务, 名称);
    if (名称) {
        (*环境)->DeleteLocalRef(环境, 名称);
    }
    return 管理器;
}

void 隐藏Android键盘(void)
{
    JNIEnv *环境 = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject 活动 = (jobject)SDL_GetAndroidActivity();
    if (!环境 || !活动) {
        return;
    }
    jobject 视图 = 取SDL文字视图(环境);
    jclass 活动类 = (*环境)->GetObjectClass(环境, 活动);
    if (视图 && 活动类) {
        jclass 视图类 = (*环境)->GetObjectClass(环境, 视图);
        jmethodID 取令牌 = 视图类 ? (*环境)->GetMethodID(
                                      环境, 视图类, "getWindowToken",
                                      "()Landroid/os/IBinder;")
                                  : NULL;
        jobject 令牌 = 取令牌 ? (*环境)->CallObjectMethod(环境, 视图, 取令牌) : NULL;
        jobject 管理器 = 取输入法管理器(环境, 活动, 活动类);
        if (管理器 && 令牌) {
            jclass 管理器类 = (*环境)->GetObjectClass(环境, 管理器);
            jmethodID 隐藏 = 管理器类 ? (*环境)->GetMethodID(
                                          环境, 管理器类,
                                          "hideSoftInputFromWindow",
                                          "(Landroid/os/IBinder;I)Z")
                                      : NULL;
            if (隐藏) {
                (*环境)->CallBooleanMethod(环境, 管理器, 隐藏, 令牌, 0);
            }
            if (管理器类) {
                (*环境)->DeleteLocalRef(环境, 管理器类);
            }
        }
        if (管理器) (*环境)->DeleteLocalRef(环境, 管理器);
        if (令牌) (*环境)->DeleteLocalRef(环境, 令牌);
        if (视图类) (*环境)->DeleteLocalRef(环境, 视图类);
    }
    if (视图) (*环境)->DeleteLocalRef(环境, 视图);
    if (活动类) (*环境)->DeleteLocalRef(环境, 活动类);
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
}

void 显示Android键盘(void)
{
    JNIEnv *环境 = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject 活动 = (jobject)SDL_GetAndroidActivity();
    if (!环境 || !活动) {
        return;
    }
    jobject 视图 = 取SDL文字视图(环境);
    jclass 活动类 = (*环境)->GetObjectClass(环境, 活动);
    if (视图 && 活动类) {
        jobject 管理器 = 取输入法管理器(环境, 活动, 活动类);
        if (管理器) {
            jclass 管理器类 = (*环境)->GetObjectClass(环境, 管理器);
            jmethodID 显示 = 管理器类 ? (*环境)->GetMethodID(
                                          环境, 管理器类, "showSoftInput",
                                          "(Landroid/view/View;I)Z")
                                      : NULL;
            if (显示) {
                (*环境)->CallBooleanMethod(环境, 管理器, 显示, 视图, 0);
            }
            if (管理器类) {
                (*环境)->DeleteLocalRef(环境, 管理器类);
            }
        }
        if (管理器) (*环境)->DeleteLocalRef(环境, 管理器);
    }
    if (视图) (*环境)->DeleteLocalRef(环境, 视图);
    if (活动类) (*环境)->DeleteLocalRef(环境, 活动类);
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
}

int 获取键盘高度(void)
{
    JNIEnv *环境 = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject 活动 = (jobject)SDL_GetAndroidActivity();
    if (!环境 || !活动) {
        return 0;
    }
    int 结果 = 0;
    jclass 活动类 = NULL;
    jobject 窗口 = NULL;
    jobject 视图 = NULL;
    jobject 矩形 = NULL;
    jclass 视图类 = NULL;
    jclass 矩形类 = NULL;
    do {
        活动类 = (*环境)->GetObjectClass(环境, 活动);
        if (!活动类) break;
        jmethodID 取窗口 = (*环境)->GetMethodID(
            环境, 活动类, "getWindow", "()Landroid/view/Window;");
        if (!取窗口) break;
        窗口 = (*环境)->CallObjectMethod(环境, 活动, 取窗口);
        if (!窗口) break;
        jclass 窗口类 = (*环境)->GetObjectClass(环境, 窗口);
        if (!窗口类) break;
        jmethodID 取装饰 = (*环境)->GetMethodID(
            环境, 窗口类, "getDecorView", "()Landroid/view/View;");
        if (取装饰) {
            视图 = (*环境)->CallObjectMethod(环境, 窗口, 取装饰);
        }
        (*环境)->DeleteLocalRef(环境, 窗口类);
        if (!视图) break;
        视图类 = (*环境)->GetObjectClass(环境, 视图);
        if (!视图类) break;
        jmethodID 取根高 = (*环境)->GetMethodID(环境, 视图类, "getHeight", "()I");
        jmethodID 取可见框 = (*环境)->GetMethodID(
            环境, 视图类, "getWindowVisibleDisplayFrame",
            "(Landroid/graphics/Rect;)V");
        if (!取根高 || !取可见框) break;
        jint 根高 = (*环境)->CallIntMethod(环境, 视图, 取根高);
        矩形类 = (*环境)->FindClass(环境, "android/graphics/Rect");
        if (!矩形类) break;
        jmethodID 构造 = (*环境)->GetMethodID(环境, 矩形类, "<init>", "()V");
        if (!构造) break;
        矩形 = (*环境)->NewObject(环境, 矩形类, 构造);
        if (!矩形) break;
        (*环境)->CallVoidMethod(环境, 视图, 取可见框, 矩形);
        jfieldID 底字段 = (*环境)->GetFieldID(环境, 矩形类, "bottom", "I");
        if (!底字段) break;
        jint 可见底 = (*环境)->GetIntField(环境, 矩形, 底字段);
        结果 = (int)(根高 - 可见底);
        if (结果 < 0) {
            结果 = 0;
        }
    } while (0);
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
        结果 = 0;
    }
    if (矩形) (*环境)->DeleteLocalRef(环境, 矩形);
    if (矩形类) (*环境)->DeleteLocalRef(环境, 矩形类);
    if (视图) (*环境)->DeleteLocalRef(环境, 视图);
    if (视图类) (*环境)->DeleteLocalRef(环境, 视图类);
    if (窗口) (*环境)->DeleteLocalRef(环境, 窗口);
    if (活动类) (*环境)->DeleteLocalRef(环境, 活动类);
    return 结果;
}

void 轻触反馈(void)
{
    JNIEnv *环境 = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject 活动 = (jobject)SDL_GetAndroidActivity();
    if (!环境 || !活动) {
        return;
    }
    jclass 活动类 = (*环境)->GetObjectClass(环境, 活动);
    jobject 窗口 = NULL;
    jobject 装饰 = NULL;
    jclass 窗口类 = NULL;
    jclass 视图类 = NULL;
    do {
        if (!活动类) break;
        jmethodID 取窗口 = (*环境)->GetMethodID(
            环境, 活动类, "getWindow", "()Landroid/view/Window;");
        if (!取窗口) break;
        窗口 = (*环境)->CallObjectMethod(环境, 活动, 取窗口);
        if (!窗口) break;
        窗口类 = (*环境)->GetObjectClass(环境, 窗口);
        if (!窗口类) break;
        jmethodID 取装饰 = (*环境)->GetMethodID(
            环境, 窗口类, "getDecorView", "()Landroid/view/View;");
        if (!取装饰) break;
        装饰 = (*环境)->CallObjectMethod(环境, 窗口, 取装饰);
        if (!装饰) break;
        视图类 = (*环境)->GetObjectClass(环境, 装饰);
        jmethodID 反馈 = 视图类 ? (*环境)->GetMethodID(
                                      环境, 视图类,
                                      "performHapticFeedback", "(I)Z")
                                  : NULL;
        if (反馈) {
            (*环境)->CallBooleanMethod(环境, 装饰, 反馈, 1);
        }
    } while (0);
    if ((*环境)->ExceptionCheck(环境)) {
        (*环境)->ExceptionClear(环境);
    }
    if (视图类) (*环境)->DeleteLocalRef(环境, 视图类);
    if (窗口类) (*环境)->DeleteLocalRef(环境, 窗口类);
    if (装饰) (*环境)->DeleteLocalRef(环境, 装饰);
    if (窗口) (*环境)->DeleteLocalRef(环境, 窗口);
    if (活动类) (*环境)->DeleteLocalRef(环境, 活动类);
}

#else

void 隐藏Android键盘(void)
{
}

void 显示Android键盘(void)
{
}

void 轻触反馈(void)
{
}

int 获取键盘高度(void)
{
    return 0;
}

#endif
