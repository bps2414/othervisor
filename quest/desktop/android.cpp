// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the app asks from Android, on a computer. Video goes through the ffmpeg program and text through FreeType,
// opened only when it runs: nothing to install to build.
#include "desktop.hpp"

#include "../src/android.hpp"

#include <aaudio/AAudio.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <sys/system_properties.h>

#include <atomic>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <map>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

double now_s()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) / 1e9;
}

std::string option(const char *name, const char *otherwise)
{
    const char *value = getenv(name);
    return value && *value ? value : otherwise;
}

// ---- log and properties ----

extern "C" int __android_log_print(int, const char *tag, const char *format, ...)
{
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    // The time of day only once: the clock of WSL jumps back and forth.
    static const double day = [] {
        timespec real{};
        clock_gettime(CLOCK_REALTIME, &real);
        return static_cast<double>(real.tv_sec) + static_cast<double>(real.tv_nsec) / 1e9 - now_s();
    }();
    double at = day + now_s();
    timespec now{static_cast<time_t>(at), static_cast<long>(std::fmod(at, 1) * 1e9)};
    tm parts{};
    localtime_r(&now.tv_sec, &parts);
    char when[32];
    strftime(when, sizeof(when), "%m-%d %H:%M:%S", &parts);
    // As logcat -v time writes it: the same tools read both.
    printf("%s.%03ld I/%s(%5d): ", when, now.tv_nsec / 1000000, tag, getpid());
    va_list args;
    va_start(args, format);
    int written = vprintf(format, args);
    va_end(args);
    putchar('\n');
    fflush(stdout);
    return written;
}

// The file is read again when it changes, at most every 5 ms: the app asks several times per frame.
extern "C" int __system_property_get(const char *name, char *value)
{
    static std::mutex mutex;
    static std::map<std::string, std::string> known;
    static double looked = 0;
    static timespec changed{};
    static const std::string path = option("OTHERVISOR_DESKTOP", ".") + "/properties";
    std::lock_guard lock(mutex);
    struct stat about{};
    if (now_s() - looked > 0.005 && !stat(path.c_str(), &about)) {
        looked = now_s();
        if (about.st_mtim.tv_sec != changed.tv_sec || about.st_mtim.tv_nsec != changed.tv_nsec) {
            changed = about.st_mtim;
            known.clear();
            if (FILE *file = fopen(path.c_str(), "r")) {
                char line[512];
                while (fgets(line, sizeof(line), file)) {
                    line[strcspn(line, "\r\n")] = 0;
                    if (char *space = strchr(line, ' ')) {
                        *space = 0;
                        known[line] = space + 1;
                    }
                }
                fclose(file);
            }
        }
    }
    auto found = known.find(name);
    snprintf(value, PROP_VALUE_MAX, "%s", found == known.end() ? "" : found->second.c_str());
    return static_cast<int>(strlen(value));
}

// ---- the program of the app ----

namespace {
android_app *g_app;
}
void desktop_app(android_app *app) { g_app = app; }
void app_finish() { g_app->destroyRequested = 1; }
extern "C" void ANativeActivity_finish(ANativeActivity *) { app_finish(); }

extern "C" int ALooper_pollOnce(int timeout, int *, int *, void **)
{
    window_events();
    if (window_closed())
        app_finish();
    if (timeout > 0)
        usleep(static_cast<useconds_t>(timeout) * 1000);
    return ALOOPER_POLL_TIMEOUT;
}

// ---- sound ----

struct AAudioStreamStruct {
    AAudioStream_dataCallback fill = nullptr;
    void *self = nullptr;
};
extern "C" {
aaudio_result_t AAudio_createStreamBuilder(AAudioStreamBuilder **out)
{
    *out = reinterpret_cast<AAudioStreamBuilder *>(new AAudioStreamStruct);
    return AAUDIO_OK;
}
void AAudioStreamBuilder_setFormat(AAudioStreamBuilder *, aaudio_format_t) {}
void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder *, int32_t) {}
void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder *, int32_t) {}
void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder *, aaudio_performance_mode_t) {}
void AAudioStreamBuilder_setUsage(AAudioStreamBuilder *, aaudio_usage_t) {}
void AAudioStreamBuilder_setErrorCallback(AAudioStreamBuilder *, AAudioStream_errorCallback, void *) {}
void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder *builder, AAudioStream_dataCallback fill, void *self)
{
    *reinterpret_cast<AAudioStreamStruct *>(builder) = {fill, self};
}
aaudio_result_t AAudioStreamBuilder_openStream(AAudioStreamBuilder *builder, AAudioStream **out)
{
    *out = new AAudioStreamStruct(*reinterpret_cast<AAudioStreamStruct *>(builder));
    return AAUDIO_OK;
}
aaudio_result_t AAudioStreamBuilder_delete(AAudioStreamBuilder *builder)
{
    delete reinterpret_cast<AAudioStreamStruct *>(builder);
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_requestStart(AAudioStream *stream)
{
    window_sound([](void *self, void *data, int frames) {
        auto *stream = static_cast<AAudioStreamStruct *>(self);
        stream->fill(stream, stream->self, data, frames);
    }, stream);
    return AAUDIO_OK;
}
aaudio_result_t AAudioStream_close(AAudioStream *stream)
{
    window_sound(nullptr, nullptr);
    delete stream;
    return AAUDIO_OK;
}
int32_t AAudioStream_getBufferSizeInFrames(AAudioStream *) { return 480; }
const char *AAudio_convertResultToText(aaudio_result_t) { return "AAUDIO_OK"; }
}

// ---- video ----

struct AHardwareBuffer {
    int width, height;
    std::vector<uint8_t> pixels; // RGBA
};
struct AImage {
    AHardwareBuffer buffer;
    int64_t time;
};
struct AImageReader {
    std::mutex mutex;
    std::deque<AImage *> ready;
    size_t most;
    int width, height;
};
struct AMediaFormat {
    std::map<std::string, int> numbers;
};

struct AMediaCodec {
    std::string type;
    AImageReader *reader = nullptr;
    int width = 0, height = 0, into = -1, from = -1;
    pid_t child = -1;
    std::vector<uint8_t> input = std::vector<uint8_t>(4 << 20);
    std::thread thread;
    std::mutex mutex;
    std::condition_variable came;
    std::deque<int64_t> times;
    std::map<size_t, AImage *> made; // index given out: picture
    std::deque<size_t> waiting;
    size_t next = 0;
    bool ended = false;

    // Annex B in, one whole RGBA picture out for each one.
    bool start()
    {
        int in[2], out[2];
        if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC))
            return false;
        fcntl(in[1], F_SETPIPE_SZ, 1 << 20);
        fcntl(out[1], F_SETPIPE_SZ, 1 << 20);
        child = fork();
        if (!child) {
            dup2(in[0], 0);
            dup2(out[1], 1);
            execlp("ffmpeg", "ffmpeg", "-v", "error", "-flags", "low_delay", "-threads", "1", "-probesize", "32", "-analyzeduration",
                   "0", "-f", type == "video/avc" ? "h264" : "hevc", "-i", "pipe:0", "-fps_mode", "passthrough", "-vf",
                   "scale=in_color_matrix=bt709:in_range=tv,format=rgba", "-f", "rawvideo", "pipe:1", nullptr);
            _exit(127);
        }
        ::close(in[0]);
        ::close(out[1]);
        into = in[1];
        from = out[0];
        thread = std::thread([this] { read(); });
        return child > 0;
    }

    void read()
    {
        size_t size = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
        for (;;) {
            auto image = std::make_unique<AImage>(AImage{{width, height, std::vector<uint8_t>(size)}, 0});
            for (size_t have = 0; have < size;) {
                ssize_t got = ::read(from, image->buffer.pixels.data() + have, size - have);
                if (got <= 0) {
                    std::lock_guard lock(mutex);
                    ended = true;
                    came.notify_all();
                    return;
                }
                have += static_cast<size_t>(got);
            }
            std::lock_guard lock(mutex);
            if (!times.empty()) {
                image->time = times.front();
                times.pop_front();
            }
            made[next] = image.release();
            waiting.push_back(next++);
            came.notify_all();
        }
    }

    ~AMediaCodec()
    {
        if (into >= 0)
            ::close(into);
        if (child > 0) {
            kill(child, SIGKILL);
            waitpid(child, nullptr, 0);
        }
        if (thread.joinable())
            thread.join();
        if (from >= 0)
            ::close(from);
        for (auto &[index, image] : made)
            delete image;
    }
};

extern "C" {
const char *AMEDIAFORMAT_KEY_MIME = "mime", *AMEDIAFORMAT_KEY_WIDTH = "width", *AMEDIAFORMAT_KEY_HEIGHT = "height",
           *AMEDIAFORMAT_KEY_MAX_INPUT_SIZE = "max-input-size";
AMediaFormat *AMediaFormat_new() { return new AMediaFormat; }
media_status_t AMediaFormat_delete(AMediaFormat *format)
{
    delete format;
    return AMEDIA_OK;
}
void AMediaFormat_setString(AMediaFormat *, const char *, const char *) {}
void AMediaFormat_setInt32(AMediaFormat *format, const char *name, int32_t value) { format->numbers[name] = value; }

AMediaCodec *AMediaCodec_createDecoderByType(const char *type)
{
    auto *codec = new AMediaCodec;
    codec->type = type;
    return codec;
}
media_status_t AMediaCodec_configure(AMediaCodec *codec, const AMediaFormat *format, ANativeWindow *window, AMediaCrypto *, uint32_t)
{
    codec->reader = reinterpret_cast<AImageReader *>(window);
    codec->width = format->numbers.at("width");
    codec->height = format->numbers.at("height");
    return AMEDIA_OK;
}
media_status_t AMediaCodec_start(AMediaCodec *codec) { return codec->start() ? AMEDIA_OK : AMEDIA_ERROR_UNKNOWN; }
media_status_t AMediaCodec_stop(AMediaCodec *) { return AMEDIA_OK; }
media_status_t AMediaCodec_delete(AMediaCodec *codec)
{
    delete codec;
    return AMEDIA_OK;
}
ssize_t AMediaCodec_dequeueInputBuffer(AMediaCodec *codec, int64_t)
{
    std::lock_guard lock(codec->mutex);
    return codec->ended ? -1 : 0;
}
uint8_t *AMediaCodec_getInputBuffer(AMediaCodec *codec, size_t, size_t *size)
{
    *size = codec->input.size() - 8;
    return codec->input.data();
}
media_status_t AMediaCodec_queueInputBuffer(AMediaCodec *codec, size_t, off_t, size_t size, uint64_t time, uint32_t)
{
    {
        std::lock_guard lock(codec->mutex);
        codec->times.push_back(static_cast<int64_t>(time));
    }
    // The start of the next picture, already: without it ffmpeg waits for the next one to know that this one ended.
    static const uint8_t AVC[] = {0, 0, 0, 1, 9, 0xF0}, HEVC[] = {0, 0, 0, 1, 0x46, 1, 0x50};
    bool avc = codec->type == "video/avc";
    memcpy(codec->input.data() + size, avc ? AVC : HEVC, avc ? sizeof(AVC) : sizeof(HEVC));
    size += avc ? sizeof(AVC) : sizeof(HEVC);
    for (size_t sent = 0; sent < size;) {
        ssize_t wrote = write(codec->into, codec->input.data() + sent, size - sent);
        if (wrote <= 0)
            return AMEDIA_ERROR_IO;
        sent += static_cast<size_t>(wrote);
    }
    return AMEDIA_OK;
}
ssize_t AMediaCodec_dequeueOutputBuffer(AMediaCodec *codec, AMediaCodecBufferInfo *info, int64_t timeout)
{
    std::unique_lock lock(codec->mutex);
    codec->came.wait_for(lock, std::chrono::microseconds(timeout), [&] { return codec->ended || !codec->waiting.empty(); });
    if (codec->waiting.empty())
        return codec->ended ? static_cast<ssize_t>(AMEDIA_ERROR_UNKNOWN) : AMEDIACODEC_INFO_TRY_AGAIN_LATER;
    size_t index = codec->waiting.front();
    codec->waiting.pop_front();
    *info = {0, 1, codec->made[index]->time, 0};
    return static_cast<ssize_t>(index);
}
media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec *codec, size_t index, bool show)
{
    AImage *image;
    {
        std::lock_guard lock(codec->mutex);
        image = codec->made[index];
        codec->made.erase(index);
    }
    std::lock_guard lock(codec->reader->mutex);
    if (show && codec->reader->ready.size() < codec->reader->most)
        codec->reader->ready.push_back(image);
    else
        delete image;
    return AMEDIA_OK;
}

media_status_t AImageReader_newWithUsage(int32_t width, int32_t height, int32_t, uint64_t, int32_t most, AImageReader **out)
{
    *out = new AImageReader;
    (*out)->most = static_cast<size_t>(most);
    (*out)->width = width;
    (*out)->height = height;
    return AMEDIA_OK;
}
void AImageReader_delete(AImageReader *reader)
{
    for (AImage *image : reader->ready)
        delete image;
    delete reader;
}
media_status_t AImageReader_getWindow(AImageReader *reader, ANativeWindow **window)
{
    *window = reinterpret_cast<ANativeWindow *>(reader);
    return AMEDIA_OK;
}
media_status_t AImageReader_acquireNextImage(AImageReader *reader, AImage **out)
{
    std::lock_guard lock(reader->mutex);
    if (reader->ready.empty())
        return AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE;
    *out = reader->ready.front();
    reader->ready.pop_front();
    return AMEDIA_OK;
}
void AImage_delete(AImage *image) { delete image; }
media_status_t AImage_getTimestamp(const AImage *image, int64_t *time)
{
    *time = image->time * 1000;
    return AMEDIA_OK;
}
media_status_t AImage_getCropRect(const AImage *image, AImageCropRect *rect)
{
    *rect = {0, 0, image->buffer.width, image->buffer.height};
    return AMEDIA_OK;
}
media_status_t AImage_getHardwareBuffer(const AImage *image, AHardwareBuffer **out)
{
    *out = const_cast<AHardwareBuffer *>(&image->buffer);
    return AMEDIA_OK;
}
void AHardwareBuffer_describe(const AHardwareBuffer *buffer, AHardwareBuffer_Desc *out)
{
    *out = {};
    out->width = static_cast<uint32_t>(buffer->width);
    out->height = static_cast<uint32_t>(buffer->height);
}
}

void upload_picture(const void *given)
{
    auto *buffer = static_cast<const AHardwareBuffer *>(given);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, buffer->width, buffer->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, buffer->pixels.data());
}

// ---- OpenGL ----

// A picture of the decoder is only a pointer to its pixels until it is bound to a texture.
DesktopFunction desktop_function(const char *name)
{
    static const std::map<std::string, DesktopFunction> OURS = {
        {"eglGetNativeClientBufferANDROID", reinterpret_cast<DesktopFunction>(+[](const AHardwareBuffer *buffer) {
             return reinterpret_cast<EGLClientBuffer>(const_cast<AHardwareBuffer *>(buffer));
         })},
        {"eglCreateImageKHR", reinterpret_cast<DesktopFunction>(+[](EGLDisplay, EGLContext, EGLenum, EGLClientBuffer buffer, const EGLint *) {
             return reinterpret_cast<EGLImageKHR>(buffer);
         })},
        {"eglDestroyImageKHR", reinterpret_cast<DesktopFunction>(+[](EGLDisplay, EGLImageKHR) { return EGLBoolean(EGL_TRUE); })},
        {"glEGLImageTargetTexture2DOES", reinterpret_cast<DesktopFunction>(+[](GLenum, GLeglImageOES image) { upload_picture(image); })},
    };
    auto found = OURS.find(name);
    return found != OURS.end() ? found->second : eglGetProcAddress(name);
}

void desktop_shader(GLuint shader, GLsizei, const char *const *source, const GLint *)
{
    std::string text = *source;
    for (const auto &[from, to] : {std::pair<std::string, std::string>{"#extension GL_OES_EGL_image_external_essl3 : require", ""},
                                   {"samplerExternalOES", "sampler2D"}})
        for (size_t at; (at = text.find(from)) != std::string::npos;)
            text.replace(at, from.size(), to);
    const char *changed = text.c_str();
    glShaderSource(shader, 1, &changed, nullptr);
}

// ---- what is Java on the headset ----

namespace {
// The start of the structures of FreeType 2, the same since 2.0.
struct FaceHead {
    long counts[5];
    char *names[2];
    int sizes;
    void *size_list;
    int maps;
    void *map_list;
    void *generic[2];
    long box[4];
    unsigned short em;
    short measures[7];
    struct Glyph {
        void *library, *face, *next;
        unsigned index;
        void *generic[2];
        long metrics[8], linear[2], advance[2];
        int format;
        struct {
            unsigned rows, width;
            int pitch;
            unsigned char *buffer;
            unsigned short grays;
            unsigned char mode, palette_mode;
            void *palette;
        } bitmap;
        int left, top;
    } *glyph;
};

struct Font {
    int (*size)(FaceHead *, long, long, unsigned, unsigned) = nullptr;
    int (*axis)(FaceHead *, unsigned, long *) = nullptr;
    int (*load)(FaceHead *, unsigned long, int) = nullptr;
    FaceHead *face = nullptr;

    Font()
    {
        void *library = dlopen("libfreetype.so.6", RTLD_NOW), *types = nullptr;
        if (!library)
            return;
        auto start = reinterpret_cast<int (*)(void **)>(dlsym(library, "FT_Init_FreeType"));
        auto open = reinterpret_cast<int (*)(void *, const char *, long, FaceHead **)>(dlsym(library, "FT_New_Face"));
        size = reinterpret_cast<decltype(size)>(dlsym(library, "FT_Set_Char_Size"));
        axis = reinterpret_cast<decltype(axis)>(dlsym(library, "FT_Set_Var_Design_Coordinates"));
        load = reinterpret_cast<decltype(load)>(dlsym(library, "FT_Load_Char"));
        if (start(&types) || open(types, option("OTHERVISOR_FONT", "brand/Onest.ttf").c_str(), 0, &face))
            face = nullptr;
    }

    // Draws with put(x, y, coverage), or only measures. The width.
    template <class F> float write(const std::string &text, float pixels, int weight, F put)
    {
        if (!face)
            return 0;
        long design = weight * 65536L;
        size(face, 0, std::lround(pixels * 64), 72, 72);
        axis(face, 1, &design);
        float x = 0;
        for (size_t i = 0; i < text.size();) {
            auto first = static_cast<unsigned char>(text[i]);
            int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
            unsigned long code = more ? first & (0x3Fu >> more) : first;
            for (i++; more-- && i < text.size(); i++)
                code = code << 6 | (static_cast<unsigned char>(text[i]) & 0x3F);
            constexpr int RENDER = 4, NO_HINTING = 2;
            if (load(face, code, RENDER | NO_HINTING))
                continue;
            const auto &glyph = *face->glyph;
            for (unsigned row = 0; row < glyph.bitmap.rows; row++)
                for (unsigned column = 0; column < glyph.bitmap.width; column++)
                    put(static_cast<int>(std::lround(x)) + glyph.left + static_cast<int>(column), static_cast<int>(row) - glyph.top,
                        glyph.bitmap.buffer[static_cast<int>(row) * glyph.bitmap.pitch + static_cast<int>(column)]);
            x += static_cast<float>(glyph.linear[0]) / 65536;
        }
        return x;
    }
};
Font &shared_font()
{
    static Font font;
    return font;
}
void nowhere(int, int, uint8_t) {}
} // namespace

void Java::start(android_app *app) { app_ = app; }
void Java::stop() {}
void Java::hold_wifi(bool) {}
std::string Java::language() { return option("OTHERVISOR_LANGUAGE", "en"); }
WifiFacts Java::wifi() { return {true, 5180, -48}; }
int Java::battery(bool &charging)
{
    charging = false;
    char value[PROP_VALUE_MAX];
    return __system_property_get("desktop.battery", value) > 0 ? atoi(value) : 80;
}
void Java::update(const std::string &url) { __android_log_print(0, "Othervisor", "desktop: would install %s", url.c_str()); }
Java::Update Java::updating() { return Update::Idle; }

float Java::measure(const std::string &text, float size, int weight) { return shared_font().write(text, size, weight, nowhere); }

TextMask Java::mask(const std::string &text, float size, int weight)
{
    TextMask out;
    float advance = measure(text, size, weight);
    if (advance <= 0)
        return out;
    constexpr int MARGIN = 2;
    out.width = static_cast<int>(advance) + 1 + 2 * MARGIN;
    out.height = static_cast<int>(size * 1.4f) + 2;
    out.baseline = size * 1.05f;
    out.pixels.resize(static_cast<size_t>(out.width * out.height));
    int line = static_cast<int>(std::lround(out.baseline));
    shared_font().write(text, size, weight, [&](int x, int y, uint8_t cover) {
        x += MARGIN;
        y += line;
        if (x >= 0 && y >= 0 && x < out.width && y < out.height)
            out.pixels[static_cast<size_t>(y * out.width + x)] = std::max(out.pixels[static_cast<size_t>(y * out.width + x)], cover);
    });
    return out;
}

std::vector<uint32_t> Java::text(const std::vector<TextLine> &lines, int width, int height)
{
    std::vector<uint32_t> out(static_cast<size_t>(width * height));
    for (const TextLine &line : lines) {
        float wide = measure(line.text, line.size, line.weight), room = static_cast<float>(width) * 0.88f;
        float size = wide > room ? line.size * room / wide : line.size;
        int left = static_cast<int>((static_cast<float>(width) - std::min(wide, room)) / 2);
        shared_font().write(line.text, size, line.weight, [&](int x, int y, uint8_t cover) {
            x += left;
            y += static_cast<int>(line.y);
            if (x < 0 || y < 0 || x >= width || y >= height || !cover)
                return;
            uint32_t c = line.color, a = (c >> 24) * cover / 255; // ARGB to RGBA already multiplied, as Android's bitmap
            auto part = [&](int shift) { return ((c >> shift) & 255) * a / 255; };
            out[static_cast<size_t>((height - 1 - y) * width + x)] = part(16) | part(8) << 8 | part(0) << 16 | a << 24;
        });
    }
    return out;
}

// ---- start ----

int main()
{
    signal(SIGPIPE, SIG_IGN);
    static std::string data = option("OTHERVISOR_DESKTOP", ".") + "/data";
    mkdir(data.c_str(), 0755);
    static ANativeActivity activity{};
    activity.internalDataPath = activity.externalDataPath = data.c_str();
    static android_app app{};
    app.activity = &activity;
    desktop_app(&app);
    android_main(&app);
    return 0;
}
