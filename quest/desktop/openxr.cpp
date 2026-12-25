// SPDX-License-Identifier: GPL-3.0-or-later
//
// An OpenXR of a single app and a single kind of headset, on a computer: only what quest/src asks for. The layers
// are put together as a headset does it, from the head at the moment of showing, and go to the window.
#include "desktop.hpp"

#include "../../protocol/stream_proto.h"

#include <android/log.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#define XR_USE_TIMESPEC
#include <jni.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#define LOG(...) __android_log_print(0, "Desktop", __VA_ARGS__)

namespace {

struct Space {
    int kind; // XrReferenceSpaceType, or 100 + hand: aim, 102 + hand: grip
    Pose offset;
};
struct Chain {
    GLuint images[3];
    int width, height;
    uint32_t next = 0, shown = 0;
};
struct Action {
    XrActionType type;
    std::vector<std::string> paths;
};

std::vector<std::string> g_paths;
std::deque<XrSessionState> g_states;
XrSessionState g_state = XR_SESSION_STATE_UNKNOWN;
std::vector<float> g_rates;
float g_rate = 90, g_view[4] = {1.3f, 0.9f, 1.0f, 1.1f}; // outer, inner, up, down: tangents
constexpr float EYES = 0.063f;
double g_vsync = 0;
bool g_recentered = false;
Pose g_local{{}, {0, 1.6f, 0}};

Pose from(const XrPosef &p) { return {{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, {p.position.x, p.position.y, p.position.z}}; }
XrPosef to(const Pose &p) { return {{p.q.x, p.q.y, p.q.z, p.q.w}, {p.p.x, p.p.y, p.p.z}}; }
double seconds(XrTime time) { return static_cast<double>(time) / 1e9; }

Pose place(const Space &space, double when)
{
    Pose base;
    if (space.kind == XR_REFERENCE_SPACE_TYPE_VIEW)
        base = person_at(when).head;
    else if (space.kind == XR_REFERENCE_SPACE_TYPE_LOCAL)
        base = g_local;
    else if (space.kind >= 100)
        base = person_at(when).hand[space.kind & 1];
    return base * space.offset;
}
int moving(const Space &space) { return space.kind == XR_REFERENCE_SPACE_TYPE_VIEW ? -1 : space.kind >= 100 ? space.kind & 1 : -2; }

void enter(XrSessionState state) { g_states.push_back(state); }

// ---- putting the layers together ----

const char POINTS[] = R"(#version 300 es
out vec2 at;
void main() {
    at = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(at * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Each point of the window is a ray from the eye; each layer says where that ray meets it.
const char LAYER[] = R"(#version 300 es
precision highp float;
in vec2 at;
out vec4 color;
uniform sampler2D image;
uniform int kind;       // 0 projection, 1 quad, 2 cylinder, 3 all around
uniform vec4 sides;     // of the eye: left right down up, tangents
uniform vec4 turned;    // eye to layer
uniform vec3 origin;    // the eye, seen from the layer
uniform vec4 shape;     // projection: tangents; quad: size; cylinder: radius angle height; around: angle low high
uniform vec4 part;      // of the image: x y width height, 0 to 1
uniform ivec2 alpha;    // uses it; still to be multiplied
uniform vec4 scale;     // of its colour
vec3 spin(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main() {
    vec3 d = spin(turned, vec3(mix(sides.x, sides.y, at.x), mix(sides.z, sides.w, at.y), -1.0));
    vec2 p;
    if (kind == 0) {
        if (d.z >= 0.0) discard;
        p = (d.xy / -d.z - shape.xz) / (shape.yw - shape.xz);
    } else if (kind == 1) {
        float t = -origin.z / d.z;
        if (t <= 0.0 || origin.z <= 0.0) discard;
        p = (origin.xy + d.xy * t) / shape.xy + 0.5;
    } else if (kind == 2) {
        float a = dot(d.xz, d.xz), b = dot(origin.xz, d.xz), c = dot(origin.xz, origin.xz) - shape.x * shape.x;
        float inside = b * b - a * c;
        if (inside < 0.0) discard;
        float t = (-b + sqrt(inside)) / a;
        if (t <= 0.0) discard;
        vec3 hit = origin + d * t;
        p = vec2(atan(hit.x, -hit.z) / shape.y + 0.5, hit.y / shape.z + 0.5);
    } else {
        d = normalize(d);
        p = vec2(atan(d.x, -d.z) / shape.x + 0.5, (asin(d.y) - shape.y) / (shape.z - shape.y));
    }
    if (p.x < 0.0 || p.y < 0.0 || p.x > 1.0 || p.y > 1.0) discard;
    vec4 seen = textureLod(image, part.xy + p * part.zw, 0.0);
    if (alpha.x == 0) seen.a = 1.0;
    else if (alpha.y != 0) seen.rgb *= seen.a;
    color = seen * scale;
}
)";

struct Mixer {
    GLuint program = 0, target = 0, buffer = 0, points = 0;
    int width = 0, height = 0, wide = 0;
    std::vector<uint32_t> pixels;
    FILE *video = nullptr;
    double filmed = 0;
    std::string photo;

    void start()
    {
        auto make = [](GLenum kind, const char *source) {
            GLuint shader = glCreateShader(kind);
            glShaderSource(shader, 1, &source, nullptr);
            glCompileShader(shader);
            GLint ok = 0;
            glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
            char text[512] = "";
            glGetShaderInfoLog(shader, sizeof(text), nullptr, text);
            if (!ok)
                LOG("shader of the layers: %s", text);
            return shader;
        };
        program = glCreateProgram();
        glAttachShader(program, make(GL_VERTEX_SHADER, POINTS));
        glAttachShader(program, make(GL_FRAGMENT_SHADER, LAYER));
        glLinkProgram(program);
        glGenVertexArrays(1, &points);
        height = 900;
        width = static_cast<int>(static_cast<float>(height) * (g_view[0] + g_view[1]) / (g_view[2] + g_view[3])) & ~1;
        glGenTextures(1, &target);
        glBindTexture(GL_TEXTURE_2D, target);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_SRGB8_ALPHA8, width * 2, height);
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &buffer);
        glBindFramebuffer(GL_FRAMEBUFFER, buffer);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        window_open(width, height);
        std::string film = option("OTHERVISOR_VIDEO");
        if (!film.empty())
            video = popen(("ffmpeg -v error -y -f rawvideo -pix_fmt rgba -s " + std::to_string(width) + "x" + std::to_string(height) +
                           " -r 30 -i - -vf vflip -c:v libx264 -preset ultrafast -pix_fmt yuv420p '" + film + "'").c_str(), "w");
    }

    void layer(const XrCompositionLayerBaseHeader *base, int eye, const Pose &head, double when)
    {
        Pose seen = head * Pose{{}, {(eye ? 0.5f : -0.5f) * EYES, 0, 0}}, at;
        const XrSwapchainSubImage *image = nullptr;
        float shape[4] = {};
        int kind = 0;
        Pose room = place(*reinterpret_cast<Space *>(base->space), when);
        switch (base->type) {
        case XR_TYPE_COMPOSITION_LAYER_PROJECTION: {
            auto &view = reinterpret_cast<const XrCompositionLayerProjection *>(base)->views[eye];
            at = from(view.pose);
            image = &view.subImage;
            float fov[4] = {std::tan(view.fov.angleLeft), std::tan(view.fov.angleRight), std::tan(view.fov.angleDown), std::tan(view.fov.angleUp)};
            memcpy(shape, fov, sizeof(fov));
            break;
        }
        case XR_TYPE_COMPOSITION_LAYER_QUAD: {
            auto *quad = reinterpret_cast<const XrCompositionLayerQuad *>(base);
            kind = 1, at = from(quad->pose), image = &quad->subImage;
            shape[0] = quad->size.width, shape[1] = quad->size.height;
            break;
        }
        case XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR: {
            auto *round = reinterpret_cast<const XrCompositionLayerCylinderKHR *>(base);
            kind = 2, at = from(round->pose), image = &round->subImage;
            shape[0] = round->radius, shape[1] = round->centralAngle;
            shape[2] = round->radius * round->centralAngle / round->aspectRatio;
            break;
        }
        case XR_TYPE_COMPOSITION_LAYER_EQUIRECT2_KHR: {
            auto *sky = reinterpret_cast<const XrCompositionLayerEquirect2KHR *>(base);
            kind = 3, at = from(sky->pose), image = &sky->subImage;
            shape[0] = sky->centralHorizontalAngle, shape[1] = sky->lowerVerticalAngle, shape[2] = sky->upperVerticalAngle;
            break;
        }
        default:
            LOG("a layer of kind %d is not drawn here", base->type);
            return;
        }
        Pose view = back(room * at) * seen;
        auto &chain = *reinterpret_cast<Chain *>(image->swapchain);
        auto name = [this](const char *text) { return glGetUniformLocation(program, text); };
        float inner = eye ? g_view[0] : g_view[1], outer = eye ? g_view[1] : g_view[0];
        glUniform1i(name("kind"), kind);
        glUniform4f(name("sides"), -outer, inner, -g_view[3], g_view[2]);
        glUniform4f(name("turned"), view.q.x, view.q.y, view.q.z, view.q.w);
        glUniform3f(name("origin"), view.p.x, view.p.y, view.p.z);
        glUniform4fv(name("shape"), 1, shape);
        auto w = static_cast<float>(chain.width), h = static_cast<float>(chain.height);
        const XrRect2Di &rect = image->imageRect;
        glUniform4f(name("part"), static_cast<float>(rect.offset.x) / w, static_cast<float>(rect.offset.y) / h,
                    static_cast<float>(rect.extent.width) / w, static_cast<float>(rect.extent.height) / h);
        glUniform2i(name("alpha"), (base->layerFlags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT) != 0,
                    (base->layerFlags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT) != 0);
        XrColor4f scale{1, 1, 1, 1};
        for (auto *more = static_cast<const XrBaseInStructure *>(base->next); more; more = more->next)
            if (more->type == XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR)
                scale = reinterpret_cast<const XrCompositionLayerColorScaleBiasKHR *>(more)->colorScale;
        glUniform4f(name("scale"), scale.r, scale.g, scale.b, scale.a);
        glBindTexture(GL_TEXTURE_2D, chain.images[chain.shown]);
        glViewport(eye * width, 0, width, height);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }

    void show(const XrFrameEndInfo &info)
    {
        if (!program)
            start();
        double when = seconds(info.displayTime);
        Pose head = person_at(when).head;
        int eyes = window_both() ? 2 : 1;
        glBindFramebuffer(GL_FRAMEBUFFER, buffer);
        glViewport(0, 0, width * 2, height);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(program);
        glUniform1i(glGetUniformLocation(program, "image"), 0);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(points);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        for (uint32_t i = 0; i < info.layerCount; i++)
            for (int eye = 0; eye < eyes; eye++)
                layer(info.layers[i], eye, head, when);
        wide = width * eyes;
        pixels.resize(static_cast<size_t>(wide * height));
        glReadPixels(0, 0, wide, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glDisable(GL_BLEND);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        window_show(pixels.data());
        if (video && eyes == 1)
            for (; filmed < when; filmed = std::max(filmed + 1 / 30.0, when - 1))
                fwrite(pixels.data(), 4, pixels.size(), video);
        // A photo: the property says the file, written whole under another name first.
        char asked[PROP_VALUE_MAX] = "";
        if (__system_property_get("desktop.photo", asked) > 0 && photo != asked) {
            photo = asked;
            std::string path = option("OTHERVISOR_DESKTOP", ".") + "/" + photo;
            if (FILE *file = fopen((path + ".part").c_str(), "wb")) {
                fprintf(file, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", wide, height);
                for (int row = height - 1; row >= 0; row--)
                    fwrite(&pixels[static_cast<size_t>(row * wide)], 4, static_cast<size_t>(wide), file);
                fclose(file);
                rename((path + ".part").c_str(), path.c_str());
            }
        }
    }

    void stop()
    {
        if (video)
            pclose(video);
        video = nullptr;
    }
} g_mixer;

const Person &input()
{
    static Person now;
    now = person_at(now_s());
    return now;
}

// The value of a path, as "/user/hand/left/input/trigger/value".
float value(const std::string &path, float *second = nullptr)
{
    const Person &person = input();
    int hand = path.find("/right/") != std::string::npos;
    auto has = [&](const char *part) { return path.find(part) != std::string::npos; };
    if (path.ends_with("/input/thumbstick")) {
        if (second)
            *second = person.stick[hand][1];
        return person.stick[hand][0];
    }
    if (has("/trigger/value"))
        return person.trigger[hand];
    if (has("/squeeze/value"))
        return person.grip[hand];
    static const std::pair<const char *, uint32_t> NAMES[] = {
        {"/a/", AVR_BUTTON_A}, {"/b/", AVR_BUTTON_B}, {"/x/", AVR_BUTTON_X}, {"/y/", AVR_BUTTON_Y}, {"/menu/", AVR_BUTTON_MENU}};
    uint32_t bit = has("/thumbstick/") ? (hand ? AVR_BUTTON_STICK_RIGHT : AVR_BUTTON_STICK_LEFT)
                   : has("/trigger/") ? (hand ? AVR_BUTTON_TRIGGER_RIGHT : AVR_BUTTON_TRIGGER_LEFT) : 0;
    for (const auto &[name, mask] : NAMES)
        bit = has(name) ? mask : bit;
    return ((has("/touch") ? person.touched | person.buttons : person.buttons) & bit) ? 1 : 0;
}

const std::string *bound(const XrActionStateGetInfo *info)
{
    auto *action = reinterpret_cast<Action *>(info->action);
    for (const std::string &path : action->paths)
        if (!info->subactionPath || path.starts_with(g_paths[info->subactionPath - 1] + "/"))
            return &path;
    return nullptr;
}

XrResult requirements(XrInstance, XrSystemId, XrGraphicsRequirementsOpenGLESKHR *) { return XR_SUCCESS; }
XrResult initialize(const XrLoaderInitInfoBaseHeaderKHR *) { return XR_SUCCESS; }
XrResult timespec_of(XrInstance, XrTime time, timespec *out)
{
    *out = {time / 1000000000, time % 1000000000};
    return XR_SUCCESS;
}
XrResult list_rates(XrSession, uint32_t room, uint32_t *count, float *out)
{
    *count = static_cast<uint32_t>(g_rates.size());
    for (uint32_t i = 0; i < std::min(room, *count); i++)
        out[i] = g_rates[i];
    return XR_SUCCESS;
}
XrResult ask_rate(XrSession, float rate)
{
    LOG("display at %.0f Hz", rate);
    g_rate = rate > 0 ? rate : g_rate;
    return XR_SUCCESS;
}
XrResult level(XrSession, XrPerfSettingsDomainEXT, XrPerfSettingsLevelEXT) { return XR_SUCCESS; }

} // namespace

extern "C" {
XRAPI_ATTR XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance, const char *name, PFN_xrVoidFunction *out)
{
    static const std::map<std::string, PFN_xrVoidFunction> KNOWN = {
        {"xrInitializeLoaderKHR", reinterpret_cast<PFN_xrVoidFunction>(initialize)},
        {"xrGetOpenGLESGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction>(requirements)},
        {"xrConvertTimeToTimespecTimeKHR", reinterpret_cast<PFN_xrVoidFunction>(timespec_of)},
        {"xrEnumerateDisplayRefreshRatesFB", reinterpret_cast<PFN_xrVoidFunction>(list_rates)},
        {"xrRequestDisplayRefreshRateFB", reinterpret_cast<PFN_xrVoidFunction>(ask_rate)},
        {"xrPerfSettingsSetPerformanceLevelEXT", reinterpret_cast<PFN_xrVoidFunction>(level)},
    };
    auto found = KNOWN.find(name);
    *out = found == KNOWN.end() ? nullptr : found->second;
    return *out ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}

XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(const char *, uint32_t room, uint32_t *count, XrExtensionProperties *out)
{
    static const char *const NAMES[] = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME,
        XR_KHR_CONVERT_TIMESPEC_TIME_EXTENSION_NAME, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME,
        XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME, XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME,
        XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME, XR_KHR_COMPOSITION_LAYER_EQUIRECT2_EXTENSION_NAME,
        XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME};
    *count = static_cast<uint32_t>(std::size(NAMES));
    for (uint32_t i = 0; i < std::min(room, *count); i++)
        strcpy(out[i].extensionName, NAMES[i]);
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo *, XrInstance *out)
{
    std::string rates = option("OTHERVISOR_RATES", "72,80,90,120"), view = option("OTHERVISOR_VIEW");
    for (size_t at = 0; at < rates.size(); at = rates.find(',', at) == std::string::npos ? rates.size() : rates.find(',', at) + 1)
        g_rates.push_back(strtof(&rates[at], nullptr));
    sscanf(view.c_str(), "%f %f %f %f", &g_view[0], &g_view[1], &g_view[2], &g_view[3]);
    *out = reinterpret_cast<XrInstance>(uintptr_t{1});
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrDestroyInstance(XrInstance) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrResultToString(XrInstance, XrResult value, char *out)
{
    snprintf(out, XR_MAX_RESULT_STRING_SIZE, "%d", value);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrGetSystem(XrInstance, const XrSystemGetInfo *, XrSystemId *out)
{
    *out = 1;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrStringToPath(XrInstance, const char *text, XrPath *out)
{
    auto found = std::find(g_paths.begin(), g_paths.end(), text);
    *out = static_cast<XrPath>(found - g_paths.begin() + 1);
    if (found == g_paths.end())
        g_paths.push_back(text);
    return XR_SUCCESS;
}

// ---- session ----

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSession(XrInstance, const XrSessionCreateInfo *, XrSession *out)
{
    *out = reinterpret_cast<XrSession>(uintptr_t{1});
    enter(XR_SESSION_STATE_IDLE);
    enter(XR_SESSION_STATE_READY);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySession(XrSession)
{
    g_mixer.stop();
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrBeginSession(XrSession, const XrSessionBeginInfo *)
{
    enter(XR_SESSION_STATE_SYNCHRONIZED);
    enter(XR_SESSION_STATE_VISIBLE);
    enter(XR_SESSION_STATE_FOCUSED);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrEndSession(XrSession)
{
    enter(XR_SESSION_STATE_IDLE);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrPollEvent(XrInstance, XrEventDataBuffer *out)
{
    // Taken off, and put back on.
    if (g_states.empty() && window_asleep() && g_state == XR_SESSION_STATE_FOCUSED)
        enter(XR_SESSION_STATE_STOPPING);
    if (g_states.empty() && !window_asleep() && g_state == XR_SESSION_STATE_IDLE)
        enter(XR_SESSION_STATE_READY);
    char asked[PROP_VALUE_MAX] = "";
    if (bool wanted = __system_property_get("desktop.recenter", asked) > 0; wanted && !g_recentered) {
        g_recentered = true;
        Pose head = person_at(now_s()).head;
        Vec ahead = turn(head.q, {0, 0, -1});
        g_local = {around_y(std::atan2(-ahead.x, -ahead.z)), head.p};
        auto *change = reinterpret_cast<XrEventDataReferenceSpaceChangePending *>(out);
        *change = {XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING};
        change->referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        change->changeTime = static_cast<XrTime>(now_s() * 1e9);
        return XR_SUCCESS;
    } else if (!wanted) {
        g_recentered = false;
    }
    if (g_states.empty())
        return XR_EVENT_UNAVAILABLE;
    auto *change = reinterpret_cast<XrEventDataSessionStateChanged *>(out);
    *change = {XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
    change->state = g_state = g_states.front();
    g_states.pop_front();
    return XR_SUCCESS;
}

// ---- frames ----

XRAPI_ATTR XrResult XRAPI_CALL xrWaitFrame(XrSession, const XrFrameWaitInfo *, XrFrameState *out)
{
    double period = 1 / static_cast<double>(g_rate), now = now_s();
    g_vsync = std::max(g_vsync + period, now - std::fmod(now - g_vsync, period)); // late: the ones in between are lost
    if (g_vsync > now)
        usleep(static_cast<useconds_t>((g_vsync - now) * 1e6));
    out->predictedDisplayTime = static_cast<XrTime>((g_vsync + 2 * period) * 1e9);
    out->predictedDisplayPeriod = static_cast<XrDuration>(period * 1e9);
    out->shouldRender = g_state == XR_SESSION_STATE_VISIBLE || g_state == XR_SESSION_STATE_FOCUSED;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrBeginFrame(XrSession, const XrFrameBeginInfo *) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrEndFrame(XrSession, const XrFrameEndInfo *info)
{
    static double since = now_s(), showing = 0;
    static int frames = 0;
    double before = now_s();
    g_mixer.show(*info);
    double after = now_s();
    showing += after - before;
    frames++;
    if (after - since > 5) {
        LOG("%.0f frames a second of %.0f; %.1f ms each to put the layers together", frames / (after - since), g_rate, showing * 1000 / frames);
        since = after, showing = 0, frames = 0;
    }
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrLocateViews(XrSession, const XrViewLocateInfo *info, XrViewState *state, uint32_t, uint32_t *count, XrView *out)
{
    *count = 2;
    state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    double when = seconds(info->displayTime);
    Pose head = back(place(*reinterpret_cast<Space *>(info->space), when)) * person_at(when).head;
    for (int eye = 0; eye < 2; eye++) {
        out[eye].pose = to(head * Pose{{}, {(eye ? 0.5f : -0.5f) * EYES, 0, 0}});
        float left = eye ? g_view[1] : g_view[0], right = eye ? g_view[0] : g_view[1];
        out[eye].fov = {-std::atan(left), std::atan(right), std::atan(g_view[2]), -std::atan(g_view[3])};
    }
    return XR_SUCCESS;
}

// ---- spaces ----

XRAPI_ATTR XrResult XRAPI_CALL xrCreateReferenceSpace(XrSession, const XrReferenceSpaceCreateInfo *info, XrSpace *out)
{
    *out = reinterpret_cast<XrSpace>(new Space{info->referenceSpaceType, from(info->poseInReferenceSpace)});
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSpace(XrSession, const XrActionSpaceCreateInfo *info, XrSpace *out)
{
    int hand = g_paths[info->subactionPath - 1] == "/user/hand/right";
    *out = reinterpret_cast<XrSpace>(new Space{100 + hand, from(info->poseInActionSpace)});
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySpace(XrSpace space)
{
    delete reinterpret_cast<Space *>(space);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrLocateSpace(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation *out)
{
    auto &what = *reinterpret_cast<Space *>(space);
    double when = seconds(time);
    Pose to_base = back(place(*reinterpret_cast<Space *>(base), when));
    out->pose = to(to_base * place(what, when));
    out->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT |
                         XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    auto *speed = static_cast<XrSpaceVelocity *>(out->next);
    if (speed && speed->type == XR_TYPE_SPACE_VELOCITY) {
        Vec spin, moves;
        if (moving(what) != -2)
            moves = person_speed(when, moving(what), spin);
        moves = turn(to_base.q, moves), spin = turn(to_base.q, spin);
        speed->velocityFlags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
        speed->linearVelocity = {moves.x, moves.y, moves.z};
        speed->angularVelocity = {spin.x, spin.y, spin.z};
    }
    return XR_SUCCESS;
}

// ---- images ----

XRAPI_ATTR XrResult XRAPI_CALL xrCreateSwapchain(XrSession, const XrSwapchainCreateInfo *info, XrSwapchain *out)
{
    auto *chain = new Chain{};
    chain->width = static_cast<int>(info->width);
    chain->height = static_cast<int>(info->height);
    glGenTextures(3, chain->images);
    for (GLuint image : chain->images) {
        glBindTexture(GL_TEXTURE_2D, image);
        glTexStorage2D(GL_TEXTURE_2D, 1, static_cast<GLenum>(info->format), chain->width, chain->height);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    *out = reinterpret_cast<XrSwapchain>(chain);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain given)
{
    auto *chain = reinterpret_cast<Chain *>(given);
    glDeleteTextures(3, chain->images);
    delete chain;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrEnumerateSwapchainImages(XrSwapchain given, uint32_t room, uint32_t *count, XrSwapchainImageBaseHeader *out)
{
    *count = 3;
    for (uint32_t i = 0; i < std::min(room, 3u); i++)
        reinterpret_cast<XrSwapchainImageOpenGLESKHR *>(out)[i].image = reinterpret_cast<Chain *>(given)->images[i];
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrAcquireSwapchainImage(XrSwapchain given, const XrSwapchainImageAcquireInfo *, uint32_t *out)
{
    auto *chain = reinterpret_cast<Chain *>(given);
    *out = chain->next = (chain->next + 1) % 3;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrWaitSwapchainImage(XrSwapchain, const XrSwapchainImageWaitInfo *) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrReleaseSwapchainImage(XrSwapchain given, const XrSwapchainImageReleaseInfo *)
{
    auto *chain = reinterpret_cast<Chain *>(given);
    chain->shown = chain->next;
    return XR_SUCCESS;
}

// ---- buttons ----

XRAPI_ATTR XrResult XRAPI_CALL xrCreateActionSet(XrInstance, const XrActionSetCreateInfo *, XrActionSet *out)
{
    *out = reinterpret_cast<XrActionSet>(uintptr_t{1});
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrCreateAction(XrActionSet, const XrActionCreateInfo *info, XrAction *out)
{
    *out = reinterpret_cast<XrAction>(new Action{info->actionType, {}}); // as long as the app
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrSuggestInteractionProfileBindings(XrInstance, const XrInteractionProfileSuggestedBinding *info)
{
    if (g_paths[info->interactionProfile - 1] != "/interaction_profiles/oculus/touch_controller")
        return XR_SUCCESS;
    for (uint32_t i = 0; i < info->countSuggestedBindings; i++)
        reinterpret_cast<Action *>(info->suggestedBindings[i].action)->paths.push_back(g_paths[info->suggestedBindings[i].binding - 1]);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrAttachSessionActionSets(XrSession, const XrSessionActionSetsAttachInfo *) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrSyncActions(XrSession, const XrActionsSyncInfo *) { return XR_SUCCESS; }
XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateBoolean(XrSession, const XrActionStateGetInfo *info, XrActionStateBoolean *out)
{
    const std::string *path = bound(info);
    out->isActive = path != nullptr;
    out->currentState = path && value(*path) > 0.5f;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateFloat(XrSession, const XrActionStateGetInfo *info, XrActionStateFloat *out)
{
    const std::string *path = bound(info);
    out->isActive = path != nullptr;
    out->currentState = path ? value(*path) : 0;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrGetActionStateVector2f(XrSession, const XrActionStateGetInfo *info, XrActionStateVector2f *out)
{
    const std::string *path = bound(info);
    out->isActive = path != nullptr;
    out->currentState.x = path ? value(*path, &out->currentState.y) : 0;
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrApplyHapticFeedback(XrSession, const XrHapticActionInfo *info, const XrHapticBaseHeader *haptic)
{
    push_haptic(g_paths[info->subactionPath - 1] == "/user/hand/right", reinterpret_cast<const XrHapticVibration *>(haptic)->amplitude);
    return XR_SUCCESS;
}
XRAPI_ATTR XrResult XRAPI_CALL xrStopHapticFeedback(XrSession, const XrHapticActionInfo *info)
{
    push_haptic(g_paths[info->subactionPath - 1] == "/user/hand/right", 0);
    return XR_SUCCESS;
}
}
