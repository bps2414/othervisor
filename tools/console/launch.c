/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Test payload: closes the game TITLE and, with -DLAUNCH, starts it again. Talks through the elfldr
 * socket. Built and sent by tools/console/open_game.py. */
#include <ps5/kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

typedef struct {
    uint32_t size, user, option;
    uint64_t crash_report;
    uint32_t check;
} launch_param;

int sceUserServiceInitialize(void *params);
int sceUserServiceGetForegroundUser(uint32_t *user);

static intptr_t find(const char *name)
{
    uint32_t library;
    intptr_t at = 0;
    if (!kernel_dynlib_handle(-1, "libSceSystemService.sprx", &library))
        at = kernel_dynlib_dlsym(-1, library, name);
    if (!at)
        printf("missing %s\n", name);
    return at;
}

int main(void)
{
    int (*app_id)(const char *) = (int (*)(const char *))find("sceLncUtilGetAppId");
    int (*end)(int, int, int, int) = (int (*)(int, int, int, int))find("sceSystemServiceKillApp");
    int (*launch)(const char *, const char **, launch_param *) =
        (int (*)(const char *, const char **, launch_param *))find("sceLncUtilLaunchApp");
    setvbuf(stdout, 0, _IONBF, 0);
    if (!app_id || !end || !launch)
        return 1;
    sceUserServiceInitialize(0);
    int running = app_id(TITLE);
    printf("%s: app 0x%x\n", TITLE, (unsigned)running);
    if (running > 0) {
        printf("close: 0x%x\n", (unsigned)end(running, -1, 0, 0));
        for (int i = 0; i < 300 && app_id(TITLE) > 0; i++)
            usleep(100000);
        if (app_id(TITLE) > 0) {
            printf("did not close\n");
            return 1;
        }
        printf("closed\n");
        sleep(3);
    }
#ifdef LAUNCH
    launch_param param = {.size = sizeof(param)};
    sceUserServiceGetForegroundUser(&param.user);
    printf("launch: 0x%x\n", (unsigned)launch(TITLE, 0, &param));
#endif
    return 0;
}
