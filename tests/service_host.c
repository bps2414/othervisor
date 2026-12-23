/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Stands in for the capture and the virtual controller when the service is built for a PC
 * (ps5/service/build.py --host): there is no screen to capture and no controller to create. */
#include "../ps5/service/capture/gv_avcap_api.h"
#include "../ps5/service/controller.h"

int gv_avcap_open(const gv_avcap_config *config, gv_avcap_log_fn log)
{
    (void)config, (void)log;
    return -1;
}
int gv_avcap_opened(uint32_t *width, uint32_t *height)
{
    (void)width, (void)height;
    return 0;
}
void gv_avcap_close(void) {}
const uint8_t *gv_avcap_params(size_t *size)
{
    *size = 0;
    return 0;
}
int gv_avcap_read_video(uint8_t *data, size_t size, int *key, uint64_t *age, uint32_t *width, uint32_t *height)
{
    (void)data, (void)size, (void)key, (void)age, (void)width, (void)height;
    return -1;
}
int gv_avcap_read_pcm(float *data, size_t frames)
{
    (void)data, (void)frames;
    return 0;
}
int gv_avcap_request_key(void) { return 0; }

int control_clean(void (*log)(const char *line))
{
    (void)log;
    return 0;
}
int control_asking(void) { return 0; }
int control_open(void (*log)(const char *line))
{
    (void)log;
    return -1;
}
int control_send(const control_state *state)
{
    (void)state;
    return -1;
}
int control_follow(void) { return 0; }
void control_alone(void) {}
void control_close(void) {}
