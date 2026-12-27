/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 HSgod & Prism5 Contributors
 *
 * Best-effort fatal-signal recorder for the injected game process. The handler
 * writes a compact record with write(2), then chains to the game's prior
 * handler so Unreal/Sony crash handling still runs.
 */
#include "crash_capture.h"

#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#ifdef __PROSPERO__
#include <fcntl.h>
#include <ucontext.h>

typedef struct OptiCrashSignalSlot {
    int               signo;
    struct sigaction  previous;
    uint8_t           installed;
} OptiCrashSignalSlot;

static const int k_crash_signals[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE };
static OptiCrashSignalSlot g_slots[sizeof(k_crash_signals) / sizeof(k_crash_signals[0])];
static volatile sig_atomic_t g_crash_fd = -1;

static size_t append_text(char *dst, size_t at, size_t cap, const char *text) {
    while (*text && at < cap) dst[at++] = *text++;
    return at;
}

static size_t append_hex(char *dst, size_t at, size_t cap, uint64_t value) {
    static const char digits[] = "0123456789abcdef";
    char rev[16];
    size_t n = 0u;
    do {
        rev[n++] = digits[value & 15u];
        value >>= 4;
    } while (value && n < sizeof(rev));
    while (n && at < cap) dst[at++] = rev[--n];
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

static uint64_t crash_pc(void *context) {
#if defined(__x86_64__) && defined(__FreeBSD__)
    const ucontext_t *uc = (const ucontext_t *)context;
    return uc ? (uint64_t)uc->uc_mcontext.mc_rip : 0u;
#else
    (void)context;
    return 0u;
#endif
}

static OptiCrashSignalSlot *find_slot(int signo) {
    size_t i;
    for (i = 0u; i < sizeof(g_slots) / sizeof(g_slots[0]); ++i) {
        if (g_slots[i].signo == signo) return &g_slots[i];
    }
    return NULL;
}

static void crash_signal_handler(int signo, siginfo_t *info, void *context) {
    OptiCrashSignalSlot *slot = find_slot(signo);
    const int fd = (int)g_crash_fd;
    if (fd >= 0) {
        char line[160];
        size_t at = 0u;
        const uintptr_t addr = (info != NULL) ? (uintptr_t)info->si_addr : 0u;
        at = append_text(line, at, sizeof(line), "PRISM5_FATAL signal=");
        at = append_dec(line, at, sizeof(line), (unsigned)signo);
        at = append_text(line, at, sizeof(line), " code=");
        at = append_dec(line, at, sizeof(line), (unsigned)((info != NULL) ? info->si_code : 0));
        at = append_text(line, at, sizeof(line), " addr=0x");
        at = append_hex(line, at, sizeof(line), (uint64_t)addr);
        at = append_text(line, at, sizeof(line), " pc=0x");
        at = append_hex(line, at, sizeof(line), crash_pc(context));
        at = append_text(line, at, sizeof(line), "\n");
        (void)write(fd, line, at);
    }

    if (slot && slot->installed) {
        const struct sigaction *old = &slot->previous;
        if ((old->sa_flags & SA_SIGINFO) != 0) {
            if (old->sa_sigaction && old->sa_sigaction != crash_signal_handler) {
                old->sa_sigaction(signo, info, context);
                return;
            }
        } else if (old->sa_handler != SIG_DFL && old->sa_handler != SIG_IGN && old->sa_handler) {
            old->sa_handler(signo);
            return;
        }
        (void)sigaction(signo, old, NULL);
        (void)kill(getpid(), signo);
    }
}

int opti_crash_capture_install(const char *path) {
    struct sigaction action;
    size_t i;
    int fd;
    if (!path || !path[0]) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return -1;
    g_crash_fd = (sig_atomic_t)fd;
    memset(&action, 0, sizeof(action));
    sigemptyset(&action.sa_mask);
    action.sa_sigaction = crash_signal_handler;
    action.sa_flags = SA_SIGINFO | SA_RESETHAND;
    for (i = 0u; i < sizeof(k_crash_signals) / sizeof(k_crash_signals[0]); ++i) {
        g_slots[i].signo = k_crash_signals[i];
        if (sigaction(g_slots[i].signo, &action, &g_slots[i].previous) == 0) {
            g_slots[i].installed = 1u;
        }
    }
    return 0;
}

void opti_crash_capture_uninstall(void) {
    size_t i;
    for (i = 0u; i < sizeof(g_slots) / sizeof(g_slots[0]); ++i) {
        if (g_slots[i].installed) {
            struct sigaction current;
            if (sigaction(g_slots[i].signo, NULL, &current) == 0 &&
                (current.sa_flags & SA_SIGINFO) != 0 &&
                current.sa_sigaction == crash_signal_handler) {
                (void)sigaction(g_slots[i].signo, &g_slots[i].previous, NULL);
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
