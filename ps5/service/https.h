/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * One HTTPS download at a time, over Mbed TLS, with the certificate authorities of Mozilla inside. */
#pragma once

#include <stddef.h>

/* Gets url and hands each piece to sink, which returns 0 to go on. Follows redirects, only to other https
 * addresses. At most limit bytes and seconds seconds. 0 = the whole file arrived. */
int https_get(const char *url, int (*sink)(void *context, const void *data, size_t size), void *context,
              size_t limit, int seconds);
