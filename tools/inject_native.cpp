/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "native_protocol.h"
#include "rest.h"
#include "stable_shellui_injector.hpp"
#include <cerrno>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/thr.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>
#include <time.h>
#include <unistd.h>
extern "C" {
#include "pt.h"
int hltb_export_catalog(void);
#ifdef HLTB_NATIVE_WATCHER
void hltb_watcher_run(pid_t shellui_pid);
#endif
}
#ifdef HLTB_RENDER_PROBE
#include "render_probe_blob.h"
#define shell_native_blob render_probe_blob
#else
#include "shell_native_blob.h"
#endif
#ifdef HLTB_NATIVE_SUPERVISOR
/* A freshly restarted ShellUI can take a while to produce its hook requests. */
#define HLTB_REQUEST_POLLS 300
static long monotonic_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static long wall_clock_ms() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
#else
#define HLTB_REQUEST_POLLS 50
#endif
struct undo_record {
    hltb_native_request q;
    uint32_t size;
    unsigned char original[16];
};
static bool write_code(pid_t pid, uint64_t addr, const void *buf, size_t size) {
    uint64_t page = addr & ~UINT64_C(0x3fff);
    size_t len = ((addr + size + 0x3fff) & ~UINT64_C(0x3fff)) - page;
    if (kernel_mprotect(pid, page, len, PROT_READ | PROT_WRITE | PROT_EXEC))
        return false;
    int rc = mdbg_copyin(pid, buf, addr, size);
    if (rc)
        rc = pt_copyin(pid, buf, addr, size);
    int restore = kernel_mprotect(pid, page, len, PROT_READ | PROT_EXEC);
    unsigned char verify[64];
    if (rc || restore || size > sizeof verify)
        return false;
    int read_rc = mdbg_copyout(pid, addr, verify, size);
    if (read_rc)
        read_rc = pt_copyout(pid, addr, verify, size);
    return !read_rc && !std::memcmp(verify, buf, size);
}
#ifdef HLTB_NATIVE_SUPERVISOR
static void supervisor_log(const char *format, ...);
#define PATCH_LOG(...) (std::printf(__VA_ARGS__), supervisor_log(__VA_ARGS__))
#else
#define PATCH_LOG(...) std::printf(__VA_ARGS__)
#endif
static bool patch(pid_t pid, const char *path, bool remove) {
    hltb_native_request q{};
    undo_record undo{};
    FILE *f = nullptr;
    char undo_path[128];
    std::snprintf(undo_path, sizeof undo_path, "%s.undo", path);
    if (remove) {
        f = std::fopen(undo_path, "rb");
        if (!f)
            return false;
        bool ok = std::fread(&undo, 1, sizeof undo, f) == sizeof undo;
        std::fclose(f);
        if (!ok)
            return false;
        q = undo.q;
    } else {
        /* An existing undo record is recovery data: never truncate it. */
        if (access(undo_path, F_OK) == 0) {
            PATCH_LOG("install refused: existing undo record %s\n", undo_path);
            return false;
        }
        for (int i = 0; i < HLTB_REQUEST_POLLS; i++) {
            f = std::fopen(path, "rb");
            if (f)
                break;
            usleep(100000);
        }
        if (!f) {
            PATCH_LOG("no hook request from renderer: %s\n", path);
            return false;
        }
        bool ok = std::fread(&q, 1, sizeof q, f) == sizeof q;
        std::fclose(f);
        if (!ok)
            return false;
    }
    if (q.magic != HLTB_NATIVE_MAGIC || q.pid != pid ||
        (q.kind != 1 && q.kind != 2 && q.kind != 3) || q.method < 0x10000 || q.hook < 0x10000 ||
        q.trampoline < 0x10000)
        return false;
    uint64_t auth = kernel_get_ucred_authid(getpid());
    if (!auth || kernel_set_ucred_authid(getpid(), UINT64_C(0x4800000000010003)))
        return false;
    bool ok = false;
    int attach_rc = pt_attach(pid);
    if (attach_rc == 0) {
        unsigned char b[16],
            jump[16] = {0xff, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x90, 0x90};
        std::memcpy(jump + 6, &q.hook, 8);
        size_t size = q.kind == 1 ? 14 : 16;
        int read_rc = mdbg_copyout(pid, q.method, b, sizeof b);
        if (read_rc)
            read_rc = pt_copyout(pid, q.method, b, sizeof b);
        if (!read_rc) {
            if (remove) {
                if (undo.size == size && !std::memcmp(b, jump, size))
                    ok = write_code(pid, q.method, undo.original, size);
            } else {
                unsigned char t[64] = {0};
                size_t tsize = 0;
                bool valid = false;
                if (q.kind == 1 && !std::memcmp(b, "\x55\x48\x89\xe5\x80\x3d", 6) && b[10] == 0 &&
                    !std::memcmp(b + 11, "\x48\x89\xf9", 3)) {
                    int32_t disp;
                    std::memcpy(&disp, b + 6, 4);
                    uint64_t cmp = q.method + 11 + disp, back = q.method + 14;
                    const unsigned char begin[] = {0x55, 0x48, 0x89, 0xe5, 0x49, 0xbb};
                    std::memcpy(t, begin, 6);
                    std::memcpy(t + 6, &cmp, 8);
                    const unsigned char mid[] = {0x41, 0x80, 0x3b, 0, 0x48, 0x89, 0xf9,
                                                 0xff, 0x25, 0,    0, 0,    0};
                    std::memcpy(t + 14, mid, sizeof mid);
                    std::memcpy(t + 27, &back, 8);
                    tsize = 35;
                    valid = true;
                } else if (q.kind == 1 &&
                           !std::memcmp(b, "\x55\x48\x89\xe5\x41\x56\x53\x80\x3d", 9) &&
                           b[13] == 0) {
                    // ReactTextShadowNode.UpdateLabel: relocate its RIP-relative guard.
                    int32_t disp;
                    std::memcpy(&disp, b + 9, 4);
                    uint64_t cmp = q.method + 14 + disp, back = q.method + 14;
                    std::memcpy(t, b, 7);
                    t[7] = 0x49;
                    t[8] = 0xbb;
                    std::memcpy(t + 9, &cmp, 8);
                    const unsigned char mid[] = {0x41, 0x80, 0x3b, 0, 0xff, 0x25, 0, 0, 0, 0};
                    std::memcpy(t + 17, mid, sizeof mid);
                    std::memcpy(t + 27, &back, 8);
                    tsize = 35;
                    valid = true;
                } else if (q.kind == 3 &&
                           !std::memcmp(
                               b,
                               "\x55\x48\x89\xe5\x41\x57\x41\x56\x53\x50\x48\x8b\x07\x49\x89\xd6",
                               16)) {
                    std::memcpy(t, b, 16);
                    const unsigned char absjmp[] = {0xff, 0x25, 0, 0, 0, 0};
                    std::memcpy(t + 16, absjmp, 6);
                    uint64_t back = q.method + 16;
                    std::memcpy(t + 22, &back, 8);
                    tsize = 30;
                    valid = true;
                } else if (q.kind == 2 &&
                           !std::memcmp(
                               b,
                               "\x55\x48\x8b\xec\x48\x83\xec\x60\x4c\x89\x6d\xe8\x4c\x89\x75\xf0",
                               16)) {
                    std::memcpy(t, b, 16);
                    const unsigned char absjmp[] = {0xff, 0x25, 0, 0, 0, 0};
                    std::memcpy(t + 16, absjmp, 6);
                    uint64_t back = q.method + 16;
                    std::memcpy(t + 22, &back, 8);
                    tsize = 30;
                    valid = true;
                }
                if (valid) {
                    undo.q = q;
                    undo.size = size;
                    std::memcpy(undo.original, b, sizeof b);
                    f = std::fopen(undo_path, "wb");
                    bool saved = false;
                    if (f) {
                        saved = std::fwrite(&undo, 1, sizeof undo, f) == sizeof undo;
                        std::fclose(f);
                    }
                    if (saved && write_code(pid, q.trampoline, t, tsize)) {
                        ok = write_code(pid, q.method, jump, size);
                        if (!ok)
                            (void)write_code(pid, q.method, b, size);
                    }
                }
            }
        } else
            PATCH_LOG("method read failed kind=%u rc=%d errno=%d\n", q.kind, read_rc, errno);
        bool detached = pt_detach(pid, 0) == 0;
        ok = ok && detached;
        // Let the target leave its debug stop before the next independent attach.
        usleep(100000);
    } else
        PATCH_LOG("attach failed kind=%u rc=%d errno=%d\n", q.kind, attach_rc, errno);
    bool restored = kernel_set_ucred_authid(getpid(), auth) == 0;
    ok = ok && restored;
    if (ok && remove)
        unlink(undo_path);
    PATCH_LOG("%s kind=%u method=%lx verified=%d\n", remove ? "restore" : "install", q.kind,
                (unsigned long)q.method, ok);
    std::fflush(stdout);
    return ok;
}
#ifdef HLTB_NATIVE_SUPERVISOR

static void supervisor_log(const char *format, ...) {
    FILE *f = std::fopen("/system_tmp/hltb-supervisor.log", "a");
    if (!f)
        return;
    if (std::ftell(f) > 32768 && ftruncate(fileno(f), 0)) {
        std::fclose(f);
        return;
    }

    va_list args;
    va_start(args, format);
    std::vfprintf(f, format, args);
    va_end(args);

    std::fclose(f);
}

static pid_t find_shellui_pid() {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t bytes = 0;
    if (sysctl(mib, 4, nullptr, &bytes, nullptr, 0))
        return 0;

    auto *buf = static_cast<char *>(std::malloc(bytes));
    if (!buf)
        return 0;

    if (sysctl(mib, 4, buf, &bytes, nullptr, 0)) {
        std::free(buf);
        return 0;
    }

    pid_t found = 0;
    for (size_t off = 0; off + sizeof(int) <= bytes;) {
        auto *k = reinterpret_cast<kinfo_proc *>(buf + off);
        if (k->ki_structsize <= 0 || off + k->ki_structsize > bytes)
            break;
        if (!std::strcmp(k->ki_comm, "SceShellUI")) {
            found = k->ki_pid;
            break;
        }
        off += k->ki_structsize;
    }
    std::free(buf);
    return found;
}

static bool process_still_exists(pid_t pid) {
    if (pid <= 0)
        return false;
    if (kill(pid, 0) == 0)
        return true;
    return errno != ESRCH;
}

/*
 * Startup recovery: remove only valid undo/request records belonging to
 * another PID that is confirmed dead. Never touch the current or a live PID.
 */
static void cleanup_stale_records(pid_t current_pid) {
    const char *paths[] = {HLTB_NATIVE_TEXT, HLTB_NATIVE_UPDATE};
#ifdef HLTB_RENDER_PROBE
    const uint32_t expected_kinds[] = {3, 0};
#else
    const uint32_t expected_kinds[] = {1, 2};
#endif

    for (size_t i = 0; i < 2; ++i) {
        if (!expected_kinds[i])
            continue;

        const char *path = paths[i];
        char undo_path[160];
        std::snprintf(undo_path, sizeof undo_path, "%s.undo", path);

        undo_record undo{};
        hltb_native_request request{};

        bool have_undo = false;
        bool have_request = false;

        FILE *f = std::fopen(undo_path, "rb");
        if (f) {
            have_undo = true;
            bool valid = std::fread(&undo, 1, sizeof undo, f) == sizeof undo;
            std::fclose(f);

            if (!valid || undo.q.magic != HLTB_NATIVE_MAGIC ||
                undo.q.pid <= 0 || undo.q.kind != expected_kinds[i] ||
                undo.size != (undo.q.kind == 1 ? 14u : 16u)) {
                supervisor_log("preserving invalid undo record for PID=%d\n", 0);
                continue;
            }
        } else if (errno != ENOENT) {
            supervisor_log("cannot inspect undo record for PID=%d\n", 0);
            continue;
        }

        f = std::fopen(path, "rb");
        if (f) {
            have_request = true;
            bool valid = std::fread(&request, 1, sizeof request, f) == sizeof request;
            std::fclose(f);

            if (!valid || request.magic != HLTB_NATIVE_MAGIC ||
                request.pid <= 0 || request.kind != expected_kinds[i]) {
                supervisor_log("preserving invalid request record for PID=%d\n", 0);
                continue;
            }
        } else if (errno != ENOENT) {
            supervisor_log("cannot inspect request record for PID=%d\n", 0);
            continue;
        }

        if (!have_undo && !have_request)
            continue;

        pid_t recorded_pid = have_undo ? undo.q.pid : request.pid;

        /* Both files, when present, must describe the same target. */
        if (have_undo && have_request && undo.q.pid != request.pid) {
            supervisor_log("preserving mismatched handoff records for PID=%d\n",
                           recorded_pid);
            continue;
        }

        if (recorded_pid == current_pid || process_still_exists(recorded_pid))
            continue;

        /* Recheck immediately before removing either file. */
        if (process_still_exists(recorded_pid))
            continue;

        bool undo_removed = !have_undo || unlink(undo_path) == 0;
        bool request_removed = !have_request || unlink(path) == 0;

        if (undo_removed && request_removed) {
            supervisor_log("removed stale handoff records for dead PID=%d\n",
                           recorded_pid);
        } else {
            supervisor_log("stale-record cleanup incomplete for PID=%d\n",
                           recorded_pid);
        }
    }
}

/* Refuse injection if any handoff or recovery path remains unexplained. */
static bool native_handoff_paths_clear() {
    const char *paths[] = {HLTB_NATIVE_TEXT, HLTB_NATIVE_UPDATE};

    for (const char *path : paths) {
        char undo_path[160];
        std::snprintf(undo_path, sizeof undo_path, "%s.undo", path);

        const char *check_paths[] = {path, undo_path};
        for (const char *check : check_paths) {
            if (access(check, F_OK) == 0) {
                supervisor_log("installation blocked by existing file: %s\n", check);
                return false;
            }
            if (errno != ENOENT) {
                supervisor_log("installation blocked: cannot inspect handoff path\n", 0);
                return false;
            }
        }
    }

    return true;
}

/* One injection attempt for a newly discovered ShellUI PID. */
static bool injection_retry_safe;

static bool install_for_shellui(pid_t pid) {
    injection_retry_safe = false;
    if (!native_handoff_paths_clear()) {
        supervisor_log("refusing injection because handoff/recovery files remain for PID=%d\n",
                       pid);
        return false;
    }
    unlink("/system_tmp/hltb-native.enable");

    auto r = common_fps::ps5::inject_shellui_stable(
        pid, shell_native_blob, sizeof shell_native_blob);

    injection_retry_safe =
        common_fps::ps5::stable_injection_retry_safe(r);
    supervisor_log("inject pid=%d failure=%s attach=%d pthread-resolved=%d mapped=%d "
                   "imports=%u unresolved=%u first=%s pthread-ok=%d pthread-rc=%d "
                   "detach=%d auth-restored=%d retry-safe=%d\n",
                   pid,
                   common_fps::ps5::stable_injection_failure_name(r.failure),
                   r.attached, r.pthread_create_resolved, r.elf_loaded,
                   r.imports_resolved, r.imports_unresolved,
                   r.first_unresolved ? r.first_unresolved : "-",
                   r.pthread_create_ok, r.pthread_create_rc, r.detached,
                   r.auth_restored, injection_retry_safe);
    if (!r.attached) {
        supervisor_log("attach refused for pid=%d errno=%d (%s)\n", pid, r.attach_errno,
                       std::strerror(r.attach_errno));
        return false;
    }
    if (r.failure != common_fps::ps5::StableInjectionFailure::None ||
        !r.pthread_create_ok || !r.detached || !r.auth_restored) {
        supervisor_log("injection failed for pid=%d at stage=%s\n", pid,
                       common_fps::ps5::stable_injection_failure_name(r.failure));
        return false;
    }

    if (!patch(pid, HLTB_NATIVE_TEXT, false)) {
        supervisor_log("text hook installation failed for pid=%d\n", pid);
        return false;
    }

    /* The request is consumed; keep the undo record for recovery. */
    if (unlink(HLTB_NATIVE_TEXT) != 0) {
        supervisor_log("could not remove consumed text request for pid=%d\n", pid);
        (void)patch(pid, HLTB_NATIVE_TEXT, true);
        return false;
    }

#ifndef HLTB_RENDER_PROBE
    if (!patch(pid, HLTB_NATIVE_UPDATE, false)) {
        (void)patch(pid, HLTB_NATIVE_TEXT, true);
        supervisor_log("update hook installation failed for pid=%d\n", pid);
        return false;
    }

    if (unlink(HLTB_NATIVE_UPDATE) != 0) {
        supervisor_log("could not remove consumed update request for pid=%d\n", pid);
        (void)patch(pid, HLTB_NATIVE_UPDATE, true);
        (void)patch(pid, HLTB_NATIVE_TEXT, true);
        return false;
    }
#endif

    FILE *enabled = std::fopen("/system_tmp/hltb-native.enable", "w");
    if (!enabled) {
        supervisor_log("could not enable annotations for pid=%d\n", pid);
        return false;
    }
    std::fclose(enabled);
    supervisor_log("native hooks enabled for ShellUI pid=%d\n", pid);
    return true;
}

/* A second copy of hltb.elf must not race the first one to inject. The lock is
 * released by the kernel when the holder exits. Return -1 on lock errors so
 * an inability to establish singleton ownership can never fail open. */
static int single_instance() {
    int fd = open("/system_tmp/hltb-supervisor.lock", O_RDWR | O_CREAT, 0600);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB)) {
        int err = errno;
        close(fd);
        errno = err;
        return (err == EWOULDBLOCK || err == EAGAIN) ? 0 : -1;
    }
    return fd; /* Keep the descriptor open to hold the lock. */
}

extern "C" int sceKernelSendNotificationRequest(int, void *, size_t, int);

/* On-screen message, so a launch is visible without reading any log. */
static void notify(const char *message) {
    static struct {
        char reserved[45];
        char text[3075];
    } request;
    std::snprintf(request.text, sizeof request.text, "%s", message);
    sceKernelSendNotificationRequest(0, &request, sizeof request, 0);
}

static int run_shellui_supervisor() {
    /* Payload managers list this instead of the generic "payload.elf". */
    syscall(SYS_thr_set_name, -1, "questlamp.elf");

    int instance_lock = single_instance();
    if (instance_lock == 0) {
        std::puts("HLTB supervisor is already running");
        notify("QuestLamp is already running. Restart the console to load a new build.");
        return 0;
    }
    if (instance_lock < 0) {
        supervisor_log("cannot acquire supervisor lock: errno=%d (%s)\n", errno,
                       std::strerror(errno));
        std::puts("QuestLamp could not verify singleton ownership");
        notify("QuestLamp could not start safely. See hltb-supervisor.log.");
        return 1;
    }

    pid_t active_pid = 0;
    bool attempted = false;
    bool installed = false;
    unsigned safe_failures = 0;
    struct hltb_rest rest{};

    supervisor_log("supervisor started; process pid=%d\n", getpid());

    for (;;) {
        pid_t current_pid = find_shellui_pid();

        if (!current_pid) {
            sleep(2);
            continue;
        }

        if (current_pid != active_pid) {
            if (active_pid && process_still_exists(active_pid)) {
                /* Do not overwrite undo records while the previous target lives. */
                sleep(2);
                continue;
            }

            /* A replacement ShellUI shows up in the process list before Mono and
             * its UI assemblies are ready. Only one attempt is made per PID, so
             * wait for it to settle first. */
            if (active_pid) {
                struct hltb_shellui_settle settle{};
                pid_t settled_pid = 0;
                for (;;) {
                    pid_t seen_pid = find_shellui_pid();
                    if (hltb_shellui_settle_step(&settle, active_pid, seen_pid,
                                                 wall_clock_ms())) {
                        settled_pid = seen_pid;
                        break;
                    }
                    sleep(1);
                }
                if (settled_pid != find_shellui_pid())
                    continue;
                supervisor_log("ShellUI pid=%d settled for %d seconds\n",
                               static_cast<int>(settled_pid),
                               HLTB_SHELLUI_SETTLE_SECS);
            }

            cleanup_stale_records(current_pid);

            active_pid = current_pid;
            attempted = false;
            installed = false;
            safe_failures = 0;
            supervisor_log("discovered ShellUI pid=%d\n", active_pid);
        }

        if (!attempted) {
            /* Do not attach a debugger while the console is going to sleep. */
            if (hltb_rest_step(&rest, hltb_rest_pending(), 0, monotonic_ms())) {
                sleep(1);
                continue;
            }
#ifndef HLTB_RENDER_PROBE
            /* Nothing in ShellUI has been touched yet, so this can be retried. */
            if (hltb_export_catalog()) {
                supervisor_log("catalog export failed for ShellUI pid=%d; retrying\n", active_pid);
                sleep(10);
                continue;
            }
#endif
            /* Retry only failures known to precede target modification. */
            attempted = true;
            installed = install_for_shellui(active_pid);
            if (!installed && injection_retry_safe) {
                attempted = false;
                if (++safe_failures == 6)
                    notify("QuestLamp cannot initialize ShellUI yet. Still retrying.");
                supervisor_log("safe retry for ShellUI pid=%d failures=%u\n",
                               active_pid, safe_failures);
                sleep(safe_failures < 6 ? 10 : 60);
                continue;
            }
            notify(installed ? "QuestLamp loaded"
                             : "QuestLamp failed to load. See hltb-supervisor.log");
        }

        /* A failed attempt must never fall through into the watcher. */
        if (!installed) {
            sleep(2);
            continue;
        }

        hltb_watcher_run(active_pid);

        if (!process_still_exists(active_pid)) {
            supervisor_log("ShellUI exited; waiting for replacement pid=%d\n", active_pid);
            continue;
        }

        if (access("/system_tmp/hltb-native.enable", F_OK) != 0) {
            supervisor_log("native enable marker removed; stopping pid=%d\n", active_pid);
            return 0;
        }

        /* Unexpected watcher exit: do not reinject into this same process. */
        supervisor_log("watcher stopped unexpectedly; supervisor exiting pid=%d\n", active_pid);
        return 1;
    }
}

int main() {
    return run_shellui_supervisor();
}

#else

int main() {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t size = 0;
    pid_t pid = 0;
    if (sysctl(mib, 4, nullptr, &size, nullptr, 0))
        return 1;
    auto *buf = static_cast<char *>(std::malloc(size));
    if (!buf)
        return 1;
    if (sysctl(mib, 4, buf, &size, nullptr, 0)) {
        std::free(buf);
        return 1;
    }
    for (size_t off = 0; off + sizeof(int) <= size;) {
        auto *k = reinterpret_cast<kinfo_proc *>(buf + off);
        if (k->ki_structsize <= 0 || off + k->ki_structsize > size)
            break;
        if (!std::strcmp(k->ki_comm, "SceShellUI"))
            pid = k->ki_pid;
        off += k->ki_structsize;
    }
    std::free(buf);
    if (!pid)
        return 1;
#ifdef HLTB_NATIVE_REMOVE
    // Let the frame callback dispose its sibling labels before restoring hooks.
#ifndef HLTB_RENDER_PROBE
    unlink("/system_tmp/hltb-native.enable");
    usleep(400000);
#endif
    bool a = patch(pid, HLTB_NATIVE_TEXT, true);
#ifdef HLTB_RENDER_PROBE
    if (a)
        unlink(HLTB_NATIVE_TEXT);
    return a ? 0 : 1;
#else
    bool b = patch(pid, HLTB_NATIVE_UPDATE, true);
    return a && b ? 0 : 1;
#endif
#else
#ifdef HLTB_NATIVE_RETRY
    if (!patch(pid, HLTB_NATIVE_TEXT, false))
        return 1;
    if (!patch(pid, HLTB_NATIVE_UPDATE, false)) {
        (void)patch(pid, HLTB_NATIVE_TEXT, true);
        return 1;
    }
    return 0;
#endif
#ifndef HLTB_NATIVE_REPLACE
    char marker[128] = {0};
    FILE *f = std::fopen(HLTB_NATIVE_LOG, "r");
    if (f) {
        std::fgets(marker, sizeof marker, f);
        std::fclose(f);
        int prev = 0;
        if (std::sscanf(marker, "entered pid=%d", &prev) == 1 && prev == pid) {
            std::puts("Native payload already resident; refusing duplicate");
            return 1;
        }
    }
#else
    // Replacement is permitted only after the old hooks have been restored.
    if (access(HLTB_NATIVE_TEXT ".undo", F_OK) == 0 ||
        access(HLTB_NATIVE_UPDATE ".undo", F_OK) == 0) {
        std::puts("Restore previous native hooks first");
        return 1;
    }
#endif
#ifndef HLTB_RENDER_PROBE
    if (hltb_export_catalog())
        return 1;
#endif
    unlink(HLTB_NATIVE_TEXT);
    unlink(HLTB_NATIVE_UPDATE);
#ifndef HLTB_RENDER_PROBE
    unlink("/system_tmp/hltb-native.enable");
#endif
    auto r =
        common_fps::ps5::inject_shellui_stable(pid, shell_native_blob, sizeof shell_native_blob);
    std::printf("native inject pid=%d attach=%d mapped=%d imports=%u unresolved=%u thread=%d "
                "detach=%d auth-restored=%d\n",
                pid, r.attached, r.elf_loaded, r.imports_resolved, r.imports_unresolved,
                r.pthread_create_ok, r.detached, r.auth_restored);
    std::fflush(stdout);
    if (!r.pthread_create_ok)
        return 1;
    if (!patch(pid, HLTB_NATIVE_TEXT, false))
        return 1;
#ifndef HLTB_RENDER_PROBE
    if (!patch(pid, HLTB_NATIVE_UPDATE, false)) {
        (void)patch(pid, HLTB_NATIVE_TEXT, true);
        return 1;
    }
#endif
#ifdef HLTB_NATIVE_AUTOSTART
    FILE *enabled = std::fopen("/system_tmp/hltb-native.enable", "w");
    if (!enabled) {
        std::perror("enable native annotations");
        return 1;
    }
    std::fclose(enabled);
    std::puts("HowLongToBeat native annotations enabled");
    std::fflush(stdout);
#ifdef HLTB_NATIVE_WATCHER
    hltb_watcher_run(pid);
#endif
#else
    std::puts("Native observer online; rendering remains disabled for inspection");
#endif
    return 0;
#endif
}
#endif /* HLTB_NATIVE_SUPERVISOR */
