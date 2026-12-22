/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A fake libSceVrSetupDialog: the "Turn on your PlayStation VR2" screen ends right away, with the
 * headset ready. */
#include "common.h"

enum {
    ERR_NOT_INITIALIZED = 0x8A7C0001,
    ERR_ALREADY_INITIALIZED = 0x8A7C0002,
    ERR_PARAMETER = 0x8A7C0003,
    ERR_NOT_FINISHED = 0x8A7C0005,
};
enum { STATUS_NONE, STATUS_INITIALIZED, STATUS_RUNNING, STATUS_FINISHED };
enum { RESULT_OK, RESULT_USER_CANCELED };

static int32_t g_status = STATUS_NONE;

int module_start(size_t args, const void *argp)
{
    (void)args;
    (void)argp;
    vr_module_start("libSceVrSetupDialog");
    return 0;
}

int32_t vr_default_general(void)
{
    return (int32_t)(g_status ? ERR_PARAMETER : ERR_NOT_INITIALIZED);
}

int32_t impl_sceVrSetupDialogInitialize(void)
{
    if (g_status != STATUS_NONE)
        RET(ERR_ALREADY_INITIALIZED);
    g_status = STATUS_INITIALIZED;
    RET(0);
}

int32_t impl_sceVrSetupDialogTerminate(void)
{
    if (g_status == STATUS_NONE)
        RET(ERR_NOT_INITIALIZED);
    g_status = STATUS_NONE;
    RET(0);
}

int32_t impl_sceVrSetupDialogOpen(const void *param)
{
    if (!param)
        RET(ERR_PARAMETER);
    if (g_status == STATUS_NONE)
        RET(ERR_NOT_INITIALIZED);
    g_status = STATUS_FINISHED;
    RET(0);
}

int32_t impl_sceVrSetupDialogClose(void)
{
    RET(g_status == STATUS_NONE ? ERR_NOT_INITIALIZED : 0);
}

int32_t impl_sceVrSetupDialogUpdateStatus(void)
{
    RET(g_status);
}

int32_t impl_sceVrSetupDialogGetStatus(void)
{
    RET(g_status);
}

int32_t impl_sceVrSetupDialogGetResult(int32_t *result)
{
    if (!result)
        RET(ERR_PARAMETER);
    if (g_status == STATUS_NONE)
        RET(ERR_NOT_INITIALIZED);
    if (g_status != STATUS_FINISHED) {
        *result = RESULT_USER_CANCELED;
        RET(ERR_NOT_FINISHED);
    }
    *result = RESULT_OK;
    RET(0);
}
