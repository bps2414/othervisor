/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Test payload: records the PS5 screen for SECONDS into /data/othervisor/screen.h264 and, half way,
 * presses RIGHT three times on a virtual controller. Says through the elfldr socket what each function
 * answered. Built by tools/console/screen_probe.py. */
#include <dlfcn.h>
#include <fcntl.h>
#include <ps5/kernel.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../../ps5/service/capture/gv_avcap_api.h"
#include "../../ps5/service/controller.h"

#ifndef SECONDS
#define SECONDS 12
#endif
#ifndef SIZE
#define SIZE 4
#endif

static void say(const char *line)
{
    printf("%s\n", line);
}

static uint64_t now_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + (uint64_t)now.tv_nsec / 1000;
}

int main(void)
{
    static uint8_t data[8 << 20];
    static float sound[8192];
    setvbuf(stdout, 0, _IONBF, 0);
    gv_avcap_config config = {.res = SIZE, .fps = 60, .kbps = 30000, .audio = 1};
    int result = gv_avcap_open(&config, say);
    printf("capture: 0x%x\n", (unsigned)result);
    int file = result ? -1 : open("/data/othervisor/screen.h264", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    uint64_t start = now_us(), age_sum = 0, bytes = 0, sound_frames = 0;
    uint32_t frames = 0, keys = 0, width = 0, height = 0;
    int pad = 0;
    while (now_us() - start < SECONDS * 1000000ull) {
        uint64_t at = now_us() - start, age = 0;
        if (!pad && at > 2000000) {
            pad = control_open(say) != CONTROL_WAIT;
        }
        if (pad) {
            control_state state = {.stick = {128, 128, 128, 128}};
            uint64_t step = at > 6000000 ? (at - 6000000) / 100000 : 99;
            if (step < 30 && step % 10 < 2)
                state.buttons = 0x20; /* right */
            control_send(&state);
        }
        int key = 0, size = result ? 0 : gv_avcap_read_video(data, sizeof(data), &key, &age, &width, &height);
        if (size < 0) {
            printf("the capture ended: 0x%x\n", (unsigned)size);
            break;
        }
        if (size > 0) {
            size_t length;
            const uint8_t *head = gv_avcap_params(&length);
            if (key)
                write(file, head, length);
            write(file, data, (size_t)size);
            frames++, keys += (uint32_t)key, bytes += (uint64_t)size, age_sum += age;
        }
        int got = result ? 0 : gv_avcap_read_pcm(sound, 4096);
        if (got > 0)
            sound_frames += (uint64_t)got;
        if (size <= 0)
            usleep(1000);
    }
    double seconds = (double)(now_us() - start) / 1e6;
    printf("%u pictures %ux%u in %.1f s (%.1f fps), %u whole, %.1f Mbit/s, mean age %.1f ms, "
           "sound %.1f s\n", frames, width, height, seconds, frames / seconds, keys,
           bytes * 8 / seconds / 1e6, frames ? age_sum / 1000.0 / frames : 0, sound_frames / 48000.0);
    control_close();
    if (file >= 0)
        close(file);
    gv_avcap_close();
    printf("end\n");
    return 0;
}
