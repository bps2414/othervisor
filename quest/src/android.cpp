// SPDX-License-Identifier: GPL-3.0-or-later
#include "android.hpp"

#include "log.hpp"

#include <android/bitmap.h>
#include <android_native_app_glue.h>
#include <cstring>

void Java::start(android_app *app)
{
    app_ = app;
    app->activity->vm->AttachCurrentThread(&env_, nullptr);
    jobject activity = app->activity->clazz;
    jclass type = env_->GetObjectClass(activity);
    jmethodID service = env_->GetMethodID(type, "getSystemService",
                                          "(Ljava/lang/String;)Ljava/lang/Object;");
    jobject manager = env_->CallObjectMethod(activity, service, env_->NewStringUTF("wifi"));
    if (failed("wifi") || !manager)
        return;
    jclass wifi = env_->GetObjectClass(manager);
    jobject multicast = env_->CallObjectMethod(
        manager,
        env_->GetMethodID(wifi, "createMulticastLock",
                          "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;"),
        env_->NewStringUTF("othervisor"));
    if (!failed("multicast") && multicast)
        multicast_ = env_->NewGlobalRef(multicast);
    constexpr jint FULL_LOW_LATENCY = 4;
    jobject lock = env_->CallObjectMethod(
        manager,
        env_->GetMethodID(wifi, "createWifiLock",
                          "(ILjava/lang/String;)Landroid/net/wifi/WifiManager$WifiLock;"),
        FULL_LOW_LATENCY, env_->NewStringUTF("othervisor"));
    if (!failed("wifi lock") && lock)
        wifi_ = env_->NewGlobalRef(lock);
}

void Java::stop()
{
    hold_wifi(false);
    if (app_)
        app_->activity->vm->DetachCurrentThread();
    app_ = nullptr;
}

bool Java::failed(const char *where)
{
    if (!env_->ExceptionCheck())
        return false;
    env_->ExceptionDescribe();
    env_->ExceptionClear();
    LOG("java: failed in %s", where);
    return true;
}

void Java::hold_wifi(bool on)
{
    for (jobject lock : {multicast_, wifi_}) {
        if (!lock)
            continue;
        jclass type = env_->GetObjectClass(lock);
        bool held = env_->CallBooleanMethod(lock, env_->GetMethodID(type, "isHeld", "()Z"));
        if (held != on)
            env_->CallVoidMethod(lock, env_->GetMethodID(type, on ? "acquire" : "release", "()V"));
        failed("new wifi lock");
        env_->DeleteLocalRef(type);
    }
}

std::string Java::language()
{
    char code[3] = {}, country[3] = {};
    AConfiguration_getLanguage(app_->config, code);
    AConfiguration_getCountry(app_->config, country);
    return *country ? std::string(code) + "-" + country : code;
}

// Global: without it, the system font.
bool Java::font()
{
    if (font_)
        return true;
    env_->PushLocalFrame(16);
    jobject activity = app_->activity->clazz;
    jclass type = env_->FindClass("android/graphics/Typeface");
    jobject assets = env_->CallObjectMethod(
        activity, env_->GetMethodID(env_->GetObjectClass(activity), "getAssets",
                                    "()Landroid/content/res/AssetManager;"));
    jobject font = env_->CallStaticObjectMethod(
        type,
        env_->GetStaticMethodID(type, "createFromAsset",
                                "(Landroid/content/res/AssetManager;Ljava/lang/String;)"
                                "Landroid/graphics/Typeface;"),
        assets, env_->NewStringUTF("Onest.ttf"));
    if (!failed("font") && font)
        font_ = env_->NewGlobalRef(font);
    env_->PopLocalFrame(nullptr);
    return font_;
}

jobject Java::painter(float size, int weight)
{
    env_->PushLocalFrame(16);
    jclass type = env_->FindClass("android/graphics/Paint");
    if (!paint_) {
        constexpr jint ANTI_ALIAS_SUBPIXEL = 1 | 128;
        jobject paint = env_->NewObject(type, env_->GetMethodID(type, "<init>", "(I)V"), ANTI_ALIAS_SUBPIXEL);
        env_->CallVoidMethod(paint, env_->GetMethodID(type, "setColor", "(I)V"), static_cast<jint>(0xFFFFFFFF));
        if (font())
            env_->CallObjectMethod(paint,
                                   env_->GetMethodID(type, "setTypeface",
                                                     "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;"),
                                   font_);
        if (!failed("paint"))
            paint_ = env_->NewGlobalRef(paint);
    }
    if (paint_) {
        std::string axis = "'wght' " + std::to_string(weight);
        env_->CallVoidMethod(paint_, env_->GetMethodID(type, "setTextSize", "(F)V"), size);
        env_->CallBooleanMethod(paint_, env_->GetMethodID(type, "setFontVariationSettings", "(Ljava/lang/String;)Z"),
                                env_->NewStringUTF(axis.c_str()));
        failed("text style");
    }
    env_->PopLocalFrame(nullptr);
    return paint_;
}

float Java::measure(const std::string &text, float size, int weight)
{
    jobject paint = painter(size, weight);
    if (!paint)
        return 0;
    env_->PushLocalFrame(4);
    jclass type = env_->FindClass("android/graphics/Paint");
    float width = env_->CallFloatMethod(paint, env_->GetMethodID(type, "measureText", "(Ljava/lang/String;)F"),
                                        env_->NewStringUTF(text.c_str()));
    if (failed("measure"))
        width = 0;
    env_->PopLocalFrame(nullptr);
    return width;
}

TextMask Java::mask(const std::string &text, float size, int weight)
{
    TextMask out;
    float advance = measure(text, size, weight);
    jobject paint = painter(size, weight);
    if (!paint || advance <= 0)
        return out;
    env_->PushLocalFrame(16);
    constexpr int MARGIN = 2;
    out.width = static_cast<int>(advance) + 1 + 2 * MARGIN;
    out.height = static_cast<int>(size * 1.4f) + 2;
    out.baseline = size * 1.05f;
    jclass bitmap_type = env_->FindClass("android/graphics/Bitmap");
    jclass config_type = env_->FindClass("android/graphics/Bitmap$Config");
    jclass canvas_type = env_->FindClass("android/graphics/Canvas");
    jobject config = env_->GetStaticObjectField(
        config_type, env_->GetStaticFieldID(config_type, "ALPHA_8", "Landroid/graphics/Bitmap$Config;"));
    jobject bitmap = env_->CallStaticObjectMethod(
        bitmap_type,
        env_->GetStaticMethodID(bitmap_type, "createBitmap",
                                "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;"),
        out.width, out.height, config);
    if (failed("bitmap") || !bitmap) {
        env_->PopLocalFrame(nullptr);
        return {};
    }
    jobject canvas = env_->NewObject(
        canvas_type, env_->GetMethodID(canvas_type, "<init>", "(Landroid/graphics/Bitmap;)V"), bitmap);
    env_->CallVoidMethod(canvas,
                         env_->GetMethodID(canvas_type, "drawText",
                                           "(Ljava/lang/String;FFLandroid/graphics/Paint;)V"),
                         env_->NewStringUTF(text.c_str()), static_cast<jfloat>(MARGIN), out.baseline, paint);
    failed("text mask");
    AndroidBitmapInfo info{};
    void *pixels = nullptr;
    out.pixels.resize(static_cast<size_t>(out.width) * static_cast<size_t>(out.height));
    if (!AndroidBitmap_getInfo(env_, bitmap, &info) && !AndroidBitmap_lockPixels(env_, bitmap, &pixels)) {
        for (int y = 0; y < out.height; y++)
            memcpy(&out.pixels[static_cast<size_t>(y) * static_cast<size_t>(out.width)],
                   static_cast<uint8_t *>(pixels) + static_cast<size_t>(y) * info.stride,
                   static_cast<size_t>(out.width));
        AndroidBitmap_unlockPixels(env_, bitmap);
    }
    env_->PopLocalFrame(nullptr);
    return out;
}

// A local reference: the caller frees it with its frame.
jobject Java::service(const char *name)
{
    jobject activity = app_->activity->clazz;
    jobject found = env_->CallObjectMethod(
        activity,
        env_->GetMethodID(env_->GetObjectClass(activity), "getSystemService",
                          "(Ljava/lang/String;)Ljava/lang/Object;"),
        env_->NewStringUTF(name));
    return failed(name) ? nullptr : found;
}

WifiFacts Java::wifi()
{
    WifiFacts out;
    env_->PushLocalFrame(16);
    if (jobject manager = service("wifi")) {
        jobject info = env_->CallObjectMethod(
            manager, env_->GetMethodID(env_->GetObjectClass(manager), "getConnectionInfo",
                                       "()Landroid/net/wifi/WifiInfo;"));
        if (!failed("wifi info") && info) {
            jclass type = env_->GetObjectClass(info);
            out.connected = env_->CallIntMethod(info, env_->GetMethodID(type, "getIpAddress", "()I")) != 0;
            out.megahertz = env_->CallIntMethod(info, env_->GetMethodID(type, "getFrequency", "()I"));
            out.signal = env_->CallIntMethod(info, env_->GetMethodID(type, "getRssi", "()I"));
            if (failed("wifi values"))
                out = {};
        }
    }
    env_->PopLocalFrame(nullptr);
    return out;
}

int Java::battery(bool &charging)
{
    int percent = -1;
    charging = false;
    env_->PushLocalFrame(16);
    if (jobject manager = service("batterymanager")) {
        constexpr jint CAPACITY = 4;
        jclass type = env_->GetObjectClass(manager);
        percent = env_->CallIntMethod(manager, env_->GetMethodID(type, "getIntProperty", "(I)I"), CAPACITY);
        charging = env_->CallBooleanMethod(manager, env_->GetMethodID(type, "isCharging", "()Z"));
        if (failed("battery") || percent < 0 || percent > 100)
            percent = -1;
    }
    env_->PopLocalFrame(nullptr);
    return percent;
}

// FindClass does not see the classes of the app from this thread: the activity does.
jclass Java::updater()
{
    if (updater_)
        return updater_;
    env_->PushLocalFrame(16);
    jobject activity = app_->activity->clazz;
    jobject loader = env_->CallObjectMethod(
        activity, env_->GetMethodID(env_->GetObjectClass(activity), "getClassLoader", "()Ljava/lang/ClassLoader;"));
    if (!failed("class loader") && loader) {
        jobject type = env_->CallObjectMethod(
            loader, env_->GetMethodID(env_->GetObjectClass(loader), "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;"),
            env_->NewStringUTF("dev.othervisor.quest.Updater"));
        if (!failed("updater") && type)
            updater_ = static_cast<jclass>(env_->NewGlobalRef(type));
    }
    env_->PopLocalFrame(nullptr);
    return updater_;
}

void Java::update(const std::string &url)
{
    if (!updater())
        return;
    env_->PushLocalFrame(4);
    env_->CallStaticVoidMethod(updater_,
                               env_->GetStaticMethodID(updater_, "start",
                                                       "(Landroid/content/Context;Ljava/lang/String;)V"),
                               app_->activity->clazz, env_->NewStringUTF(url.c_str()));
    failed("update");
    env_->PopLocalFrame(nullptr);
}

Java::Update Java::updating()
{
    if (!updater_)
        return Update::Idle;
    return static_cast<Update>(env_->GetStaticIntField(updater_, env_->GetStaticFieldID(updater_, "state", "I")));
}

std::vector<uint32_t> Java::text(const std::vector<TextLine> &lines, int width, int height)
{
    std::vector<uint32_t> out(static_cast<size_t>(width) * static_cast<size_t>(height));
    env_->PushLocalFrame(32);
    jclass bitmap_type = env_->FindClass("android/graphics/Bitmap");
    jclass config_type = env_->FindClass("android/graphics/Bitmap$Config");
    jclass canvas_type = env_->FindClass("android/graphics/Canvas");
    jclass paint_type = env_->FindClass("android/graphics/Paint");
    jclass align_type = env_->FindClass("android/graphics/Paint$Align");
    font();
    jobject config = env_->GetStaticObjectField(
        config_type,
        env_->GetStaticFieldID(config_type, "ARGB_8888", "Landroid/graphics/Bitmap$Config;"));
    jobject bitmap = env_->CallStaticObjectMethod(
        bitmap_type,
        env_->GetStaticMethodID(bitmap_type, "createBitmap",
                                "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;"),
        width, height, config);
    jobject canvas = env_->NewObject(
        canvas_type, env_->GetMethodID(canvas_type, "<init>", "(Landroid/graphics/Bitmap;)V"),
        bitmap);
    constexpr jint ANTI_ALIAS = 1;
    jobject paint = env_->NewObject(paint_type, env_->GetMethodID(paint_type, "<init>", "(I)V"),
                                    ANTI_ALIAS);
    jobject center = env_->GetStaticObjectField(
        align_type, env_->GetStaticFieldID(align_type, "CENTER", "Landroid/graphics/Paint$Align;"));
    env_->CallVoidMethod(
        paint, env_->GetMethodID(paint_type, "setTextAlign", "(Landroid/graphics/Paint$Align;)V"),
        center);
    if (font_)
        env_->CallObjectMethod(paint,
                               env_->GetMethodID(paint_type, "setTypeface",
                                                 "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;"),
                               font_);
    jmethodID color = env_->GetMethodID(paint_type, "setColor", "(I)V");
    jmethodID size = env_->GetMethodID(paint_type, "setTextSize", "(F)V");
    jmethodID weight = env_->GetMethodID(paint_type, "setFontVariationSettings", "(Ljava/lang/String;)Z");
    jmethodID measure = env_->GetMethodID(paint_type, "measureText", "(Ljava/lang/String;)F");
    jmethodID draw = env_->GetMethodID(canvas_type, "drawText",
                                       "(Ljava/lang/String;FFLandroid/graphics/Paint;)V");
    if (!failed("panel")) {
        for (const TextLine &line : lines) {
            env_->PushLocalFrame(8);
            jstring text = env_->NewStringUTF(line.text.c_str());
            std::string axis = "'wght' " + std::to_string(line.weight);
            env_->CallVoidMethod(paint, color, static_cast<jint>(line.color));
            env_->CallVoidMethod(paint, size, line.size);
            env_->CallBooleanMethod(paint, weight, env_->NewStringUTF(axis.c_str()));
            // A longer language shrinks the line instead of leaving the card.
            float wide = env_->CallFloatMethod(paint, measure, text);
            float room = static_cast<float>(width) * 0.88f;
            if (wide > room)
                env_->CallVoidMethod(paint, size, line.size * room / wide);
            env_->CallVoidMethod(canvas, draw, text, static_cast<jfloat>(width) / 2, line.y, paint);
            failed("texts");
            env_->PopLocalFrame(nullptr);
        }
        AndroidBitmapInfo info{};
        void *pixels = nullptr;
        if (!AndroidBitmap_getInfo(env_, bitmap, &info) &&
            !AndroidBitmap_lockPixels(env_, bitmap, &pixels)) {
            for (int y = 0; y < height; y++)
                memcpy(&out[static_cast<size_t>(height - 1 - y) * static_cast<size_t>(width)],
                       static_cast<uint8_t *>(pixels) + static_cast<size_t>(y) * info.stride,
                       static_cast<size_t>(width) * 4);
            AndroidBitmap_unlockPixels(env_, bitmap);
        }
    }
    env_->PopLocalFrame(nullptr);
    return out;
}
