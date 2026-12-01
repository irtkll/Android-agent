# JNI 通过固定类名/方法名查找 Native 入口，R8 不能改名或删除。
-keep class dev.androidagent.** { *; }
-keepclasseswithmembernames class * {
    native <methods>;
}
