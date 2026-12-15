/* Metroid Zero Mission Updater (MZMU00001): installs the game's new version while the game is closed.
 *
 * The system does not let a running app replace its own eboot.bin (0x8001000D: what broke Sonic Mania's
 * v0.5.0 and v0.5.1 updaters), so the game's updater (platform/pc/source/port_updater_console.c) only
 * unpacks the new VPK into ux0:data/mzm/update/pkg, writes update/install.txt, installs this small app,
 * opens it and closes. This app then:
 *   1. makes sure the game is closed;
 *   2. installs the new version over the old one with the system installer (see update());
 *   3. opens the game, which then uninstalls this app (as VSA does with its own updater).
 * The ROM, saves and settings are in ux0:data/mzm/, which neither touches. Log:
 * ux0:data/mzm/update-log.txt. Built by platform/pc/Makefile and shipped in the VPK as app0:helper/;
 * the same scheme as Sonic Mania's and VSA's updaters (pkg/: VSA's system installer code). */

#include <psp2/apputil.h>
#include <psp2/appmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/system_param.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <vita2d.h>

#include "pkg.h"

#define GAME_ID     "MZMV00001"
#define APP_DIR     "ux0:app/" GAME_ID
#define LOG_PATH    "ux0:data/mzm/update-log.txt"
#define UPDATE_PKG  "ux0:data/mzm/update/pkg"
#define UPDATE_MARK "ux0:data/mzm/update/install.txt"

#define C_BG     RGBA8(8, 14, 32, 255)
#define C_CARD   RGBA8(24, 40, 84, 255)
#define C_TRACK  RGBA8(12, 22, 50, 255)
#define C_ACCENT RGBA8(255, 150, 30, 255)
#define C_TEXT   RGBA8(255, 255, 255, 255)
#define C_MUTED  RGBA8(160, 180, 230, 255)
#define C_BAD    RGBA8(255, 110, 110, 255)

void log_line(const char *fmt, ...)
{
    SceUID fd = sceIoOpen(LOG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0)
        return;
    char line[256];
    int n = snprintf(line, sizeof(line), "[%u ms] ", (unsigned int)(sceKernelGetProcessTimeWide() / 1000));
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof(line) - n - 1, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(line) - 2)
        n = sizeof(line) - 2;
    line[n++] = '\n';
    sceIoWrite(fd, line, n);
    sceIoClose(fd);
}

static int exists(const char *path)
{
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

static volatile int done, failed;

/* The game unpacked the new version into UPDATE_PKG and wrote UPDATE_MARK: the system installer puts
 * it over the installed game, as VSA's updater does. Not an uninstall and a fresh install (which would
 * also refresh the LiveArea, as Sonic Mania's helper does): when the game has opened this app, deleting
 * the game from the system closes this app too (tested on 3.60: killed inside
 * scePromoterUtilityDeletePkg, with the old game already moved aside). An install that fails leaves
 * the installed game as it was. */
static int update(void)
{
    char title[16];
    if (pkg_title_id(UPDATE_PKG, title, sizeof(title)) < 0 || strcmp(title, GAME_ID) != 0 || !exists(UPDATE_PKG "/eboot.bin")) {
        log_line("update: nothing staged in " UPDATE_PKG);
        return -1;
    }
    /* The package header the system installer wants, made from the installed game's. */
    int ret = pkg_make_head_bin(UPDATE_PKG, APP_DIR "/sce_sys/package/head.bin");
    log_line("update: head.bin 0x%08X", ret);
    if (ret < 0)
        return ret;
    ret = pkg_promote(UPDATE_PKG);
    if (ret < 0) {
        ret = pkg_promote(UPDATE_PKG); /* once more */
        log_line("update: install again: 0x%08X", ret);
    }
    if (ret >= 0)
        pkg_remove_tree(UPDATE_PKG); /* the promoter moves it; clear what is left */
    return ret;
}

static int update_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    failed = update() < 0;
    done   = 1;
    return sceKernelExitDeleteThread(0);
}

static vita2d_pgf *pgf;
static int spanish;
static const char *L(const char *en, const char *es)
{
    return spanish ? es : en;
}

static void frame(const char *title, const char *line, unsigned int line_color, int busy)
{
    vita2d_start_drawing();
    vita2d_clear_screen();
    int w = 680, h = 170, x = (960 - w) / 2, y = (544 - h) / 2;
    vita2d_draw_rectangle(x, y, w, h, C_CARD);
    vita2d_pgf_draw_text(pgf, x + 30, y + 40, C_MUTED, 0.8f, "METROID: ZERO MISSION");
    vita2d_pgf_draw_text(pgf, x + 30, y + 74, C_TEXT, 1.2f, title);
    vita2d_pgf_draw_text(pgf, x + 30, y + 108, line_color, 1.0f, line);
    vita2d_draw_rectangle(x + 30, y + 128, w - 60, 10, C_TRACK);
    if (busy) {
        unsigned int ms = (unsigned int)(sceKernelGetProcessTimeWide() / 1000);
        int bw = (w - 60) / 4, span = w - 60 - bw, t = (int)(ms % 1600);
        int pos = t < 800 ? span * t / 800 : span * (1600 - t) / 800;
        vita2d_draw_rectangle(x + 30 + pos, y + 128, bw, 10, C_ACCENT);
    }
    else
        vita2d_draw_rectangle(x + 30, y + 128, w - 60, 10, line_color == (unsigned int)C_BAD ? C_BAD : C_ACCENT);
    vita2d_end_drawing();
    vita2d_swap_buffers();
}

int main(void)
{
    const int updating = exists(UPDATE_MARK);
    sceIoRemove(UPDATE_MARK); /* once: no loop */
    log_line("Metroid Zero Mission Updater: %s", updating ? "an update" : "nothing to install");
    int ret = sceAppMgrDestroyOtherApp(); /* the game closes itself after opening us; make sure it is gone */
    log_line("close the game: 0x%08X", ret);

    if (updating) {
        vita2d_init();
        vita2d_set_clear_color(C_BG);
        SceAppUtilInitParam init;
        SceAppUtilBootParam boot;
        memset(&init, 0, sizeof(init));
        memset(&boot, 0, sizeof(boot));
        sceAppUtilInit(&init, &boot);
        int lang = 0;
        sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, &lang);
        spanish = lang == SCE_SYSTEM_PARAM_LANG_SPANISH;
        pgf = vita2d_load_default_pgf();

        const char *title = L("Updating the game...", "Actualizando el juego...");
        for (int i = 0; i < 20; i++) /* ~0.3 s for the game to finish closing */
            frame(title, L("Closing the game", "Cerrando el juego"), C_MUTED, 1);
        SceUID th = sceKernelCreateThread("mzm_update", update_thread, 0x10000100, 0x10000, 0, 0, NULL);
        if (th >= 0)
            sceKernelStartThread(th, 0, NULL);
        else
            failed = 1, done = 1;
        while (!done)
            frame(title, L("Installing the new version (your saves stay)", "Instalando la nueva versi\xC3\xB3n (tus partidas se quedan)"),
                  C_MUTED, 1);

        const char *msg  = !failed ? L("Done. Opening the game...", "Hecho. Abriendo el juego...")
                                   : L("Not installed: the old version stays (see update-log.txt)",
                                       "No se instal\xC3\xB3: se queda la versi\xC3\xB3n anterior (mira update-log.txt)");
        const char *head = failed ? L("Update failed", "Error al actualizar") : L("Game updated", "Juego actualizado");
        for (int i = 0; i < (failed ? 300 : 40); i++) /* 5 s to read an error, else ~0.7 s */
            frame(head, msg, failed ? C_BAD : C_TEXT, 0);

        vita2d_wait_rendering_done();
        vita2d_free_pgf(pgf);
        vita2d_fini();
    }
    ret = sceAppMgrLaunchAppByUri(0xFFFFF, "psgm:play?titleid=" GAME_ID);
    log_line("open the game: 0x%08X", ret);
    sceKernelExitProcess(0);
    return 0;
}
