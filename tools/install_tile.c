/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One-time payload: adds the QuestLamp dashboard tile under /user only. */
#include <errno.h>
#include <fcntl.h>
#include <ps5/kernel.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TILE_ID "PPSA99777"
#define APP_DIR "/user/app/" TILE_ID
#define DASHBOARD_FILE "/user/hltb/dashboard-tile.txt"

int sceAppInstUtilInitialize(void);
int sceAppInstUtilAppInstallTitleDir(const char *, const char *, void *);
int sceKernelSendNotificationRequest(int, void *, size_t, int);

#include "tile_files.h"

static void notify(const char *text) {
    static struct {
        char reserved[45];
        char message[3075];
    } request;
    snprintf(request.message, sizeof request.message, "%s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof request, 0);
    puts(text);
}

static int path_exists(const char *path) {
    struct stat st;
    if (!lstat(path, &st))
        return 1;
    return errno == ENOENT ? 0 : -1;
}

static int write_file(const char *path, const void *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    int bad = fwrite(data, 1, size, f) != size;
    if (fclose(f))
        bad = 1;
    return bad ? -1 : 0;
}

static int write_dashboard_id(void) {
    static const char id[] = TILE_ID "\n";
    int fd = open(DASHBOARD_FILE, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return -1;
    size_t done = 0;
    while (done < sizeof id - 1) {
        ssize_t n = write(fd, id + done, sizeof id - 1 - done);
        if (n <= 0) {
            int err = errno;
            close(fd);
            unlink(DASHBOARD_FILE);
            errno = err;
            return -1;
        }
        done += (size_t)n;
    }
    if (close(fd)) {
        int err = errno;
        unlink(DASHBOARD_FILE);
        errno = err;
        return -1;
    }
    return 0;
}

static int restore_auth(pid_t pid, uint64_t authid) {
    return kernel_set_ucred_authid(pid, authid) != 0 ||
           kernel_get_ucred_authid(pid) != authid;
}

int main(void) {
    char message[160];
    int app_exists = path_exists(APP_DIR);
    int marker_exists = path_exists(DASHBOARD_FILE);
    if (app_exists < 0 || marker_exists < 0) {
        notify("QuestLamp tile: cannot inspect install paths. Nothing changed.");
        return 1;
    }
    if (app_exists || marker_exists) {
        notify("QuestLamp tile: install path already exists. Nothing changed.");
        return 1;
    }

    pid_t self = getpid();
    uint64_t authid = kernel_get_ucred_authid(self);
    if (!authid) {
        notify("QuestLamp tile: cannot read authorization. Nothing changed.");
        return 1;
    }
    if (mkdir(APP_DIR, 0755)) {
        snprintf(message, sizeof message,
                 "QuestLamp tile: cannot create app directory (errno %d)", errno);
        notify(message);
        return 1;
    }
    if (mkdir(APP_DIR "/sce_sys", 0755) ||
        write_file(APP_DIR "/sce_sys/param.json", tile_param, sizeof tile_param) ||
        write_file(APP_DIR "/sce_sys/icon0.png", tile_icon, sizeof tile_icon)) {
        snprintf(message, sizeof message,
                 "QuestLamp tile: cannot write tile files (errno %d); partial files may remain",
                 errno);
        notify(message);
        return 1;
    }

    if (kernel_set_ucred_authid(self, 0x4801000000000013UL)) {
        if (restore_auth(self, authid)) {
            notify("QuestLamp tile: failed to restore authorization; restart the console before continuing.");
            return 1;
        }
        notify("QuestLamp tile: cannot authorize installation. Tile files were written; install stopped.");
        return 1;
    }
    int rc = sceAppInstUtilInitialize();
    if (!rc)
        rc = sceAppInstUtilAppInstallTitleDir(TILE_ID, "/user/app/", 0);
    if (restore_auth(self, authid)) {
        notify("QuestLamp tile: failed to restore authorization; restart the console before continuing.");
        return 1;
    }
    if (rc) {
        snprintf(message, sizeof message, "QuestLamp tile: install failed (0x%x)", (unsigned)rc);
        notify(message);
        return 1;
    }

    if (mkdir("/user/hltb", 0755) && errno != EEXIST) {
        notify("QuestLamp tile added, but its dashboard ID could not be saved.");
        return 1;
    }
    if (write_dashboard_id()) {
        snprintf(message, sizeof message,
                 "QuestLamp tile added, but its dashboard ID could not be saved (errno %d)", errno);
        notify(message);
        return 1;
    }
    notify("QuestLamp tile added. Restart, then load QuestLamp.");
    return 0;
}
