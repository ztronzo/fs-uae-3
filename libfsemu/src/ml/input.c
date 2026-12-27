#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#include <fs/conf.h>
#include <fs/lazyness.h>
#include <fs/log.h>
#include <fs/glib.h>
#include <fs/i18n.h>
#include <fs/ml/options.h>
#include "ml_internal.h"

#include <fs/base.h>
// For fs_emu_mouse_integration
#include <fs/emu.h>

static GQueue *g_input_queue = NULL;
static fs_mutex *g_input_mutex = NULL;
static fs_ml_input_function g_input_function = NULL;

int g_fs_log_input = 0;
int g_fs_ml_first_keyboard_index = 0;
int g_fs_ml_first_mouse_index = 0;
int g_fs_ml_first_joystick_index = 0;

int fs_ml_first_mouse_index(void)
{
    return g_fs_ml_first_mouse_index;
}

/* maps SDL joystick indices to fs_ml indices */
SDL_JoystickID g_fs_ml_sdl_joystick_index_map[MAX_SDL_JOYSTICK_IDS];

/* The joysticks, by fs_ml index. When one is unplugged and comes back, it gets a new SDL instance ID, but keeps its fs_ml index, so
 * the port it is in and its mappings still apply. */
typedef struct {
    SDL_Joystick *joystick;  /* NULL while it is disconnected */
    SDL_JoystickID instance_id;
    SDL_JoystickGUID guid;
    char *path;
    bool known;
} joystick_state;

static joystick_state g_joysticks[FS_ML_INPUT_DEVICES_MAX];

/* The input tables in emu/input.c have room for 64 devices, where the
 * keyboard occupies 15 extra. */
#define MAX_JOYSTICK_DEVICE_INDEX (FS_ML_INPUT_DEVICES_MAX - 15)

#define CURSOR_MODE_ON 1
#define CURSOR_MODE_OFF 0
#define CURSOR_MODE_AUTO -1
static int g_cursor_mode = CURSOR_MODE_ON;

static int g_mouse_integration = 0;

bool fs_ml_mouse_integration(void)
{
    return g_mouse_integration;
}

bool fs_ml_cursor_allowed(void)
{
    return g_cursor_mode != CURSOR_MODE_OFF;
}

fs_ml_event* fs_ml_alloc_event()
{
    return g_malloc(sizeof(fs_ml_event));
}

static void fs_ml_input_event_free(fs_ml_event *event)
{
    g_free(event);
}

void fs_ml_set_input_function(fs_ml_input_function function)
{
    g_input_function = function;
}

int fs_ml_post_event(fs_ml_event* event)
{
    if (g_input_function) {
        g_input_function(event);
    }
    return 1;
}

char *fs_ml_input_fix_joystick_name(const char *name, int upper)
{
    char *n, *temp;
    n = g_strdup(name);
    g_strstrip(n);

    if (n[0] == '\0') {
        g_free(n);
        n = g_strdup("Unnamed");
    }

#if 0
#warning Joystick device test hack enabled
    if (strcasecmp(n, "Microsoft X-Box 360 pad") == 0) {
        /* To test the above hacks. */
        temp = n;
        //n = g_strdup("Hack Test");
        n = g_strdup("XInput Controller #1");
        g_free(temp);
    }
#endif

    if (strncasecmp(n, "XInput Controller #", 19) == 0) {
        /* Hack because parts of the code don't like #x in the original
         * joystick names. SDL 2 has begun naming XInput devices like this. */
        temp = n;
        n = g_strdup("XInput Controller");
        g_free(temp);
    }

    if (strcmp(n, "\xd0\x89") == 0) {
        /* Hack for a specific joystick adapter having a single non-ASCII
         * letter as device name. */
        temp = n;
        n = g_strdup("Hexagons Joystick Adapter");
        g_free(temp);
    }

    if (upper) {
        temp = n;
        n = g_ascii_strup(n, -1);
        g_free(temp);
    }

    char *p = n;
    while (*p) {
        if (*p == '\r' || *p == '\n') {
            *p = ' ';
        }
        p++;
    }

    // GString *string = g_string_new(n);
    // g_free(n);
    // g_string_replace(string, "\r", " ", 0);
    // g_string_replace(string, "\n", " ", 0);
    // // Take ownership of the string data and return it
    // return g_string_free(string, FALSE);
    return n;
}

static const char *joystick_path(int device_index)
{
#if SDL_VERSION_ATLEAST(2, 24, 0)
    return SDL_JoystickPathForIndex(device_index);
#else
    return NULL;
#endif
}

static int fs_ml_check_joystick_blacklist_by_guid(const char *guid)
{
    if (false) {
#if 0
    } else if (strcasecmp(guid, "efbeedfe000000000000504944564944") == 0) {
        /* VIRTUAL HID DEVICE */
        return 1;
#endif
#if 0
    } else if (strcasecmp(guid, "030000000b0400003365000000010000") == 0) {
        /* MOSIC      SPEED-LINK COMPETITION PRO */
        return 1;
#endif
    }
    return 0;
}

GList *fs_ml_input_list_custom_keyboards(void)
{
#if 0
    char *keyboards_path = g_build_filename(
        fs_data_dir(), "Devs", NULL);
#else
    char *keyboards_path = g_build_filename(
        fs_data_dir(), "Devs", "Keyboards", NULL);
#endif
    printf("# Keyboards path: %s\n", keyboards_path);
    GList *list = NULL;
    GDir *dir = g_dir_open(keyboards_path, 0, NULL);
    if (dir) {
        const gchar *name;
        while ((name = g_dir_read_name(dir))) {
            if (!g_str_has_suffix(name, ".ini")) {
                continue;
            }
            gchar *path = g_build_filename(keyboards_path, name, NULL);
            GKeyFile *key_file = g_key_file_new();
            if (!g_key_file_load_from_file(
                    key_file, path, G_KEY_FILE_NONE, NULL)) {
                fs_log("WARNING: Could not load %s\n", path);
                continue;
            }
            gchar *type = g_key_file_get_string(
                        key_file, "device", "type", NULL);
            if (!type || strcmp(type, "keyboard") != 0) {
                g_free(type);
                continue;
            }
            g_free(type);
            gchar *attached = g_key_file_get_string(
                        key_file, "device", "attached", NULL);
            if (!attached || strcmp(attached, "1") != 0) {
                g_free(attached);
                continue;
            }
            g_free(attached);
            char *name2 = g_strdup(name);
            name2[strlen(name) - 4] = '\0';
            gchar *disable_name = g_strdup_printf("%s.disabled", name2);
            gchar *disable_path = g_build_filename(
                keyboards_path, disable_name, NULL);
            g_free(disable_name);
            if (g_file_test(disable_path, G_FILE_TEST_EXISTS)) {
                g_free(disable_path);
                continue;
            }
            g_free(disable_path);
            list = g_list_append(list, name2);
        }
        g_dir_close(dir);
    }
    list = g_list_sort(list, (GCompareFunc) g_ascii_strcasecmp);
    gchar *disable_path = g_build_filename(
                keyboards_path, "Keyboard.disabled", NULL);
    if (!g_file_test(disable_path, G_FILE_TEST_EXISTS)) {
        list = g_list_prepend(list, g_strdup("Keyboard"));
    }
    g_free(disable_path);
    g_free(keyboards_path);
    return list;
}

/* Opens SDL joystick device_index and makes it fs_ml device k. */
static bool add_joystick(int device_index, int k)
{
    if (k >= MAX_JOYSTICK_DEVICE_INDEX) {
        fs_log("[INPUT] WARNING: Reached max num devices\n");
        return false;
    }

    char guid_str[33];
    SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(device_index);
    SDL_JoystickGetGUIDString(guid, guid_str, 33);
    guid_str[32] = '\0';
    fs_log("[INPUT] SDL_JoystickGetDeviceGUID(%d) = %s\n",
           device_index, guid_str);
    if (fs_ml_check_joystick_blacklist_by_guid(guid_str)) {
        fs_log("[INPUT] Blacklisted joystick, not opening!\n");
        return false;
    }

    SDL_Joystick *joystick = SDL_JoystickOpen(device_index);
    fs_log("[INPUT] SDL_JoystickOpen(%d)\n", device_index);
    if (joystick == NULL) {
        fs_log("[INPUT] Could not open joystick: %s\n", SDL_GetError());
        return false;
    }
    SDL_JoystickID instance_id = SDL_JoystickInstanceID(joystick);
    fs_log("[INPUT] Joystick instance ID = %d\n", instance_id);
    if (instance_id < 0 || instance_id >= MAX_SDL_JOYSTICK_IDS) {
        fs_log("[INPUT] SDL_JoystickID > %d\n", MAX_SDL_JOYSTICK_IDS);
        fs_log("[INPUT] Closing joystick\n");
        SDL_JoystickClose(joystick);
        return false;
    }

    fs_ml_input_device *device = &g_fs_ml_input_devices[k];
    device->guid = g_strdup(guid_str);
    char *mapping = SDL_GameControllerMappingForDeviceIndex(device_index);
    if (mapping) {
        fs_log("[INPUT] SDL mapping: %s\n", mapping);
        device->sdl_mapping = g_strdup(mapping);
        SDL_free(mapping);
    }

    const char *sdl_name = SDL_JoystickName(joystick);
    char *name = fs_ml_input_fix_joystick_name(sdl_name ? sdl_name : "", 1);
    /* fs_ml_input_unique_device_name either returns name, or frees it
     * and return another name, so name must be malloced and owned by
     * caller. */
    name = fs_ml_input_unique_device_name(name);

    device->type = FS_ML_JOYSTICK;
    device->index = k;
    static int joystick_number = 0;
    joystick_number += 1;
    if (joystick_number == 1) {
        device->alias = g_strdup("JOYSTICK");
    } else {
        device->alias = g_strdup_printf("JOYSTICK #%d", joystick_number);
    }
    device->hats = SDL_JoystickNumHats(joystick);
    device->buttons = SDL_JoystickNumButtons(joystick);
    device->axes = SDL_JoystickNumAxes(joystick);
    device->balls = SDL_JoystickNumBalls(joystick);
    /* Last, a device without a name does not exist. */
    device->name = name;

    fs_log("[INPUT] Joystick device #%02d found: %s\n",
           joystick_number, name);
    fs_log("[INPUT] %d buttons %d hats %d axes %d balls\n",
           device->buttons, device->hats, device->axes, device->balls);

    g_fs_ml_sdl_joystick_index_map[instance_id] = k;
    g_joysticks[k].joystick = joystick;
    g_joysticks[k].instance_id = instance_id;
    g_joysticks[k].guid = guid;
    g_joysticks[k].path = g_strdup(joystick_path(device_index));
    g_joysticks[k].known = true;
    return true;
}

const char *fs_ml_input_rumble(int index, int low, int high, int duration)
{
    if (index < 0 || index >= FS_ML_INPUT_DEVICES_MAX) {
        return "no such device";
    }
    const char *error = NULL;
    /* The main thread closes the joystick when it is unplugged. SDL finds it
     * by its ID only while it is open, and not while SDL is locked. */
    SDL_LockJoysticks();
    SDL_Joystick *joystick = NULL;
    if (g_joysticks[index].known && g_joysticks[index].joystick != NULL) {
        joystick = SDL_JoystickFromInstanceID(g_joysticks[index].instance_id);
    }
    if (joystick == NULL) {
        error = "not connected";
    } else if (SDL_JoystickRumble(joystick, low, high, duration) != 0) {
        error = SDL_GetError();
        if (error[0] == 0) {
            error = "failed";
        }
    }
    SDL_UnlockJoysticks();
    return error;
}

static void report_mappings(int count, const char *name,
                            void (*report)(const char *))
{
    char *line;
    if (count < 0) {
        line = g_strdup_printf("%s: %s", name, SDL_GetError());
    } else {
        line = g_strdup_printf("Added %d mappings from %s", count, name);
    }
    report(line);
    g_free(line);
}

void fs_ml_input_add_controller_mappings(const char *controllers_dir,
                                         void (*report)(const char *line))
{
    char *data = NULL;
    int size = 0;
    if (fs_get_program_data("gamecontrollerdb.txt", &data, &size) == 0) {
        int count = SDL_GameControllerAddMappingsFromRW(
            SDL_RWFromConstMem(data, size), 1);
        free(data);
        report_mappings(count, "the bundled gamecontrollerdb.txt",
                        report);
    } else {
        report("No bundled gamecontrollerdb.txt");
    }
    if (controllers_dir == NULL) {
        return;
    }
    char *path = g_build_filename(controllers_dir, "gamecontrollerdb.txt",
                                  NULL);
    if (g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        int count = SDL_GameControllerAddMappingsFromFile(path);
        report_mappings(count, path, report);
    }
    g_free(path);
}

static void log_mappings(const char *line)
{
    fs_log("[INPUT] %s\n", line);
}

void fs_ml_input_init()
{
    FS_ML_INIT_ONCE;

    /* The game controller subsystem has SDL's own mappings, which joysticks
     * without a controller file are mapped from. */
    SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER);

    fs_log("[INPUT] fs_ml_input_init\n");
    fs_ml_input_add_controller_mappings(fs_emu_controllers_dir(),
                                        log_mappings);

    g_fs_log_input = getenv("FS_DEBUG_INPUT") && \
            getenv("FS_DEBUG_INPUT")[0] == '1';

    if (fs_config_get_boolean(OPTION_LOG_INPUT) == 1) {
        fs_log("[INPUT] enable input event logging\n");
        g_fs_log_input = 1;
    }

    if (fs_config_get_boolean(OPTION_MOUSE_INTEGRATION) == 1) {
        g_mouse_integration = 1;
    }

    g_cursor_mode = fs_config_get_boolean(OPTION_CURSOR);
    if (fs_config_check_auto(OPTION_CURSOR, FS_CONFIG_AUTO)) {
        if (fs_emu_mouse_integration()) {
            g_cursor_mode = CURSOR_MODE_OFF;
        } else {
            g_cursor_mode = CURSOR_MODE_AUTO;
        }
    }

    g_input_queue = g_queue_new();
    g_input_mutex = fs_mutex_create();

    int size = sizeof(fs_ml_input_device) * FS_ML_INPUT_DEVICES_MAX;
    /* Allocate zeroed memory. */
    g_fs_ml_input_devices = g_malloc0(size);

    fs_ml_initialize_keymap();

    int k = 0;
    g_fs_ml_first_joystick_index = 0;
#if 0
    g_fs_ml_input_devices[k].type = FS_ML_KEYBOARD;
    g_fs_ml_input_devices[k].index = k;
    g_fs_ml_input_devices[k].name = g_strdup("KEYBOARD");
    g_fs_ml_input_devices[k].alias = g_strdup("KEYBOARD");
    k += 1;
#endif
    GList *list = fs_ml_input_list_custom_keyboards();
    GList *iterator = list;
    while (iterator) {
        const char *name = (const char *) iterator->data;
        g_fs_ml_input_devices[k].type = FS_ML_KEYBOARD;
        g_fs_ml_input_devices[k].index = k;
        g_fs_ml_input_devices[k].name = g_strdup(name);
        g_fs_ml_input_devices[k].alias = g_strdup(name);
        k += 1;
        iterator = g_list_next(iterator);
    }
    g_list_free_full(list, g_free);

    g_fs_ml_input_device_count = k;
    fs_ml_mouse_init();
    k = g_fs_ml_input_device_count;

    g_fs_ml_first_joystick_index = g_fs_ml_input_device_count;

    int num_joysticks = SDL_NumJoysticks();
    fs_log("[INPUT] Joystick device count: %d\n", num_joysticks);
    if (SDL_WasInit(SDL_INIT_JOYSTICK) == 0) {
        fs_log("[INPUT] WARNING: Joystick module not initialized\n");
    }
    for (int i = 0; i < num_joysticks; i++) {
        if (add_joystick(i, k)) {
            k += 1;
        }
    }

    g_fs_ml_input_device_count = k;

    fs_ml_initialize_keymap();
}

void fs_ml_input_joystick_removed(SDL_JoystickID instance_id)
{
    for (int k = 0; k < FS_ML_INPUT_DEVICES_MAX; k++) {
        if (g_joysticks[k].joystick == NULL ||
                g_joysticks[k].instance_id != instance_id) {
            continue;
        }
        /* SDL has already sent events releasing its buttons and centering
         * its axes and hats, so nothing remains pressed. */
        fs_log("[INPUT] Joystick instance ID %d disconnected (device %d)\n",
               instance_id, k);
        SDL_JoystickClose(g_joysticks[k].joystick);
        g_joysticks[k].joystick = NULL;
        g_fs_ml_input_devices[k].disconnected = true;
        fs_emu_menu_update_current();
        fs_emu_warning(_("Controller disconnected: %s"),
                       g_fs_ml_input_devices[k].name);
        return;
    }
}

void fs_ml_input_joystick_added(int device_index)
{
    SDL_JoystickID instance_id =
        SDL_JoystickGetDeviceInstanceID(device_index);
    if (instance_id < 0) {
        /* Already gone again. */
        return;
    }
    for (int k = 0; k < FS_ML_INPUT_DEVICES_MAX; k++) {
        if (g_joysticks[k].joystick != NULL &&
                g_joysticks[k].instance_id == instance_id) {
            /* SDL also reports the joysticks which were found at startup. */
            return;
        }
    }

    /* The same kind of controller as a disconnected one. With more than one
     * to choose from, the one which was connected in the same place. */
    SDL_JoystickGUID guid = SDL_JoystickGetDeviceGUID(device_index);
    const char *path = joystick_path(device_index);
    int found = -1;
    for (int k = 0; k < FS_ML_INPUT_DEVICES_MAX; k++) {
        if (!g_joysticks[k].known || g_joysticks[k].joystick != NULL ||
                memcmp(&g_joysticks[k].guid, &guid, sizeof(guid)) != 0) {
            continue;
        }
        bool same_path = path != NULL && g_joysticks[k].path != NULL &&
                strcmp(path, g_joysticks[k].path) == 0;
        if (found == -1 || same_path) {
            found = k;
        }
        if (same_path) {
            break;
        }
    }
    if (found == -1) {
        /* A new one: it can be selected for a port in the menu. */
        int k = g_fs_ml_input_device_count;
        if (add_joystick(device_index, k)) {
            g_fs_ml_input_device_count = k + 1;
            fs_emu_input_device_added(k);
            fs_emu_menu_update_current();
            fs_emu_warning(_("Controller connected: %s"),
                           g_fs_ml_input_devices[k].name);
        }
        return;
    }
    if (instance_id >= MAX_SDL_JOYSTICK_IDS) {
        fs_log("[INPUT] SDL_JoystickID > %d\n", MAX_SDL_JOYSTICK_IDS);
        return;
    }

    SDL_Joystick *joystick = SDL_JoystickOpen(device_index);
    if (joystick == NULL) {
        fs_log("[INPUT] Could not reopen joystick: %s\n", SDL_GetError());
        return;
    }
    g_joysticks[found].joystick = joystick;
    g_joysticks[found].instance_id = instance_id;
    g_free(g_joysticks[found].path);
    g_joysticks[found].path = g_strdup(path);
    g_fs_ml_sdl_joystick_index_map[instance_id] = found;
    g_fs_ml_input_devices[found].disconnected = false;
    fs_emu_menu_update_current();
    fs_log("[INPUT] Joystick reconnected with instance ID %d (device %d)\n",
           instance_id, found);
    fs_emu_warning(_("Controller reconnected: %s"),
                   g_fs_ml_input_devices[found].name);
}
