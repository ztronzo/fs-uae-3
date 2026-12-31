#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#define _GNU_SOURCE 1
#include <uae/uae.h>
#ifdef USE_SDL
/* We must include SDL first before emu.h, so libfsemu's #definition of main
 * is the current one (on Windows) when main is encountered further down. */
#include <SDL.h>
#endif
#ifdef MACOSX
#include <SDL.h>
#endif
#include <fs/base.h>
#include <fs/data.h>
#include <fs/emu.h>
#include <fs/emu/audio.h>
#include <fs/emu/options.h>
#include <fs/emu/path.h>
#include <fs/emu/render.h>
#include <fs/emu/video.h>
#include <fs/glib.h>
#include <fs/lazyness.h>
#include <fs/main.h>
#include <fs/i18n.h>
#include <fs/thread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <locale.h>
#include "config-common.h"
#include "fs-uae.h"
#include "recording.h"
#include "plugins.h"
#include "options.h"
#include "paths.h"
#include "config-drives.h"
#include "fsuae-buildinfo.h"
#ifdef WITH_CEF
#include <fs/emu/cef.h>
#endif
#include <fs/emu/hacks.h>

#ifdef LINUX
#include "../../gamemode/lib/gamemode_client.h"
#endif

static int fs_uae_argc;
static char **fs_uae_argv;
static int g_warn_about_missing_config_file;

#define LOG_LINE "---------------------------------------------------------" \
        "-------------------\n"

static void change_port_device_mode(int data)
{
    int modes = INPUTEVENT_AMIGA_JOYPORT_MODE_0_LAST -
            INPUTEVENT_AMIGA_JOYPORT_MODE_0_NONE + 1;
    int port = data / modes;
    int mode = data % modes;
    if (port >= 0 && port < FS_UAE_NUM_INPUT_PORTS) {
        g_fs_uae_input_ports[port].mode = mode;
        g_fs_uae_input_ports[port].new_mode = mode;
        // The fifth port isn't an Amiga port, but rather a fake
        // port used with custom input mapping only
        if (port < 4) {
            amiga_set_joystick_port_mode(port, mode);
        }
        fs_uae_reconfigure_input_ports_host();
        fs_emu_menu_update_current();
    }
}

static void select_port_0_device(int data)
{
    printf("--> device index %d\n", data);
    int port = 0;
    if (data == 9) {
        // 9 is currently a hack to indicate the local mouse
        g_fs_uae_input_ports[port].mode = AMIGA_JOYPORT_MOUSE;
        g_fs_uae_input_ports[port].new_mode = AMIGA_JOYPORT_MOUSE;
        strcpy(g_fs_uae_input_ports[port].device, "MOUSE");
        amiga_set_joystick_port_mode(port, AMIGA_JOYPORT_MOUSE);
        // FIXME: not a warning, rather a notification
        fs_emu_warning(_("Port 0: %s"), _("Mouse"));
    }
    else {
        int count = 0;
        int new_mode = AMIGA_JOYPORT_DJOY;
        if (g_fs_uae_amiga_model == MODEL_CD32) {
            new_mode = AMIGA_JOYPORT_CD32JOY;
        }
        fs_emu_input_device *devices = fs_emu_get_input_devices(&count);
        if (data < count) {
            g_fs_uae_input_ports[port].mode = new_mode;
            g_fs_uae_input_ports[port].new_mode = new_mode;
            uae_strlcpy(g_fs_uae_input_ports[port].device, devices[data].name,
                        sizeof(g_fs_uae_input_ports[port].device));
            amiga_set_joystick_port_mode(port, new_mode);
            // FIXME: not a warning, rather a notification
            fs_emu_warning(_("Port 0: %s"), devices[data].name);
        }
    }
    fs_uae_reconfigure_input_ports_host();
    fs_emu_menu_update_current();

    //fs_emu_get_input_devices()
    //g_fs_uae_input_ports[port].mode = mode;
    //amiga_set_joystick_port_mode(port,  mode);
    //g_fs_uae_input_ports[port].new_mode = mode;
    //fs_uae_reconfigure_input_ports_host();
    //fs_emu_menu_update_current();
}

/* Option joystick_port_N_mode_watch: the game's own controller setting, in
 * its memory, decides the mode of the port. For example
 *   $138C b 0=joystick 1=joystick 2=cd32
 * Read once per frame, between two frames of the Amiga, so it happens in the
 * same frame for every player in net play. */

#define MODE_WATCH_PORTS 4
#define MODE_WATCH_VALUES 8
/* The value must stay the same this long: the memory is used for other things
 * while the game loads. */
#define MODE_WATCH_FRAMES 25

typedef struct {
    int size;
    uint32_t address;
    int count;
    uint32_t values[MODE_WATCH_VALUES];
    int modes[MODE_WATCH_VALUES];
    uint32_t last_value;
    int frames;
    int logged;
} mode_watch;

static mode_watch g_mode_watch[MODE_WATCH_PORTS];
static bool g_mode_watch_enabled;

static bool parse_mode_watch_number(const char *s, uint32_t *value)
{
    int base = 0;
    if (*s == '$') {
        s++;
        base = 16;
    }
    char *end;
    *value = (uint32_t) strtoul(s, &end, base);
    return *s != 0 && *end == 0;
}

static bool parse_mode_watch(mode_watch *watch, char **parts)
{
    int i = 0;
    int size = 1;
    for (char **part = parts; *part; part++) {
        char *s = *part;
        if (*s == 0) {
            continue;
        }
        i++;
        if (i == 1) {
            if (!parse_mode_watch_number(s, &watch->address)) {
                return false;
            }
            continue;
        }
        char *equals = strchr(s, '=');
        if (equals == NULL) {
            if (g_ascii_strcasecmp(s, "b") == 0) {
                size = 1;
            } else if (g_ascii_strcasecmp(s, "w") == 0) {
                size = 2;
            } else if (g_ascii_strcasecmp(s, "l") == 0) {
                size = 4;
            } else {
                return false;
            }
            continue;
        }
        *equals = 0;
        const char *name = equals + 1;
        int mode;
        if (g_ascii_strcasecmp(name, "joystick") == 0) {
            mode = AMIGA_JOYPORT_DJOY;
        } else if (g_ascii_strcasecmp(name, "cd32") == 0) {
            mode = AMIGA_JOYPORT_CD32JOY;
        } else if (g_ascii_strcasecmp(name, "mouse") == 0) {
            mode = AMIGA_JOYPORT_MOUSE;
        } else {
            return false;
        }
        if (watch->count == MODE_WATCH_VALUES || !parse_mode_watch_number(
                s, &watch->values[watch->count])) {
            return false;
        }
        watch->modes[watch->count] = mode;
        watch->count += 1;
    }
    watch->size = size;
    return watch->count > 0;
}

static void initialize_mode_watch(void)
{
    for (int port = 0; port < MODE_WATCH_PORTS; port++) {
        mode_watch *watch = &g_mode_watch[port];
        char *key = g_strdup_printf("joystick_port_%d_mode_watch", port);
        const char *value = fs_config_get_const_string(key);
        if (value && value[0]) {
            char **parts = g_strsplit(value, " ", 0);
            if (parse_mode_watch(watch, parts)) {
                fs_log("[INPUT] %s = %s\n", key, value);
                g_mode_watch_enabled = true;
            } else {
                memset(watch, 0, sizeof(*watch));
                fs_emu_warning(_("Error in option %s"), key);
            }
            g_strfreev(parts);
        }
        g_free(key);
    }
}

static void check_mode_watch(void)
{
    for (int port = 0; port < MODE_WATCH_PORTS; port++) {
        mode_watch *watch = &g_mode_watch[port];
        uint32_t value;
        if (watch->count == 0 ||
                !amiga_peek_ram(watch->address, watch->size, &value)) {
            continue;
        }
        if (value != watch->last_value) {
            watch->last_value = value;
            watch->frames = 0;
            continue;
        }
        if (watch->frames >= MODE_WATCH_FRAMES) {
            /* Only a new value changes the mode, so that another one can
             * still be chosen in the menu. */
            continue;
        }
        watch->frames += 1;
        if (watch->frames < MODE_WATCH_FRAMES) {
            continue;
        }
        int new_mode = -1;
        bool known = false;
        int mode = g_fs_uae_input_ports[port].mode;
        for (int i = 0; i < watch->count; i++) {
            if (watch->values[i] == value) {
                new_mode = watch->modes[i];
            }
            known = known || watch->modes[i] == mode;
        }
        /* A port with something else in it, such as the mouse, is left
         * alone. */
        if (new_mode < 0 || new_mode == mode || !known) {
            continue;
        }
        if (watch->logged < 50) {
            watch->logged += 1;
            fs_log("[INPUT] Port %d, frame %d: value %u at $%X, mode %d\n",
                   port, g_fs_uae_frame, value, watch->address, new_mode);
        }
        int modes = INPUTEVENT_AMIGA_JOYPORT_MODE_0_LAST -
                INPUTEVENT_AMIGA_JOYPORT_MODE_0_NONE + 1;
        change_port_device_mode(port * modes + new_mode);
    }
}

int g_fs_uae_last_input_event = 0;
int g_fs_uae_last_input_event_state = 0;
int g_fs_uae_state_number = 0;


static int g_throttle_lowered_frame;

/* PAL or NTSC was changed in the menu, or by a saved state. */
static void update_video_standard(void)
{
    int ntsc = amiga_is_ntsc();
    if (ntsc == g_fs_uae_ntsc_mode) {
        return;
    }
    g_fs_uae_ntsc_mode = ntsc;
    /* As at the start, see fs_uae_configure_amiga_model. */
    fse_set_pixel_aspect(ntsc ? (4.0 / 3.0) / (640.0 / 400.0) : 1.0);
    fse_notify(0, ntsc ? _("NTSC mode (60 Hz)") : _("PAL mode (50 Hz)"));
}

/* Is this computer fast enough? busy is how long the last frame took, in
 * microseconds, without the time spent waiting for the next one: for the
 * clock, or for the server in net play. So a slow connection does not count. */
static void check_speed(int64_t busy)
{
    static int warning = -1;
    static int lower;
    static int64_t total;
    static int frames;
    static int slow_seconds;
    static int skip = 500;
    static int last_warning;
    static bool lowering;
    static int steps;
    static int units;
    static double busy_before;

    if (warning == -1) {
        warning = fs_config_get_boolean(OPTION_SPEED_WARNING) != 0;
        lower = fs_config_get_boolean(OPTION_CPU_THROTTLE_AUTO) == 1;
    }
    if (g_throttle_lowered_frame &&
            g_fs_uae_frame - g_throttle_lowered_frame > 200) {
        g_throttle_lowered_frame = 0;
        fs_emu_warning("uae_cpu_throttle = %.1f", amiga_get_cpu_throttle());
    }
    if (!warning && !lower) {
        return;
    }
    double throttle = amiga_get_cpu_throttle();
    /* As fast as possible uses all the time there is, warp mode too. A very
     * long frame is a file being loaded, or the computer being busy. */
    if (throttle < 0 || amiga_is_warp_mode() || busy > 250000) {
        total = frames = slow_seconds = 0;
        return;
    }
    if (skip > 0) {
        skip -= 1;
        return;
    }
    total += busy;
    frames += 1;
    int rate = (int) (fs_emu_get_video_frame_rate() + 0.5);
    if (rate < 1 || frames < rate) {
        return;
    }
    /* Once per second: how much of the time of a frame is needed. */
    double needed = (double) total / frames * rate / 1000000.0;
    total = frames = 0;
    slow_seconds = needed > 1.01 ? slow_seconds + 1 : 0;

    bool can_lower = throttle >= 1000 && amiga_can_change_cpu_throttle();
    if (lowering) {
        /* Until there is a little to spare. */
        if (needed < 0.95 || !can_lower) {
            lowering = false;
        } else if (steps == 10 && needed > busy_before * 0.98) {
            /* It is not the CPU of the Amiga that needs the time. */
            fs_log("[SPEED] A lower CPU throttle does not help\n");
            for (; units > 0; units -= 50) {
                fs_emu_queue_action(INPUTEVENT_UAE_CPU_SPEED, MIN(units, 50));
            }
            lowering = false;
            lower = false;
        }
    } else if (lower && can_lower && slow_seconds >= 3) {
        fs_log("[SPEED] %.0f%% of the time is needed, lowering the CPU "
               "throttle\n", needed * 100);
        lowering = true;
        steps = units = 0;
        busy_before = needed;
    }
    if (lowering) {
        /* 400 less, and more at once when it is far too slow. */
        int state = AMIGA_CPU_SPEED_AUTO;
        int less = 2;
        if (needed > 1.5 && throttle >= 20000) {
            state = AMIGA_CPU_SPEED_AUTO_50;
            less = 50;
        } else if (needed > 1.15 && throttle >= 4000) {
            state = AMIGA_CPU_SPEED_AUTO_10;
            less = 10;
        }
        steps += 1;
        units += less;
        fs_emu_queue_action(INPUTEVENT_UAE_CPU_SPEED, state & 0xff);
        /* Until it has arrived, and JIT has compiled everything again. */
        skip = 25;
        return;
    }
    if (warning && slow_seconds >= 3 && (last_warning == 0 ||
            g_fs_uae_frame - last_warning > 60 * rate)) {
        last_warning = g_fs_uae_frame;
        fs_emu_warning(_("This PC is too slow for this game (%d of %d fps)"),
                       (int) (rate / needed), rate);
        if (can_lower && !lower) {
            fs_emu_warning(_("Lower CPU Throttle in F12 menu"));
        }
    }
}

/* Option load_state_0_slot. */
static int g_state_0_slot = -1;

/* The number (1-9) for which "Saved State 0.uss" is loaded, or 0. In net play
 * the players have the state the game started from as number 0, while the host
 * may have it as number 3: loading 3 must then give everyone that same state.
 * When 3 is saved during the game, everyone has the same number 3. */
int fs_uae_state_0_slot(void)
{
    if (g_state_0_slot == -1) {
        int slot = fs_config_get_int("load_state_0_slot");
        g_state_0_slot = slot >= 1 && slot <= 9 ? slot : 0;
    }
    return g_state_0_slot;
}

#ifdef WITH_NETPLAY
/* The buttons, directions and keys which are held down now, by any player. */
#define MAX_HELD_ACTION INPUTEVENT_AUTOFIRE_END
static bool g_held_actions[MAX_HELD_ACTION];

static void update_held_action(int action, int state)
{
    if ((action > 0 && action < INPUTEVENT_SPC_START &&
            action != INPUTEVENT_KEY_CAPS_LOCK) ||
            (action > INPUTEVENT_AUTOFIRE_BEGIN &&
            action < INPUTEVENT_AUTOFIRE_END)) {
        g_held_actions[action] = state != 0;
    }
}

/* The connection has ended, and the game goes on alone: what the others held
 * down is never released by them, and a release of this player may be lost. */
static void check_net_play_ended(void)
{
    static bool was_connected = false;
    bool connected = fs_emu_netplay_connected();
    if (was_connected && !connected) {
        for (int i = 0; i < MAX_HELD_ACTION; i++) {
            if (g_held_actions[i]) {
                fs_log("net play has ended, releasing input event %d\n", i);
                fs_uae_process_input_event(0, i, 0, 0);
            }
        }
    }
    was_connected = connected;
}
#endif

void fs_uae_process_input_event(int line, int action, int state, int playback)
{
#ifdef WITH_NETPLAY
    update_held_action(action, state);
#endif
    static int first_time = 1;
    if (first_time == 1) {
        first_time = 0;
        const char *load_state = fs_config_get_const_string("load_state");
        int load_state_number = -1;
        if (load_state && load_state[0] >= '0' && load_state[0] <= '9') {
            load_state_number = atoi(load_state);
        }
        if (load_state_number >= 0 && load_state_number <= 9) {
            fs_log("trying to load state number: %d\n", load_state_number);
            char *state_file = g_strdup_printf(
                "%s %d.uss", fs_uae_get_state_base_name(), load_state_number);
            if (!fs_path_exists(state_file)) {
                fs_emu_warning(_("Saved state %d was not found"),
                               load_state_number);
            }
            g_free(state_file);
            /* Number 0 is not next to the others. */
            amiga_send_input_event(load_state_number == 0 ?
                INPUTEVENT_SPC_STATERESTORE :
                INPUTEVENT_SPC_STATERESTORE1 - 1 + load_state_number, 1);
        }
    }

    if (action == INPUTEVENT_SPC_ENTERDEBUGGER && fs_emu_netplay_enabled()) {
        /* Would stop the game of every player. */
        return;
    }

#if 0
    g_fs_uae_last_input_event = input_event;
    g_fs_uae_last_input_event_state = state;
    fs_emu_lua_run_handler("on_fs_uae_input_event");
    // handler can modify input event
    amiga_send_input_event(g_fs_uae_last_input_event,
            g_fs_uae_last_input_event_state);
#endif

#if 0
    if (action == INPUTEVENT_KEY_RETURN) {
        printf("FIXME: ignoring RETURN event for now\n");
        return;
    }
#endif

    if (action >= INPUTEVENT_AMIGA_JOYPORT_MODE_0_NONE &&
            action < INPUTEVENT_AMIGA_JOYPORT_MODE_3_LAST) {
        change_port_device_mode(
                action - INPUTEVENT_AMIGA_JOYPORT_MODE_0_NONE);
        return;

    }
    if (action >= INPUTEVENT_AMIGA_JOYPORT_0_DEVICE_0 &&
            action < INPUTEVENT_AMIGA_JOYPORT_0_DEVICE_LAST) {
        select_port_0_device(action - INPUTEVENT_AMIGA_JOYPORT_0_DEVICE_0);
        return;
    }
    if (state && action >= INPUTEVENT_AMIGA_JOYPORT_0_AUTOFIRE &&
            action <= INPUTEVENT_AMIGA_JOYPORT_3_AUTOFIRE) {
        int port = action - INPUTEVENT_AMIGA_JOYPORT_0_AUTOFIRE;
        if (g_fs_uae_input_ports[port].autofire_mode) {
            g_fs_uae_input_ports[port].autofire_mode = 0;
            amiga_set_joystick_port_autofire(port, 0);
            fs_emu_warning(_("Auto-fire disabled for port %d"), port);
        }
        else {
            g_fs_uae_input_ports[port].autofire_mode = 1;
            amiga_set_joystick_port_autofire(port, 1);
            fs_emu_warning(_("Auto-fire enabled for port %d"), port);
        }
        fs_emu_menu_update_current();
        // this event must be passed on to the Amiga core
    }

    int state_0_slot = fs_uae_state_0_slot();
    if (state_0_slot > 0) {
        if (action == INPUTEVENT_SPC_STATERESTORE1 - 1 + state_0_slot) {
            fs_log("loading state 0 for number %d\n", state_0_slot);
            action = INPUTEVENT_SPC_STATERESTORE;
        } else if (action == INPUTEVENT_SPC_STATESAVE1 - 1 + state_0_slot &&
                   state) {
            g_state_0_slot = 0;
        }
    }

    int record_event = 1;
    if (playback) {
        record_event = 0;
    }

    bool load_state = false;
    bool save_state = false;
    if (action >= INPUTEVENT_SPC_STATESAVE1 &&
            action <= INPUTEVENT_SPC_STATESAVE9) {
        save_state = true;
        g_fs_uae_state_number = action - INPUTEVENT_SPC_STATESAVE1 + 1;
    } else if (action == INPUTEVENT_SPC_STATESAVE) {
        save_state = true;
        g_fs_uae_state_number = 0;
    }

    if (action >= INPUTEVENT_SPC_STATERESTORE1 &&
            action <= INPUTEVENT_SPC_STATERESTORE9) {
        load_state = true;
        g_fs_uae_state_number = action - INPUTEVENT_SPC_STATERESTORE1 + 1;
    } else if (action == INPUTEVENT_SPC_STATERESTORE) {
        load_state = true;
        g_fs_uae_state_number = 0;
    }

    if (load_state) {
#ifdef WITH_LUA
        fs_log("run handler on_fs_uae_load_state\n");
        fs_emu_lua_run_handler("on_fs_uae_load_state");
#endif
        record_event = 0;
    }
    else if (save_state) {
#ifdef WITH_LUA
        fs_log("run handler on_fs_uae_save_state\n");
        fs_emu_lua_run_handler("on_fs_uae_save_state");
#endif
        record_event = 0;
    }

    if (record_event) {
        fs_uae_record_input_event(line, action, state);
    }
    amiga_send_input_event(action, state);

    if ((action == INPUTEVENT_UAE_PORT_0_AUTO_MOUSE ||
            action == INPUTEVENT_UAE_PORT_1_AUTO_MOUSE) && state) {
        fs_uae_set_auto_mouse(
            action - INPUTEVENT_UAE_PORT_0_AUTO_MOUSE, state == 2);
        fs_emu_menu_update_current();
    }

    if (action == INPUTEVENT_UAE_CPU_SPEED && state) {
        double throttle = amiga_get_cpu_throttle();
        if ((int8_t) state <= AMIGA_CPU_SPEED_AUTO) {
            /* Not each step. The result is shown at the end. */
            if (g_throttle_lowered_frame == 0) {
                fs_emu_warning(_("Lowering CPU Throttle"));
            }
            g_throttle_lowered_frame = g_fs_uae_frame;
        } else if (throttle < 0) {
            fs_emu_warning(_("CPU throttle: maximum"));
        } else {
            fs_emu_warning("uae_cpu_throttle = %.1f", throttle);
        }
        fs_emu_menu_update_current();
    }

    if (load_state) {
#ifdef WITH_LUA
        fs_log("run handler on_fs_uae_load_state_done\n");
        fs_emu_lua_run_handler("on_fs_uae_load_state_done");
#endif
    }
    else if (save_state) {
#ifdef WITH_LUA
        fs_log("run handler on_fs_uae_save_state_done\n");
        fs_emu_lua_run_handler("on_fs_uae_save_state_done");
#endif
    }
}

int g_fs_uae_frame = 0;

static int input_handler_loop(int line)
{
    static int last_frame = -1;
    if (g_fs_uae_frame != last_frame) {
        // only run this for the first input handler loop per frame
#ifdef WITH_LUA
        fs_emu_lua_run_handler("on_fs_uae_read_input");
#endif
        last_frame = g_fs_uae_frame;
    }

    // FIXME: Move to another place?
    uae_clipboard_update();

    int action;
    //int reconfigure_input = 0;
    while ((action = fs_emu_get_input_event()) != 0) {
        //printf("event_handler_loop received input action %d\n", action);
        int istate = (action & 0x00ff0000) >> 16;
        // force to -128 to 127 range
        signed char state = (signed char) istate;
        action = action & 0x0000ffff;
        //amiga_keyboard_set_host_key(input_event, state);

        g_fs_uae_last_input_event = action;
        g_fs_uae_last_input_event_state = state;
#ifdef WITH_LUA
        fs_emu_lua_run_handler("on_fs_uae_input_event");
#endif

        // handler can modify input event
        //action = g_fs_uae_last_input_event;
        //state = g_fs_uae_last_input_event_state;
        fs_uae_process_input_event(line, g_fs_uae_last_input_event,
                g_fs_uae_last_input_event_state, 0);
    }

#if 0
    if (line == 0) {
        int o = 300;
        if (g_fs_uae_frame == o + 600) {
            printf("Fake events!\n");
            fs_uae_process_input_event(line, INPUTEVENT_MOUSE1_HORIZ, 50, 0);
        }
        if (g_fs_uae_frame == o + 650) {
            fs_uae_process_input_event(line, INPUTEVENT_MOUSE1_VERT, 200, 0);
        }
        if (g_fs_uae_frame == o + 675) {
            fs_uae_process_input_event(line, INPUTEVENT_MOUSE1_VERT, 30, 0);
        }
        if (g_fs_uae_frame == o + 700) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_FIRE_BUTTON, 1, 0);
        }
        if (g_fs_uae_frame == o + 710) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_FIRE_BUTTON, 0, 0);
        }
        if (g_fs_uae_frame == o + 800) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_FIRE_BUTTON, 1, 0);
        }
        if (g_fs_uae_frame == o + 810) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_FIRE_BUTTON, 0, 0);
        }
        if (g_fs_uae_frame == o + 900) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_FIRE_BUTTON, 1, 0);
        }
        if (g_fs_uae_frame == o + 910) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_FIRE_BUTTON, 0, 0);
        }
#if 0
        if (g_fs_uae_frame == 1000) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_2ND_BUTTON, 1, 0);
        }
        if (g_fs_uae_frame == 1050) {
            fs_uae_process_input_event(line, INPUTEVENT_JOY1_2ND_BUTTON, 0, 0);
        }
#endif
    }
#endif

    int event, state;
    while (fs_uae_get_recorded_input_event(g_fs_uae_frame, line, &event, &state)) {
        fs_uae_process_input_event(line, event, state, 1);
    }

    return 1;
}

static void pause_throttle(void)
{
    /*
    if (fs_emu_get_vblank_sync()) {
        return;
    }
    */
    fs_emu_msleep(5);
}

static bool is_state_action(int action)
{
    return action == INPUTEVENT_SPC_STATESAVE ||
            action == INPUTEVENT_SPC_STATERESTORE ||
            (action >= INPUTEVENT_SPC_STATESAVE1 &&
             action <= INPUTEVENT_SPC_STATESAVE9) ||
            (action >= INPUTEVENT_SPC_STATERESTORE1 &&
             action <= INPUTEVENT_SPC_STATERESTORE9);
}

/* A state is saved or loaded between two frames. While paused, the emulation
 * runs a few frames for it: until it is done, and a loaded state is shown. */
#define STATE_FRAMES_WHEN_PAUSED 6

static bool run_paused_frame(void)
{
    static int frames = 0;
    if (fs_emu_paused_action_waiting()) {
        frames = STATE_FRAMES_WHEN_PAUSED;
    }
    if (frames > 0) {
        frames--;
        return true;
    }
    return false;
}

static void event_handler(int line)
{
    // printf("%d\n", line);
    if (line >= 0) {
        input_handler_loop(line);
        return;
    }
    //static int busy = 0;
    //static int idle = 0;
    //static int64_t last_time = 0;
    g_fs_uae_frame = g_fs_uae_frame + 1;

#if 0
    if (g_fs_uae_frame != amiga_get_vsync_counter()) {
        printf("g_fs_uae_frame %d amiga_get_vsync_count %d\n", g_fs_uae_frame, amiga_get_vsync_counter());
    }
#endif
    //printf("event_handler frame=%d\n", frame);

    fs_uae_record_frame(g_fs_uae_frame);
    fs_uae_calibrate_mouse();
    if (g_mode_watch_enabled) {
        check_mode_watch();
    }
    fs_uae_update_rumble();
    update_video_standard();

    /*
    int64_t t = fs_emu_monotonic_time();
    if (last_time > 0) {
        int dt = (t - last_time) / 1000;
        printf("%d\n", dt);
    }
    */

    //fs_emu_lua_run_handler("on_fs_uae_frame_start");

    static int64_t frame_started;
    int64_t busy = frame_started ? fs_emu_monotonic_time() - frame_started : 0;
    fs_emu_wait_for_frame(g_fs_uae_frame);
    check_speed(busy);
#ifdef WITH_NETPLAY
    fs_emu_netplay_update_warp(amiga_is_warp_mode());
    check_net_play_ended();
#endif
    if (g_fs_uae_frame == 1) {
        if (!fs_emu_netplay_enabled()) {
            if (fs_config_true(OPTION_WARP_MODE)) {
                amiga_send_input_event(INPUTEVENT_SPC_WARP, 1);
            }
        }
        /* We configure input ports after first frame are confirmed,
         * because otherwise configure events would get lost if initially
         * connected to the server (for net play game), but aborted connection
         * before game started. */
        fs_uae_reconfigure_input_ports_amiga();
        /* Also configure input ports now (which also makes sure keyboard
         * etc. is initialized) to ensure it is configured at least once. */
        fs_uae_reconfigure_input_ports_host();
        initialize_mode_watch();
        fs_uae_init_rumble();
    }

    if (fs_emu_is_quitting()) {
        if (fs_emu_is_paused()) {
            fs_emu_pause(0);
        }
        static int quit_called = 0;
        if (quit_called == 0) {
            fs_log("calling amiga_quit\n");
            amiga_quit();
            quit_called = 1;
        }
        //return;
    }
    while (fs_emu_is_paused() && !run_paused_frame()) {
        /*
        if (!event_handler_loop()) {
            break;
        }
        */
        pause_throttle();
#ifdef WITH_NETPLAY
        if (fs_emu_netplay_take_resume()) {
            fs_emu_pause(0);
        }
#endif
        if (fs_emu_is_quitting()) {
            break;
        }
    }

    //last_time = fs_emu_monotonic_time();

    frame_started = fs_emu_monotonic_time();
}

char *g_fs_uae_disk_file_path = NULL;
char *g_fs_uae_config_file_path = NULL;
char *g_fs_uae_config_dir_path = NULL;
//GKeyFile *g_fs_uae_config = NULL;

static int audio_callback_function(int type, int16_t *buffer, int size)
{
    if (type == 0) {
        return fse_queue_audio_buffer(0, buffer, size);
    } else if (type == 1) {
        fse_set_audio_paused(0, true);
        return 0;
    } else if (type == 2) {
        fse_set_audio_paused(0, false);
        return 0;
    } else if (type == 3) {
        /* CD audio stream */
        if (buffer == NULL) {
            /* Check status of buffer number given by size. */
            return fse_check_audio_buffer(1, size);
        }
        return fse_queue_audio_buffer(1, buffer, size);
    }
    return -1;
}

void fs_uae_load_rom_files(const char *path)
{
    fs_log("fs_uae_load_rom_files %s\n", path);
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir == NULL) {
        fs_log("error opening dir\n");
        return;
    }

    // we include the rom key when generating the cache name for the
    // kickstart cache file, so the cache will be regenerated if rom.key
    // is replaced or removed/added.
    char *key_path = g_build_filename(path, "rom.key", NULL);
    GChecksum *rom_checksum = g_checksum_new(G_CHECKSUM_MD5);
    FILE *f = g_fopen(key_path, "rb");
    if (f != NULL) {
        int64_t key_size = fs_path_get_size(key_path);
        if (key_size > 0 && key_size < 1024 * 1024) {
            guchar *key_data = malloc(key_size);
            if (fread(key_data, key_size, 1, f) != 1) {
                free(key_data);
            }
            else {
                fs_log("read rom key file, size = %d\n", key_size);
                g_checksum_update(rom_checksum, key_data, key_size);
            }
        }
        fclose(f);
    }
    g_free(key_path);

    amiga_add_key_dir(path);
    const char *name = g_dir_read_name(dir);
    while (name) {
        char *lname = g_utf8_strdown(name, -1);
        if (g_str_has_suffix(lname, ".rom")
                || g_str_has_suffix(lname, ".bin")) {
            fs_log("found file \"%s\"\n", name);
            char *full_path = g_build_filename(path, name, NULL);
            //GChecksum *checksum = g_checksum_new(G_CHECKSUM_MD5);
            GChecksum *checksum = g_checksum_copy(rom_checksum);
            g_checksum_update(
                checksum, (guchar *) full_path, strlen(full_path));
            const gchar *cache_name = g_checksum_get_string(checksum);
            char* cache_path = g_build_filename(
                fs_uae_kickstarts_cache_dir(), cache_name, NULL);
            amiga_add_rom_file(full_path, cache_path);
            // check if amiga_add_rom_file needs to own full_path
            //free(full_path);
            if (cache_path != NULL) {
                free(cache_path);
            }
            g_checksum_free(checksum);
        }
        free(lname);
        name = g_dir_read_name(dir);
    }
    g_dir_close(dir);

    if (rom_checksum != NULL) {
        g_checksum_free(rom_checksum);
    }
    //exit(1);
}

char *fs_uae_encode_path(const char *path)
{
    // FIXME: libamiga now always accepts UTF-8, so this function is
    // deprecated. Simply returning a duplicate now.
    return g_strdup(path);
}

char *fs_uae_decode_path(const char *path)
{
    // FIXME: libamiga now always accepts UTF-8, so this function is
    // deprecated. Simply returning a duplicate now.
    return g_strdup(path);
}

static void on_gui_message(const char *message)
{
    printf("MESSAGE: %s\n", message);
    fs_emu_warning("%s", message);
}

static void on_init(void)
{
    fs_log("\n");
    fs_log(LOG_LINE);
    fs_log("uae configuration\n");
    fs_log(LOG_LINE);
    fs_log("\n");

    amiga_set_gui_message_function(on_gui_message);

    //fs_uae_configure_amiga_model();
    fs_uae_configure_amiga_hardware();
    fs_uae_configure_floppies();
    fs_uae_configure_hard_drives();
    fs_uae_configure_cdrom();
    fs_uae_configure_input();
    fs_uae_configure_directories();

    if (fs_config_get_int("save_state_compression") == 0) {
        amiga_set_save_state_compression(0);
    }
    else {
        amiga_set_save_state_compression(1);
    }

    if (fs_config_get_int("min_first_line_pal") != FS_CONFIG_NONE) {
        amiga_set_min_first_line(fs_config_get_int("min_first_line_pal"), 0);
    }
    if (fs_config_get_int("min_first_line_ntsc") != FS_CONFIG_NONE) {
        amiga_set_min_first_line(fs_config_get_int("min_first_line_ntsc"), 1);
    }
    if (fs_config_true(OPTION_CLIPBOARD_SHARING)) {
        amiga_set_option("clipboard_sharing", "yes");
    }

    /*
    if (fs_emu_get_video_sync()) {
        fs_log("fs_emu_get_video_sync returned true\n");
        amiga_set_option("gfx_vsync", "true");
    }
    else {
        fs_log("fs_emu_get_video_sync returned false\n");
    }
    if (fs_emu_netplay_enabled()) {
        fs_log("netplay is enabled\n");
        // make sure UAE does not sleep between frames, we must be able
        // to control sleep times for net play
        amiga_set_option("gfx_vsync", "true");
    }
    */

    /* With sound_auto set to true, UAE stops audio output if the amiga does
     * not produce sound.  */
    // amiga_set_option("sound_auto", "false");

    amiga_set_audio_frequency(fs_emu_audio_output_frequency());

    //amiga_set_audio_frequency(22050);


    // set the input frequency to the output frequency, since we configured
    // libamiga to output at the same frequency

    // FIXME: check the actual frequency libuae/libamiga outputs, seems
    // to output at 44100 Hz even though currprefs.freq says 48000.
    // fs_emu_set_audio_buffer_frequency(0, fs_emu_get_audio_frequency());

    //amiga_set_option("gfx_gamma", "40");

    fs_uae_set_uae_paths();
    fs_uae_read_custom_uae_options(fs_uae_argc, fs_uae_argv);

    char *uae_file;

    uae_file = g_build_filename(fs_uae_logs_dir(), "LastConfig.uae", NULL);
    if (fs_path_exists(uae_file)) {
        g_unlink(uae_file);
    }
    g_free(uae_file);

    uae_file = g_build_filename(fs_uae_logs_dir(), "DebugConfig.uae", NULL);
    if (fs_path_exists(uae_file)) {
        g_unlink(uae_file);
    }
    g_free(uae_file);

    uae_file = g_build_filename(fs_uae_logs_dir(), "Debug.uae", NULL);
    if (fs_path_exists(uae_file)) {
        g_unlink(uae_file);
    }
    g_free(uae_file);

    uae_file = g_build_filename(fs_uae_logs_dir(), "debug.uae", NULL);
    amiga_write_uae_config(uae_file);
    g_free(uae_file);

    fs_log("\n");
    fs_log(LOG_LINE);
    fs_log("end of uae configuration\n");
    fs_log(LOG_LINE);
    fs_log("\n");
}

static void pause_function(int pause)
{
    fs_log("pause_function %d\n", pause);
    //uae_pause(pause);
    amiga_pause(pause);
}

static int load_config_file(void)
{
    fs_log("load config file\n");
    const char *msg = "checking config file %s\n";

    char *data;
    int size;
    if (fs_data_file_content("META-INF/Config.fs-uae", &data, &size) == 0) {
        fs_ini_file *ini_file = fs_ini_file_open_data(data, size);
        if (ini_file == NULL) {
            fs_log("error loading config file\n");
            return 1;
        }
        fs_config_parse_ini_file(ini_file, 0);
        fs_ini_file_destroy(ini_file);
        return 0;
    }

    //g_fs_uae_config = g_key_file_new();
    if (g_fs_uae_config_file_path == NULL) {
        char *path = g_build_filename(fs_uae_exe_dir(), "Config.fs-uae",
                NULL);
        fs_log(msg, path);
        if (fs_path_exists(path)) {
            g_fs_uae_config_file_path = path;
        }
        else {
            free(path);
        }
    }
#ifdef MACOSX
    if (g_fs_uae_config_file_path == NULL) {
        char *path = g_build_filename(fs_uae_exe_dir(), "..", "..",
                "Config.fs-uae", NULL);
        fs_log(msg, path);
        if (fs_path_exists(path)) {
            g_fs_uae_config_file_path = path;
        }
        else {
            free(path);
        }
    }
#endif
    if (g_fs_uae_config_file_path == NULL) {
        fs_log(msg, "Config.fs-uae");
        if (fs_path_exists("Config.fs-uae")) {
            g_fs_uae_config_file_path = "Config.fs-uae";
        }
    }
    if (g_fs_uae_config_file_path == NULL) {
        fs_log(msg, "fs-uae.conf");
        if (fs_path_exists("fs-uae.conf")) {
            g_fs_uae_config_file_path = "fs-uae.conf";
        }
    }
    if (g_fs_uae_config_file_path == NULL) {
        char *path = g_build_filename(fse_user_config_dir(),
                "fs-uae", "fs-uae.conf", NULL);
        fs_log(msg, path);
        if (fs_path_exists(path)) {
            g_fs_uae_config_file_path = path;
        }
        else {
            free(path);
        }
    }
    if (g_fs_uae_config_file_path == NULL) {
        char *path = g_build_filename(fs_uae_configurations_dir(),
                "Default.fs-uae", NULL);
        fs_log(msg, path);
        if (fs_path_exists(path)) {
            g_fs_uae_config_file_path = path;
        }
        else {
            free(path);
        }
    }
    if (g_fs_uae_config_file_path) {
        fs_log("loading config from %s\n", g_fs_uae_config_file_path);
        fs_config_read_file(g_fs_uae_config_file_path, 0);
        g_fs_uae_config_dir_path = g_path_get_dirname(
                g_fs_uae_config_file_path);
    }
#if 0
    else {
        if (fs_config_get_boolean("end_config") == 1) {
            // do not warn in case end_config was specified via argv
        }
        else {
            fs_log("No configuration file was found");
            g_warn_about_missing_config_file = 1;
        }
    }
#endif

    char *path = g_build_filename(fs_uae_configurations_dir(),
            "Host.fs-uae", NULL);
    fs_log(msg, path);
    if (fs_path_exists(path)) {
        fs_config_read_file(path, 0);
        free(path);
    }

    return 0;
}

static void log_to_libfsemu(const char *message)
{
    /* UAE logs some messages char-for-char, so we need to buffer logging
     * here if we want to log with [UAE] prefix. */
    // fs_log("[UAE] %s", message);
    static bool initialized;
    static bool ignore;
    if (!initialized) {
        initialized = true;
        ignore = fs_config_false(OPTION_UAELOG);
    }
    if (!ignore) {
        fs_log_string(message);
    }
}

static void main_function()
{
    amiga_main();
    fs_log("[CORE] Return from amiga_main\n");
    fs_uae_write_recorded_session();
}

#ifdef WINDOWS
// FIXME: move to fs_putenv
// int _putenv(const char *envstring);
#endif

static void init_i18n(void)
{
    // FIXME: language = 0 instead?
    if (fs_config_get_boolean("localization") == 0) {
        fs_log("[I18N ] Localization was forcefully disabled\n");
        return;
    }

    char *locale = setlocale(LC_MESSAGES, "");
    if (locale) {
        fs_log("[I18N] Locale is set to %s\n", locale);
    } else {
        fs_log("[I18N] Failed to set current locale\n");
    }

    const char *language = fs_config_get_const_string("language");
    if (language) {
        fs_log("[I18N] Set environment LANGUAGE=%s\n", language);
        char *env_str = g_strdup_printf("LANGUAGE=%s", language);
#ifdef WINDOWS
        _putenv(env_str);
#else
        putenv(env_str);
#endif
        /* Do not free env_str, it's put directly in the environment. */
    }

#ifndef ANDROID
    textdomain(SHARE_DIR_NAME);

    char executable_dir[FS_PATH_MAX];
    fs_get_application_exe_dir(executable_dir, FS_PATH_MAX);
    char *locale_base = g_build_filename(
        executable_dir, "..", "..", "Locale", NULL);
    fs_log("[I18N] Checking locale dir \"%s\"\n", locale_base);
    if (g_file_test(locale_base, G_FILE_TEST_IS_DIR)) {
        fs_log("[I18N] Using locale dir \"%s\"\n", locale_base);
        bindtextdomain(SHARE_DIR_NAME, locale_base);
        free(locale_base);
    } else {
        const char *marker = SHARE_DIR_NAME "/share-dir";
        char *path = fs_get_data_file(marker);
        if (path) {
            fs_log("[I18N] Using data dir \"%s\"\n", path);
            /* Remove the trailing "<share dir name>/share-dir" from the returned path. */
            size_t len = strlen(path);
            size_t marker_len = strlen(marker);
            if (len > marker_len) {
                path[len - marker_len] = '\0';
            }
            char *locale_base = g_build_filename(path, "locale", NULL);
            fs_log("[I18N] Using locale dir \"%s\"\n", locale_base);
            bindtextdomain(SHARE_DIR_NAME, locale_base);
            free(locale_base);
            free(path);
        }
    }
    bind_textdomain_codeset(SHARE_DIR_NAME, "UTF-8");
#endif
}

static void led_function(int led, int state)
{
    /* floppy led status is custom overlay 0..3 */
#if 0
    if (led >= 0) {
        printf("led %d state %d\n", led, state);
    }
#endif
    fs_emu_set_custom_overlay_state(led, state);
}

static void on_update_leds(void *data)
{
    amiga_led_data *leds = (amiga_led_data *) data;
    for (int i = 0; i < 4; i++) {
        int led = 12; // df0_d1
        led = led + i * 2;
        fs_emu_set_custom_overlay_state(led + 0, leds->df_t1[i]);
        fs_emu_set_custom_overlay_state(led + 1, leds->df_t0[i]);
    }
}

static unsigned int whdload_quit_key = 0;
static int64_t whdload_quit_time = 0;

static void fs_emu_send_whdload_quit_key(int whdload_quit_key) {
    fs_log("Find input event for amiga key %d\n", whdload_quit_key);
    int input_event = amiga_find_input_event_for_key(whdload_quit_key);
    fs_log("Found input event %d for amiga key %d\n", input_event, whdload_quit_key);
    if (input_event) {
        fs_log("Sending WHDLoad quit key input");
        fs_emu_queue_action(input_event, 1);
    }
}

static int quit_function()
{
    fs_log("quit_function\n");
    if (whdload_quit_key) {
        if (whdload_quit_time > 0) {
            int64_t diff = fs_ml_monotonic_time() - whdload_quit_time;
            if (diff < 0.1 * 1000000) {
                // Duplicate SDL_QUIT event?
                return 0;
            }
            // Press quit twice within one second to force quit
            if (diff < 1.0 * 1000000) {
                return 1;
            }
        }
        fs_log("NOT QUITING\n");
        if (whdload_quit_time == 0) {
            // Only show this message once
            fs_emu_warning(
                "Sent WHDLoad quit key ($%02X) to exit gracefully",
                whdload_quit_key
            );
        } else {
            fs_emu_warning("Press Quit twice to force quit");
        }
        fs_emu_send_whdload_quit_key(whdload_quit_key);
        whdload_quit_time = fs_ml_monotonic_time();
        return 0;
    }
    return 1;
}

static void media_function(int drive, const char *path)
{
    // media insertion status is custom overlay 4..7
    fs_emu_set_custom_overlay_state(4 + drive, path && path[0]);
}

int ManyMouse_Init(void);
void ManyMouse_Quit(void);
const char *ManyMouse_DeviceName(unsigned int index);

static void list_joysticks()
{
    printf("# FS-UAE %s\n", fsuae_buildinfo_get_version());
    printf("# listing keyboards\n");
    printf("K: Keyboard\n");
    printf("# listing mice\n");
    printf("M: Mouse\n");
    int count = ManyMouse_Init();
    if (count >= 0) {
        for (int i = 0; i < count; i++) {
            const char *name = ManyMouse_DeviceName(i);
            if (name[0] == 0 || strcasecmp(name, "mouse") == 0) {
                printf("M: Unnamed Mouse\n");
            }
            else {
                printf("M: %s\n", ManyMouse_DeviceName(i));
            }
        }
        ManyMouse_Quit();
    }

    printf("# listing joysticks\n");
#ifdef USE_SDL
    if (SDL_Init(SDL_INIT_JOYSTICK ) < 0) {
        printf("# SDL_Init(SDL_INIT_JOYSTICK ) < 0\n");
        return;
    }
    printf("# SDL_NumJoysticks(): %d\n", SDL_NumJoysticks());
    for(int i = 0; i < SDL_NumJoysticks(); i++) {
        if (SDL_JoystickName(i)[0] == '\0') {
            printf("J: Unnamed\n");
        }
        else {
            printf("J: %s\n", SDL_JoystickName(i));
        }
    }
#else
    printf("# USE_SDL is not defined\n");
#endif
    printf("# listing joysticks done\n");
}

extern int disk_debug_logging;
extern int g_frame_debug_logging;
extern int g_fsdb_debug;
extern int g_random_debug_logging;
extern int inputdevice_logging;

static void configure_logging(const char *logstr)
{
    if (fs_config_get_int(OPTION_LOG_BSDSOCKET) == 1) {
        log_bsd = 1;
    }

    if (!logstr) {
        fs_log("configure logging: none\n");
        return;
    }
    fs_log("configure logging: %s\n", logstr);
    int all = strstr(logstr, "all") != 0;
    int uae_all = all || strstr(logstr, "uae") != 0;
    if (uae_all || strstr(logstr, "uae_disk")) {
        disk_debug_logging = 2;
    }
    if (uae_all || strstr(logstr, "uae_rand")) {
        g_random_debug_logging = 2;
    }
    if (uae_all || strstr(logstr, "uae_input")) {
        inputdevice_logging = 0xffff;
    }
    if (uae_all || strstr(logstr, "uae_fs")) {
        g_fsdb_debug = 1;
    }
    if (uae_all || strstr(logstr, "uae_frame")) {
        g_frame_debug_logging = 1;
    }
}

static void cleanup_old_file(const char *path)
{
    char *p = fs_uae_expand_path(path);
    if (fs_path_exists(p)) {
        if (fs_path_is_dir(p)) {
            fs_log("trying to remove old directory %s\n", p);
            g_rmdir(p);
        }
        else {
            fs_log("trying to remove old file %s\n", p);
            g_unlink(p);
        }
    }
    free(p);
}

static void cleanup_old_files()
{
    // Logs are now stored in $BASE/Cache/Logs by default
    cleanup_old_file("$BASE/Logs/FS-UAE.log");
    cleanup_old_file("$BASE/Logs/FS-UAE.log.txt");
    cleanup_old_file("$BASE/Logs/DebugConfig.uae");
    cleanup_old_file("$BASE/Logs/Launcher.log.txt");
    cleanup_old_file("$BASE/Logs/Synchronization.log");
    // try to remove the dir - if it now is empty
    cleanup_old_file("$BASE/Logs");
}

static bool check_extension(const char *path, const char *ext)
{
    if (path == NULL) {
        return false;
    }
    gchar* path_lower = g_ascii_strdown(path, -1);
    bool result = g_str_has_suffix(path_lower, ext);
    g_free(path_lower);
    return result;
}

#ifdef LINUX
static void check_linux_cpu_governor()
{
    gchar *governor;
    if (!g_file_get_contents(
            "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor",
            &governor, NULL, NULL)) {
        return;
    }
    g_strstrip(governor);
    fs_log("CPU scaling governor: '%s'\n", governor);
    if (fs_config_get_boolean(OPTION_GOVERNOR_WARNING) != 1) {
        return;
    }
    if (strcmp(governor, "performance") != 0) {
        fs_emu_warning(
            _("CPU scaling governor is '%s', not '%s'"),
            governor,
            "performance"
        );
        fs_emu_warning(_("Emulation frame rate may suffer"));
    }
    g_free(governor);
}
#endif

static const char *overlay_names[] = {
    "df0_led",     // 0
    "df1_led",     // 1
    "df2_led",     // 2
    "df3_led",     // 3
    "df0_disk",    // 4
    "df1_disk",    // 5
    "df2_disk",    // 6
    "df3_disk",    // 7
    "power_led",   // 8
    "hd_led",      // 9
    "cd_led",      // 10
    "md_led",      // 11

    "df0_d1",      // 12
    "df0_d0",
    "df1_d1",
    "df1_d0",
    "df2_d1",
    "df2_d0",
    "df3_d1",
    "df3_d0",
    NULL,
};

#if defined(__x86_64__) || defined(_M_AMD64) || defined(_M_X64)
#define ARCH_NAME_2 "x86-64"
#elif defined(__i386__) || defined (_M_IX86)
#define ARCH_NAME_2 "x86"
#elif defined(__ppc__)
#define ARCH_NAME_2 "PPC"
#elif defined(__arm__)
#define ARCH_NAME_2 "ARM"
#else
#define ARCH_NAME_2 "?"
#endif

#define COPYRIGHT_NOTICE "FS-UAE " FSUAE_EDITION " (%s, built for %s %s)\n" \
"Copyright 1995-2002 Bernd Schmidt, 1999-2017 Toni Wilen,\n" \
"2003-2007 Richard Drummond, 2006-2011 Mustafa 'GnoStiC' Tufan,\n" \
"2011-2026 Frode Solheim, and contributors.\n" \
"\n" \
"This is free software; see the file COPYING for copying conditions. There\n" \
"is NO warranty; not even for MERCHANTABILITY or FITNESS FOR A PARTICULAR\n" \
"PURPOSE. See the README for more copyright info, and the source code for\n" \
"a full list of contributors\n\n"

#define EXTRA_HELP_TEXT "" \
"Documentation is available at http://fs-uae.net/documentation\n" \
"(See http://fs-uae.net/options for a list of configuration options)\n" \
"\n"

FILE *g_state_log_file = NULL;

int main(int argc, char *argv[])
{
    fs_uae_argc = argc;
    fs_uae_argv = argv;
    fs_set_argv(argc, argv);

#ifdef WITH_CEF
    cef_init(argc, argv);
#endif

    char **arg;
    arg = argv + 1;
    while (arg && *arg) {
        if (strcmp(*arg, "--list-joysticks") == 0) {
            list_joysticks();
            exit(0);
        } else if (strcmp(*arg, "--list-devices") == 0) {
            list_joysticks();
            exit(0);
        } else if (strcmp(*arg, "--version") == 0) {
            printf("%s\n", fsuae_buildinfo_get_version());
            exit(0);
        } else if (strcmp(*arg, "--help") == 0) {
            printf(COPYRIGHT_NOTICE, fsuae_buildinfo_get_version(), OS_NAME_2,
                   ARCH_NAME_2);
            printf(EXTRA_HELP_TEXT);
            exit(0);
        }
        arg++;
    }

    fs_init();
    /* The build header (the version, and where the build comes from) first, so that it is at the
     * top of the log file: what is logged before the log file is opened is copied to its top
     * (fs_config_set_log_file). */
    fsuae_buildinfo_log_header();
    int error = fs_data_init(SHARE_DIR_NAME, "fs-uae.dat");
    if (error) {
        printf("WARNING: error (%d) loading fs-uae.dat\n", error);
    }

    fs_set_prgname("fs-uae");
    fs_set_application_name("Amiga Emulator");

    amiga_set_log_function(log_to_libfsemu);

    //result = parse_options(argc, argv);

    printf(COPYRIGHT_NOTICE, fsuae_buildinfo_get_version(), OS_NAME_2, ARCH_NAME_2);
    fs_log(COPYRIGHT_NOTICE, fsuae_buildinfo_get_version(), OS_NAME_2, ARCH_NAME_2);

    char *current_dir = g_get_current_dir();
    fs_log("current directory is %s\n", current_dir);
    g_free(current_dir);

    amiga_init();

#ifdef MACOSX
    /* Can be overriden via environment variable (or launcher setting):
     *  SDL_VIDEO_MAC_FULLSCREEN_SPACES = 1 */
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");

    SDL_Init(SDL_INIT_EVERYTHING);
    SDL_PumpEvents();
    SDL_Event event;
    fs_log("OS X: Check for pending SDL_DROPFILE event\n");
    while (SDL_PollEvent(&event)) {
        fs_log("Got SDL event 0x%x\n", event.type);
        if (event.type == SDL_DROPFILE) {
            if (event.drop.file != NULL) {
                g_fs_uae_config_file_path = strdup(event.drop.file);
            }
            SDL_free(event.drop.file);
        }
    }
#endif

    // skip first entry
    arg = argv + 1;
    if (g_fs_uae_config_file_path == NULL) {
        while (arg && *arg) {
            const gchar *test_path = *arg;
            if (test_path && fs_path_exists(test_path)) {
                if (check_extension(test_path, ".fs-uae")) {
                    g_fs_uae_config_file_path = g_strdup(test_path);
                } else if (check_extension(test_path, ".conf")) {
                    g_fs_uae_config_file_path = g_strdup(test_path);
                } else if (check_extension(test_path, ".adf")) {
                    g_fs_uae_disk_file_path = g_strdup(test_path);
                } else if (check_extension(test_path, ".ipf")) {
                    g_fs_uae_disk_file_path = g_strdup(test_path);
                } else if (check_extension(test_path, ".dms")) {
                    g_fs_uae_disk_file_path = g_strdup(test_path);
                }
            }
            arg++;
        }
    }

    /* Parse options first, in case base_dir, logging  options etc is
     * specified on the command line. */
    fs_config_parse_options(argc - 1, argv + 1);

    fs_log("\n");
    fs_log(LOG_LINE);
    fs_log("libfsemu init\n");
    fs_log(LOG_LINE);
    fs_log("\n");

    fs_emu_path_set_expand_function(fs_uae_expand_path);

    fs_emu_init_overlays(overlay_names);
    fse_init_early();

    /* Then load the config file and set data dir */
    load_config_file();
    fs_set_data_dir(fs_uae_data_dir());

    init_i18n();

    if (g_fs_uae_disk_file_path) {
        fs_config_set_string(OPTION_FLOPPY_DRIVE_0, g_fs_uae_disk_file_path);
        g_warn_about_missing_config_file = 0;
    }

    if (g_warn_about_missing_config_file) {
        fs_emu_warning(_("No configuration file was found"));
    }
#if 0
    const char *expect_version = fs_config_get_const_string(
                OPTION_EXPECT_VERSION);
    if (expect_version && strcmp(expect_version, PACKAGE_VERSION) != 0) {
        fs_emu_warning(_("Expected FS-UAE version %s, got %s"),
                       expect_version, PACKAGE_VERSION);
    }
#endif

#ifdef LINUX
    if (fs_config_get_boolean(OPTION_GAME_MODE) != 0) {
        if (gamemode_request_start() < 0) {
            fs_log("GameMode: Request failed: %s\n", gamemode_error_string());
        } else {
            fs_log("GameMode: Enabled game mode\n");
        }
    }
    check_linux_cpu_governor();
#endif

    fs_log("\n");
    fs_log(LOG_LINE);
    fs_log("fs-uae init\n");
    fs_log(LOG_LINE);
    fs_log("\n");

    configure_logging(fs_config_get_const_string("log"));

    fs_log("[GLIB] Version %d.%d.%d (Compiled against %d.%d.%d)\n",
           glib_major_version, glib_minor_version, glib_micro_version,
           GLIB_MAJOR_VERSION, GLIB_MINOR_VERSION, GLIB_MICRO_VERSION);
#if 0
    fs_log("[GLIB] Using system malloc: %s\n",
           g_mem_is_system_malloc() ? "Yes" : "No");
#endif

    fs_emu_set_state_check_function(amiga_get_state_checksum);
    fs_emu_set_rand_check_function(amiga_get_rand_checksum);
    fs_emu_set_quit_function(quit_function);

    // force creation of some recommended default directories
    fs_uae_kickstarts_dir();
    fs_uae_configurations_dir();
    fs_uae_init_path_resolver();
    fs_uae_configure_screenshots_dir();

    fs_uae_plugins_init();

    // must be called early, before fs_emu_init -affects video output
    fs_uae_configure_amiga_model();

    // force creation of state directories
    //fs_uae_flash_memory_dir();
    //fs_uae_save_states_dir();
    //fs_uae_floppy_overlays_dir();
    fs_uae_state_dir();
    /* The cache directory is otherwise first created in the emulation
     * thread (the module ripper and kickstart caches): created here, before
     * any thread starts. */
    fs_uae_cache_dir();

    const char *controllers_dir = fs_uae_controllers_dir();
    if (controllers_dir) {
        fs_emu_set_controllers_dir(controllers_dir);
    }
    const char *logs_dir = fs_uae_logs_dir();
    if (logs_dir) {
        char *log_file;

        log_file = g_build_filename(logs_dir, "FS-UAE.log", NULL);
        if (fs_path_exists(log_file)) {
            g_unlink(log_file);
        }
        g_free(log_file);

        log_file = g_build_filename(logs_dir, "FS-UAE.log.txt", NULL);
        if (fs_path_exists(log_file)) {
            g_unlink(log_file);
        }
        g_free(log_file);

        log_file = g_build_filename(logs_dir, "Emulator.log.txt", NULL);
        if (fs_path_exists(log_file)) {
            g_unlink(log_file);
        }
        g_free(log_file);

        log_file = g_build_filename(logs_dir, "FS-UAE-3.log.txt", NULL);
        fs_config_set_log_file(log_file);
        g_free(log_file);
    }

    fs_config_set_string_if_unset("themes_dir", fs_uae_themes_dir());

    fs_emu_set_pause_function(pause_function);
    fs_emu_set_paused_action_test(is_state_action);

    //fs_uae_init_input();
    fse_init(FS_EMU_INIT_EVERYTHING);

    // we initialize the recording module either it is used or not, so it
    // can delete state-specific recordings (if necessary) when states are
    // saved
    fs_uae_init_recording();

    int deterministic_mode = 0;
    const char* record_file = fs_config_get_const_string("record");
    if (record_file) {
        fs_log("record file specified: %s, forcing deterministic mode\n",
            record_file);
        deterministic_mode = 1;
        fs_uae_enable_recording(record_file);
    } else {
        fs_log("not running in record mode\n");
    }
    if (fs_emu_netplay_enabled() ||
            fs_config_get_boolean(OPTION_DETERMINISTIC) == 1) {
        deterministic_mode = 1;
    }
    amiga_set_warp_sound(fs_config_get_boolean(OPTION_WARP_SOUND) != 0);
    if (deterministic_mode) {
        amiga_set_deterministic_mode();
    }

    if (logs_dir) {
        if (fs_emu_netplay_enabled()) {
            char *sync_log_file = g_build_filename(logs_dir,
                    "Synchronization.log", NULL);
            amiga_set_synchronization_log_file(sync_log_file);
            free(sync_log_file);
        }
    }

#if 1 // def FSE_DRIVERS
    fse_audio_stream_options **options = fs_emu_audio_alloc_stream_options(2);
    options[0]->frequency = fs_emu_audio_output_frequency();
    /* 12 * 2352 is CDDA_BUFFERS * 2352 (blkdev_cdimage.cpp) */
    options[1]->buffer_size = 12 * 2352;
    // begin playing with only one buffer queued
    options[1]->min_buffers = 1;
    fs_emu_audio_configure(options);
    amiga_set_audio_buffer_size(options[0]->buffer_size);
    fs_emu_audio_free_stream_options(options);
#else
    // this stream is for paula output and drive clicks
    // FIXME: could mix drive clicks in its own stream instead, -might
    // give higher quality mixing
    fse_audio_stream_options options;
    options.struct_size = sizeof(fse_audio_stream_options);
    fs_emu_init_audio_stream_options(&options);
    options.frequency = fs_emu_audio_output_frequency();
    fs_emu_init_audio_stream(0, &options);
    amiga_set_audio_buffer_size(options.buffer_size);

    // this stream is for CD audio output (CDTV/CD32)
    fs_emu_init_audio_stream_options(&options);
    // 12 * 2352 is CDDA_BUFFERS * 2352 (blkdev_cdimage.cpp)
    options.buffer_size = 12 * 2352;
    // begin playing with only one buffer queued
    options.min_buffers = 1;
    fs_emu_init_audio_stream(1, &options);
#endif

    amiga_set_audio_callback(audio_callback_function);
    amiga_set_cd_audio_callback(audio_callback_function);
    amiga_set_event_function(event_handler);

    amiga_set_led_function(led_function);
    amiga_on_update_leds(on_update_leds);

    amiga_set_media_function(media_function);
    amiga_set_init_function(on_init);

    if (fs_config_get_boolean(OPTION_JIT_COMPILER) == 1) {
        amiga_init_jit_compiler();
    }

#ifdef WITH_LUA
    amiga_init_lua(fs_emu_acquire_lua, fs_emu_release_lua);
    amiga_init_lua_state(fs_emu_get_lua_state());
    fs_uae_init_lua_state(fs_emu_get_lua_state());
#endif

    if (fs_emu_get_video_format() == FS_EMU_VIDEO_FORMAT_RGBA) {
        amiga_set_video_format(AMIGA_VIDEO_FORMAT_RGBA);
    } else if (fs_emu_get_video_format() == FS_EMU_VIDEO_FORMAT_BGRA) {
        amiga_set_video_format(AMIGA_VIDEO_FORMAT_BGRA);
    } else if (fs_emu_get_video_format() == FS_EMU_VIDEO_FORMAT_R5G6B5) {
        amiga_set_video_format(AMIGA_VIDEO_FORMAT_R5G6B5);
    } else if (fs_emu_get_video_format() == FS_EMU_VIDEO_FORMAT_R5G5B5A1) {
        amiga_set_video_format(AMIGA_VIDEO_FORMAT_R5G5B5A1);
    } else {
        fs_emu_warning("Unsupported video format requested");
    }
    amiga_add_rtg_resolution(672, 540);
    amiga_add_rtg_resolution(960, 540);
    amiga_add_rtg_resolution(672 * 2, 540 * 2);
    amiga_add_rtg_resolution(fs_emu_get_windowed_width(),
            fs_emu_get_windowed_height());
    amiga_add_rtg_resolution(fs_emu_get_fullscreen_width(),
            fs_emu_get_fullscreen_height());
    fs_uae_init_video();

    //fs_uae_init_keyboard();
    fs_uae_init_mouse();
    fs_uae_configure_menu();

    const char *value = fs_config_get_const_string("whdload_quit_key");
    if (value) {
        sscanf(value, "%02x", &whdload_quit_key);
        if (whdload_quit_key) {
            fs_log("Using WHDLoad quit key: %02X\n", whdload_quit_key);
        }
    }

    fs_emu_run(main_function);
    fs_log("fs-uae shutting down, fs_emu_run returned\n");
    if (g_rmdir(fs_uae_state_dir()) == 0) {
        fs_log("state dir %s was removed because it was empty\n",
                fs_uae_state_dir());
    }
    else {
        fs_log("state dir %s was not removed (non-empty)\n",
                fs_uae_state_dir());
    }
    fs_log("end of main function\n");
    cleanup_old_files();

#ifdef WITH_CEF
    cef_destroy();
#endif
    return 0;
}
