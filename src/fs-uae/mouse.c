#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdlib.h>
#include <uae/uae.h>
#include <fs/emu.h>
#include <fs/conf.h>
#include <fs/log.h>
#include <fs/emu/options.h>
#include <fs/i18n.h>
#include "fs-uae.h"
#include "options.h"

void fs_uae_init_mouse(void)
{

}

/* Whether moving the mouse turns a joystick port into a mouse port: from the
 * options (port 0: unless it is switched off, port 1: only when it is switched
 * on) until it is changed in the menu. */
static int g_auto_mouse[2] = { -1, -1 };

bool fs_uae_auto_mouse(int port)
{
    if (port < 0 || port > 1) {
        return false;
    }
    if (g_auto_mouse[port] == -1) {
        g_auto_mouse[port] = port == 0 ?
            fs_config_get_boolean(OPTION_JOYSTICK_PORT_0_AUTOSWITCH) != 0 :
            fs_config_get_boolean(OPTION_JOYSTICK_PORT_1_AUTOSWITCH) == 1;
    }
    return g_auto_mouse[port];
}

/* Can it be changed in the menu? Port 1: only with its option (0 or 1). */
bool fs_uae_can_change_auto_mouse(int port)
{
    return port == 0 || (port == 1 && fs_config_get_boolean(
        OPTION_JOYSTICK_PORT_1_AUTOSWITCH) != FS_CONFIG_NONE);
}

void fs_uae_set_auto_mouse(int port, bool enable)
{
    fs_log("[INPUT] Port %d: automatic mouse mode %d\n", port, enable);
    g_auto_mouse[port] = enable;
    amiga_enable_auto_mouse_mode(port, enable);
    fs_uae_reconfigure_input_ports_host();
    fse_notify(0, enable ? _("[ Port %d ] Auto-Mouse is on") :
                           _("[ Port %d ] Auto-Mouse is off"), port);
}

void fs_uae_configure_mouse(void)
{
    if (fs_emu_mouse_integration()) {
        fs_log("INPUT: Mouse integration requested\n");
        amiga_set_option("magic_mouse", "yes");
        amiga_set_option("absolute_mouse", "mousehack");
    }

    amiga_enable_auto_mouse_mode(0, fs_uae_auto_mouse(0));
    amiga_enable_auto_mouse_mode(1, fs_uae_auto_mouse(1));
}

/* Option mouse_calibration: the pointer moves as far on the screen as the
 * pointer of the computer. How far a game moves its pointer for a mouse step
 * is measured, when the pointer is sprite 0. Until then, or when it is not,
 * one lores pixel per step. */

#define HISTORY 32
#define WINDOW 12
#define RESULTS 15

typedef struct {
    int pointer[HISTORY];
    int mouse[HISTORY];
    double results[RESULTS];
    int num_results;
    double ratio;
    bool measured;
} calibration_axis;

static int compare_doubles(const void *a, const void *b)
{
    double d = *(const double *) a - *(const double *) b;
    return d < 0 ? -1 : d > 0;
}

/* Returns true when the ratio has changed. */
static bool measure_axis(calibration_axis *axis, int frame)
{
#define AT(array, back) (axis->array[(frame - (back)) & (HISTORY - 1)])
    /* The game reads the mouse one frame before the pointer is seen there. */
    int pointer = AT(pointer, 0) - AT(pointer, WINDOW);
    int mouse = AT(mouse, 1) - AT(mouse, WINDOW + 1);
    if (abs(mouse) < 24 || pointer == 0 || (pointer < 0) != (mouse < 0)) {
        return false;
    }
    /* Only an even movement: not when it stops, turns, or at an edge. */
    int moving = 0;
    for (int i = 0; i < WINDOW; i++) {
        int dp = AT(pointer, i) - AT(pointer, i + 1);
        int dm = AT(mouse, i + 1) - AT(mouse, i + 2);
        if ((dp && (dp < 0) != (pointer < 0)) || (dm && (dm < 0) != (mouse < 0))) {
            return false;
        }
        moving += dp != 0 && dm != 0;
    }
    if (moving < WINDOW * 3 / 4) {
        return false;
    }
#undef AT
    axis->results[axis->num_results++] = (double) pointer / mouse;
    if (axis->num_results < RESULTS) {
        return false;
    }
    axis->num_results = 0;
    qsort(axis->results, RESULTS, sizeof(double), compare_doubles);
    double ratio = axis->results[RESULTS / 2];
    double spread = axis->results[RESULTS * 3 / 4] - axis->results[RESULTS / 4];
    if (ratio < 0.1 || ratio > 8 || spread > ratio * 0.2) {
        return false;
    }
    axis->measured = true;
    if (ratio > axis->ratio * 0.92 && ratio < axis->ratio * 1.08) {
        return false;
    }
    axis->ratio = ratio;
    return true;
}

void fs_uae_calibrate_mouse(void)
{
    static int enabled = -1;
    static calibration_axis axes[2];
    static double pixels_x, pixels_y;
    static int frame;
    static int seen;

    if (enabled == 0) {
        return;
    }
    if (enabled == -1) {
        enabled = fs_config_get_boolean(OPTION_MOUSE_CALIBRATION) == 1;
        if (!enabled) {
            return;
        }
        /* Pixels of the picture per lores pixel and line. */
        pixels_x = fs_config_true("low_resolution") ? 1 : 2;
        pixels_y = fs_config_false("line_doubling") ? 1 : 2;
        axes[0].ratio = axes[1].ratio = 1;
        fs_emu_set_mouse_calibration(pixels_x, pixels_y);
    }
    int x, y, mouse_x, mouse_y;
    if (!amiga_get_pointer(&x, &y, &mouse_x, &mouse_y)) {
        seen = 0;
        return;
    }
    frame += 1;
    int i = frame & (HISTORY - 1);
    axes[0].pointer[i] = x;
    axes[0].mouse[i] = mouse_x;
    axes[1].pointer[i] = y;
    axes[1].mouse[i] = mouse_y;
    if (++seen < WINDOW + 3) {
        return;
    }
    bool changed = measure_axis(&axes[0], frame);
    changed = measure_axis(&axes[1], frame) || changed;
    /* Most games use the same speed for both. */
    for (int j = 0; j < 2; j++) {
        if (axes[j].measured && !axes[!j].measured &&
                axes[!j].ratio != axes[j].ratio) {
            axes[!j].ratio = axes[j].ratio;
            changed = true;
        }
    }
    if (changed) {
        fs_log("[INPUT] Mouse calibration: the pointer moves %.2f pixels and "
               "%.2f lines per step\n", axes[0].ratio, axes[1].ratio);
        fs_emu_set_mouse_calibration(pixels_x * axes[0].ratio,
                                     pixels_y * axes[1].ratio);
    }
}
