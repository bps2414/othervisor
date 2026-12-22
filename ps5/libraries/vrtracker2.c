/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A fake libSceVrTracker2: a still head at eye height and still hands in front of the body, always
 * tracked. The hooks of libSceHmd2 put the poses of the real headset on top. */
#include "common.h"

enum {
    ERR_NOT_INITIALIZED = 0x8A740001,
    ERR_ALREADY_INITIALIZED = 0x8A740002,
    ERR_INVALID_ARGUMENT = 0x8A740006,
    ERR_NO_PLAY_AREA = 0x8A740021,
};

typedef struct {
    uint32_t size;
    int32_t handle;
    uint32_t reserved0[2];
    uint64_t time;
    uint32_t reserved1[2];
    int64_t flip_arg;
    uint32_t reserved2[2];
} result_param;
_Static_assert(sizeof(result_param) == 0x30, "result_param");

typedef struct {
    float position[3];
    float reserved0;
    float orientation[4];
    float reserved1[8];
} pose;
_Static_assert(sizeof(pose) == 0x40, "pose");

enum { DEVICE_HMD, DEVICE_RIGHT, DEVICE_LEFT, DEVICES };
#define EYE_HEIGHT 1.6f
#define EYE_OFFSET 0.0315f

/* Relative to the eyes. */
static const float g_positions[DEVICES][3] = {
    {0.0f, 0.0f, 0.0f}, {0.2f, -0.35f, -0.35f}, {-0.2f, -0.35f, -0.35f}};

static int g_initialized;
static uint32_t g_coordinate_system;
static int32_t g_handles[DEVICES] = {-1, -1, -1};
static uint32_t g_recenters;

int module_start(size_t args, const void *argp)
{
    (void)args;
    (void)argp;
    vr_module_start("libSceVrTracker2");
    return 0;
}

int32_t vr_default_general(void)
{
    return (int32_t)(g_initialized ? ERR_INVALID_ARGUMENT : ERR_NOT_INITIALIZED);
}

int32_t impl_sceVrTracker2QueryMemory(const uint32_t *param, uint32_t *requirement)
{
    if (!param || !requirement)
        RET(ERR_INVALID_ARGUMENT);
    uint32_t mode = param[1];
    vr_zero(requirement, 32);
    requirement[0] = 32;
    requirement[1] = (mode == 1000 ? 7u : mode == 1001 ? 3u : 32u) << 20;
    requirement[2] = 0x10000;
    RET(0);
}

int32_t impl_sceVrTracker2Initialize(const uint32_t *param)
{
    if (!param)
        RET(ERR_INVALID_ARGUMENT);
    vr_log("  tracker: size=%u mode=%u coordinates=%u\n", param[0], param[1], param[13]);
    if (__atomic_exchange_n(&g_initialized, 1, __ATOMIC_ACQ_REL))
        RET(ERR_ALREADY_INITIALIZED);
    g_coordinate_system = param[13];
    RET(0);
}

int32_t impl_sceVrTracker2Finalize(void)
{
    if (!__atomic_exchange_n(&g_initialized, 0, __ATOMIC_ACQ_REL))
        RET(ERR_NOT_INITIALIZED);
    RET(0);
}

int32_t impl_sceVrTracker2RegisterDevice(uint32_t type, int32_t handle)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (type >= DEVICES || handle < 0)
        RET(ERR_INVALID_ARGUMENT);
    g_handles[type] = handle;
    RET(0);
}

int32_t impl_sceVrTracker2UnregisterDevice(int32_t handle)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    for (int i = 0; i < DEVICES; i++)
        if (g_handles[i] == handle)
            g_handles[i] = -1;
    RET(0);
}

int32_t impl_sceVrTracker2ResetLocalCoordinate(int32_t handle)
{
    (void)handle;
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    /* The game waits for this count to go up to know the recentering is over. */
    __atomic_fetch_add(&g_recenters, 1, __ATOMIC_RELAXED);
    RET(0);
}

int32_t impl_sceVrTracker2SetCoordinateSystem(uint32_t system)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (system > 2)
        RET(ERR_INVALID_ARGUMENT);
    g_coordinate_system = system;
    RET(0);
}

int32_t impl_sceVrTracker2GetCoordinateSystem(uint32_t *system)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (!system)
        RET(ERR_INVALID_ARGUMENT);
    *system = g_coordinate_system;
    RET(0);
}

/* Height of the origin of a coordinate system: only number 1 (local) starts at the eyes. */
static float origin_height(uint32_t system)
{
    return system == 1 ? EYE_HEIGHT : 0.0f;
}

static void put_pose(void *out, float x, float y, float z)
{
    pose *at = out;
    at->position[0] = x;
    at->position[1] = y;
    at->position[2] = z;
    at->orientation[3] = 1.0f;
}

int32_t impl_sceVrTracker2LocateCoordinateSystem(uint32_t system, pose *out)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (system > 2 || !out)
        RET(ERR_INVALID_ARGUMENT);
    vr_zero(out, sizeof(*out));
    put_pose(out, 0.0f, origin_height(system) - origin_height(g_coordinate_system), 0.0f);
    *(uint32_t *)((uint8_t *)out + TRACKER_SYSTEM_LOCATE) = g_coordinate_system;
    RET(0);
}

int32_t impl_sceVrTracker2GetResult(const result_param *param, uint8_t *result)
{
    if (!g_initialized)
        RET(ERR_NOT_INITIALIZED);
    if (!param || !result)
        RET(ERR_INVALID_ARGUMENT);
    vr_zero(result, 0x1A8);
    *(int32_t *)result = param->handle;
    *(uint64_t *)(result + 0x10) = param->time ? param->time : vr_time_us();
    *(int64_t *)(result + 0x58) = param->flip_arg;

    int device = 0;
    while (device < DEVICES && g_handles[device] != param->handle)
        device++;
    if (device == DEVICES)
        RET(0); /* not registered: stays as disconnected */

    float x = g_positions[device][0], z = g_positions[device][2];
    float y = g_positions[device][1] + EYE_HEIGHT - origin_height(g_coordinate_system);
    *(uint32_t *)(result + 0x04) = 1; /* connected */
    *(uint32_t *)(result + 0x08) = 1 + g_recenters;
    *(uint32_t *)(result + TRACKER_SYSTEM_RESULT) = g_coordinate_system;
    *(uint32_t *)(result + 0x18) = 1; /* tracking */
    *(uint32_t *)(result + 0x1C) = 9; /* best quality: position and orientation */
    *(uint32_t *)(result + 0x20) = 9;
    *(uint32_t *)(result + 0x54) = 3;
    put_pose(result + 0x60, x, y, z);
    if (device == DEVICE_HMD) {
        put_pose(result + 0xA0, x - EYE_OFFSET, y, z);
        put_pose(result + 0xE0, x + EYE_OFFSET, y, z);
        put_pose(result + 0x120, x, y, z);
        put_pose(result + 0x160, x, y, z);
    } else {
        *(uint64_t *)(result + 0xA0) = *(uint64_t *)(result + 0x10);
        *(uint64_t *)(result + 0xA8) = *(uint64_t *)(result + 0x10);
    }
    RET(0);
}

int32_t impl_sceVrTracker2GetPlayAreaBoundaryGeometry(void *geometry)
{
    (void)geometry;
    RET(g_initialized ? ERR_NO_PLAY_AREA : ERR_NOT_INITIALIZED);
}

int32_t impl_sceVrTracker2GetPlayAreaOrientedBoundingBox(void *box)
{
    (void)box;
    RET(g_initialized ? ERR_NO_PLAY_AREA : ERR_NOT_INITIALIZED);
}
