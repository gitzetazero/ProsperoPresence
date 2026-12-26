/* See tile.h. Done the way John Törnblom's websrv and ftpsrv and itsPLK's
 * PS5 Payload Manager (all GPL-3.0) add theirs. */
#include "tile.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <ps5/kernel.h>

#define TITLE_ID "PRSP00001"
#define APP_DIR  "/user/app/" TITLE_ID

#define INCLUDE_FILE(name, file)                                       \
    __asm__(".section .rodata\n.global " #name "\n.global " #name      \
            "_end\n.align 16\n" #name ":\n.incbin \"" file "\"\n" #name \
            "_end:\n.byte 0\n.previous\n");                            \
    extern const uint8_t name[], name##_end[]

INCLUDE_FILE(tile_param, "tile/param.json");
INCLUDE_FILE(tile_icon, "tile/icon0.png");

int sceAppInstUtilInitialize(void);
int sceAppInstUtilTerminate(void);
int sceAppInstUtilAppInstallAll(void *);

static int same(const char *path, const uint8_t *data, size_t len) {
    uint8_t buf[1024];
    size_t n;
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return 0;
    }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (n > len || memcmp(buf, data, n) != 0) {
            fclose(f);
            return 0;
        }
        data += n;
        len -= n;
    }
    fclose(f);
    return len == 0;
}

static int save(const char *path, const uint8_t *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }
    int ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok ? 0 : -1;
}

static int make_dir(const char *path) {
    return mkdir(path, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

static int register_app(void) {
    /* sceAppInstUtilAppInstallTitleDir, which the SDK has no name for. */
    int (*install_dir)(const char *, const char *, void *) = NULL;
    uint32_t handle;
    if (kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &handle) == 0) {
        install_dir = (void *)kernel_dynlib_resolve(-1, handle, "Wudg3Xe3heE");
    }
    return install_dir != NULL ? install_dir(TITLE_ID, "/user/app/", NULL) : sceAppInstUtilAppInstallAll(NULL);
}

int tile_install(void) {
    static const char param[] = APP_DIR "/sce_sys/param.json", icon[] = APP_DIR "/sce_sys/icon0.png";
    size_t param_len = (size_t)(tile_param_end - tile_param), icon_len = (size_t)(tile_icon_end - tile_icon);
    if (same(param, tile_param, param_len) && same(icon, tile_icon, icon_len)) {
        return 0;
    }
    if (sceAppInstUtilInitialize() != 0) {
        return -1;
    }
    int result = -1;
    if (make_dir(APP_DIR) == 0 && make_dir(APP_DIR "/sce_sys") == 0 && save(icon, tile_icon, icon_len) == 0 &&
        save(param, tile_param, param_len) == 0) {
        result = register_app() == 0 ? 1 : -1;
        if (result < 0) {
            remove(param); /* so that it's tried again next time */
        }
    }
    sceAppInstUtilTerminate();
    return result;
}
