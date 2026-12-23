/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The fake libSceHmd2 as a game calls it: the order of the calls, bad arguments and the memory lent to the
 * streaming. The source is included whole, to reach what is inside it. */
#include "../ps5/libraries/hmd2.c"

#include "case.h"

#include <string.h>

/* ---- what is imitated ---- */

static int g_headset, g_lent, g_given_back, g_tv_stopped;
static uint32_t g_tv_across_;
static uint64_t g_tv_address;
static uint32_t g_period;

void vr_link_start(void) {}
void vr_link_load(void) {}
void vr_link_stop(void) {}
int vr_link_headset(void) { return g_headset; }
static int g_tight;
int vr_link_tight(const char *what) { (void)what; return g_tight; }
size_t vr_link_extra_memory(void) { return 0x2000000; }
void vr_link_lend(void *address, size_t size) { (void)address; g_lent += size == 0x8000000; }
void vr_link_give_back(void) { g_given_back++; }
uint32_t vr_link_period(uint32_t asked) { return asked; }
void vr_link_view(float tangents[4]) { (void)tangents; }
static int g_count = -1;
void vr_link_layer(uint32_t index, int64_t flip_arg, const void *layer, uint32_t count)
{
    (void)index, (void)flip_arg, (void)layer;
    g_count = (int)count;
}
void vr_hooks_install(void) {}
void vr_hooks_finish(void) {}
void vr_hooks_remove(void) {}
void vr_set_period(uint32_t microseconds) { g_period = microseconds; }
void vr_tv_memory(uint64_t address, uint32_t width) { g_tv_address = address, g_tv_across_ = width; }
void vr_tv_stop(void) { g_tv_stopped++; }
static int g_left, g_listed;
void vr_link_left(void) { g_left++; }
void vr_link_layers(const void *list, int registered) { (void)registered; g_listed += list != 0; }

#define IS(call, expected) CHECK((uint32_t)(call) == (uint32_t)(expected), "0x%x", (uint32_t)(call))

/* ---- cases ---- */

static void headset(void)
{
    device_information info;
    float tangents[4];
    memset(&info, 0xAA, sizeof(info));
    IS(impl_sceHmd2GetDeviceInformation(&info), ERR_NOT_INITIALIZED);
    CHECK(!info.status && !info.panel_width, "not cleared");
    IS(impl_sceHmd2Open(1, 0, 0, 0), ERR_NOT_INITIALIZED);
    IS(impl_sceHmd2Close(HMD_HANDLE), ERR_NOT_INITIALIZED);
    IS(impl_sceHmd2Terminate(), ERR_NOT_INITIALIZED);
    IS(impl_sceHmd2GetFieldOfViewWithoutHandle(tangents), ERR_NOT_INITIALIZED);
    IS(vr_default_general(), ERR_NOT_INITIALIZED);

    IS(impl_sceHmd2Initialize(0), 0);
    IS(impl_sceHmd2Initialize(0), ERR_ALREADY_INITIALIZED);
    IS(impl_sceHmd2Open(1, 1, 0, 0), ERR_PARAMETER_INVALID);
    IS(impl_sceHmd2Open(1, 0, 1, 0), ERR_PARAMETER_INVALID);
    IS(impl_sceHmd2GetFieldOfView(HMD_HANDLE, tangents), ERR_INVALID_HANDLE); /* not open yet */
    IS(impl_sceHmd2Open(77, 0, 0, 0), HMD_HANDLE);
    IS(impl_sceHmd2Open(77, 0, 0, 0), ERR_ALREADY_OPENED);
    IS(impl_sceHmd2GetFieldOfView(HMD_HANDLE, tangents), 0);
    IS(impl_sceHmd2GetFieldOfView(HMD_HANDLE, 0), ERR_PARAMETER_NULL);
    CHECK(tangents[0] > tangents[1] && tangents[1] > 0);

    IS(impl_sceHmd2GetDeviceInformation(0), ERR_PARAMETER_NULL);
    IS(impl_sceHmd2GetDeviceInformationByHandle(HMD_HANDLE, &info), 0);
    CHECK(info.status == DEVICE_NOT_DETECTED, "a headset out of nowhere");
    g_headset = 1;
    IS(impl_sceHmd2GetDeviceInformationByHandle(HMD_HANDLE, &info), 0);
    CHECK(info.status == DEVICE_READY && info.user_id == 77 && info.mounted && info.panel_width == 4000);
    IS(impl_sceHmd2GetDeviceInformationByHandle(1, &info), ERR_INVALID_HANDLE);

    IS(impl_sceHmd2SetVibration(HMD_HANDLE, 1), 0);
    IS(impl_sceHmd2SetVibration(1, 1), ERR_INVALID_HANDLE);
    IS(impl_sceHmd2Close(1), ERR_INVALID_HANDLE);
    IS(impl_sceHmd2Close(HMD_HANDLE), 0);
    IS(impl_sceHmd2Close(HMD_HANDLE), ERR_INVALID_HANDLE);
    IS(impl_sceHmd2Open(77, 0, 0, 0), HMD_HANDLE); /* and again */
    IS(impl_sceHmd2Terminate(), 0);
    IS(impl_sceHmd2SetVibration(HMD_HANDLE, 1), ERR_INVALID_HANDLE);
}

static void picture(void)
{
    static uint8_t work[64], display[64];
    reprojection_init param = {.work = work, .display = display};
    uint8_t status[0x68];
    uint64_t time = 0;

    IS(impl_sceHmd2ReprojectionTerminate(), ERR_REPROJECTION_NOT_INITIALIZED);
    IS(impl_sceHmd2ReprojectionEnableVrMode(MODE_120HZ), ERR_REPROJECTION_NOT_INITIALIZED);
    IS(impl_sceHmd2ReprojectionSetTiming(3000), ERR_REPROJECTION_NOT_INITIALIZED);
    IS(impl_sceHmd2ReprojectionSetParam(0, 1, &time, 0), ERR_REPROJECTION_NOT_INITIALIZED);
    IS(impl_sceHmd2ReprojectionGetPredictedDisplayTime(1, &time), ERR_REPROJECTION_NOT_INITIALIZED);
    IS(impl_sceHmd2ReprojectionGetStatus(status), ERR_REPROJECTION_NOT_INITIALIZED);
    IS(vr_default_reprojection(), ERR_REPROJECTION_NOT_INITIALIZED);

    IS(impl_sceHmd2ReprojectionInitialize(0, 0), ERR_PARAMETER_NULL);
    reprojection_init no_memory = {0};
    IS(impl_sceHmd2ReprojectionInitialize(&no_memory, 0), ERR_PARAMETER_NULL);
    CHECK(impl_sceHmd2ReprojectionQueryDisplayBufferSizeAlign().size == 0x8000000);
    IS(impl_sceHmd2ReprojectionInitialize(&param, 0), 0);
    CHECK(g_lent == 1, "the memory the game reserved was not lent: %d", g_lent);
    IS(impl_sceHmd2ReprojectionInitialize(&param, 0), ERR_REPROJECTION_ALREADY_INITIALIZED);

    IS(impl_sceHmd2ReprojectionEnableVrMode(1), VIDEO_OUT_INVALID_VALUE);
    IS(impl_sceHmd2ReprojectionEnableVrMode(MODE_90HZ), 0);
    CHECK(g_period == 11111, "%u", g_period);
    IS(impl_sceHmd2ReprojectionEnableVrMode(MODE_120HZ), 0);
    CHECK(g_period == 8333, "%u", g_period);
    IS(impl_sceHmd2ReprojectionSetTiming(1999), ERR_PARAMETER_INVALID);
    IS(impl_sceHmd2ReprojectionSetTiming(7001), ERR_PARAMETER_INVALID);
    IS(impl_sceHmd2ReprojectionSetTiming(2500), 0);
    IS(impl_sceHmd2ReprojectionSetAllowPositionalReprojection(6), ERR_PARAMETER_INVALID);
    IS(impl_sceHmd2ReprojectionSetParam(0, 1, 0, 0), ERR_PARAMETER_NULL);
    IS(impl_sceHmd2ReprojectionGetPredictedDisplayTime(1, 0), ERR_PARAMETER_NULL);
    IS(impl_sceHmd2ReprojectionGetStatus(0), ERR_PARAMETER_NULL);
    IS(impl_sceHmd2ReprojectionGetStatus(status), 0);

    static uint64_t layers[LAYER_SIZE]; /* room for more than one */
    struct { const void *first; uint32_t count, reserved; } list = {layers, 1, 0};
    IS(impl_sceHmd2ReprojectionSetParam(0, 1, &list, 0), 0);
    CHECK(g_count == 1 && g_listed == 1, "one layer: %d", g_count);
    list.count = 2;
    IS(impl_sceHmd2ReprojectionSetParam(0, 1, &list, 0), 0);
    CHECK(g_count == 2, "two layers: %d", g_count);
    list.count = 0x7EEFF000; /* a game that leaves rubbish there */
    IS(impl_sceHmd2ReprojectionSetParam(0, 1, &list, 0), 0);
    CHECK(g_count == 1, "%d", g_count);

    uint64_t mirroring[2] = {0x1000, 0x2000};
    g_tight = 1;
    CHECK(impl_sceHmd2ReprojectionGetMirroringDisplayBufferSizeAlign().size == 0x1950000);
    IS(impl_sceHmd2ReprojectionEnableMirroring(mirroring), ERR_PARAMETER_INVALID);
    CHECK(g_tv_address == 0x2000 && g_tv_across_ == TV_SMALL);
    g_tight = 0;
    CHECK(impl_sceHmd2ReprojectionGetMirroringDisplayBufferSizeAlign().size == 0x5FA0000);
    IS(impl_sceHmd2ReprojectionEnableMirroring(mirroring), ERR_PARAMETER_INVALID);
    CHECK(g_tv_address == 0x2000 && g_tv_across_ == TV_WIDTH);
    IS(impl_sceHmd2ReprojectionDisableVrMode(), 0);
    CHECK(g_left == 1, "%d", g_left);
    CHECK(g_tv_stopped == 1);
    IS(impl_sceHmd2ReprojectionTerminate(), 0);
    CHECK(g_given_back == 1, "the game frees the memory with the streaming still using it");
    IS(impl_sceHmd2ReprojectionTerminate(), ERR_REPROJECTION_NOT_INITIALIZED);
    CHECK(g_given_back == 1);
}

static void gaze(void)
{
    static uint8_t result[0x40] __attribute__((aligned(8)));
    gaze_param param = {.size = sizeof(param), .handle = HMD_HANDLE};
    *(uint32_t *)result = 0x38;
    IS(impl_sceHmd2GazeGetResult(0, result), ERR_PARAMETER_NULL);
    IS(impl_sceHmd2GazeGetResult(&param, 0), ERR_PARAMETER_NULL);
    IS(impl_sceHmd2GazeGetResult(&param, result), ERR_INVALID_HANDLE); /* not open */
    IS(impl_sceHmd2Initialize(0), 0);
    IS(impl_sceHmd2Open(1, 0, 0, 0), HMD_HANDLE);
    memset(result, 0xAA, sizeof(result));
    *(uint32_t *)result = 0x38;
    IS(impl_sceHmd2GazeGetResult(&param, result), 0);
    CHECK(result[0x10] == 1 && result[0x38] == 0xAA, "wrote past the size of the result");
    *(uint32_t *)result = 0x20;
    IS(impl_sceHmd2GazeGetResult(&param, result), ERR_PARAMETER_INVALID);
    *(uint32_t *)result = 0x18;
    IS(impl_sceHmd2GazeGetResultForFoveatedRendering(&param, result), 0);
    param.size = 1;
    IS(impl_sceHmd2GazeGetResultForFoveatedRendering(&param, result), ERR_PARAMETER_INVALID);
}

int main(void)
{
    run_case("opening and closing the headset", headset);
    run_case("turning the picture on and off", picture);
    run_case("gaze", gaze);
    return finish("hmd2");
}
