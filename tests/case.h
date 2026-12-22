/* SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Each case runs in its own process: it starts with the module zeroed, and whatever ASan or UBSan
 * brings down counts as its failure without hiding the others. */
#pragma once

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_failures, g_cases, g_failed;

#define CHECK(condition, ...)                                              \
    do {                                                                   \
        if (!(condition) && g_failures++ < 5) {                            \
            printf("    %s:%d: %s ", __FILE__, __LINE__, #condition);      \
            printf("" __VA_ARGS__);                                        \
            puts("");                                                      \
        }                                                                  \
    } while (0)
#define NEAR(a, b, margin) \
    CHECK(fabs((double)(a) - (double)(b)) <= (margin), "(%g, expected %g)", (double)(a), (double)(b))

static void run_case(const char *name, void (*test)(void))
{
    int status = 0;
    fflush(stdout);
    pid_t child = fork();
    if (!child) {
        test();
        fflush(stdout);
        _exit(g_failures != 0);
    }
    waitpid(child, &status, 0);
    g_cases++;
    if (status) {
        g_failed++;
        printf("  FAILED: %s\n", name);
    }
}

static int finish(const char *name)
{
    printf("%s: %d cases, %d failed\n", name, g_cases, g_failed);
    return g_failed != 0;
}
