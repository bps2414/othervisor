/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A fake libSceHmd2: answers like a PS5 with a PS VR2 connected and on someone's head.
 * Nothing here depends on the game: only on the public interface of the library. */
#include "common.h"
#include "stream_api.h"

enum {
    ERR_ALREADY_INITIALIZED = 0x8A720001,
    ERR_NOT_INITIALIZED = 0x8A720002,
    ERR_INVALID_HANDLE = 0x8A720003,
    ERR_ALREADY_OPENED = 0x8A720006,
    ERR_PARAMETER_NULL = 0x8A720008,
    ERR_PARAMETER_INVALID = 0x8A720009,
    ERR_REPROJECTION_NOT_INITIALIZED = 0x8A72000B,
    ERR_REPROJECTION_ALREADY_INITIALIZED = 0x8A72000C,
    VIDEO_OUT_INVALID_VALUE = 0x80290001,
};

#define HMD_HANDLE 0x0E010000
#define DEVICE_READY 0
#define DEVICE_NOT_DETECTED 2
#define MODE_90HZ 0x2000C
#define MODE_120HZ 0x2000F
#define DEFAULT_TIMING_US 3000
#define LATENCY_90HZ_US 11122
#define LATENCY_120HZ_US 8342
#define LAYER_SIZE 304

typedef struct {
    uint32_t status;
    int32_t user_id;
    uint32_t panel_width;
    uint32_t panel_height;
    uint16_t latency_90hz_us;
    uint16_t latency_120hz_us;
    uint8_t mounted;
    uint8_t lens_separation_mm;
    uint8_t reserved[2];
    float image_distance_m;
} device_information;
_Static_assert(sizeof(device_information) == 28, "device_information");

typedef struct {
    void *work;
    void *display;
    uint8_t unused[32];
    int32_t timing_us;
    uint32_t reserved[5];
} reprojection_init;
_Static_assert(offsetof(reprojection_init, timing_us) == 48, "timing_us");
_Static_assert(sizeof(reprojection_init) == 72, "reprojection_init");

typedef struct {
    uint32_t size;
    int32_t handle;
    int64_t flip_arg;
} gaze_param;

static int g_initialized;
static uint32_t g_tv_across = TV_WIDTH; /* what the memory asked for the TV is enough for */
static int g_open;
static int g_reprojection;
static uint32_t g_timing_us = DEFAULT_TIMING_US;
static uint8_t g_positional;
static int32_t g_user = 0x10000000; /* first user of the console, until the game says which */
static uint32_t g_latency_us = LATENCY_120HZ_US;
static uint64_t g_display_size; /* 0 = the game has not asked yet */

int module_start(size_t args, const void *argp)
{
    (void)args;
    (void)argp;
    vr_module_start("libSceHmd2");
    vr_link_start();
    vr_hooks_install();
    return 0;
}

int module_stop(size_t args, const void *argp)
{
    (void)args;
    (void)argp;
    vr_hooks_remove();
    vr_link_stop();
    return 0;
}

/* ---- default answers ---- */

int32_t vr_default_general(void)
{
    return (int32_t)(g_initialized ? ERR_PARAMETER_INVALID : ERR_NOT_INITIALIZED);
}

int32_t vr_default_gaze(void)
{
    return (int32_t)(g_initialized ? ERR_INVALID_HANDLE : ERR_NOT_INITIALIZED);
}

int32_t vr_default_reprojection(void)
{
    return g_reprojection ? 0 : (int32_t)ERR_REPROJECTION_NOT_INITIALIZED;
}

/* ---- headset ---- */

int32_t impl_sceHmd2Initialize(const void *param)
{
    (void)param;
    if (__atomic_exchange_n(&g_initialized, 1, __ATOMIC_ACQ_REL))
        RET(ERR_ALREADY_INITIALIZED);
    vr_link_load();
    RET(0);
}

int32_t impl_sceHmd2Terminate(void)
{
    if (!__atomic_exchange_n(&g_initialized, 0, __ATOMIC_ACQ_REL))
        RET(ERR_NOT_INITIALIZED);
    g_open = 0;
    RET(0);
}

int32_t impl_sceHmd2Open(int32_t user, int32_t type, int32_t index, const void *param)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (type != 0 || index != 0 || param)
        RET(ERR_PARAMETER_INVALID);
    if (__atomic_exchange_n(&g_open, 1, __ATOMIC_ACQ_REL))
        RET(ERR_ALREADY_OPENED);
    g_user = user;
    vr_hooks_finish();
    RET(HMD_HANDLE);
}

int32_t impl_sceHmd2Close(int32_t handle)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (handle != HMD_HANDLE || !__atomic_exchange_n(&g_open, 0, __ATOMIC_ACQ_REL))
        RET(ERR_INVALID_HANDLE);
    RET(0);
}

int32_t impl_sceHmd2GetDeviceInformation(device_information *info)
{
    if (!info)
        RET(ERR_PARAMETER_NULL);
    vr_zero(info, sizeof(*info));
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (!vr_link_headset()) {
        info->status = DEVICE_NOT_DETECTED;
        RET(0);
    }
    info->status = DEVICE_READY;
    info->user_id = g_user;
    info->panel_width = 4000;
    info->panel_height = 2040;
    info->latency_90hz_us = 5555;
    info->latency_120hz_us = 4160;
    info->mounted = 1;
    info->lens_separation_mm = 63;
    info->image_distance_m = 2.0f;
    RET(0);
}

int32_t impl_sceHmd2GetDeviceInformationByHandle(int32_t handle, device_information *info)
{
    if (handle != HMD_HANDLE || !g_open)
        RET(ERR_INVALID_HANDLE);
    return impl_sceHmd2GetDeviceInformation(info);
}

int32_t impl_sceHmd2GetFieldOfViewWithoutHandle(float tangents[4])
{
    if (!tangents)
        RET(ERR_PARAMETER_NULL);
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    tangents[0] = 1.84177089f;  /* outer side */
    tangents[1] = 0.947190642f; /* nose side */
    tangents[2] = 1.32898104f;
    tangents[3] = 1.32898104f;
    vr_link_view(tangents);
    RET(0);
}

int32_t impl_sceHmd2GetFieldOfView(int32_t handle, float tangents[4])
{
    if (handle != HMD_HANDLE || !g_open)
        RET(ERR_INVALID_HANDLE);
    return impl_sceHmd2GetFieldOfViewWithoutHandle(tangents);
}

int32_t impl_sceHmd2SetVibration(int32_t handle, uint32_t level)
{
    (void)level;
    RET(handle == HMD_HANDLE && g_open ? 0 : ERR_INVALID_HANDLE);
}

/* ---- gaze ---- */

static int32_t gaze_result(const gaze_param *param, uint8_t *result, uint32_t size)
{
    if (!param || !result)
        return (int32_t)ERR_PARAMETER_NULL;
    if (param->size != sizeof(*param) || *(uint32_t *)result != size)
        return (int32_t)ERR_PARAMETER_INVALID;
    vr_zero(result + 4, size - 4);
    return param->handle == HMD_HANDLE && g_open ? 0 : (int32_t)ERR_INVALID_HANDLE;
}

int32_t impl_sceHmd2GazeGetResult(const gaze_param *param, uint8_t *result)
{
    int32_t error = gaze_result(param, result, 0x38);
    if (!error) { /* always looking straight ahead */
        *(uint64_t *)(result + 0x08) = vr_time_us();
        result[0x10] = 1;
        *(float *)(result + 0x1C) = -1.0f;
    }
    RET(error);
}

int32_t impl_sceHmd2GazeGetResultForFoveatedRendering(const gaze_param *param, uint8_t *result)
{
    int32_t error = gaze_result(param, result, 0x18);
    if (!error)
        *(float *)(result + 0x10) = -1.0f;
    RET(error);
}

/* ---- picture output ---- */

int32_t impl_sceHmd2ReprojectionSetAllowPositionalReprojection(uint8_t mode)
{
    if (mode > 5)
        RET(ERR_PARAMETER_INVALID);
    g_positional = mode;
    RET(0);
}

size_align impl_sceHmd2ReprojectionQueryBufferSizeAlign(void)
{
    if (g_positional)
        return (size_align){0x1103000 + (uint64_t)g_positional * 0x1000000, 0x1000};
    return (size_align){0x100828, 0x100};
}

size_align impl_sceHmd2ReprojectionQueryDisplayBufferSizeAlign(void)
{
    g_display_size = 0x6000000 + vr_link_extra_memory();
    return (size_align){g_display_size, 0x10000};
}

size_align impl_sceHmd2ReprojectionQuerySeeThroughBufferSizeAlign(void)
{
    return (size_align){0x1106000, 0x100};
}

size_align impl_sceHmd2ReprojectionGetMirroringDisplayBufferSizeAlign(void)
{
    /* Never more than for a PS VR2, which every game counts on. The encoder also lives on what is left. */
    _Static_assert(TV_BYTES(TV_WIDTH) * TV_IMAGES == 0x5FA0000, "what a PS VR2 asks");
    g_tv_across = vr_link_tight("TV memory") ? TV_SMALL : TV_WIDTH;
    return (size_align){TV_BYTES(g_tv_across) * TV_IMAGES, 0x10000};
}

size_align impl_sceHmd2ReprojectionGetMirroringWorkMemorySizeAlign(void)
{
    return (size_align){0x4000, 0x100};
}

int32_t impl_sceHmd2ReprojectionInitialize(const reprojection_init *param, const void *reserved)
{
    (void)reserved;
    if (!param || !param->work || !param->display)
        RET(ERR_PARAMETER_NULL);
    vr_log("  reproj: work=%X display=%X timing=%d\n", (uint64_t)param->work,
           (uint64_t)param->display, param->timing_us);
    if (__atomic_exchange_n(&g_reprojection, 1, __ATOMIC_ACQ_REL))
        RET(ERR_REPROJECTION_ALREADY_INITIALIZED);
    g_timing_us = param->timing_us ? (uint32_t)param->timing_us : DEFAULT_TIMING_US;
    if (g_display_size)
        vr_link_lend(param->display, g_display_size);
    RET(0);
}

int32_t impl_sceHmd2ReprojectionTerminate(void)
{
    if (!__atomic_exchange_n(&g_reprojection, 0, __ATOMIC_ACQ_REL))
        RET(ERR_REPROJECTION_NOT_INITIALIZED);
    vr_tv_stop();
    vr_link_give_back(); /* the game is about to free the memory */
    RET(0);
}

int32_t impl_sceHmd2ReprojectionEnableVrMode(uint64_t mode)
{
    if (!g_reprojection)
        RET(ERR_REPROJECTION_NOT_INITIALIZED);
    if (mode != MODE_90HZ && mode != MODE_120HZ)
        RET(VIDEO_OUT_INVALID_VALUE);
    g_latency_us = mode == MODE_120HZ ? LATENCY_120HZ_US : LATENCY_90HZ_US;
    vr_set_period(vr_link_period(mode == MODE_120HZ ? 8333 : 11111));
    RET(0);
}

int32_t impl_sceHmd2ReprojectionSetTiming(int32_t timing_us)
{
    if (!g_reprojection)
        RET(ERR_REPROJECTION_NOT_INITIALIZED);
    if (timing_us < 2000 || timing_us > 7000)
        RET(ERR_PARAMETER_INVALID);
    g_timing_us = (uint32_t)timing_us;
    RET(0);
}

int32_t impl_sceHmd2ReprojectionSetParam(uint32_t index, uint64_t flip_arg, const void *param,
                                         const void *option)
{
    (void)option;
    if (!g_reprojection)
        RET(ERR_REPROJECTION_NOT_INITIALIZED);
    if (!param)
        RET(ERR_PARAMETER_NULL);
    /* The real format of the image of each eye, for the streaming. */
    static uint32_t logged;
    const uint64_t *layer = *(const uint64_t *const *)param;
    uint32_t count = ((const uint32_t *)param)[2];
    if (layer)
        vr_link_layer(index, (int64_t)flip_arg, layer, count <= LISTED ? count : 1);
    vr_link_layers(param, 0);
    if (layer && vr_should_log(&logged)) {
        vr_log("  layer: image=%u frame=%X type=0x%x\n", index, flip_arg, (uint32_t)layer[0]);
        for (int i = 0; i < LAYER_SIZE / 8; i += 2)
            vr_log("    +0x%x: %X %X\n", i * 8, layer[i], layer[i + 1]);
    }
    RET(0);
}

int32_t impl_sceHmd2ReprojectionGetPredictedDisplayTime(int64_t flip_arg, uint64_t *time)
{
    (void)flip_arg;
    if (!g_reprojection)
        RET(ERR_REPROJECTION_NOT_INITIALIZED);
    if (!time)
        RET(ERR_PARAMETER_NULL);
    *time = vr_time_us() + g_latency_us;
    RET(0);
}

/* The one that shows VR on the TV is the compositor of the system, which does not run here. When refused,
 * the game keeps flipping the TV picture by itself and hooks.c puts VR in it. */
int32_t impl_sceHmd2ReprojectionEnableMirroring(const uint64_t param[2])
{
    if (param)
        vr_tv_memory(param[1], g_tv_across); /* param[0] = work area, param[1] = TV images */
    RET(ERR_PARAMETER_INVALID);
}

int32_t impl_sceHmd2ReprojectionDisableVrMode(void)
{
    vr_tv_stop();
    vr_link_left();
    RET(g_reprojection ? 0 : ERR_REPROJECTION_NOT_INITIALIZED);
}

int32_t impl_sceHmd2ReprojectionGetStatus(uint8_t *status)
{
    if (!g_reprojection)
        RET(ERR_REPROJECTION_NOT_INITIALIZED);
    if (!status)
        RET(ERR_PARAMETER_NULL);
    vr_zero(status, 0x68);
    uint64_t now = vr_time_us();
    for (int i = 0; i < 4; i++)
        ((uint64_t *)(status + 0x28))[i] = now + (uint64_t)i * g_timing_us;
    RET(0);
}
