#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdlib.h>
#include <string.h>

#include <uae/uae.h>
#include <fs/emu.h>
#include <fs/emu/options.h>
#include <fs/i18n.h>
#include <fs/ml.h>
#include "fs-uae.h"
#include "options.h"

/* Options rumble_1, rumble_2, ...: the controller rumbles when something
 * happens in the game, seen in the memory of the Amiga. For example
 *   rumble_1 = find $76F0 5328 0001
 *   rumble_2 = watch $7AC9 b dec vib 50 50 250
 * find: bytes of the game (its code) which are there while it runs; with more
 *   than one find line, one of them is enough. Nothing rumbles without.
 * watch: an address, its size (b, w or l), when (dec, inc, change, eq N,
 *   below N, above N), vib and the strength of the large and the small motor
 *   in percent, and how long in milliseconds. port N: the controller in that
 *   port, else the one in port 1, or this player's in net play.
 * The memory is only read, once per frame, so this does not affect the Amiga
 * or net play. */

#define MAX_LINES 64
#define MAX_FINDS 16
#define MAX_WATCHES 32
#define MAX_FIND_BYTES 32
#define MAX_LOGGED 100

enum { COND_DEC, COND_INC, COND_CHANGE, COND_EQ, COND_BELOW, COND_ABOVE };

static const char *g_conditions[] = {
    "dec", "inc", "change", "eq", "below", "above", NULL
};

typedef struct {
    uint32_t address;
    int count;
    uint8_t bytes[MAX_FIND_BYTES];
} rumble_find;

typedef struct {
    uint32_t address;
    int size;
    int condition;
    uint32_t operand;
    int low;
    int high;
    int duration;
    int port;
    bool have_last;
    uint32_t last;
} rumble_watch;

static rumble_find g_finds[MAX_FINDS];
static int g_find_count;
static rumble_watch g_watches[MAX_WATCHES];
static int g_watch_count;
static bool g_found;

static bool parse_number(const char *s, uint32_t *value)
{
    int base = 10;
    if (*s == '$') {
        s++;
        base = 16;
    } else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        base = 16;
    }
    if (!g_ascii_isxdigit(*s)) {
        return false;
    }
    char *end;
    *value = (uint32_t) strtoul(s, &end, base);
    return *end == 0;
}

static bool parse_find(char **parts, int count)
{
    if (count < 3 || g_find_count == MAX_FINDS) {
        return false;
    }
    rumble_find find = {};
    if (!parse_number(parts[1], &find.address)) {
        return false;
    }
    for (int i = 2; i < count; i++) {
        size_t len = strlen(parts[i]);
        if (len % 2 != 0) {
            return false;
        }
        for (size_t j = 0; j < len; j += 2) {
            int hi = g_ascii_xdigit_value(parts[i][j]);
            int lo = g_ascii_xdigit_value(parts[i][j + 1]);
            if (hi < 0 || lo < 0 || find.count == MAX_FIND_BYTES) {
                return false;
            }
            find.bytes[find.count++] = hi << 4 | lo;
        }
    }
    if (find.count < 2) {
        return false;
    }
    g_finds[g_find_count++] = find;
    return true;
}

static bool parse_percent(const char *s, int *value)
{
    uint32_t v;
    if (!parse_number(s, &v)) {
        return false;
    }
    *value = MIN(v, 100);
    return true;
}

static bool parse_watch(char **parts, int count)
{
    if (count < 6 || g_watch_count == MAX_WATCHES) {
        return false;
    }
    rumble_watch watch = {};
    watch.port = -1;
    watch.duration = 1000;
    if (!parse_number(parts[1], &watch.address)) {
        return false;
    }
    if (g_ascii_strcasecmp(parts[2], "b") == 0) {
        watch.size = 1;
    } else if (g_ascii_strcasecmp(parts[2], "w") == 0) {
        watch.size = 2;
    } else if (g_ascii_strcasecmp(parts[2], "l") == 0) {
        watch.size = 4;
    } else {
        return false;
    }
    watch.condition = -1;
    for (int i = 0; g_conditions[i]; i++) {
        if (g_ascii_strcasecmp(parts[3], g_conditions[i]) == 0) {
            watch.condition = i;
        }
    }
    int i = 4;
    if (watch.condition < 0) {
        return false;
    }
    if (watch.condition >= COND_EQ && !parse_number(parts[i++],
                                                    &watch.operand)) {
        return false;
    }
    bool vib = false;
    while (i < count) {
        uint32_t n;
        if (g_ascii_strcasecmp(parts[i], "port") == 0 && i + 1 < count &&
                parse_number(parts[i + 1], &n) && n < 4) {
            watch.port = n;
            i += 2;
        } else if (g_ascii_strcasecmp(parts[i], "vib") == 0 && !vib) {
            i++;
            if (i == count || !parse_percent(parts[i++], &watch.low)) {
                return false;
            }
            watch.high = watch.low;
            if (i < count && parse_percent(parts[i], &watch.high)) {
                i++;
                if (i < count && parse_number(parts[i], &n)) {
                    watch.duration = CLAMP(n, 20, 10000);
                    i++;
                }
            }
            vib = true;
        } else {
            return false;
        }
    }
    if (!vib) {
        return false;
    }
    g_watches[g_watch_count++] = watch;
    return true;
}

void fs_uae_init_rumble(void)
{
    if (fs_config_get_boolean(OPTION_RUMBLE) == 0) {
        return;
    }
    for (int n = 1; n <= MAX_LINES; n++) {
        char *key = g_strdup_printf("rumble_%d", n);
        const char *value = fs_config_get_const_string(key);
        if (value && value[0]) {
            /* Without the empty parts, for more than one space. */
            char **split = g_strsplit_set(value, " \t", 0);
            GPtrArray *parts = g_ptr_array_new();
            for (char **part = split; *part; part++) {
                if (**part) {
                    g_ptr_array_add(parts, *part);
                }
            }
            char **p = (char **) parts->pdata;
            int count = parts->len;
            bool ok = false;
            if (count > 0 && g_ascii_strcasecmp(p[0], "find") == 0) {
                ok = parse_find(p, count);
            } else if (count > 0 && g_ascii_strcasecmp(p[0], "watch") == 0) {
                ok = parse_watch(p, count);
            }
            if (ok) {
                fs_log("[RUMBLE] %s = %s\n", key, value);
            } else {
                fs_emu_warning(_("Error in option %s"), key);
            }
            g_ptr_array_free(parts, TRUE);
            g_strfreev(split);
        }
        g_free(key);
    }
    if (g_watch_count > 0 && g_find_count == 0) {
        fs_log("[RUMBLE] No find line, so nothing will rumble\n");
        g_watch_count = 0;
    }
}

static bool find_game(void)
{
    for (int i = 0; i < g_find_count; i++) {
        const rumble_find *find = &g_finds[i];
        int k = 0;
        uint32_t value;
        while (k < find->count &&
                amiga_peek_ram(find->address + k, 1, &value) &&
                value == find->bytes[k]) {
            k++;
        }
        if (k == find->count) {
            return true;
        }
    }
    return false;
}

/* The controller of this computer in the port, or -1. In net play, the ports
 * of the other players have no device here. */
static int port_joystick(int port)
{
    const fs_uae_input_port *p = &g_fs_uae_input_ports[port];
    if (p->mode == AMIGA_JOYPORT_NONE || p->device[0] == 0) {
        return -1;
    }
    fs_ml_input_device device;
    for (int i = 0; i < FS_ML_INPUT_DEVICES_MAX; i++) {
        if (fs_ml_input_device_get(i, &device) && device.name &&
                device.type == FS_ML_JOYSTICK &&
                (g_ascii_strcasecmp(device.name, p->device) == 0 ||
                 g_ascii_strcasecmp(device.alias, p->device) == 0)) {
            return i;
        }
    }
    return -1;
}

static void rumble(const rumble_watch *watch, uint32_t value)
{
    static int logged;
    static const int order[] = { 1, 0, 2, 3 };
    int port = watch->port;
    int device = -1;
    if (port >= 0) {
        device = port_joystick(port);
    } else {
        for (int i = 0; i < 4 && device < 0; i++) {
            port = order[i];
            device = port_joystick(port);
        }
    }
    const char *result = "no controller here";
    if (device >= 0) {
        result = fs_ml_input_rumble(device, watch->low * 65535 / 100,
                                    watch->high * 65535 / 100,
                                    watch->duration);
        if (result == NULL) {
            result = "ok";
        }
    }
    if (logged < MAX_LOGGED) {
        logged++;
        fs_log("[RUMBLE] Frame %d: $%X %u -> %u, port %d, device %d: %s\n",
               g_fs_uae_frame, watch->address, watch->last, value, port,
               device, result);
    }
}

static bool condition_met(const rumble_watch *watch, uint32_t value)
{
    switch (watch->condition) {
    case COND_DEC:
        return value < watch->last;
    case COND_INC:
        return value > watch->last;
    case COND_CHANGE:
        return true;
    case COND_EQ:
        return value == watch->operand;
    case COND_BELOW:
        return value < watch->operand && watch->last >= watch->operand;
    case COND_ABOVE:
        return value > watch->operand && watch->last <= watch->operand;
    }
    return false;
}

void fs_uae_update_rumble(void)
{
    if (g_watch_count == 0) {
        return;
    }
    bool found = find_game();
    if (found != g_found) {
        g_found = found;
        static int logged;
        if (logged < MAX_LOGGED) {
            logged++;
            fs_log("[RUMBLE] Frame %d: game %s\n", g_fs_uae_frame,
                   found ? "found" : "gone");
        }
        for (int i = 0; i < g_watch_count; i++) {
            g_watches[i].have_last = false;
        }
    }
    if (!found) {
        return;
    }
    for (int i = 0; i < g_watch_count; i++) {
        rumble_watch *watch = &g_watches[i];
        uint32_t value;
        if (!amiga_peek_ram(watch->address, watch->size, &value)) {
            watch->have_last = false;
            continue;
        }
        if (watch->have_last && value != watch->last &&
                condition_met(watch, value) && !amiga_is_warp_mode()) {
            rumble(watch, value);
        }
        watch->last = value;
        watch->have_last = true;
    }
}
