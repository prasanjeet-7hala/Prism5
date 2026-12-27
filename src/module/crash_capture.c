/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 HSgod & Prism5 Contributors
 *
 * Best-effort fatal-signal recorder for the injected game process. The PS5
 * payload SDK exposes the classic signal() interface, so this records the
 * signal number and PID, then chains to the game's prior handler.
 */
#include "crash_capture.h"

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#ifdef __PROSPERO__
#include <fcntl.h>

typedef void (*OptiCrashHandler)(int);

typedef struct OptiCrashSignalSlot {
    int              signo;
    OptiCrashHandler previous;
    uint8_t          installed;
} OptiCrashSignalSlot;

static const int k_crash_signals[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE };
static OptiCrashSignalSlot g_slots[sizeof(k_crash_signals) / sizeof(k_crash_signals[0])];
static volatile sig_atomic_t g_crash_fd = -1;

static size_t append_text(char *dst, size_t at, size_t cap, const char *text) {
    while (*text && at < cap) dst[at++] = *text++;
    return at;
}

static size_t append_dec(char *dst, size_t at, size_t cap, unsigned value) {
    char rev[10];
    size_t n = 0u;
    do {
        rev[n++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value && n < sizeof(rev));
    while (n && at < cap) dst[at++] = rev[--n];
    return at;
}

static OptiCrashSignalSlot *find_slot(int signo) {
    size_t i;
    for (i = 0u; i < sizeof(g_slots) / sizeof(g_slots[0]); ++i) {
        if (g_slots[i].signo == signo) return &g_slots[i];
    }
    return NULL;
}

static void crash_signal_handler(int signo) {
    OptiCrashSignalSlot *slot = find_slot(signo);
    const int fd = (int)g_crash_fd;
    if (fd >= 0) {
        char line[96];
        size_t at = 0u;
        at = append_text(line, at, sizeof(line), "PRISM5_FATAL signal=");
        at = append_dec(line, at, sizeof(line), (unsigned)signo);
        at = append_text(line, at, sizeof(line), " pid=");
        at = append_dec(line, at, sizeof(line), (unsigned)getpid());
        at = append_text(line, at, sizeof(line), "\n");
        (void)write(fd, line, at);
    }

    if (slot && slot->installed) {
        const OptiCrashHandler old = slot->previous;
        (void)signal(signo, old);
        if (old == SIG_DFL) {
            (void)kill(getpid(), signo);
        } else if (old != SIG_IGN && old != SIG_ERR && old != crash_signal_handler) {
            old(signo);
        }
    }
}

int opti_crash_capture_install(const char *path) {
    size_t i;
    size_t installed = 0u;
    int fd;
    if (!path || !path[0]) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return -1;
    g_crash_fd = (sig_atomic_t)fd;
    for (i = 0u; i < sizeof(k_crash_signals) / sizeof(k_crash_signals[0]); ++i) {
        g_slots[i].signo = k_crash_signals[i];
        g_slots[i].previous = signal(g_slots[i].signo, crash_signal_handler);
        if (g_slots[i].previous != SIG_ERR) {
            g_slots[i].installed = 1u;
            ++installed;
        }
    }
    if (installed == 0u) {
        close(fd);
        g_crash_fd = -1;
        return -1;
    }
    return 0;
}

void opti_crash_capture_uninstall(void) {
    size_t i;
    for (i = 0u; i < sizeof(g_slots) / sizeof(g_slots[0]); ++i) {
        if (g_slots[i].installed) {
            const OptiCrashHandler current = signal(g_slots[i].signo, SIG_IGN);
            if (current == crash_signal_handler) {
                (void)signal(g_slots[i].signo, g_slots[i].previous);
            } else if (current != SIG_ERR) {
                (void)signal(g_slots[i].signo, current);
            }
            g_slots[i].installed = 0u;
        }
    }
    if (g_crash_fd >= 0) close((int)g_crash_fd);
    g_crash_fd = -1;
}
#else
int opti_crash_capture_install(const char *path) {
    (void)path;
    return 0;
}

void opti_crash_capture_uninstall(void) {}
#endif