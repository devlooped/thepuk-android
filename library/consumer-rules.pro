# R8/ProGuard rules for apps that use the library (applied to them automatically): libthepuk.so finds these methods
# by name (JNI RegisterNatives and GetStaticMethodID), so they must keep their names.
-keep class bot.puk.android.ThePuk {
    native <methods>;
    static void onOpenSettings();
    static void onRestart();
}
