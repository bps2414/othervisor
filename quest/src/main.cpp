// SPDX-License-Identifier: GPL-3.0-or-later
//
// Othervisor on the headset: shows what the PS5 drew and gives back head, hands, buttons and measures. It
// only uses OpenXR; what changes from one device to another is the profile of the controllers.
#include "android.hpp"
#include "battery.hpp"
#include "chime.hpp"
#include "client.hpp"
#include "colors.hpp" // made by build.py
#include "curtain.hpp"
#include "draw.hpp"
#include "dust.hpp"
#include "heat.hpp"
#include "jitter.hpp"
#include "judder.hpp"
#include "lobby.hpp"
#include "log.hpp"
#include "menu.hpp"
#include "opening_sound.hpp"
#include "panel.hpp"
#include "parallax.hpp"
#include "sound.hpp"
#include "video.hpp"
#include "waiting.hpp"
#include "texts.hpp" // made by build.py

#include <aaudio/AAudio.h>
#include <android_native_app_glue.h>
#include <sys/resource.h>
#include <sys/system_properties.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <future>
#include <random>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#define XR_USE_TIMESPEC
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

namespace {

XrInstance g_instance = XR_NULL_HANDLE;

bool ok(XrResult result, const char *what)
{
    if (XR_SUCCEEDED(result))
        return true;
    char name[XR_MAX_RESULT_STRING_SIZE] = "?";
    if (g_instance)
        xrResultToString(g_instance, result, name);
    LOG("openxr: %s -> %s (%d)", what, name, result);
    return false;
}
#define XR(call) ok(call, #call)

template <class T> T load(const char *name)
{
    PFN_xrVoidFunction function = nullptr;
    xrGetInstanceProcAddr(g_instance, name, &function);
    return reinterpret_cast<T>(function);
}

template <class T> const XrCompositionLayerBaseHeader *as_layer(const T &layer)
{
    return reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer);
}

const XrPosef IDENTITY = {{0, 0, 0, 1}, {0, 0, 0}};

XrVector3f rotate(const XrQuaternionf &q, const XrVector3f &v)
{
    float x = 2 * (q.y * v.z - q.z * v.y), y = 2 * (q.z * v.x - q.x * v.z);
    float z = 2 * (q.x * v.y - q.y * v.x);
    return {v.x + q.w * x + q.y * z - q.z * y, v.y + q.w * y + q.z * x - q.x * z,
            v.z + q.w * z + q.x * y - q.y * x};
}

// Only the turn around the vertical axis.
XrQuaternionf heading(const XrQuaternionf &q)
{
    float size = std::hypot(q.y, q.w);
    return size < 0.01f ? XrQuaternionf{0, 0, 0, 1} : XrQuaternionf{0, q.y / size, 0, q.w / size};
}

XrVector3f operator+(const XrVector3f &a, const XrVector3f &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
XrVector3f operator-(const XrVector3f &a, const XrVector3f &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
XrVector3f operator*(const XrVector3f &a, float by) { return {a.x * by, a.y * by, a.z * by}; }
float dot(const XrVector3f &a, const XrVector3f &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
XrVector3f cross(const XrVector3f &a, const XrVector3f &b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
XrVector3f unit(const XrVector3f &a)
{
    float size = std::sqrt(dot(a, a));
    return size > 1e-6f ? a * (1 / size) : XrVector3f{0, 0, 1};
}

// q after a turn around its own x axis.
XrQuaternionf tilted(const XrQuaternionf &q, float angle)
{
    float s = std::sin(angle / 2), c = std::cos(angle / 2);
    return {q.x * c + q.w * s, q.y * c + q.z * s, q.z * c - q.y * s, q.w * c - q.x * s};
}

XrQuaternionf from_axes(const XrVector3f &x, const XrVector3f &y, const XrVector3f &z)
{
    float trace = x.x + y.y + z.z;
    if (trace > 0) {
        float s = 2 * std::sqrt(trace + 1);
        return {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, s / 4};
    }
    if (x.x > y.y && x.x > z.z) {
        float s = 2 * std::sqrt(1 + x.x - y.y - z.z);
        return {s / 4, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s};
    }
    if (y.y > z.z) {
        float s = 2 * std::sqrt(1 + y.y - x.x - z.z);
        return {(y.x + x.y) / s, s / 4, (z.y + y.z) / s, (z.x - x.z) / s};
    }
    float s = 2 * std::sqrt(1 + z.z - x.x - y.y);
    return {(z.x + x.z) / s, (z.y + y.z) / s, s / 4, (x.y - y.x) / s};
}

constexpr uint64_t GUIDE_US = 700000;  // the drawing of the controllers does not close by accident before this
constexpr uint64_t DEVICE_US = 2000000; // the TV hears about the headset this often
constexpr uint64_t PACE_US = 500000;
constexpr uint64_t PATIENT_US = 180000000; // still hot after this long with less work: the slower display too
// Points per unit of tangent, at most. LIGHT = with the headset hot, or painting twice as often for extra frames.
constexpr float OUTER = 700, OUTER_LIGHT = 560, INNER = 1400, INNER_LIGHT = 1000;
constexpr float REACH = 0.42f; // how far from the middle the inner screen goes, 1 = the edge
constexpr float ROOM = 0.0873f; // rad (5 degrees) sent around what is seen, for the turn of the head
constexpr uint64_t COOL_US = 120000000; // back to full speed after this long without heat
constexpr int SKY_ROWS = 128;          // of the surroundings, sent to the GPU per frame
constexpr uint64_t HUB_US = 200000;    // the service forgets the app after 1 s without news
constexpr uint64_t SWAP_US = 4000000;  // the game and the PS5 screen take up to this to trade places
constexpr uint64_t SLOW_US = 12000000; // still searching after this: say what to check
constexpr uint64_t HINT_US = 7000000;
constexpr uint64_t PLAIN_US = 5000000;      // black for this long: say that the game is loading
constexpr uint64_t PLAIN_LONG_US = 90000000; // and this long: say what to do
constexpr uint64_t FROZEN_US = Waiting::FROZEN_US; // no new picture from a game still there: it is loading too
constexpr int BLACK = 16;                   // of 255: a picture with nothing brighter has nothing to see
constexpr uint64_t FROZEN_LONG_US = 10000000; // it may be waiting for something on the PS5 screen
constexpr uint64_t HOLD_US = 25000000;      // the last picture stays this long; the PS5 gives up on the game before
constexpr uint64_t MARKED_US = 3000000;     // the panel says that the moment was marked
constexpr uint64_t UPDATE_US = 150000000; // the PS5 gives up on a download before this
constexpr float PANEL_WIDE = 1.2f, PANEL_FAR = 1.3f; // meters
constexpr float PANEL_POINT = PANEL_WIDE / Panel::WIDTH;
constexpr int HINT_WIDTH = 860, HINT_HEIGHT = 84;
constexpr float NUMBERS_FAR = 1.4f, NUMBERS_SIDE = 0.92f, NUMBERS_UP = 0.76f; // meters: how far the corners go
constexpr float NUMBERS_POINT = 0.0014f; // of each point: read at a glance, while looking at the game
constexpr int BEAM_WIDTH = 8, BEAM_HEIGHT = 128;
constexpr uint64_t LONG_US = 15000000;    // a load longer than this shows for how long it goes on
constexpr uint64_t WAITED_US = 8000000;   // the end of one longer than this is felt in the hands
constexpr uint64_t BATTERY_US = 4000000;  // the notice about the battery stays this long
constexpr uint64_t DROPPED_US = 500000;   // without the PS5 for this long: say so
constexpr uint64_t LEARNED_US = 1700000;  // that the shortcut worked, before the panel goes away
constexpr uint64_t AMBIENT_US = 90000;    // the light around the PS5 screen follows it this often
constexpr uint64_t JUST_ON_US = 10000000;  // who put the headset on this long ago is the one that was expected
constexpr uint64_t LIFTED_US = 250000;    // the pictures on their way still have the height of before
constexpr float LIFT_SPEED = 0.4f;        // m/s: a new height comes as a lift, not as a jump
constexpr int VEIL_SIZE = 8;

std::string dotted(uint32_t ip) // network order
{
    return std::to_string(ip & 255) + "." + std::to_string(ip >> 8 & 255) + "." + std::to_string(ip >> 16 & 255) + "." +
           std::to_string(ip >> 24);
}

uint8_t stick_byte(float value)
{
    return static_cast<uint8_t>(std::clamp(128 + value * 127.5f, 0.0f, 255.0f));
}

struct Screen { // an OpenXR swapchain
    XrSwapchain chain = XR_NULL_HANDLE;
    int width = 0, height = 0;
    std::vector<XrSwapchainImageOpenGLESKHR> images;

    bool create(XrSession session, int w, int h)
    {
        destroy();
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                          XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        info.format = GL_SRGB8_ALPHA8;
        info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
        info.width = static_cast<uint32_t>(w);
        info.height = static_cast<uint32_t>(h);
        if (!XR(xrCreateSwapchain(session, &info, &chain))) {
            chain = XR_NULL_HANDLE;
            return false;
        }
        uint32_t count = 0;
        xrEnumerateSwapchainImages(chain, 0, &count, nullptr);
        images.assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        width = w;
        height = h;
        return XR(xrEnumerateSwapchainImages(
            chain, count, &count, reinterpret_cast<XrSwapchainImageBaseHeader *>(images.data())));
    }

    template <class F> bool paint(F draw)
    {
        uint32_t index = 0;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        if (!chain || !XR(xrAcquireSwapchainImage(chain, &acquire, &index)) ||
            !XR(xrWaitSwapchainImage(chain, &wait)))
            return false;
        bool drawn = draw(images[index].image);
        return XR(xrReleaseSwapchainImage(chain, &release)) && drawn;
    }

    void destroy()
    {
        if (chain)
            xrDestroySwapchain(chain);
        chain = XR_NULL_HANDLE;
        width = height = 0;
    }
};

class Speaker {
public:
    SoundRing ring;
    OpeningSound opening;
    Chime chime;

    void start()
    {
        broken_ = false;
        AAudioStreamBuilder *builder = nullptr;
        if (AAudio_createStreamBuilder(&builder) != AAUDIO_OK)
            return;
        AAudioStreamBuilder_setFormat(builder, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setChannelCount(builder, 2);
        AAudioStreamBuilder_setSampleRate(builder, SoundRing::RATE);
        AAudioStreamBuilder_setPerformanceMode(builder, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setUsage(builder, AAUDIO_USAGE_GAME);
        AAudioStreamBuilder_setDataCallback(builder, play, this);
        AAudioStreamBuilder_setErrorCallback(builder, broke, this);
        aaudio_result_t result = AAudioStreamBuilder_openStream(builder, &stream_);
        AAudioStreamBuilder_delete(builder);
        if (result == AAUDIO_OK)
            result = AAudioStream_requestStart(stream_);
        LOG("sound: %s", AAudio_convertResultToText(result));
    }

    void stop()
    {
        if (stream_)
            AAudioStream_close(stream_);
        stream_ = nullptr;
    }

    // Plugging headphones in or out takes the output down: open another.
    void check()
    {
        if (!broken_)
            return;
        stop();
        start();
    }

    // Keeps enough for the sound to come out together with the picture.
    void follow(uint32_t video_latency_us)
    {
        int32_t buffer = stream_ ? AAudioStream_getBufferSizeInFrames(stream_) : 0;
        int32_t wanted = static_cast<int32_t>(video_latency_us / 1000 * 48) - std::max(buffer, 0);
        constexpr int32_t MS = SoundRing::RATE / 1000;
        ring.target = static_cast<uint32_t>(std::clamp(wanted, 45 * MS, 150 * MS));
    }

private:
    static aaudio_data_callback_result_t play(AAudioStream *, void *self, void *data, int32_t frames)
    {
        auto *speaker = static_cast<Speaker *>(self);
        speaker->ring.read(static_cast<int16_t *>(data), static_cast<uint32_t>(frames));
        speaker->opening.mix(static_cast<int16_t *>(data), static_cast<uint32_t>(frames));
        speaker->chime.mix(static_cast<int16_t *>(data), static_cast<uint32_t>(frames));
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }

    static void broke(AAudioStream *, void *self, aaudio_result_t)
    {
        static_cast<Speaker *>(self)->broken_ = true;
    }

    AAudioStream *stream_ = nullptr;
    std::atomic<bool> broken_{false};
};

class App {
public:
    explicit App(android_app *app) : app_(app) {}
    void run();

private:
    bool create();
    bool create_actions();
    void destroy();
    void events();
    void recenter(XrTime now);
    void frame();
    void read_input(XrTime when);
    void read_controllers(XrTime when, avr_state &state);
    void test_input(avr_state &state);
    void read_menu(avr_state &state);
    void swap_controls(avr_state &state);
    void press_hub(uint32_t buttons);
    void watch_heat();
    void tell_device();
    void paint_sky();
    void paint_frame();
    int sharpness();
    void send_pad(const avr_state &state);
    void send_hub();
    void open_panel(bool open);
    void point(PanelPointer &pointer);
    void draw_panel(XrTime display);
    void watch_update(PanelView &view);
    void recenter_here(XrTime now);
    void show_hint(const std::string &words, bool wide);
    void vibrate(int hand, float strength, uint32_t ms);
    void feel(int hands, float strength, uint32_t ms, uint32_t later_ms = 0); // hands: 1 = left, 2 = right, 3 = both
    void sound(Chime::Sound which);
    void play_feel();
    void lift(XrTime now);
    void fit(avr_state &state);
    void follow_light();
    void paint_light();
    void paint_veil(float dark);
    std::string say(const std::string &key, const std::string &value);
    void draw_numbers();
    void mark();
    bool waiting(); // the game is there, but may have stopped drawing
    void watch();
    void play_rumble();
    void take_picture(XrTime display);
    bool plan(const avr_frame &info);
    bool paint_picture(float ahead);
    void fill_gap();
    void tell_view(const XrView eyes[2]);
    void tell_pace();
    bool smoothing();
    void measure_jitter();
    void test_hands(avr_state &state);
    void trace(XrTime display);
    bool paint_dust(XrTime display, const XrView seen[2], XrCompositionLayerProjectionView views[2]);
    void show_lobby(XrTime display);
    const char *text(const std::string &key);
    void pick_rate();
    uint64_t to_local_us(XrTime time);
    XrPosef front(XrTime time, float distance);
    bool locate(XrSpace space, XrTime time, avr_pose &out, XrPosef *pose = nullptr);

    android_app *app_;
    Java java_;
    Draw draw_;
    Client client_;
    Decoder decoder_;
    Speaker speaker_;

    XrSession session_ = XR_NULL_HANDLE;
    XrSystemId system_ = XR_NULL_SYSTEM_ID;
    XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
    bool running_ = false, quit_ = false;
    // room_ = the floor of STAGE with the center and the front of LOCAL, which the Meta button recenters.
    XrSpace room_ = XR_NULL_HANDLE, stage_ = XR_NULL_HANDLE, local_ = XR_NULL_HANDLE;
    XrSpace view_ = XR_NULL_HANDLE, aim_[2] = {}, grip_[2] = {};
    XrTime recenter_at_ = 0; // -1 = nothing to do
    XrPath hands_[2] = {};
    XrActionSet actions_ = XR_NULL_HANDLE;
    XrAction pose_aim_ = XR_NULL_HANDLE, pose_grip_ = XR_NULL_HANDLE, haptic_ = XR_NULL_HANDLE;
    XrAction stick_ = XR_NULL_HANDLE, trigger_ = XR_NULL_HANDLE, squeeze_ = XR_NULL_HANDLE;
    struct Button {
        const char *name;
        uint32_t bit;
        bool touch;
        const char *path;
        XrAction action;
    };
    std::vector<Button> buttons_;

    std::vector<uint16_t> rates_;
    uint32_t rate_for_ = 0; // the session the rate was already chosen for
    PFN_xrConvertTimeToTimespecTimeKHR to_timespec_ = nullptr;
    PFN_xrRequestDisplayRefreshRateFB request_rate_ = nullptr;

    // ---- heat and speed ----
    Heat heat_;
    PFN_xrPerfSettingsSetPerformanceLevelEXT set_level_ = nullptr;
    int heat_now_ = 0, level_ = 0;  // Android's thermal status; the XrPerfSettingsLevelEXT asked for
    uint64_t hot_since_ = 0;
    bool hot_ = false, saving_ = false; // saving = fewer frames and lower levels
    uint64_t cool_since_ = 0;
    avr_device device_sent_{};
    uint64_t device_at_ = 0;
    uint32_t device_session_ = 0;

    Screen veil_, ambient_, pool_;
    float veiled_ = -1; // how dark veil_ was painted
    Curtain curtain_;
    uint32_t shown_session_ = 0; // that the picture on the screen came from
    ScreenLight light_;
    uint64_t light_at_ = 0;
    bool light_fresh_ = false, light_on_ = false; // fresh = followed the picture since it was painted; on = there is some
    bool tints_ = false;  // the system can give a layer another colour
    uint64_t sky_at_ = 0; // when the surroundings changed
    float warmth_ = 0;    // of the surroundings: 0 = searching, 1 = with the PS5
    LowBattery low_battery_;
    std::string battery_words_;
    uint64_t battery_at_ = 0;
    struct Feel {
        uint64_t at;
        int hand;
        float strength;
        uint32_t ms;
    };
    std::vector<Feel> feels_;
    float lift_ = 0; // m added to the height of what goes to the PS5
    XrTime lift_at_ = 0;
    uint64_t lifted_at_ = 0; // when it moved last
    uint64_t ready_at_ = 0; // when the headset was put on

    Screen inner_; // the finer one over the middle of screen_
    Area inner_area_[2];
    bool inner_on_ = false;
    int smooth_ = 0;
    bool gaps_ = false; // the search found what moves in shown_
    Judder judder_;
    float gap_ = 0;     // how far past shown_ the screen is, 1 = one picture
    float view_sent_[4] = {};
    uint32_t view_session_ = 0;
    uint64_t view_at_ = 0, pace_at_ = 0;
    Screen screen_, card_, wire_, sky_, frame_;
    int sky_shown_ = -1, sky_making_ = -1; // Around; -1 = none yet
    std::future<std::vector<uint32_t>> sky_work_;
    std::vector<uint32_t> sky_pixels_; // on the way to the GPU, some rows per frame
    int sky_row_ = 0;
    uint32_t sky_image_ = 0;
    int frame_painted_ = 0;
    bool sharpen_ = false, had_picture_ = false;
    std::string language_, model_ = "?", card_text_; // what the card says
    std::vector<uint32_t> wire_pixels_;
    uint64_t lobby_at_ = 0; // when the card appeared
    avr_frame shown_{}; // the picture on the screen
    Jitter jitter_;
    bool steady_ = true; // takes the jitter away
    Depth depth_;
    float closeness_ = 0; // 1 / meters, of the whole picture; 0 = does not follow where the head went
    struct {
        avr_frame info{};
        std::vector<uint8_t> pixels;
    } patch_, patch_before_;
    bool has_picture_ = false;
    uint64_t picture_at_ = 0;
    XrPosef cinema_ = IDENTITY, card_pose_ = IDENTITY;
    bool cinema_placed_ = false, card_placed_ = false;
    float eye_distance_ = 0.063f;
    float latency_ = 0, video_latency_ = 0; // us

    // ---- panel ----
    Ui ui_, hint_ui_, numbers_ui_;
    Settings settings_, saved_;
    std::string settings_path_;
    uint64_t settings_at_ = 0; // when they changed: saved a moment later, not on every step of a slider
    Panel panel_{ui_, settings_, [this](const std::string &key) { return std::string(text(key)); }};
    Console console_;
    Checkup checkup_;
    std::atomic<bool> awake_{false};
    Screen panel_screen_, hint_, beam_, numbers_screen_;
    Numbers numbers_;
    int numbers_tall_ = 0; // of what was drawn, 0 = nothing yet
    avr_mark mark_{};
    int mark_left_ = 0; // times still to send it
    uint64_t marked_at_ = 0;
    bool panel_open_ = false, curves_ = false;
    XrPosef panel_pose_ = IDENTITY;
    uint64_t update_asked_ = 0; // when the update of the app was asked for
    uint64_t panel_at_ = 0, drawn_at_ = 0; // when it was placed (0 = place it); when it was last drawn
    int pointing_ = 1;                     // the hand with the laser
    bool ray_ = false;
    XrVector3f ray_from_ = {}, ray_to_ = {};
    std::string hint_text_;
    float hint_wide_ = 0;
    enum class Word { None, Hint, Loading, Dropped, Battery } word_ = Word::None; // what the line under the picture says
    uint64_t word_at_ = 0;
    XrPosef hint_pose_ = IDENTITY;
    bool hint_placed_ = false;
    uint64_t hint_at_ = 0; // when it showed up; 0 = not yet
    bool loading_ = false; // the game sends only black
    uint64_t loading_at_ = 0;
    Waiting waiting_;
    DustDrawing dust_;
    Screen dust_screen_;
    XrPosef dust_pose_ = IDENTITY; // where the head was when it began, looking to the horizon
    int dust_told_ = 0; // what the log said last: 0 = nothing, 1 = calm, 2 = the opening
    XrTime dust_at_ = 0;
    XrVector3f aimed_[2] = {}; // where the hands pointed then, and how much each stirs the dust
    float push_[2] = {};
    bool dusty_ = false, dust_placed_ = false, black_ = false; // dusty = it can be drawn; black = nothing to see in shown_
    DeviceFacts facts_;
    uint64_t facts_at_ = 0, searching_since_ = 0, lost_at_ = 0;
    bool network_ = false, was_linked_ = false;
    int rate_ = 0; // Hz

    // ---- buttons ----
    avr_state input_{}; // what the hands did, before deciding who gets it
    bool aims_[2] = {};
    XrPosef aim_pose_[2] = {IDENTITY, IDENTITY};
    Menu menu_;
    bool guide_ready_ = false; // every button was up since the drawing of the controllers opened
    uint64_t guide_at_ = 0;    // when its step began
    bool wait_release_ = false; // nothing goes to the PS5 until every button is up
    uint32_t input_session_ = 0;
    bool grip_down_[2] = {}, trigger_down_[2] = {};
    uint32_t hub_buttons_ = 0, hub_sent_ = 0;
    uint64_t hub_until_ = 0, hub_at_ = 0;
    bool want_screen_ = false, screen_sent_ = false;
    uint64_t want_screen_at_ = 0;
    struct {
        std::string id;
        avr_state state;
        float x, y;
        uint64_t until;
    } test_{};
    std::atomic<uint32_t> rumble_{0};       // 0x10000 = news; left and right in the low bits
};

// ---- start ----

uint64_t device_id(const std::string &folder)
{
    std::string path = folder + "/device";
    uint64_t id = 0;
    if (FILE *file = fopen(path.c_str(), "rb")) {
        if (fread(&id, sizeof(id), 1, file) != 1)
            id = 0;
        fclose(file);
    }
    if (id)
        return id;
    std::random_device random;
    id = (static_cast<uint64_t>(random()) << 32 | random()) | 1;
    if (FILE *file = fopen(path.c_str(), "wb")) {
        fwrite(&id, sizeof(id), 1, file);
        fclose(file);
    }
    return id;
}

bool App::create()
{
    PFN_xrVoidFunction function = nullptr;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", &function);
    auto initialize = reinterpret_cast<PFN_xrInitializeLoaderKHR>(function);
    XrLoaderInitInfoAndroidKHR loader{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    loader.applicationVM = app_->activity->vm;
    loader.applicationContext = app_->activity->clazz;
    if (!initialize || !XR(initialize(reinterpret_cast<XrLoaderInitInfoBaseHeaderKHR *>(&loader))))
        return false;

    uint32_t count = 0;
    xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
    std::vector<XrExtensionProperties> offered(count, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, count, &count, offered.data());
    auto has = [&](const char *name) {
        return std::any_of(offered.begin(), offered.end(), [&](const XrExtensionProperties &e) {
            return !strcmp(e.extensionName, name);
        });
    };
    std::vector<const char *> extensions = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                            XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
                                            XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME};
    bool rates = has(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    bool levels = has(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    sharpen_ = has(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
    if (sharpen_)
        extensions.push_back(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
    curves_ = has(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    if (curves_)
        extensions.push_back(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    bool around = has(XR_KHR_COMPOSITION_LAYER_EQUIRECT2_EXTENSION_NAME);
    if (around)
        extensions.push_back(XR_KHR_COMPOSITION_LAYER_EQUIRECT2_EXTENSION_NAME);
    tints_ = has(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
    if (tints_)
        extensions.push_back(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
    if (rates)
        extensions.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    if (levels)
        extensions.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);

    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM = app_->activity->vm;
    android.applicationActivity = app_->activity->clazz;
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO, &android};
    strcpy(info.applicationInfo.applicationName, "Othervisor");
    info.applicationInfo.applicationVersion = 1;
    info.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.enabledExtensionNames = extensions.data();
    if (!XR(xrCreateInstance(&info, &g_instance)))
        return false;
    XrSystemGetInfo wanted{XR_TYPE_SYSTEM_GET_INFO};
    wanted.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if (!XR(xrGetSystem(g_instance, &wanted, &system_)))
        return false;

    // The specification demands asking for the requirements before creating the session.
    XrGraphicsRequirementsOpenGLESKHR needs{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
    auto requirements =
        load<PFN_xrGetOpenGLESGraphicsRequirementsKHR>("xrGetOpenGLESGraphicsRequirementsKHR");
    if (!requirements || !XR(requirements(g_instance, system_, &needs)) || !draw_.start()) {
        LOG("opengl: did not open");
        return false;
    }
    XrGraphicsBindingOpenGLESAndroidKHR graphics{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    graphics.display = draw_.display();
    graphics.config = draw_.config();
    graphics.context = draw_.context();
    XrSessionCreateInfo session{XR_TYPE_SESSION_CREATE_INFO, &graphics};
    session.systemId = system_;
    if (!XR(xrCreateSession(g_instance, &session, &session_)))
        return false;

    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space.poseInReferenceSpace = IDENTITY;
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    if (!XR(xrCreateReferenceSpace(session_, &space, &local_)))
        return false;
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE; // origin on the floor
    if (XR(xrCreateReferenceSpace(session_, &space, &stage_))) {
        if (!XR(xrCreateReferenceSpace(session_, &space, &room_)))
            return false;
    } else {
        stage_ = XR_NULL_HANDLE;
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        space.poseInReferenceSpace.position.y = -1.6f; // floor height unknown: assumes standing
        if (!XR(xrCreateReferenceSpace(session_, &space, &room_)))
            return false;
        space.poseInReferenceSpace = IDENTITY;
    }
    space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    if (!XR(xrCreateReferenceSpace(session_, &space, &view_)))
        return false;

    to_timespec_ = load<PFN_xrConvertTimeToTimespecTimeKHR>("xrConvertTimeToTimespecTimeKHR");
    if (rates) {
        request_rate_ = load<PFN_xrRequestDisplayRefreshRateFB>("xrRequestDisplayRefreshRateFB");
        auto list = load<PFN_xrEnumerateDisplayRefreshRatesFB>("xrEnumerateDisplayRefreshRatesFB");
        float values[16];
        uint32_t found = 0;
        if (list && XR(list(session_, 16, &found, values)))
            for (uint32_t i = 0; i < found; i++)
                rates_.push_back(static_cast<uint16_t>(std::lround(values[i])));
    }
    if (levels) // the level itself: watch_heat()
        set_level_ = load<PFN_xrPerfSettingsSetPerformanceLevelEXT>("xrPerfSettingsSetPerformanceLevelEXT");
    card_.create(session_, CARD_WIDTH, CARD_HEIGHT);
    wire_.create(session_, WIRE_WIDTH, WIRE_HEIGHT);
    panel_screen_.create(session_, Panel::WIDTH, Panel::HEIGHT);
    hint_.create(session_, HINT_WIDTH, HINT_HEIGHT);
    numbers_screen_.create(session_, NUMBERS_WIDTH, NUMBERS_HEIGHT);
    frame_.create(session_, FRAME_WIDTH, FRAME_HEIGHT);
    veil_.create(session_, VEIL_SIZE, VEIL_SIZE);
    ambient_.create(session_, AMBIENT_WIDTH, AMBIENT_HEIGHT);
    pool_.create(session_, POOL_SIZE, POOL_SIZE);
    if (beam_.create(session_, BEAM_WIDTH, BEAM_HEIGHT)) { // fades towards the tip
        std::vector<uint32_t> pixels(BEAM_WIDTH * BEAM_HEIGHT);
        for (int i = 0; i < BEAM_WIDTH * BEAM_HEIGHT; i++) {
            int side = std::min(i % BEAM_WIDTH, BEAM_WIDTH - 1 - i % BEAM_WIDTH);
            int alpha = (230 - 170 * (i / BEAM_WIDTH) / BEAM_HEIGHT) * (side ? 2 : 1) / 2;
            pixels[static_cast<size_t>(i)] = 0x00C8E4FFu | static_cast<uint32_t>(alpha) << 24;
        }
        beam_.paint([&](GLuint target) {
            draw_.panel(target, BEAM_WIDTH, BEAM_HEIGHT, pixels.data());
            return true;
        });
    }
    if (!ui_.start(java_) || !hint_ui_.start(java_) || !numbers_ui_.start(java_))
        LOG("panel: the drawing did not start");
    if (around)
        sky_.create(session_, 4096, 2048);
    dusty_ = dust_.start();
    return to_timespec_ && create_actions();
}

bool App::create_actions()
{
    auto path = [](const std::string &text) {
        XrPath out = XR_NULL_PATH;
        ok(xrStringToPath(g_instance, text.c_str(), &out), text.c_str());
        return out;
    };
    const std::string users[2] = {"/user/hand/left", "/user/hand/right"};
    for (int hand = 0; hand < 2; hand++)
        hands_[hand] = path(users[hand]);
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(set.actionSetName, "game");
    strcpy(set.localizedActionSetName, "Game");
    if (!XR(xrCreateActionSet(g_instance, &set, &actions_)))
        return false;

    std::vector<XrActionSuggestedBinding> touch, simple;
    auto action = [&](const char *name, XrActionType type, bool per_hand) {
        XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
        strcpy(info.actionName, name);
        strcpy(info.localizedActionName, name);
        info.actionType = type;
        info.countSubactionPaths = per_hand ? 2 : 0;
        info.subactionPaths = per_hand ? hands_ : nullptr;
        XrAction out = XR_NULL_HANDLE;
        ok(xrCreateAction(actions_, &info, &out), name);
        return out;
    };
    auto both = [&](const char *name, XrActionType type, const char *end, bool in_simple) {
        XrAction out = action(name, type, true);
        for (const std::string &user : users) {
            touch.push_back({out, path(user + end)});
            if (in_simple)
                simple.push_back({out, path(user + end)});
        }
        return out;
    };
    pose_aim_ = both("aim", XR_ACTION_TYPE_POSE_INPUT, "/input/aim/pose", true);
    pose_grip_ = both("grip", XR_ACTION_TYPE_POSE_INPUT, "/input/grip/pose", true);
    haptic_ = both("vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT, "/output/haptic", true);
    stick_ = both("stick", XR_ACTION_TYPE_VECTOR2F_INPUT, "/input/thumbstick", false);
    trigger_ = both("trigger", XR_ACTION_TYPE_FLOAT_INPUT, "/input/trigger/value", false);
    squeeze_ = both("squeeze", XR_ACTION_TYPE_FLOAT_INPUT, "/input/squeeze/value", false);
    buttons_ = {
        {"a", AVR_BUTTON_A, false, "/user/hand/right/input/a/click", {}},
        {"b", AVR_BUTTON_B, false, "/user/hand/right/input/b/click", {}},
        {"x", AVR_BUTTON_X, false, "/user/hand/left/input/x/click", {}},
        {"y", AVR_BUTTON_Y, false, "/user/hand/left/input/y/click", {}},
        {"l3", AVR_BUTTON_STICK_LEFT, false, "/user/hand/left/input/thumbstick/click", {}},
        {"r3", AVR_BUTTON_STICK_RIGHT, false, "/user/hand/right/input/thumbstick/click", {}},
        {"menu", AVR_BUTTON_MENU, false, "/user/hand/left/input/menu/click", {}},
        {"touch_a", AVR_BUTTON_A, true, "/user/hand/right/input/a/touch", {}},
        {"touch_b", AVR_BUTTON_B, true, "/user/hand/right/input/b/touch", {}},
        {"touch_x", AVR_BUTTON_X, true, "/user/hand/left/input/x/touch", {}},
        {"touch_y", AVR_BUTTON_Y, true, "/user/hand/left/input/y/touch", {}},
        {"touch_l3", AVR_BUTTON_STICK_LEFT, true, "/user/hand/left/input/thumbstick/touch", {}},
        {"touch_r3", AVR_BUTTON_STICK_RIGHT, true, "/user/hand/right/input/thumbstick/touch", {}},
        {"touch_l2", AVR_BUTTON_TRIGGER_LEFT, true, "/user/hand/left/input/trigger/touch", {}},
        {"touch_r2", AVR_BUTTON_TRIGGER_RIGHT, true, "/user/hand/right/input/trigger/touch", {}},
    };
    for (Button &button : buttons_) {
        button.action = action(button.name, XR_ACTION_TYPE_BOOLEAN_INPUT, false);
        touch.push_back({button.action, path(button.path)});
    }
    auto suggest = [&](const char *profile, const std::vector<XrActionSuggestedBinding> &bindings) {
        XrInteractionProfileSuggestedBinding info{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        info.interactionProfile = path(profile);
        info.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
        info.suggestedBindings = bindings.data();
        return ok(xrSuggestInteractionProfileBindings(g_instance, &info), profile);
    };
    suggest("/interaction_profiles/khr/simple_controller", simple);
    if (!suggest("/interaction_profiles/oculus/touch_controller", touch))
        return false;
    for (int hand = 0; hand < 2; hand++) {
        XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        space.subactionPath = hands_[hand];
        space.poseInActionSpace = IDENTITY;
        space.action = pose_aim_;
        XR(xrCreateActionSpace(session_, &space, &aim_[hand]));
        space.action = pose_grip_;
        XR(xrCreateActionSpace(session_, &space, &grip_[hand]));
    }
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &actions_;
    return XR(xrAttachSessionActionSets(session_, &attach));
}

void App::destroy()
{
    screen_.destroy();
    inner_.destroy();
    card_.destroy();
    wire_.destroy();
    panel_screen_.destroy();
    hint_.destroy();
    numbers_screen_.destroy();
    beam_.destroy();
    sky_.destroy();
    frame_.destroy();
    veil_.destroy();
    ambient_.destroy();
    pool_.destroy();
    dust_screen_.destroy();
    if (session_)
        xrDestroySession(session_);
    if (g_instance)
        xrDestroyInstance(g_instance);
    session_ = XR_NULL_HANDLE;
    g_instance = XR_NULL_HANDLE;
    draw_.stop();
}

// ---- state ----

void App::events()
{
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(g_instance, &event) == XR_SUCCESS) {
        if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            state_ = reinterpret_cast<XrEventDataSessionStateChanged *>(&event)->state;
            LOG("openxr: state %d", state_);
            if (state_ == XR_SESSION_STATE_READY) {
                XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
                begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                running_ = XR(xrBeginSession(session_, &begin));
                java_.hold_wifi(running_);
                awake_ = running_;
                rate_for_ = 0;
                level_ = 0;
                ready_at_ = local_us();
                if (settings_.guest) { // someone else put it on
                    if (panel_open_) // as whoever passed it on left it
                        open_panel(false);
                    settings_.guest = settings_.guide_seen = 0;
                }
            } else if (state_ == XR_SESSION_STATE_STOPPING) {
                running_ = false;
                awake_ = false;
                java_.hold_wifi(false);
                speaker_.opening.want = Waiting::Sound::None;
                XR(xrEndSession(session_));
            } else if (state_ == XR_SESSION_STATE_EXITING ||
                       state_ == XR_SESSION_STATE_LOSS_PENDING) {
                quit_ = true;
            }
        } else if (event.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            recenter_at_ = reinterpret_cast<XrEventDataReferenceSpaceChangePending *>(&event)->changeTime;
            cinema_placed_ = card_placed_ = dust_placed_ = false;
            panel_at_ = 0;
        } else if (event.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
            quit_ = true;
        }
        event = {XR_TYPE_EVENT_DATA_BUFFER};
    }
}

void App::recenter(XrTime now)
{
    if (recenter_at_ < 0 || now < recenter_at_)
        return;
    XrSpaceLocation center{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags VALID =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (stage_) {
        if (XR_FAILED(xrLocateSpace(local_, stage_, now, &center)) ||
            (center.locationFlags & VALID) != VALID)
            return; // tries on the next frame
        XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        space.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
        space.poseInReferenceSpace.orientation = heading(center.pose.orientation);
        space.poseInReferenceSpace.position = {center.pose.position.x, 0, center.pose.position.z};
        XrSpace placed = XR_NULL_HANDLE;
        if (XR(xrCreateReferenceSpace(session_, &space, &placed))) {
            xrDestroySpace(room_);
            room_ = placed;
        }
    }
    recenter_at_ = -1;
}

// The button of the panel: the same as the headset's own, but the room goes in front of the head.
void App::recenter_here(XrTime now)
{
    XrSpaceLocation head{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags VALID =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (XR_FAILED(xrLocateSpace(view_, stage_ ? stage_ : local_, now, &head)) ||
        (head.locationFlags & VALID) != VALID)
        return;
    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space.referenceSpaceType = stage_ ? XR_REFERENCE_SPACE_TYPE_STAGE : XR_REFERENCE_SPACE_TYPE_LOCAL;
    space.poseInReferenceSpace.orientation = heading(head.pose.orientation);
    space.poseInReferenceSpace.position = {head.pose.position.x, stage_ ? 0 : -1.6f, head.pose.position.z};
    XrSpace placed = XR_NULL_HANDLE;
    if (!XR(xrCreateReferenceSpace(session_, &space, &placed)))
        return;
    xrDestroySpace(room_);
    room_ = placed;
    cinema_placed_ = card_placed_ = dust_placed_ = false;
    panel_at_ = 0;
}

// The one chosen in the panel; the fastest multiple of the video's rate, so every picture stays the same
// time on the screen; the one of the PS5; or else 90 or 72. Saving asks for 72 first.
// For tests, over all that: setprop debug.othervisor.hz N
void App::pick_rate()
{
    if (client_.link() != Link::Connected || !request_rate_ || rates_.empty())
        return;
    avr_session session = client_.session();
    auto offers = [&](uint16_t rate) {
        return std::find(rates_.begin(), rates_.end(), rate) != rates_.end();
    };
    char forced[PROP_VALUE_MAX] = "";
    __system_property_get("debug.othervisor.hz", forced);
    uint16_t chosen = static_cast<uint16_t>(atoi(forced));
    if (!chosen || !offers(chosen))
        chosen = saving_ ? offers(72) ? 72 : offers(90) ? 90 : 0 : 0;
    if (!chosen && (!session.fps || settings_.hz % session.fps == 0))
        chosen = static_cast<uint16_t>(settings_.hz);
    uint32_t key = 1u << 31 | static_cast<uint32_t>(session.fps) << 16 | (chosen ? chosen : session.hz);
    if (key == rate_for_)
        return;
    rate_for_ = key;
    uint16_t best = chosen && offers(chosen) ? chosen : 0;
    for (uint16_t rate : rates_)
        if (!chosen && session.fps && rate >= 72 && rate % session.fps == 0)
            best = std::max(best, rate);
    if (!best && offers(session.hz))
        best = session.hz;
    if (!best)
        best = offers(90) ? 90 : 72;
    if (XR(request_rate_(session_, best)))
        rate_ = best;
    LOG("display: %u Hz for video at %u fps", best, session.fps);
}

uint64_t App::to_local_us(XrTime time)
{
    timespec at{};
    if (XR_FAILED(to_timespec_(g_instance, time, &at)))
        return local_us();
    return static_cast<uint64_t>(at.tv_sec) * 1000000 + static_cast<uint64_t>(at.tv_nsec) / 1000;
}

// ---- head, hands and buttons ----

bool App::locate(XrSpace space, XrTime time, avr_pose &out, XrPosef *pose)
{
    constexpr XrSpaceLocationFlags VALID =
        XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    constexpr XrSpaceLocationFlags TRACKED =
        XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    XrSpaceVelocity velocity{XR_TYPE_SPACE_VELOCITY};
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION, &velocity};
    out = {};
    out.orientation[3] = 1;
    if (XR_FAILED(xrLocateSpace(space, room_, time, &location)) ||
        (location.locationFlags & VALID) != VALID)
        return false;
    memcpy(out.position, &location.pose.position, 12);
    memcpy(out.orientation, &location.pose.orientation, 16);
    if (velocity.velocityFlags & XR_SPACE_VELOCITY_LINEAR_VALID_BIT)
        memcpy(out.velocity, &velocity.linearVelocity, 12);
    if (velocity.velocityFlags & XR_SPACE_VELOCITY_ANGULAR_VALID_BIT)
        memcpy(out.angular_velocity, &velocity.angularVelocity, 12);
    out.flags = AVR_POSE_VALID;
    if ((location.locationFlags & TRACKED) == TRACKED)
        out.flags |= AVR_POSE_TRACKED;
    if (pose)
        *pose = location.pose;
    return true;
}

void App::read_controllers(XrTime when, avr_state &state)
{
    XrActiveActionSet active{actions_, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    xrSyncActions(session_, &sync);

    for (int hand = 0; hand < 2; hand++) {
        // The place of the grip pose, the direction of the aim pose.
        avr_pose aim;
        aims_[hand] = locate(aim_[hand], when, aim, &aim_pose_[hand]);
        if (locate(grip_[hand], when, state.hand[hand]) && aims_[hand])
            memcpy(state.hand[hand].orientation, aim.orientation, sizeof(aim.orientation));
        XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
        get.subactionPath = hands_[hand];
        XrActionStateFloat value{XR_TYPE_ACTION_STATE_FLOAT};
        get.action = trigger_;
        if (XR_SUCCEEDED(xrGetActionStateFloat(session_, &get, &value)) && value.isActive)
            state.trigger[hand] = value.currentState;
        value = {XR_TYPE_ACTION_STATE_FLOAT};
        get.action = squeeze_;
        if (XR_SUCCEEDED(xrGetActionStateFloat(session_, &get, &value)) && value.isActive)
            state.grip[hand] = value.currentState;
        XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
        get.action = stick_;
        if (XR_SUCCEEDED(xrGetActionStateVector2f(session_, &get, &stick)) && stick.isActive) {
            state.stick[hand][0] = stick.currentState.x;
            state.stick[hand][1] = stick.currentState.y;
        }
    }
    for (const Button &button : buttons_) {
        XrActionStateGetInfo get{XR_TYPE_ACTION_STATE_GET_INFO};
        get.action = button.action;
        XrActionStateBoolean pressed{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (XR_FAILED(xrGetActionStateBoolean(session_, &get, &pressed)) || !pressed.isActive ||
            !pressed.currentState)
            continue;
        if (button.touch)
            state.touched |= button.bit;
        else
            state.buttons |= button.bit;
    }
}

// Plays the hands from a computer, to test without wearing the headset. Only adb can set it:
//   setprop debug.othervisor.input "id ms buttons(hex) lx ly rx ry lt rt lg rg x y"
// Each new id holds that input for ms; x and y are a point of the panel, below 0 = not pointing.
void App::test_input(avr_state &state)
{
    char line[PROP_VALUE_MAX] = "", id[16] = "";
    unsigned ms = 0, buttons = 0;
    float v[10] = {};
    __system_property_get("debug.othervisor.input", line);
    int count = sscanf(line, "%15s %u %x %f %f %f %f %f %f %f %f %f %f", id, &ms, &buttons, &v[0], &v[1], &v[2],
                       &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9]);
    std::string now = *id ? id : "-";
    if (test_.id != now) {
        bool first = test_.id.empty(); // left over from before the app opened
        test_ = {now, {}, v[8], v[9], first || count != 13 ? 0 : local_us() + ms * 1000ull};
        test_.state.buttons = buttons;
        memcpy(test_.state.stick, v, 16);
        memcpy(test_.state.trigger, v + 4, 8);
        memcpy(test_.state.grip, v + 6, 8);
    }
    if (local_us() >= test_.until)
        return;
    state.buttons = test_.state.buttons;
    memcpy(state.stick, test_.state.stick, sizeof(state.stick));
    memcpy(state.trigger, test_.state.trigger, sizeof(state.trigger));
    memcpy(state.grip, test_.state.grip, sizeof(state.grip));
}

// Holds both hands in front of the headset while the real ones sleep, aiming that many degrees to the right
// and above the horizon:   setprop debug.othervisor.hands "right up"
void App::test_hands(avr_state &state)
{
    char line[PROP_VALUE_MAX] = "";
    float right = 0, up = 0;
    if (__system_property_get("debug.othervisor.hands", line) <= 0 || sscanf(line, "%f %f", &right, &up) != 2)
        return;
    const float *q = state.head.orientation, *p = state.head.position;
    XrQuaternionf ahead = heading({q[0], q[1], q[2], q[3]});
    float half = -right * 0.0087266f, s = std::sin(half), c = std::cos(half);
    XrQuaternionf aim = tilted({0, ahead.y * c + ahead.w * s, 0, ahead.w * c - ahead.y * s}, up * 0.0174533f);
    for (int hand = 0; hand < 2; hand++) {
        avr_pose &pose = state.hand[hand];
        if (pose.flags & AVR_POSE_VALID)
            continue;
        XrVector3f at = XrVector3f{p[0], p[1], p[2]} + rotate(ahead, {hand ? 0.2f : -0.2f, -0.3f, -0.35f});
        pose = {{at.x, at.y, at.z}, {aim.x, aim.y, aim.z, aim.w}, {}, {}, AVR_POSE_VALID | AVR_POSE_TRACKED};
    }
}

// What the buttons mean is in menu.hpp.
void App::read_menu(avr_state &state)
{
    bool on_screen = client_.link() == Link::Connected && client_.session().source == AVR_FROM_SCREEN;
    bool open = menu_.read(state, local_us(), on_screen, panel_open_, wait_release_);
    if (!open && panel_open_ && panel_.guide() == Panel::Guide::Trying && !(input_.buttons & AVR_BUTTON_MENU) &&
        (input_.buttons & AVR_BUTTON_STICK_LEFT)) { // the person did it: say so before going
        panel_.show_guide(Panel::Guide::Done);
        guide_at_ = local_us();
        settings_.guide_seen = 1;
        sound(Chime::Done);
        feel(3, 0.5f, 30);
        feel(3, 0.5f, 30, 90);
    } else if (open != panel_open_) {
        open_panel(open);
    }
    if (menu_.ps())
        press_hub(PAD_PS);
}

// The swaps chosen in the panel, before anything goes to the PS5.
void App::swap_controls(avr_state &state)
{
    auto trade = [](uint32_t &bits, uint32_t one, uint32_t other) {
        bool had_one = bits & one, had_other = bits & other;
        bits = (bits & ~(one | other)) | (had_one ? other : 0) | (had_other ? one : 0);
    };
    if (settings_.swap_ab) {
        trade(state.buttons, AVR_BUTTON_A, AVR_BUTTON_B);
        trade(state.touched, AVR_BUTTON_A, AVR_BUTTON_B);
    }
    if (settings_.swap_sticks) {
        trade(state.buttons, AVR_BUTTON_STICK_LEFT, AVR_BUTTON_STICK_RIGHT);
        trade(state.touched, AVR_BUTTON_STICK_LEFT, AVR_BUTTON_STICK_RIGHT);
        std::swap(state.stick[0], state.stick[1]);
    }
    for (int hand = 0; settings_.swap_grip && hand < 2; hand++) {
        std::swap(state.trigger[hand], state.grip[hand]);
        // The grip does not feel the finger resting on it.
        uint32_t bit = hand ? AVR_BUTTON_TRIGGER_RIGHT : AVR_BUTTON_TRIGGER_LEFT;
        state.touched = (state.touched & ~bit) | (state.trigger[hand] > 0.05f ? bit : 0);
    }
}

void App::read_input(XrTime when)
{
    avr_state state{};
    read_controllers(when, state);
    test_input(state);
    input_ = state;
    bool was_open = panel_open_;
    read_menu(state);

    // A button held while the panel closes, or while game and screen trade places, stays out.
    uint32_t session = client_.session_id();
    if (session != input_session_ || was_open != panel_open_)
        wait_release_ = true;
    input_session_ = session;
    if (!input_.buttons && input_.trigger[0] < 0.2f && input_.trigger[1] < 0.2f && input_.grip[0] < 0.2f &&
        input_.grip[1] < 0.2f)
        wait_release_ = false;
    swap_controls(state);
    if (panel_open_ || wait_release_) {
        state.buttons = state.touched = 0;
        memset(state.stick, 0, sizeof(state.stick));
        memset(state.trigger, 0, sizeof(state.trigger));
        memset(state.grip, 0, sizeof(state.grip));
        menu_.clear();
    }
    if (client_.link() != Link::Connected)
        return;
    if (client_.session().source == AVR_FROM_SCREEN) {
        send_pad(state);
        return;
    }
    uint64_t ps5 = 0;
    if (!client_.to_ps5(to_local_us(when), ps5))
        return;
    state.time = ps5;
    state.latency_us = static_cast<int32_t>(latency_);
    state.eye_distance = eye_distance_;
    if (!locate(view_, when, state.head))
        return;
    test_hands(state);
    fit(state);
    if (menu_.tapped(local_us()))
        state.buttons |= AVR_BUTTON_MENU;
    if (menu_.holding())
        state.buttons |= AVR_BUTTON_OPTIONS;
    if (menu_.create())
        state.buttons |= AVR_BUTTON_CREATE;
    client_.send_state(state);
    play_rumble();
}

// The height comes and goes smoothly, or the person would lose their balance.
void App::lift(XrTime now)
{
    float passed = std::clamp(static_cast<float>(now - lift_at_) / 1e9f, 0.0f, 0.1f), left = static_cast<float>(settings_.height) / 100 - lift_;
    lift_at_ = now;
    if (std::fabs(left) > 0.0005f)
        lifted_at_ = local_us();
    lift_ += std::clamp(left, -LIFT_SPEED * passed, LIFT_SPEED * passed);
}

// What the person chose for their comfort, in the poses the game gets. The pictures come back with the height in them:
// take_picture() takes it away again.
void App::fit(avr_state &state)
{
    state.head.position[1] += lift_;
    for (avr_pose &hand : state.hand) {
        if (!(hand.flags & AVR_POSE_VALID))
            continue;
        hand.position[1] += lift_;
        if (!settings_.tilt)
            continue;
        float *q = hand.orientation;
        XrQuaternionf turned = tilted({q[0], q[1], q[2], q[3]}, static_cast<float>(settings_.tilt) * 0.0174533f);
        q[0] = turned.x, q[1] = turned.y, q[2] = turned.z, q[3] = turned.w;
    }
}

// On the PS5 screen the two controllers are one DualSense.
void App::send_pad(const avr_state &state)
{
    static const struct {
        uint32_t from, to;
    } MAP[] = {{AVR_BUTTON_A, PAD_CROSS},      {AVR_BUTTON_B, PAD_CIRCLE},        {AVR_BUTTON_X, PAD_SQUARE},
               {AVR_BUTTON_Y, PAD_TRIANGLE}, {AVR_BUTTON_STICK_LEFT, PAD_L3}, {AVR_BUTTON_STICK_RIGHT, PAD_R3}};
    avr_pad pad{};
    for (const auto &pair : MAP)
        if (state.buttons & pair.from)
            pad.buttons |= pair.to;
    auto held = [](bool &down, float value) { // presses at 60%, lets go at 40%
        down = value > (down ? 0.4f : 0.6f);
        return down;
    };
    for (int hand = 0; hand < 2; hand++) {
        if (held(grip_down_[hand], state.grip[hand]))
            pad.buttons |= hand ? PAD_R1 : PAD_L1;
        if (held(trigger_down_[hand], state.trigger[hand]))
            pad.buttons |= hand ? PAD_R2 : PAD_L2;
        pad.trigger[hand] = static_cast<uint8_t>(std::clamp(state.trigger[hand], 0.0f, 1.0f) * 255);
        const float *stick = state.stick[hand];
        bool moved = std::hypot(stick[0], stick[1]) > 0.12f;
        if (!hand && settings_.left_dpad) {
            pad.buttons |= arrows(stick);
            moved = false;
        }
        pad.stick[hand * 2] = moved ? stick_byte(stick[0]) : 128;
        pad.stick[hand * 2 + 1] = moved ? stick_byte(-stick[1]) : 128; // down is positive on the PS5
    }
    pad.buttons |= menu_.arrows();
    if (menu_.tapped(local_us()) || menu_.holding())
        pad.buttons |= PAD_OPTIONS;
    if (menu_.create())
        pad.buttons |= PAD_CREATE;
    if (menu_.touchpad())
        pad.buttons |= PAD_TOUCHPAD;
    client_.send_pad(pad);
}

// Call it again while they are held.
void App::press_hub(uint32_t buttons)
{
    uint64_t now = local_us();
    hub_buttons_ = buttons;
    hub_until_ = now + TAP_US;
    if (buttons & PAD_PS && client_.link() == Link::Connected && client_.session().source == AVR_FROM_GAME) {
        want_screen_ = true; // the PS5 menus are not in the game's picture
        want_screen_at_ = now;
    }
}

// Buttons of the panel and which picture to show: the service listens in any session.
void App::send_hub()
{
    uint64_t now = local_us();
    uint32_t buttons = now < hub_until_ ? hub_buttons_ : 0;
    if (want_screen_ && now - want_screen_at_ > 3 * SWAP_US) {
        // The game left VR by itself: the next time it enters, show it.
        auto summary = console_.summary();
        auto vr = summary.find("vr");
        if (vr != summary.end() && vr->second == "0")
            want_screen_ = false;
    }
    bool fresh = buttons != hub_sent_ || want_screen_ != screen_sent_;
    if (!fresh && (now - hub_at_ < HUB_US || (!panel_open_ && !want_screen_ && !buttons)))
        return;
    client_.send_hub(buttons, want_screen_);
    hub_sent_ = buttons;
    screen_sent_ = want_screen_;
    hub_at_ = now;
}

// ---- panel ----

void App::open_panel(bool open)
{
    LOG("panel: %s", open ? "open" : "closed");
    panel_open_ = open;
    if (!open) {
        if (panel_.guide() != Panel::Guide::None)
            settings_.guide_seen = 1;
        return;
    }
    guide_ready_ = false;
    guide_at_ = local_us();
    panel_.open();
    panel_at_ = 0; // placed on the next frame, which knows where the head is
    facts_at_ = 0;
    hint_at_ = 1; // already knows how to open it
}

// Where the laser meets the panel.
void App::point(PanelPointer &pointer)
{
    XrVector3f right = rotate(panel_pose_.orientation, {1, 0, 0}), up = rotate(panel_pose_.orientation, {0, 1, 0});
    XrVector3f out = rotate(panel_pose_.orientation, {0, 0, 1});
    if (local_us() < test_.until) {
        pointer.on = ray_ = test_.x >= 0;
        pointer.down = input_.trigger[1] > 0.5f;
        pointer.x = test_.x;
        pointer.y = test_.y;
        ray_from_ = panel_pose_.position + right * 0.25f - up * 0.35f + out * 0.9f;
        ray_to_ = panel_pose_.position + right * ((test_.x - Panel::WIDTH / 2.0f) * PANEL_POINT) -
                  up * ((test_.y - Panel::HEIGHT / 2.0f) * PANEL_POINT);
        return;
    }
    for (int hand = 0; hand < 2; hand++) // whoever pulls the trigger takes the laser
        if (input_.trigger[hand] > 0.6f && aims_[hand] && input_.trigger[!hand] < 0.4f)
            pointing_ = hand;
    if (!aims_[pointing_] && aims_[!pointing_])
        pointing_ = !pointing_;
    pointer.down = input_.trigger[pointing_] > 0.5f || input_.buttons & (AVR_BUTTON_A | AVR_BUTTON_X);
    ray_ = aims_[pointing_];
    if (!ray_)
        return;
    const XrPosef &aim = aim_pose_[pointing_];
    XrVector3f way = rotate(aim.orientation, {0, 0, -1});
    ray_from_ = aim.position + way * 0.06f;
    ray_to_ = aim.position + way * 0.8f;
    float towards = dot(way, out);
    if (towards > -0.05f)
        return;
    float far = dot(panel_pose_.position - aim.position, out) / towards;
    XrVector3f hit = aim.position + way * far, from = hit - panel_pose_.position;
    pointer.x = Panel::WIDTH / 2.0f + dot(from, right) / PANEL_POINT;
    pointer.y = Panel::HEIGHT / 2.0f - dot(from, up) / PANEL_POINT;
    pointer.on = far > 0.05f && Box{0, 0, Panel::WIDTH, Panel::HEIGHT}.has(pointer.x, pointer.y);
    if (pointer.on)
        ray_to_ = hit;
}

void App::draw_panel(XrTime display)
{
    uint64_t now = local_us();
    if (!panel_at_) {
        panel_pose_ = front(display, PANEL_FAR);
        panel_pose_.position.y -= 0.12f; // a little below the eyes, leaning back
        panel_pose_.orientation = tilted(panel_pose_.orientation, -0.1f);
        panel_at_ = drawn_at_ = now;
    }
    PanelPointer pointer;
    point(pointer);
    if (panel_.guide() != Panel::Guide::None) { // no laser: any button goes on, and the menu button skips
        pointer = {};
        ray_ = false;
        bool any = input_.buttons & ~static_cast<uint32_t>(AVR_BUTTON_MENU);
        for (int hand = 0; hand < 2; hand++)
            any = any || input_.trigger[hand] > 0.5f || input_.grip[hand] > 0.5f;
        if (!any)
            guide_ready_ = true;
        if (panel_.guide() == Panel::Guide::Drawing && any && guide_ready_ && now - guide_at_ > GUIDE_US) {
            panel_.show_guide(Panel::Guide::Trying);
            guide_at_ = now;
        } else if (panel_.guide() == Panel::Guide::Done && now - guide_at_ > LEARNED_US) {
            open_panel(false);
            wait_release_ = true; // that press is not for the game
            return;
        }
    }
    PanelView view;
    view.linked = client_.link() == Link::Connected;
    view.game_video = view.linked && client_.session().source == AVR_FROM_GAME;
    view.screen_asked = want_screen_;
    view.loading = loading_;
    if (uint32_t ip = client_.ps5())
        view.ps5 = dotted(ip);
    view.summary = console_.summary();
    view.traffic = client_.traffic();
    view.latency_us = static_cast<uint32_t>(video_latency_);
    view.facts = facts_;
    view.rate = rate_;
    view.cooling = saving_ && settings_.power == 0;
    view.marked = marked_at_ && now - marked_at_ < MARKED_US;
    view.testing = checkup_.running();
    view.progress = checkup_.progress();
    view.checks = checkup_.results();
    time_t today = time(nullptr);
    tm local{};
    char clock[8] = "";
    if (localtime_r(&today, &local) && strftime(clock, sizeof(clock), "%H:%M", &local))
        view.clock = clock;
    view.held = input_.buttons;
    for (int hand = 0; hand < 2; hand++)
        view.trigger[hand] = input_.trigger[hand], view.grip[hand] = input_.grip[hand];
    avr_pose head;
    if (stage_ && locate(view_, display, head))
        view.eyes = head.position[1];
    watch_update(view);
    PanelAsk ask = panel_.draw(view, pointer, static_cast<float>(now - drawn_at_) / 1e6f);
    drawn_at_ = now;
    if (ui_.changed())
        panel_screen_.paint([&](GLuint target) {
            ui_.paint(target, Panel::WIDTH, Panel::HEIGHT);
            return true;
        });

    int pointing = 1 << pointing_;
    if (ask.press) {
        feel(pointing, 0.45f, 14);
        sound(Chime::Touch);
    } else if (ask.tick) {
        feel(pointing, 0.15f, 10);
    }
    if (ask.buttons)
        press_hub(ask.buttons);
    if (ask.screen >= 0) {
        want_screen_ = ask.screen;
        want_screen_at_ = now;
    }
    if (!ask.level.empty())
        console_.post("/api/level?name=" + ask.level);
    if (!ask.audio.empty())
        console_.post("/api/adjust", "audio=" + ask.audio + "\n");
    if (ask.visit) {
        console_.post("/api/visit?app=1");
        settings_.guest = 1;
        sound(Chime::Done);
        feel(pointing, 0.5f, 25, 60);
    }
    if (ask.recenter) {
        recenter_here(display);
        feel(3, 0.35f, 25);
    }
    if (ask.update_ps5)
        console_.post("/api/update");
    if (ask.update_app) {
        update_asked_ = now;
        console_.post("/api/update?only=app"); // it may have it already: then it only checks
    }
    if (ask.test)
        checkup_.start(client_, console_, facts_);
    if (ask.mark) {
        mark();
        sound(Chime::Done);
        feel(pointing, 0.5f, 25, 60);
        feel(pointing, 0.5f, 25, 150);
    }
    if (ask.close) {
        open_panel(false);
        wait_release_ = true;
    } else if (ask.guide) {
        panel_.show_guide();
        guide_ready_ = false;
        guide_at_ = now;
    }
}

// The update of the app: waits for the PS5 to have the file, then hands it to Android.
void App::watch_update(PanelView &view)
{
    auto &known = view.summary;
    std::string app = known["app_version"], error = known["update_error"];
    if (update_asked_ && known["update"] == "idle" && app == known["version"] && newer(app, OTHERVISOR_VERSION)) {
        update_asked_ = 0;
        java_.update("http://" + view.ps5 + ":9780/api/app");
    } else if (update_asked_ && local_us() - update_asked_ > UPDATE_US) {
        update_asked_ = 0;
    }
    Java::Update state = java_.updating();
    view.update_busy = (update_asked_ && error.empty()) || state == Java::Update::Getting;
    view.update = view.update_busy ? "p.update_getting" : state == Java::Update::Confirm ? "p.update_confirm"
                  : state == Java::Update::Failed ? "p.update_failed" : "";
}

// Something odd just happened: the last half minute goes to both logs, and the PS5 keeps the picture of the game.
void App::mark()
{
    marked_at_ = local_us();
    mark_ = {};
    mark_.number = static_cast<uint32_t>(marked_at_ / 1000);
    mark_.battery = static_cast<uint8_t>(facts_.battery < 0 ? 255 : facts_.battery);
    mark_.thermal = static_cast<uint8_t>(heat_now_);
    numbers_.fill(mark_);
    mark_left_ = 3;
    LOG("MARK %u: battery %u, heat %u, saving %d; each half second before it, oldest first:", mark_.number, mark_.battery,
        mark_.thermal, saving_);
    for (int i = 0; i < mark_.count; i++) {
        const avr_moment &m = mark_.moment[i];
        LOG("  %u fps on %u Hz, %u late, %u slow, %u extra, %u ms, network %u ms, %u kbit/s, %u lost", m.fps, m.hz, m.late,
            m.slow, m.extra, m.delay_ms, m.trip_ms, m.kbits, m.lost);
    }
}

// Twice a second: what is behind the numbers, and the numbers themselves if they are on.
void App::draw_numbers()
{
    uint64_t now = local_us();
    Traffic traffic = client_.traffic();
    if (mark_left_ && now - marked_at_ > static_cast<uint64_t>(3 - mark_left_) * 100000) {
        client_.send_mark(mark_);
        mark_left_--;
    }
    bool fresh = numbers_.tick(now, rate_, static_cast<uint32_t>(video_latency_), client_.round_trip_us(), traffic.kbits,
                               traffic.lost_packets);
    if (!settings_.numbers) {
        numbers_tall_ = 0;
        return;
    }
    if (panel_open_ || (!fresh && numbers_tall_))
        return;
    NumbersView view{numbers_.shown(), settings_.numbers == 2, client_.session().source == AVR_FROM_GAME,
                     facts_.battery, facts_.charging, heat_now_};
    numbers_tall_ = ::draw_numbers(numbers_ui_, view, [this](const std::string &key) { return std::string(text(key)); });
    if (numbers_ui_.changed())
        numbers_screen_.paint([&](GLuint target) {
            numbers_ui_.paint(target, NUMBERS_WIDTH, NUMBERS_HEIGHT);
            return true;
        });
}

bool App::waiting()
{
    return has_picture_ && client_.link() == Link::Connected && client_.session().source == AVR_FROM_GAME;
}

// One line under the picture: how to open the panel, why there is nothing to see, or what needs the person.
void App::show_hint(const std::string &words, bool wide)
{
    float room = wide ? HINT_WIDTH : 480; // what is seen often stays small
    if (hint_text_ == words && hint_wide_ == room)
        return;
    hint_text_ = words;
    hint_wide_ = room;
    hint_ui_.begin();
    room = std::clamp(hint_ui_.measure(words, 30, 520) + 90, room, static_cast<float>(HINT_WIDTH));
    hint_ui_.box({(HINT_WIDTH - room) / 2, 0, room, HINT_HEIGHT}, HINT_HEIGHT / 2.0f, tint(COLOR_AREA, 0.94f), tint(COLOR_NIGHT, 0.94f),
                 tint(COLOR_STRONG, 0.8f), 2);
    hint_ui_.text(HINT_WIDTH / 2.0f, 53, words, 30, 520, tint(COLOR_TEXT), Align::Center, room - 60);
    hint_.paint([&](GLuint target) {
        hint_ui_.paint(target, HINT_WIDTH, HINT_HEIGHT);
        return true;
    });
}

std::string App::say(const std::string &key, const std::string &value)
{
    std::string out = text(key);
    size_t at = out.find("{v}");
    return at == std::string::npos ? out : out.replace(at, 3, value);
}

// The speed the headset runs at, for how hot it is. For tests, with setprop:
//   debug.othervisor.heat N          in place of what Android says (2 and up = hot)
//   debug.othervisor.level low|high  in place of what was decided here
void App::watch_heat()
{
    uint64_t now = local_us();
    char value[PROP_VALUE_MAX] = "";
    int heat = __system_property_get("debug.othervisor.heat", value) > 0 ? std::clamp(atoi(value), 0, 6) : heat_.status();
    if (heat != heat_now_)
        LOG("heat: status %d", heat);
    heat_now_ = heat;
    if (heat >= 1)
        cool_since_ = 0;
    else if (!cool_since_)
        cool_since_ = now;
    if (heat >= 2)
        hot_ = true;
    else if (hot_ && cool_since_ && now - cool_since_ > COOL_US)
        hot_ = false;
    // Hot = less work for the same video first; only if that is not enough, the slower display.
    if (!hot_)
        hot_since_ = 0;
    else if (!hot_since_)
        hot_since_ = now;
    bool saving = settings_.power == 2 || (settings_.power == 0 && hot_ && (heat >= 3 || saving_ || now - hot_since_ > PATIENT_US));
    if (saving != saving_)
        LOG("speed: %s", saving ? "saving" : "full");
    saving_ = saving;

    *value = '\0';
    __system_property_get("debug.othervisor.level", value);
    bool low = !strcmp(value, "low") || (saving && strcmp(value, "high"));
    int level = low ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
    if (level == level_ || !set_level_)
        return;
    level_ = level;
    for (auto domain : {XR_PERF_SETTINGS_DOMAIN_CPU_EXT, XR_PERF_SETTINGS_DOMAIN_GPU_EXT})
        XR(set_level_(session_, domain, static_cast<XrPerfSettingsLevelEXT>(level)));
    LOG("speed: levels %s", low ? "low" : "high");
}

// What the TV shows about the headset.
void App::tell_device()
{
    if (client_.link() != Link::Connected)
        return;
    uint64_t now = local_us();
    avr_device device{};
    device.battery = static_cast<uint8_t>(facts_.battery < 0 ? 255 : facts_.battery);
    device.charging = facts_.charging;
    device.thermal = static_cast<uint8_t>(heat_now_);
    device.tv = static_cast<uint8_t>(settings_.tv);
    device.hz = static_cast<uint16_t>(rate_);
    device.now = static_cast<uint16_t>((loading_ ? AVR_NOW_LOADING : 0) | (panel_open_ ? AVR_NOW_PANEL : 0));
    uint32_t session = client_.session_id();
    if (session == device_session_ && now - device_at_ < DEVICE_US && !memcmp(&device, &device_sent_, sizeof(device)))
        return;
    device_sent_ = device;
    device_session_ = session;
    device_at_ = now;
    client_.send_device(device);
}

// Slow things, a few times per second at most.
void App::watch()
{
    uint64_t now = local_us();
    bool linked = client_.link() == Link::Connected;
    if (linked)
        searching_since_ = 0;
    else if (!searching_since_)
        searching_since_ = now;
    if (!linked && was_linked_)
        lost_at_ = now;
    if (linked && !was_linked_ && (!lost_at_ || now - lost_at_ > SWAP_US)) { // found, not just back from a swap
        sound(Chime::Found);
        feel(3, 0.25f, 40);
    }
    was_linked_ = linked;
    if (uint32_t ip = client_.ps5()) {
        console_.set_address(ip);
        settings_.ps5 = ip;
    }
    if (now - facts_at_ > 3000000) {
        facts_at_ = now;
        WifiFacts wifi = java_.wifi();
        facts_.wifi = wifi.connected;
        facts_.megahertz = wifi.megahertz;
        facts_.signal = wifi.signal;
        facts_.battery = java_.battery(facts_.charging);
        facts_.rates = rates_;
        if (low_battery_.step(facts_.battery, facts_.charging)) {
            battery_words_ = say(facts_.battery <= LowBattery::LAST ? "battery_last" : "battery_low", std::to_string(facts_.battery) + "%");
            battery_at_ = now;
            sound(Chime::Low);
        }
    }
    watch_heat();
    tell_device();
    if (console_.take_test_request() && !checkup_.running()) {
        LOG("test: asked on the page");
        checkup_.start(client_, console_, facts_);
        panel_.show_test();
    }
    if (console_.take_visit_request()) { // someone else is about to play
        LOG("visit: asked on the page");
        if (now - ready_at_ < JUST_ON_US)
            settings_.guide_seen = 0;
        else // not over the game of who is playing now
            settings_.guest = 1;
        settings_.tv = AVR_TV_CLEAN;
    }
    if (settings_ == saved_)
        return;
    if (settings_.language != saved_.language) {
        language_ = settings_.language.empty() ? java_.language() : settings_.language;
        card_text_.clear();
        hint_text_.clear();
        saved_.language = settings_.language;
        settings_at_ = now;
    }
    if (!settings_at_)
        settings_at_ = now;
    if (now - settings_at_ > 1000000) {
        settings_.save(settings_path_);
        saved_ = settings_;
        settings_at_ = 0;
    }
}

void App::vibrate(int hand, float strength, uint32_t ms)
{
    XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
    info.action = haptic_;
    info.subactionPath = hands_[hand];
    XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
    vibration.amplitude = strength;
    vibration.duration = static_cast<XrDuration>(ms) * 1000000;
    vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
    if (strength > 0)
        xrApplyHapticFeedback(session_, &info, reinterpret_cast<XrHapticBaseHeader *>(&vibration));
    else
        xrStopHapticFeedback(session_, &info);
}

void App::play_rumble()
{
    uint32_t rumble = rumble_.exchange(0);
    for (int hand = 0; rumble && hand < 2; hand++)
        vibrate(hand, static_cast<float>(rumble >> (hand ? 0 : 8) & 255) / 255.0f, 100); // 100 ms, as the protocol says
}

// The vibration and the sounds of the app itself, which the person can turn off.
void App::feel(int hands, float strength, uint32_t ms, uint32_t later_ms)
{
    for (int hand = 0; hand < 2 && settings_.feedback; hand++)
        if (hands >> hand & 1)
            feels_.push_back({local_us() + later_ms * 1000ull, hand, strength, ms});
}

void App::play_feel()
{
    uint64_t now = local_us();
    std::erase_if(feels_, [&](const Feel &one) {
        if (now < one.at)
            return false;
        vibrate(one.hand, one.strength, one.ms);
        return true;
    });
}

void App::sound(Chime::Sound which)
{
    if (settings_.feedback)
        speaker_.chime.play(which);
}

// ---- picture ----

// How far the head went from one place to the other, in the axes of the picture drawn from the first.
Step3 head_step(const float from[3], const float axes[4], const XrVector3f &to)
{
    XrVector3f way = rotate({-axes[0], -axes[1], -axes[2], axes[3]}, to - XrVector3f{from[0], from[1], from[2]});
    return {way.x, way.y, way.z};
}

// The screens this picture needs. The video has more points in the middle (avr_warp): one screen with all of them
// everywhere would be mostly waste, so one covers the whole picture and a finer one lies over its middle.
bool App::plan(const avr_frame &info)
{
    int width = info.width, height = info.height;
    const float *t = info.tangents[0], *o = info.tangents[1];
    inner_on_ = false;
    if (info.layout == AVR_STEREO && t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f && o[0] > 0.1f && o[1] > 0.1f) {
        float wide = t[0] + t[1], tall = t[2] + t[3], room = 1 - static_cast<float>(std::min<int>(info.center, 60)) / 100;
        float across = static_cast<float>(width) / 2 / wide, down = static_cast<float>(height) / tall;
        auto size = [](float points, float tangents) { return std::max(static_cast<int>(points * tangents), 64) & ~7; };
        bool light = hot_ || smooth_;
        float outer = light ? OUTER_LIGHT : OUTER, most = light ? INNER_LIGHT : INNER;
        width = size(std::min(across, outer), wide) * 2;
        height = size(std::min(down, outer), tall);
        float finer = std::min(across / room, most), finer_down = std::min(down / room, most);
        if (finer > std::min(across, outer) * 1.15f) {
            int inner_width = size(finer, wide * REACH) * 2, inner_height = size(finer_down, tall * REACH);
            if ((inner_.width != inner_width || inner_.height != inner_height) &&
                !inner_.create(session_, inner_width, inner_height))
                return false;
            for (int eye = 0; eye < 2; eye++) {
                const float *s = info.tangents[eye];
                inner_area_[eye] = {s[0] / (s[0] + s[1]) * (1 - REACH), s[2] / (s[2] + s[3]) * (1 - REACH), REACH, REACH};
            }
            inner_on_ = true;
        }
    }
    if (screen_.width == width && screen_.height == height)
        return true;
    if (!screen_.create(session_, width, height))
        return false;
    LOG("screens: %dx%d and %dx%d for a video of %ux%u", width, height, inner_on_ ? inner_.width : 0,
        inner_on_ ? inner_.height : 0, info.width, info.height);
    return true;
}

// The picture open in draw_, on all its screens.
bool App::paint_picture(float ahead)
{
    static constexpr Area WHOLE[2];
    return screen_.paint([&](GLuint target) {
               return draw_.video(target, screen_.width, screen_.height, WHOLE, false, ahead);
           }) &&
           (!inner_on_ || inner_.paint([&](GLuint target) {
               return draw_.video(target, inner_.width, inner_.height, inner_area_, true, ahead);
           }));
}

// Makes the pictures between the ones of the game. For tests, over the setting: setprop debug.othervisor.smooth
// 0 = off, 1 = on, -1 = backwards, to see which way the search of this device counts
bool App::smoothing()
{
    char value[PROP_VALUE_MAX] = "";
    smooth_ = __system_property_get("debug.othervisor.smooth", value) > 0 ? atoi(value) : hot_ ? 0 : settings_.smooth;
    return smooth_ && draw_.searches();
}

// A refresh with no picture for it: the last one, with what was moving a little farther along.
void App::fill_gap()
{
    uint16_t fps = client_.session().fps;
    if (!gaps_ || !has_picture_ || shown_.layout != AVR_STEREO || !fps || rate_ < fps * 1.4f)
        return;
    gap_ += static_cast<float>(fps) / rate_;
    if (gap_ <= 1.01f) { // longer than one picture: something was lost, and guessing on would tear it apart
        paint_picture(gap_ * static_cast<float>(smooth_));
        numbers_.extra();
    }
}

// What this headset shows, for the PS5 to leave the rest out.
void App::tell_view(const XrView eyes[2])
{
    const XrFovf &left = eyes[0].fov, &right = eyes[1].fov;
    auto side = [](float one, float other) { return std::tan(std::clamp(std::max(one, other) + ROOM, 0.5f, 1.3f)); };
    float view[4] = {side(-left.angleLeft, right.angleRight), side(left.angleRight, -right.angleLeft),
                     side(left.angleUp, right.angleUp), side(-left.angleDown, -right.angleDown)};
    uint64_t now = local_us();
    uint32_t session = client_.session_id();
    bool same = session == view_session_;
    for (int i = 0; i < 4; i++)
        same = same && std::fabs(view[i] - view_sent_[i]) < 0.004f;
    if (same && now - view_at_ < DEVICE_US)
        return;
    if (std::fabs(view[0] - view_sent_[0]) > 0.004f)
        LOG("view: %.3f %.3f %.3f %.3f with room for turns", view[0], view[1], view[2], view[3]);
    memcpy(view_sent_, view, sizeof(view));
    view_session_ = session;
    view_at_ = now;
    client_.send_view(view);
}

// Only when each picture stays the same number of refreshes: otherwise there is no step to keep.
void App::tell_pace()
{
    avr_session session = client_.session();
    uint64_t now = local_us();
    if (client_.link() != Link::Connected || session.source != AVR_FROM_GAME || !session.fps || !rate_ ||
        rate_ % session.fps || !has_picture_ || now - picture_at_ > 100000 || now - pace_at_ < PACE_US)
        return;
    pace_at_ = now;
    client_.send_pace(decoder_.later_us(1000000u / rate_));
}


void App::take_picture(XrTime display)
{
    uint64_t at = 0;
    if (!client_.to_ps5(to_local_us(display), at))
        at = 0;
    Picture picture = decoder_.next(at, 1000000u / (rate_ ? rate_ : 72));
    if (!picture.image) {
        fill_gap();
        return;
    }
    avr_frame &info = picture.info;
    if (info.layout == AVR_STEREO)
        info.position[1] -= lift_; // see fit()
    char on[PROP_VALUE_MAX] = "";
    uint64_t zero = 0;
    if (at && __system_property_get("debug.othervisor.trace", on) && *on == '1' && client_.to_ps5(0, zero)) {
        uint64_t now = local_us(), drawn = info.render_time - zero, shown = at - zero;
        LOG("stages %.1f %.1f %.1f %.1f", static_cast<double>(picture.arrived - drawn) / 1000,
            static_cast<double>(picture.decoded - picture.arrived) / 1000,
            static_cast<double>(now - picture.decoded) / 1000, static_cast<double>(shown - now) / 1000);
    }
    if (at && info.layout == AVR_STEREO) {
        Judder::Kind kind = judder_.add(at, info.render_time, client_.session().fps);
        if (kind != Judder::Fine)
            client_.stalled(kind == Judder::Game, judder_.wait_us);
        if (kind == Judder::Game)
            numbers_.slow();
        else if (kind == Judder::Late)
            numbers_.late();
    }
    bool search = smoothing() && info.layout == AVR_STEREO && !judder_.rough(at);
    if (!plan(info)) {
        has_picture_ = false;
        return;
    }
    AHardwareBuffer *buffer = nullptr;
    AImageCropRect crop{};
    if (AImage_getHardwareBuffer(picture.image, &buffer) != AMEDIA_OK)
        return;
    AImage_getCropRect(picture.image, &crop);
    int crop_width = crop.right > crop.left ? crop.right - crop.left : info.width;
    int crop_height = crop.bottom > crop.top ? crop.bottom - crop.top : info.height;
    if (!draw_.open(buffer, crop_width, crop_height, info) || !paint_picture(0))
        return;
    if (search) {
        const avr_frame &last = shown_;
        bool follows = has_picture_ && last.layout == AVR_STEREO && info.frame == last.frame + 1 &&
                       info.width == last.width && info.center == last.center &&
                       !memcmp(info.tangents, last.tangents, sizeof(last.tangents));
        // From the axes of this picture to the ones of the last, with everything at the distance of the middle.
        XrQuaternionf now_to = {info.orientation[0], info.orientation[1], info.orientation[2], info.orientation[3]};
        XrQuaternionf back = {-last.orientation[0], -last.orientation[1], -last.orientation[2], last.orientation[3]};
        XrVector3f x = rotate(back, rotate(now_to, {1, 0, 0})), y = rotate(back, rotate(now_to, {0, 1, 0}));
        XrVector3f z = rotate(back, rotate(now_to, {0, 0, 1}));
        Step3 went = head_step(last.position, last.orientation, {info.position[0], info.position[1], info.position[2]});
        float turn[9] = {x.x, x.y, x.z, y.x, y.y, y.z, z.x - went.right * closeness_, z.y - went.up * closeness_,
                         z.z - went.back * closeness_};
        Shift now_off = steady_ ? jitter_.of(info.drawn) : Shift{}, last_off = steady_ ? jitter_.of(last.drawn) : Shift{};
        const float shake[4] = {now_off.x, now_off.y, last_off.x, last_off.y};
        gaps_ = draw_.search(turn, shake, follows);
    } else {
        gaps_ = false;
    }
    gap_ = 0;
    if (info.layout == AVR_FLAT && (!has_picture_ || shown_.layout != AVR_FLAT))
        cinema_placed_ = false;
    numbers_.drew(info.drawn ? info.drawn : info.frame); // the PS5 screen has no count of its own
    shown_ = info;
    has_picture_ = had_picture_ = true;
    picture_at_ = local_us();
    shown_session_ = client_.session_id();
    measure_jitter();
    if (info.layout != AVR_STEREO) {
        black_ = false;
        follow_light();
    } else if (client_.plain_us() || waiting_.dust().on || info.frame % 8 == 0) { // seldom, while the game is playing
        int brightest = draw_.brightest();
        black_ = brightest >= 0 && brightest < BLACK;
    }

    if (!at)
        return;
    auto smooth = [](float &value, int64_t sample) {
        if (sample < 0 || sample > 500000)
            return;
        float now = static_cast<float>(sample);
        value = value > 0 ? value + (now - value) / 32 : now;
    };
    if (info.pose_time)
        smooth(latency_, static_cast<int64_t>(at - info.pose_time));
    smooth(video_latency_, static_cast<int64_t>(at - info.render_time));
    speaker_.follow(static_cast<uint32_t>(video_latency_));
    client_.report(static_cast<uint32_t>(video_latency_), decoder_.decode_us());
}

// With the picture still open: its colours, for the light around the PS5 screen.
void App::follow_light()
{
    uint64_t now = local_us(), passed = now - light_at_;
    if (!settings_.ambient || settings_.around == static_cast<int>(Around::Black) || passed < AMBIENT_US)
        return;
    light_at_ = now;
    if (draw_.brightest() < 0) // the answer comes one time later
        return;
    light_.follow(draw_.looked(), Draw::LOOK_WIDTH, Draw::LOOK_HEIGHT, std::min(static_cast<float>(passed) / 1e6f, 1.0f));
    light_fresh_ = true;
}

void App::paint_light()
{
    if (!light_fresh_ || !ambient_.chain || !pool_.chain)
        return;
    light_fresh_ = false;
    std::vector<uint32_t> pixels;
    lobby_ambient(pixels, light_);
    light_on_ = ambient_.paint([&](GLuint target) {
        draw_.panel(target, AMBIENT_WIDTH, AMBIENT_HEIGHT, pixels.data());
        return true;
    });
    lobby_pool(pixels, light_);
    light_on_ = pool_.paint([&](GLuint target) {
        draw_.panel(target, POOL_SIZE, POOL_SIZE, pixels.data());
        return true;
    }) && light_on_;
}

void App::paint_veil(float dark)
{
    if (dark == veiled_)
        return;
    std::vector<uint32_t> pixels(VEIL_SIZE * VEIL_SIZE, static_cast<uint32_t>(std::lround(dark * 255)) << 24);
    veil_.paint([&](GLuint target) {
        draw_.panel(target, VEIL_SIZE, VEIL_SIZE, pixels.data());
        return true;
    });
    veiled_ = dark;
}

// See jitter.hpp and parallax.hpp. To compare, with setprop:
//   debug.othervisor.steady    0 = the picture as the game made it; 2 = learns the jitter with the head moving too
//   debug.othervisor.parallax  0 = nothing follows where the head went; 1.5 = everything at 1.5 m; empty = measured
void App::measure_jitter()
{
    char value[PROP_VALUE_MAX] = "";
    int steady = __system_property_get("debug.othervisor.steady", value) > 0 ? atoi(value) : 1;
    steady_ = steady != 0;
    float meters = __system_property_get("debug.othervisor.parallax", value) > 0 ? strtof(value, nullptr) : -1;
    closeness_ = meters < 0 ? depth_.closeness() : meters > 0 ? 1 / meters : 0;
    std::swap(patch_, patch_before_);
    if (!draw_.patch(patch_.pixels, patch_.info)) {
        patch_.info = {};
        return;
    }
    const avr_frame &now = patch_.info, &before = patch_before_.info;
    if (now.drawn < before.drawn) { // another game
        jitter_ = {};
        depth_ = {};
    }
    if (now.drawn != before.drawn + 1 || !before.drawn || now.width != before.width ||
        now.center != before.center || memcmp(now.tangents, before.tangents, sizeof(now.tangents)) != 0)
        return;
    if (local_us() - lifted_at_ < LIFTED_US)
        return; // the game moves for the height the person is choosing, and the head does not
    // Where the head's turn alone would have taken what was straight ahead.
    const float *p = before.orientation, *q = now.orientation;
    XrVector3f ahead = rotate({-q[0], -q[1], -q[2], q[3]}, rotate({p[0], p[1], p[2], p[3]}, {0, 0, -1}));
    if (ahead.z > -0.5f)
        return;
    Shift turn{ahead.x / -ahead.z, ahead.y / -ahead.z}, moved;
    float finer = 1 - static_cast<float>(now.center) / 100; // the middle of the video has more points
    float across = (now.tangents[0][0] + now.tangents[0][1]) * finer * 2 / static_cast<float>(now.width);
    float down = (now.tangents[0][2] + now.tangents[0][3]) * finer / static_cast<float>(now.height);
    bool had = jitter_.found();
    if (find_shift(patch_before_.pixels.data(), patch_.pixels.data(), Draw::PATCH,
                   {turn.x / across, -turn.y / down}, moved)) {
        Shift left{moved.x * across - turn.x, -moved.y * down - turn.y};
        Step3 head = head_step(before.position, before.orientation, {now.position[0], now.position[1], now.position[2]});
        depth_.add(head, left);
        // Learned with the head moving, the cycle took in the movement itself, and gave it back as wobble.
        bool still = std::hypot(turn.x, turn.y) < 0.0012f && std::hypot(head.right, head.up, head.back) < 0.0006f;
        Shift slid = seen_from({}, head, depth_.closeness());
        if (still || steady == 2)
            jitter_.add(now.drawn, steady == 2 ? left : Shift{left.x - slid.x, left.y - slid.y});
    }
    if (had != jitter_.found())
        LOG("jitter of the game: %s (%.2f known)", had ? "gone" : "found", jitter_.known());
}

// One line per refresh, to measure judder: setprop debug.othervisor.trace 1, read by tools/measure/pose_trace.py.
void App::trace(XrTime display)
{
    char on[PROP_VALUE_MAX] = "";
    uint64_t at = 0;
    avr_pose head;
    if (!__system_property_get("debug.othervisor.trace", on) || *on != '1' || !has_picture_ ||
        shown_.layout != AVR_STEREO || !client_.to_ps5(to_local_us(display), at) || !locate(view_, display, head))
        return;
    const float *p = shown_.position, *q = shown_.orientation, *hp = head.position, *hq = head.orientation;
    LOG("trace %llu %u %llu %llu %d %.6f %.6f %.6f %.7f %.7f %.7f %.7f %.6f %.6f %.6f %.7f %.7f %.7f %.7f",
        static_cast<unsigned long long>(at), shown_.frame, static_cast<unsigned long long>(shown_.pose_time),
        static_cast<unsigned long long>(shown_.render_time), shown_.residual_us, p[0], p[1], p[2], q[0], q[1], q[2],
        q[3], hp[0], hp[1], hp[2], hq[0], hq[1], hq[2], hq[3]);
    static uint32_t last;
    if (shown_.drawn != last && shown_.drawn % (Jitter::CYCLE * 8) < Jitter::CYCLE) {
        Shift off = jitter_.of(shown_.drawn);
        LOG("jitter %u %+.4f,%+.4f degrees, known %.2f, middle at %.2f m", shown_.drawn % Jitter::CYCLE,
            off.x * 57.2958f, off.y * 57.2958f, jitter_.known(), 1 / std::max(depth_.closeness(), 0.01f));
    }
    last = shown_.drawn;
}

XrPosef App::front(XrTime time, float distance)
{
    avr_pose head;
    XrPosef pose = {{0, 0, 0, 1}, {0, 1.5f, 0}};
    locate(view_, time, head, &pose);
    pose.orientation = heading(pose.orientation);
    XrVector3f ahead = rotate(pose.orientation, {0, 0, -distance});
    pose.position.x += ahead.x;
    pose.position.z += ahead.z;
    return pose;
}

// ---- waiting ----

// The dust of light over the game's picture, for where the eyes are now. False = there is nothing to show.
bool App::paint_dust(XrTime display, const XrView seen[2], XrCompositionLayerProjectionView views[2])
{
    if (!dust_placed_)
        dust_pose_ = front(display, 0);
    dust_placed_ = true;
    avr_pose unused;
    XrPosef head = IDENTITY;
    if (!locate(view_, display, unused, &head))
        return false;
    DustEye eyes[2];
    float wide = 0, tall = 0;
    const XrQuaternionf &place = dust_pose_.orientation, back = {-place.x, -place.y, -place.z, place.w};
    auto put = [](float out[3], const XrVector3f &v) { out[0] = v.x, out[1] = v.y, out[2] = v.z; };
    for (int eye = 0; eye < 2; eye++) {
        const XrPosef &pose = seen[eye].pose;
        const XrQuaternionf &a = head.orientation, &b = pose.orientation;
        views[eye] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        views[eye].fov = seen[eye].fov;
        views[eye].pose.position = head.position + rotate(a, pose.position);
        views[eye].pose.orientation = {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                                       a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
        const XrQuaternionf &q = views[eye].pose.orientation, to = {-q.x, -q.y, -q.z, q.w};
        put(eyes[eye].at, rotate(back, views[eye].pose.position - dust_pose_.position));
        for (int axis = 0; axis < 3; axis++)
            put(eyes[eye].turn + axis * 3, rotate(to, rotate(place, {axis == 0 ? 1.0f : 0, axis == 1 ? 1.0f : 0, axis == 2 ? 1.0f : 0})));
        const float sides[4] = {std::tan(seen[eye].fov.angleLeft), std::tan(seen[eye].fov.angleRight),
                                std::tan(seen[eye].fov.angleDown), std::tan(seen[eye].fov.angleUp)};
        memcpy(eyes[eye].sides, sides, sizeof(sides));
        wide = std::max(wide, sides[1] - sides[0]), tall = std::max(tall, sides[3] - sides[2]);
    }
    float points = hot_ ? OUTER_LIGHT : OUTER;
    int width = (static_cast<int>(points * wide) & ~7) * 2, height = static_cast<int>(points * tall) & ~7;
    if (width < 16 || height < 8 || ((dust_screen_.width != width || dust_screen_.height != height) &&
                                     !dust_screen_.create(session_, width, height)))
        return false;
    DustHand hands[2];
    int count = 0;
    float passed = std::clamp(static_cast<float>(display - dust_at_) / 1e9f, 0.001f, 0.1f);
    dust_at_ = display;
    for (int hand = 0; hand < 2; hand++) {
        XrVector3f way = rotate(aim_pose_[hand].orientation, {0, 0, -1}), went = way - aimed_[hand];
        aimed_[hand] = way;
        float speed = aims_[hand] && !panel_open_ ? std::min(std::sqrt(dot(went, went)) / passed / 1.5f, 1.0f) : 0; // rad/s
        push_[hand] += (speed - push_[hand]) * std::min(passed / (speed > push_[hand] ? 0.15f : 0.9f), 1.0f);
        if (push_[hand] < 0.01f)
            continue; // held still, it only points
        put(hands[count].from, rotate(back, aim_pose_[hand].position - dust_pose_.position));
        put(hands[count].to, rotate(back, way));
        hands[count++].push = push_[hand];
    }
    for (int eye = 0; eye < 2; eye++)
        views[eye].subImage = {dust_screen_.chain, {{eye * width / 2, 0}, {width / 2, height}}, 0};
    return dust_screen_.paint([&](GLuint target) {
        return dust_.draw(target, width, height, waiting_.dust(), eyes, hands, count, hot_ ? 0.6f : 1.0f);
    });
}

// The language of the headset; without it, another variant of the same one; without any, English.
const char *App::text(const std::string &key)
{
    const char *near = nullptr, *english = "";
    for (const auto &entry : TEXTS) {
        if (key != entry.key)
            continue;
        std::string code = entry.language;
        if (code == language_)
            return entry.text;
        if (!near && code.substr(0, 2) == language_.substr(0, 2))
            near = entry.text;
        if (code == "en")
            english = entry.text;
    }
    return near ? near : english;
}

// The surroundings chosen, made by another thread and sent to the GPU a few rows per frame. The previous
// ones stay until the new ones are whole.
void App::paint_sky()
{
    if (!sky_.chain)
        return;
    if (!sky_pixels_.empty()) {
        int rows = std::min(SKY_ROWS, sky_.height - sky_row_);
        draw_.panel(sky_.images[sky_image_].image, sky_.width, rows,
                    sky_pixels_.data() + static_cast<size_t>(sky_row_) * static_cast<size_t>(sky_.width), sky_row_);
        sky_row_ += rows;
        if (sky_row_ < sky_.height)
            return;
        sky_pixels_ = {};
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (XR(xrReleaseSwapchainImage(sky_.chain, &release)))
            sky_shown_ = sky_making_, sky_at_ = local_us();
        return;
    }
    if (sky_work_.valid()) {
        if (sky_work_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        auto pixels = sky_work_.get();
        if (!XR(xrAcquireSwapchainImage(sky_.chain, &acquire, &sky_image_)) ||
            !XR(xrWaitSwapchainImage(sky_.chain, &wait))) {
            sky_.destroy(); // goes on without surroundings
            return;
        }
        sky_pixels_ = std::move(pixels);
        sky_row_ = 0;
        return;
    }
    if (settings_.around == sky_shown_ || settings_.around == static_cast<int>(Around::Black))
        return;
    sky_making_ = settings_.around;
    sky_work_ = std::async(std::launch::async, [around = static_cast<Around>(sky_making_), width = sky_.width,
                                                height = sky_.height] {
        setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 10); // never takes the place of the video
        return lobby_sky(around, width, height);
    });
}

void App::paint_frame()
{
    if (!settings_.frame || settings_.frame == frame_painted_)
        return;
    std::vector<uint32_t> pixels;
    lobby_frame(pixels, settings_.frame);
    frame_.paint([&](GLuint target) {
        draw_.panel(target, FRAME_WIDTH, FRAME_HEIGHT, pixels.data());
        return true;
    });
    frame_painted_ = settings_.frame;
}

// 0 = off, 1 = normal, 2 = strong. For tests, over the setting: setprop debug.othervisor.sharp N
int App::sharpness()
{
    char value[PROP_VALUE_MAX] = "";
    return !sharpen_ ? 0 : __system_property_get("debug.othervisor.sharp", value) > 0 ? atoi(value) : settings_.sharp;
}

void App::show_lobby(XrTime display)
{
    Link link = client_.link();
    if (link != Link::Connected)
        had_picture_ = false;
    Mood mood = link == Link::Refused ? Mood::Asking
                : link == Link::Connected ? Mood::Connected : Mood::Searching;
    uint64_t now = local_us(), searching = searching_since_ ? now - searching_since_ : 0;
    std::string key = "searching";
    if (!network_)
        key = "error";
    else if (link == Link::Refused)
        key = "allow";
    else if (link == Link::Connected)
        key = had_picture_ ? "stalled" : "connected";
    else if (facts_at_ && !facts_.wifi)
        key = "no_wifi";
    else if (searching > SLOW_US)
        key = "slow";
    else if (lost_at_)
        key = client_.said_bye() && now - lost_at_ < SWAP_US ? "switching" : "lost";
    if (key != card_text_) {
        std::string device = text("device");
        size_t at = device.find("{name}");
        if (at != std::string::npos)
            device.replace(at, 6, model_);
        std::string address;
        if (uint32_t ip = link == Link::Refused ? client_.refused_by() : client_.ps5())
            address = "http://" + dotted(ip) + ":9780";
        auto pixels = java_.text({{text(key), 404, 66, 700, 0xFF000000 | COLOR_TEXT},
                                  {text(key + "_1"), 482, 36, 450, 0xFF000000 | COLOR_SOFT},
                                  {say(key + "_2", address), 534, 36, 450, 0xFF000000 | COLOR_SOFT},
                                  {device, 648, 27, 450, 0xFF000000 | COLOR_SOFT}},
                                 CARD_WIDTH, CARD_HEIGHT);
        lobby_card(pixels, mood);
        if (card_.paint([&](GLuint target) {
                draw_.panel(target, CARD_WIDTH, CARD_HEIGHT, pixels.data());
                return true;
            }))
            card_text_ = key;
    }
    if (!card_placed_) {
        card_pose_ = front(display, 1.7f);
        card_placed_ = true;
        lobby_at_ = local_us();
    }
    lobby_wire(wire_pixels_, static_cast<float>(local_us() - lobby_at_) / 1e6f, mood);
    wire_.paint([&](GLuint target) {
        draw_.panel(target, WIRE_WIDTH, WIRE_HEIGHT, wire_pixels_.data());
        return true;
    });
}

void App::frame()
{
    XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
    XrFrameState state{XR_TYPE_FRAME_STATE};
    XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
    if (!XR(xrWaitFrame(session_, &wait, &state)) || !XR(xrBeginFrame(session_, &begin)))
        return;
    XrTime display = state.predictedDisplayTime;
    recenter(display);

    XrView eyes[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    XrViewLocateInfo where{XR_TYPE_VIEW_LOCATE_INFO};
    where.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    where.displayTime = display;
    where.space = view_;
    XrViewState eyes_state{XR_TYPE_VIEW_STATE};
    uint32_t count = 0;
    if (XR_SUCCEEDED(xrLocateViews(session_, &where, &eyes_state, 2, &count, eyes)) && count == 2 &&
        eyes_state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)
    {
        eye_distance_ = std::fabs(eyes[1].pose.position.x - eyes[0].pose.position.x);
        tell_view(eyes);
    }

    pick_rate();
    watch();
    lift(display);
    read_input(display);
    if (panel_open_ && state.shouldRender)
        draw_panel(display);
    play_feel();
    send_hub();
    // While the game and the PS5 screen trade places, the last picture stays.
    if (client_.link() != Link::Connected && local_us() - lost_at_ > SWAP_US)
        has_picture_ = false;
    if (state.shouldRender) {
        // To measure if choosing the picture later gains anything: setprop debug.othervisor.late MS
        char late[PROP_VALUE_MAX] = "";
        if (__system_property_get("debug.othervisor.late", late) > 0)
            usleep(static_cast<useconds_t>(std::clamp(atoi(late), 0, 8)) * 1000);
        take_picture(display);
        tell_pace();
    }
    // A game that loads may stop for some seconds: its last picture stays, and a line says why.
    uint64_t frozen = waiting() ? local_us() - picture_at_ : 0;
    bool alive = has_picture_ && local_us() - picture_at_ < (frozen ? HOLD_US : SWAP_US);
    if (has_picture_ && client_.link() != Link::Connected && !client_.said_bye())
        alive = true; // the connection dropped: the picture waits for it as long as it is kept, and a line says so
    if (alive)
        card_placed_ = false;
    else if (state.shouldRender)
        show_lobby(display);

    // The dark closes over what is going away, and opens on what came. Only a moment, and never before there is something
    // to show: the PS5 and the game do not wait for it.
    bool gone = client_.link() != Link::Connected && (client_.said_bye() || local_us() - lost_at_ > DROPPED_US);
    bool leaving = has_picture_ && (!alive || gone || (client_.link() == Link::Connected && client_.session_id() != shown_session_));
    float dark = curtain_.step(local_us(), !has_picture_ ? Curtain::Place::Lobby : shown_.layout == AVR_STEREO ? Curtain::Place::Game :
                               Curtain::Place::Screen, leaving);

    draw_numbers();
    if (alive && !settings_.guide_seen && !panel_open_) {
        open_panel(true);
        panel_.show_guide();
    }
    bool in_game = has_picture_ && shown_.layout == AVR_STEREO;
    if (state.shouldRender && !in_game)
        paint_sky();

    trace(display);
    // The last picture stays on the screen, with its own pose: the system corrects the rest.
    XrCompositionLayerProjection world{XR_TYPE_COMPOSITION_LAYER_PROJECTION}, middle{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerProjectionView views[2], middles[2];
    XrCompositionLayerProjection dust_layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerProjectionView dust_views[2];
    XrCompositionLayerSettingsFB settings{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
    int sharp = sharpness();
    settings.layerFlags = sharp > 1 ? XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB
                                    : XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB;
    XrCompositionLayerQuad border{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerCylinderKHR round_border{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerQuad cinema{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerCylinderKHR round{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerQuad panel{XR_TYPE_COMPOSITION_LAYER_QUAD}, beam{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad hint{XR_TYPE_COMPOSITION_LAYER_QUAD}, numbers{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad ambient{XR_TYPE_COMPOSITION_LAYER_QUAD}, pool{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerCylinderKHR round_ambient{XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
    XrCompositionLayerQuad veil{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerColorScaleBiasKHR mood{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR};
    XrCompositionLayerEquirect2KHR sky{XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR};
    XrCompositionLayerQuad card{XR_TYPE_COMPOSITION_LAYER_QUAD};
    XrCompositionLayerQuad wire{XR_TYPE_COMPOSITION_LAYER_QUAD};
    std::vector<const XrCompositionLayerBaseHeader *> layers;
    if (state.shouldRender && sky_.chain && sky_shown_ >= 0 && settings_.around != static_cast<int>(Around::Black) &&
        !in_game) {
        sky.space = room_;
        sky.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        sky.subImage.swapchain = sky_.chain;
        sky.subImage.imageRect = {{0, 0}, {sky_.width, sky_.height}};
        sky.pose.orientation = has_picture_ ? cinema_.orientation : card_pose_.orientation;
        sky.centralHorizontalAngle = 6.2831853f;
        sky.upperVerticalAngle = 1.5707963f;
        sky.lowerVerticalAngle = -1.5707963f;
        if (tints_) { // cold and dim while alone, and it warms up when the PS5 answers
            float wanted = has_picture_ || client_.link() == Link::Connected ? 1.0f : client_.link() == Link::Refused ? 0.5f : 0.0f;
            warmth_ += (wanted - warmth_) * 0.012f;
            float risen = std::min(static_cast<float>(local_us() - sky_at_) / 1.2e6f, 1.0f); // new ones come out of the dark
            mood.colorScale = {std::lerp(0.42f, 1.0f, warmth_) * risen, std::lerp(0.60f, 1.0f, warmth_) * risen,
                               std::lerp(0.78f, 1.0f, warmth_) * risen, 1};
            sky.next = &mood;
        }
        layers.push_back(as_layer(sky));
    }
    if (state.shouldRender && has_picture_ && shown_.layout == AVR_STEREO) {
        XrPosef head;
        memcpy(&head.orientation, shown_.orientation, 16);
        memcpy(&head.position, shown_.position, 12);
        Step3 went;
        avr_pose here;
        if (closeness_ > 0 && locate(view_, display, here)) {
            XrVector3f at = {here.position[0], here.position[1], here.position[2]};
            went = head_step(shown_.position, shown_.orientation, at);
            float far = std::hypot(went.right, went.up, went.back);
            if (far < 0.25f) // farther than that the person was moved, not the head
                head.position = at;
            else
                went = {};
        }
        for (int eye = 0; eye < 2; eye++) {
            static const float PSVR2[2][4] = {{1.842f, 0.947f, 1.329f, 1.329f},
                                              {0.947f, 1.842f, 1.329f, 1.329f}};
            const float *t = shown_.tangents[eye];
            if (!(t[0] > 0.1f && t[1] > 0.1f && t[2] > 0.1f && t[3] > 0.1f))
                t = PSVR2[eye];
            XrVector3f side = rotate(head.orientation, {(eye ? 0.5f : -0.5f) * eye_distance_, 0, 0});
            int half = screen_.width / 2;
            views[eye] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
            views[eye].pose.orientation = head.orientation;
            views[eye].pose.position = {head.position.x + side.x, head.position.y + side.y,
                                        head.position.z + side.z};
            Shift off = steady_ ? jitter_.of(shown_.drawn) : Shift{};
            Shift low = seen_from({-t[0] - off.x, -t[3] - off.y}, went, closeness_);
            Shift high = seen_from({t[1] - off.x, t[2] - off.y}, went, closeness_);
            views[eye].fov = {std::atan(low.x), std::atan(high.x), std::atan(high.y), std::atan(low.y)};
            views[eye].subImage.swapchain = screen_.chain;
            views[eye].subImage.imageRect = {{eye * half, 0}, {half, screen_.height}};
            if (!inner_on_)
                continue;
            const Area &area = inner_area_[eye];
            float wide = t[0] + t[1], tall = t[2] + t[3], left = area.left * wide - t[0], top = t[2] - area.top * tall;
            low = seen_from({left - off.x, top - area.height * tall - off.y}, went, closeness_);
            high = seen_from({left + area.width * wide - off.x, top - off.y}, went, closeness_);
            middles[eye] = views[eye];
            middles[eye].fov = {std::atan(low.x), std::atan(high.x), std::atan(high.y), std::atan(low.y)};
            middles[eye].subImage.swapchain = inner_.chain;
            middles[eye].subImage.imageRect = {{eye * inner_.width / 2, 0}, {inner_.width / 2, inner_.height}};
        }
        world.space = room_;
        world.next = sharp > 0 ? &settings : nullptr;
        world.viewCount = 2;
        world.views = views;
        layers.push_back(as_layer(world));
        if (inner_on_) {
            middle = world;
            middle.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            middle.views = middles;
            layers.push_back(as_layer(middle));
        }
    } else if (state.shouldRender && has_picture_) {
        if (!cinema_placed_) {
            cinema_ = front(display, 0); // where the person is; the panel says how far the screen goes
            cinema_placed_ = true;
        }
        XrVector3f back = rotate(cinema_.orientation, {0, 0, 1});
        XrPosef at = cinema_;
        at.position = cinema_.position - back * settings_.distance;
        float shape = static_cast<float>(shown_.width) / static_cast<float>(shown_.height);
        XrSwapchainSubImage image{screen_.chain, {{0, 0}, {screen_.width, screen_.height}}, 0};
        paint_frame();
        float past = 2 * FRAME_PAST[settings_.frame] * settings_.width;
        float frame_wide = settings_.width + past, frame_tall = settings_.width / shape + past;
        cinema.next = round.next = sharp > 0 ? &settings : nullptr;
        border.space = round_border.space = room_;
        border.eyeVisibility = round_border.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        border.layerFlags = round_border.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                                                      XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
        border.subImage = round_border.subImage = {frame_.chain, {{0, 0}, {FRAME_WIDTH, FRAME_HEIGHT}}, 0};
        bool framed = settings_.frame && frame_.chain;
        paint_light();
        bool lit = settings_.ambient && light_on_ && settings_.around != static_cast<int>(Around::Black);
        float light_wide = settings_.width * (1 + 2 * AMBIENT_PAST), light_tall = settings_.width * (1 / shape + 2 * AMBIENT_PAST);
        if (lit) { // on the floor, from under the screen towards the person
            float deep = settings_.width * 0.8f;
            pool.space = room_;
            pool.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            pool.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            pool.subImage = {pool_.chain, {{0, 0}, {POOL_SIZE, POOL_SIZE}}, 0};
            pool.pose = {tilted(cinema_.orientation, -1.5707963f), at.position + back * (deep / 2)};
            pool.pose.position.y = 0.002f;
            pool.size = {settings_.width * 1.5f, deep};
            layers.push_back(as_layer(pool));
        }
        ambient.space = round_ambient.space = room_;
        ambient.eyeVisibility = round_ambient.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        ambient.layerFlags = round_ambient.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        ambient.subImage = round_ambient.subImage = {ambient_.chain, {{0, 0}, {AMBIENT_WIDTH, AMBIENT_HEIGHT}}, 0};
        if (curves_ && settings_.curve > 0.02f) {
            // Full curve = every point of the screen at the same distance.
            float radius = std::max(settings_.distance / settings_.curve, settings_.width / 5);
            round.space = room_;
            round.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            round.subImage = image;
            round.pose = at;
            round.pose.position = at.position + back * radius;
            round.radius = radius;
            round.centralAngle = settings_.width / radius;
            round.aspectRatio = shape;
            round_border.pose = round.pose;
            round_border.radius = radius;
            round_border.centralAngle = std::min(frame_wide / radius, 6.28f);
            round_border.aspectRatio = frame_wide / frame_tall;
            round_ambient.pose = round.pose;
            round_ambient.radius = radius;
            round_ambient.centralAngle = std::min(light_wide / radius, 6.28f);
            round_ambient.aspectRatio = light_wide / light_tall;
            if (lit)
                layers.push_back(as_layer(round_ambient));
            if (framed) // behind the screen: the first one drawn is the farthest
                layers.push_back(as_layer(round_border));
            layers.push_back(as_layer(round));
        } else {
            cinema.space = room_;
            cinema.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            cinema.subImage = image;
            cinema.pose = at;
            cinema.size = {settings_.width, settings_.width / shape};
            border.pose = ambient.pose = at;
            border.size = {frame_wide, frame_tall};
            ambient.size = {light_wide, light_tall};
            if (lit)
                layers.push_back(as_layer(ambient));
            if (framed)
                layers.push_back(as_layer(border));
            layers.push_back(as_layer(cinema));
        }
        if (!hint_at_)
            hint_at_ = local_us();
    }
    if (state.shouldRender && dark > 0.004f && veil_.chain) {
        paint_veil(dark);
        veil.space = view_;
        veil.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        veil.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        veil.subImage = {veil_.chain, {{0, 0}, {VEIL_SIZE, VEIL_SIZE}}, 0};
        veil.pose = IDENTITY;
        veil.pose.position.z = -0.8f;
        veil.size = {4, 4};
        layers.push_back(as_layer(veil));
    }
    if (state.shouldRender && !alive && !panel_open_ && !card_text_.empty()) {
        constexpr float METERS = 1.28f / CARD_WIDTH;
        // Comes gently closer instead of popping up.
        float age = std::min(static_cast<float>(local_us() - lobby_at_) / 0.7e6f, 1.0f);
        float far = 0.12f * std::pow(1 - age, 4.0f);
        XrVector3f back = rotate(card_pose_.orientation, {0, 0, -far});
        card.space = wire.space = room_;
        card.eyeVisibility = wire.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        card.layerFlags = wire.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                                            XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
        card.pose = card_pose_;
        card.pose.position.x += back.x;
        card.pose.position.z += back.z;
        card.subImage.swapchain = card_.chain;
        card.subImage.imageRect = {{0, 0}, {CARD_WIDTH, CARD_HEIGHT}};
        card.size = {CARD_WIDTH * METERS, CARD_HEIGHT * METERS};
        layers.push_back(as_layer(card));
        XrVector3f place = rotate(card_pose_.orientation, {0, (CARD_HEIGHT / 2.0f - WIRE_Y) * METERS, 0.004f});
        wire.pose = card.pose;
        wire.pose.position.x += place.x;
        wire.pose.position.y += place.y;
        wire.pose.position.z += place.z;
        wire.subImage.swapchain = wire_.chain;
        wire.subImage.imageRect = {{0, 0}, {WIRE_WIDTH, WIRE_HEIGHT}};
        wire.size = {WIRE_WIDTH * METERS, WIRE_HEIGHT * METERS};
        layers.push_back(as_layer(wire));
    }
    uint64_t now = local_us();
    XrCompositionLayerSettingsFB smooth{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB};
    smooth.layerFlags = XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB; // small text
    uint64_t plain = in_game && alive ? client_.plain_us() : 0;
    // While there is nothing to see, light in place of the black. It ends by itself when the game has a picture.
    const Dust &dust = waiting_.step({now, in_game && alive, black_, frozen, shown_.drawn}, dusty_ && settings_.loading);
    speaker_.opening.want = settings_.loading == 2 ? waiting_.sound() : Waiting::Sound::None;
    if (int shows = !dust.on ? 0 : dust.calm ? 1 : 2; shows != dust_told_) {
        LOG("loading: %s", !shows ? "over" : shows == 1 ? "calm dust" : "opening");
        dust_told_ = shows;
    }
    if (!dust.on)
        dust_placed_ = false;
    if (dust.on && state.shouldRender && paint_dust(display, eyes, dust_views)) {
        if (dust.cover >= 1)
            layers.clear(); // the game is all behind it
        dust_layer.space = room_;
        dust_layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        dust_layer.viewCount = 2;
        dust_layer.views = dust_views;
        layers.push_back(as_layer(dust_layer));
    }
    bool loading = dust.on ? waiting_.notice() : (plain > PLAIN_US && black_) || (frozen > FROZEN_US && alive);
    if (loading != loading_) {
        if (!loading && alive && now - loading_at_ > WAITED_US) { // the hands know that the wait is over
            feel(3, 0.18f, 50);
            feel(3, 0.30f, 70, 110);
        }
        loading_ = loading;
        loading_at_ = now;
    }
    uint64_t dropped = has_picture_ && client_.link() != Link::Connected && !client_.said_bye() ? now - lost_at_ : 0;
    Word word = battery_at_ && now - battery_at_ < BATTERY_US ? Word::Battery
                : dropped > DROPPED_US && alive               ? Word::Dropped
                : loading && alive                            ? Word::Loading
                : hint_at_ > 1 && now - hint_at_ < HINT_US && alive ? Word::Hint : Word::None;
    if (word != word_) {
        word_ = word;
        word_at_ = now;
        hint_placed_ = false;
    }
    if (state.shouldRender && word != Word::None && !panel_open_) {
        uint64_t waited = now - (dust.on && waiting_.began() ? waiting_.began() : loading_at_);
        if (word == Word::Battery) {
            show_hint(battery_words_, false);
        } else if (word == Word::Dropped) {
            show_hint(text("reconnecting"), false);
        } else if (word == Word::Hint) {
            show_hint(text("hint"), true);
        } else if (frozen > FROZEN_LONG_US || plain > PLAIN_LONG_US) {
            show_hint(text(frozen > FROZEN_LONG_US ? "frozen" : "loading_long"), true);
        } else if (waited > LONG_US) {
            char passed[16];
            snprintf(passed, sizeof(passed), "%d:%02d", static_cast<int>(waited / 60000000), static_cast<int>(waited / 1000000 % 60));
            show_hint(say("loading_count", passed), false);
        } else {
            show_hint(text(dust.on ? "loading_short" : "loading"), !dust.on);
        }
        if (!hint_placed_)
            hint_pose_ = front(display, 1.4f);
        if (!hint_placed_ && dust.on && dust_placed_) { // under the dust, wherever the head is by now
            hint_pose_ = dust_pose_;
            hint_pose_.position = dust_pose_.position + rotate(dust_pose_.orientation, {0, 0, -1.4f});
        }
        hint_placed_ = true;
        const XrPosef &head = hint_pose_;
        hint.space = room_;
        hint.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        hint.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        hint.next = sharpen_ ? &smooth : nullptr;
        hint.subImage = {hint_.chain, {{0, 0}, {HINT_WIDTH, HINT_HEIGHT}}, 0};
        hint.pose = head;
        hint.pose.position.y -= dust.on ? 0.52f : 0.42f;
        hint.pose.orientation = tilted(head.orientation, -0.28f);
        // Grows in and shrinks out.
        uint64_t until = word == Word::Hint ? hint_at_ + HINT_US : word == Word::Battery ? battery_at_ + BATTERY_US : now + 1000000;
        float age = static_cast<float>(now - word_at_) / 1e6f, left = static_cast<float>(until - now) / 1e6f;
        float size = std::clamp(std::min(age, left) / 0.18f, 0.01f, 1.0f);
        hint.size = {HINT_WIDTH * PANEL_POINT * size, HINT_HEIGHT * PANEL_POINT * size};
        layers.push_back(as_layer(hint));
    }
    if (state.shouldRender && settings_.numbers && numbers_tall_ && alive && !panel_open_) {
        float wide = NUMBERS_WIDTH * NUMBERS_POINT, tall = static_cast<float>(numbers_tall_) * NUMBERS_POINT;
        numbers.space = view_; // goes with the head
        numbers.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        numbers.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        numbers.next = sharpen_ ? &smooth : nullptr;
        numbers.subImage = {numbers_screen_.chain, {{0, 0}, {NUMBERS_WIDTH, numbers_tall_}}, 0};
        numbers.pose = IDENTITY;
        numbers.pose.position = {settings_.corner == 4 ? 0 : (NUMBERS_SIDE - wide / 2) * (settings_.corner & 1 ? 1.0f : -1.0f),
                                 (NUMBERS_UP - tall / 2) * (settings_.corner >= 2 ? -1.0f : 1.0f), -NUMBERS_FAR};
        numbers.size = {wide, tall};
        layers.push_back(as_layer(numbers));
    }
    if (state.shouldRender && panel_open_ && panel_at_) {
        float age = std::min(static_cast<float>(now - panel_at_) / 0.22e6f, 1.0f);
        float size = 1 - 0.08f * std::pow(1 - age, 3.0f);
        panel.space = beam.space = room_;
        panel.eyeVisibility = beam.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        panel.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        beam.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                          XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
        panel.next = sharpen_ ? &smooth : nullptr;
        panel.subImage = {panel_screen_.chain, {{0, 0}, {Panel::WIDTH, Panel::HEIGHT}}, 0};
        panel.pose = panel_pose_;
        panel.size = {Panel::WIDTH * PANEL_POINT * size, Panel::HEIGHT * PANEL_POINT * size};
        layers.push_back(as_layer(panel));
        if (ray_) { // a thin strip along the ray, facing the eyes
            XrVector3f along = ray_to_ - ray_from_, middle = (ray_from_ + ray_to_) * 0.5f;
            float length = std::sqrt(dot(along, along));
            XrPosef head = IDENTITY;
            avr_pose unused;
            locate(view_, display, unused, &head);
            XrVector3f y = unit(along), x = unit(cross(y, head.position - middle)), z = cross(x, y);
            beam.subImage = {beam_.chain, {{0, 0}, {BEAM_WIDTH, BEAM_HEIGHT}}, 0};
            beam.pose = {from_axes(x, y, z), middle};
            beam.size = {0.004f, length};
            layers.push_back(as_layer(beam));
        }
    }
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO};
    end.displayTime = display;
    end.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    end.layerCount = static_cast<uint32_t>(layers.size());
    end.layers = layers.data();
    XR(xrEndFrame(session_, &end));
}

void App::run()
{
    java_.start(app_);
    char model[PROP_VALUE_MAX] = "Headset";
    __system_property_get("ro.product.model", model);
    model_ = model;
    settings_path_ = std::string(app_->activity->internalDataPath) + "/settings.txt";
    settings_.load(settings_path_);
    saved_ = settings_;
    language_ = settings_.language.empty() ? java_.language() : settings_.language;
    if (create()) {
        client_.on_sound = [this](const avr_sound &sound) {
            speaker_.ring.write(sound.samples, sound.sequence);
        };
        client_.on_rumble = [this](const uint8_t *strength) {
            rumble_ = 0x10000u | static_cast<uint32_t>(strength[0]) << 8 | strength[1];
        };
        client_.remember(settings_.ps5);
        console_.set_address(settings_.ps5);
        network_ = client_.start(device_id(app_->activity->internalDataPath), model, rates_, true);
        if (!network_)
            LOG("network: port %d is taken", AVR_PORT_HEADSET);
        console_.start(&awake_);
        const char *shared = app_->activity->externalDataPath;
        decoder_.start(client_, shared ? shared : "");
        speaker_.start();
        heat_.start();
    } else {
        LOG("no OpenXR on this device");
        quit_ = true;
    }
    bool finishing = false;
    while (!app_->destroyRequested) {
        android_poll_source *source = nullptr;
        while (ALooper_pollOnce(running_ && !quit_ ? 0 : 50, nullptr, nullptr,
                                reinterpret_cast<void **>(&source)) >= 0) {
            if (source)
                source->process(app_, source);
            if (app_->destroyRequested)
                break;
        }
        if (quit_) {
            if (!finishing)
                ANativeActivity_finish(app_->activity);
            finishing = true;
            continue;
        }
        events();
        speaker_.check();
        if (running_)
            frame();
    }
    if (settings_ != saved_)
        settings_.save(settings_path_);
    heat_.stop();
    speaker_.stop();
    checkup_.stop();
    console_.stop();
    decoder_.stop();
    client_.stop();
    destroy();
    java_.stop();
}

} // namespace

void android_main(android_app *app)
{
    App *self = new App(app);
    self->run();
    delete self;
}
