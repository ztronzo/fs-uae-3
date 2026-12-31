#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <uae/uae.h>
#include <fs/emu.h>
#include <fs/fs.h>
#include <fs/i18n.h>
#include <fs/time.h>
#include "fs-uae.h"
#include "config-common.h"
#include "options.h"

#define NUM_SAVE_SLOTS 9
/* "Saved State 0.uss" is not a slot for the player: it is put there by a
 * front-end, for example the state a net play game starts from. */
#define STATE_0_SLOT -1
/// TRANSLATORS: This is a menu entry and must not be too long: If you struggle
/// to get in short enough, just translate "No Device" instead.
/// The context is that no host device is inserted into the joystick port.
#define NO_HOST_DEVICE _("No Host Device")
/// TRANSLATORS: This is a menu entry and must not be too long: If you struggle
/// to get in short enough, just translate "No Device" instead.
/// The context is that nothing (no emulated device) is inserted into the
/// joystick port.
#define NO_AMIGA_DEVICE _("No Amiga Device")

static int pause_function(fs_emu_menu_item *item, void **data) {
    fs_emu_log("pause_function\n");
    //return FS_EMU_MENU_RESULT_CLOSE;
    fs_emu_pause(!fs_emu_is_paused());
    return FS_EMU_MENU_RESULT_UPDATE;
}

static int hard_reset_function(fs_emu_menu_item *item, void **data) {
    fs_emu_log("hard_reset_function\n");
    fs_emu_queue_action(INPUTEVENT_SPC_HARDRESET, 1);
    return FS_EMU_MENU_RESULT_CLOSE | FS_EMU_MENU_RESULT_ROOT;
}

static int soft_reset_function(fs_emu_menu_item *item, void **data) {
    fs_emu_log("soft_reset_function\n");
    fs_emu_queue_action(INPUTEVENT_SPC_SOFTRESET, 1);
    return FS_EMU_MENU_RESULT_CLOSE | FS_EMU_MENU_RESULT_ROOT;
}

static int reset_menu_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    /// TRANSLATORS: Reset Amiga as in reboot the computer
    fs_emu_menu_item_set_title(item, _("Reset Amiga"));
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    /// TRANSLATORS: Soft reset reboots the computer without a power cycle
    fs_emu_menu_item_set_title(item, _("Soft Reset"));
    fs_emu_menu_item_set_activate_function(item, soft_reset_function);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    /// TRANSLATORS: Hard reset is a computer reboot with an emulated power
    /// cycle
    fs_emu_menu_item_set_title(item, _("Hard Reset"));
    fs_emu_menu_item_set_activate_function(item, hard_reset_function);

    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static char *get_floppy_label(const char* path) {
    if (!path || path[0] == '\0') {
        return g_strdup("");
    }
    char *name = g_path_get_basename(path);
#ifdef USE_GLIB
    GError *error = NULL;
    GRegex *re = g_regex_new(
            "([A-Za-z0-9_ ]*[Dd][Ii][Ss][Kk][A-Za-z0-9_ ]*)",
            0, 0, &error);
    if (error) {
        fs_emu_log(" *** error\n");
        return name;
    }
    GMatchInfo *mi = NULL;
    if (!g_regex_match(re, name, 0, &mi) || !g_match_info_matches(mi)) {
        //fs_emu_log(" *** false\n");
        g_match_info_free(mi);
        g_regex_unref(re);
        return name;
    }
    //fs_emu_log(" *** ok?\n");
    char *result = g_match_info_fetch(mi, 1);
    g_match_info_free(mi);
    g_regex_unref(re);
    if (!result) {
        return name;
    }
    g_free(name);
    return result;
#else
    return name;
#endif
}

static void update_input_item(fs_emu_menu_item *item, int port)
{
    char mode;
    switch (g_fs_uae_input_ports[port].mode) {
    case AMIGA_JOYPORT_NONE:
        mode = 'X';
        break;
    case AMIGA_JOYPORT_DJOY:
        mode = 'J';
        break;
    case AMIGA_JOYPORT_CD32JOY:
        mode = 'C';
        break;
    case AMIGA_JOYPORT_MOUSE:
        mode = 'M';
        break;
    case AMIGA_JOYPORT_LIGHTPEN:
        mode = 'L';
        break;
    default:
        mode = '?';
    }
    /* Net play: the players with a controller in this port. */
    char *players = NULL;
#ifdef WITH_NETPLAY
    players = fs_emu_netplay_port_players(port);
#endif
    bool has_players = players != NULL && players[0] != '\0';
    const char* s = g_fs_uae_input_ports[port].device;
    if (s[0] == '\0') {
        /* No need to say so when it is another player's port. */
        s = has_players ? "" : NO_HOST_DEVICE;
    }
    else if (strcmp(s, "KEYBOARD") == 0) {
        s = _("Keyboard");
    }
    else if (strcmp(s, "MOUSE") == 0) {
        s = _("Mouse");
    }
    char *title = g_strdup_printf("%s%s[%c] %s", has_players ? players : "",
                                  has_players ? " " : "", mode, s);
    g_free(players);
    fs_emu_menu_item_set_title(item, title);
    g_free(title);
}

/* Some menus are made again whenever they are updated. These two keep the
 * same item selected, by its function and idata. */

typedef struct {
    int (*activate)(fs_emu_menu_item *item, void **data);
    int idata;
    int index;
} menu_selection;

static menu_selection clear_menu(fs_emu_menu *menu)
{
    menu_selection selection = { NULL, 0, menu->index };
    if (menu->count > 0) {
        selection.activate = menu->items[menu->index]->activate;
        selection.idata = menu->items[menu->index]->idata;
    }
    for (int i = 0; i < menu->count; i++) {
        fs_unref(menu->items[i]);
    }
    menu->count = 0;
    return selection;
}

static void restore_menu_selection(fs_emu_menu *menu, menu_selection selection)
{
    int first = 0;
    int last = 0;
    menu->index = 0;
    for (int i = 0; i < menu->count; i++) {
        fs_emu_menu_item *item = menu->items[i];
        if (item->type == FS_EMU_MENU_ITEM_TYPE_HEADING) {
            continue;
        }
        if (first == 0) {
            first = i;
        }
        if (i <= selection.index) {
            last = i;
        }
        if (selection.activate != NULL &&
                item->activate == selection.activate &&
                item->idata == selection.idata) {
            menu->index = i;
            return;
        }
    }
    /* It is gone: the one which is in its place, or the first. */
    menu->index = last ? last : first;
}

static fs_emu_menu_item *add_menu_item(fs_emu_menu *menu, const char *title,
        int type, int (*function)(fs_emu_menu_item *item, void **data))
{
    fs_emu_menu_item *item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, title);
    fs_emu_menu_item_set_type(item, type);
    if (function) {
        fs_emu_menu_item_set_activate_function(item, function);
    }
    return item;
}

static void get_drive_for_index(int index, int *type, int *drive) {
    int count = 0;
    int num_floppy_drives = amiga_get_num_floppy_drives();
    int num_cdrom_drives = amiga_get_num_cdrom_drives();
    if (g_fs_uae_amiga_model == MODEL_CD32 ||
            g_fs_uae_amiga_model == MODEL_CDTV) {
        if (num_cdrom_drives < 1) {
            num_cdrom_drives = 1;
        }
    }
    //printf("num drives: floppy %d cd-rom %d\n", num_floppy_drives,
    //        num_cdrom_drives);

    for (int i = 0; i < num_cdrom_drives; i++) {
        if (index == count) {
            *type = 1;
            *drive = i;
            return;
        }
        count++;
    }
    for (int i = 0; i < num_floppy_drives; i++) {
        if (index == count) {
            *type = 0;
            *drive = i;
            return;
        }
        count++;
    }
    *type = -1;
    *drive = 0;
}

static int g_last_save_slot = 0;

static int load_function(fs_emu_menu_item *item, void **data) {
    int slot = item->idata;
    fs_emu_log("load_function slot = %d\n", slot);
    if (slot == STATE_0_SLOT) {
        fs_emu_queue_action(INPUTEVENT_SPC_STATERESTORE, 1);
        return FS_EMU_MENU_RESULT_CLOSE | FS_EMU_MENU_RESULT_ROOT;
    }
    g_last_save_slot = slot;

    //amiga_state_load(slot);
    fs_emu_queue_action(INPUTEVENT_SPC_STATERESTORE1 + slot, 1);
    return FS_EMU_MENU_RESULT_CLOSE | FS_EMU_MENU_RESULT_ROOT;
}

static int save_function(fs_emu_menu_item *item, void **data) {
    int slot = item->idata;
    fs_emu_log("save_function slot = %d\n", slot);
    g_last_save_slot = slot;

    //amiga_state_save(slot);
    fs_emu_queue_action(INPUTEVENT_SPC_STATESAVE1 + slot, 1);
    return FS_EMU_MENU_RESULT_CLOSE | FS_EMU_MENU_RESULT_ROOT;
}

static char *get_state_file(int slot, const char *ext) {
    char *path = g_strdup_printf("%s %d.%s", fs_uae_get_state_base_name(),
            slot + 1, ext);
    return path;
}

static char *check_save_state(int slot) {
    char *title = NULL;
    char *state_file = get_state_file(slot, "uss");
    fs_emu_log("check %s\n", state_file);
    if (fs_path_exists(state_file)) {
        fs_emu_log("exists\n");
        struct fs_stat buf;
        if (fs_stat(state_file, &buf) == 0) {
            //GDate date;
            //g_date_clear(&date, 1);
            //g_date_set_time_t(&date, buf.mtime);
            struct tm tm_struct;
            fs_localtime_r(&buf.mtime, &tm_struct);
            char strbuf[32];
            //g_date_strftime(strbuf, 32, "");
            strftime(strbuf, 32, "%Y-%m-%d %H:%M:%S", &tm_struct);
            //title = fs_strdup_printf("%d", buf.mtime);
            title = g_strdup(strbuf);
        }
    }
    g_free(state_file);
    return title;
}

static int check_save_state_exists(int slot) {
    char *state_file = get_state_file(slot, "uss");
    fs_emu_log("check %s\n", state_file);
    int result = fs_path_exists(state_file);
    free(state_file);
    return result;
}

static void update_save_state_item(fs_emu_menu_item* item, int slot,
        int save) {
    char *title = check_save_state(slot);
    if (title) {
        fs_emu_menu_item_set_title(item, title);
        free(title);
    }
    else {
        fs_emu_menu_item_set_title(item, _("Empty"));
    }
}

/* What is loaded for this slot, see fs_uae_state_0_slot. */
static int load_slot(int slot) {
    return slot + 1 == fs_uae_state_0_slot() ? STATE_0_SLOT : slot;
}

static void update_load_states_menu(fs_emu_menu *menu) {
    for (int i = 0; i < NUM_SAVE_SLOTS; i++) {
        update_save_state_item(menu->items[1 + i], load_slot(i), 0);
    }
}

static void update_save_states_menu(fs_emu_menu *menu) {
    for (int i = 0; i < NUM_SAVE_SLOTS; i++) {
        fs_emu_menu_item *item = menu->items[1 + i];
        update_save_state_item(item, i, 1);
    }
}

#if 0
static int save_state_menu_function(fs_emu_menu_item *menu_item,
        void **result_data) {

    int slot = menu_item->idata;
    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();
    //fs_emu_menu_set_update_function(menu, update_save_states_menu);

    char *title = check_save_state(slot);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    if (title) {
        fs_emu_menu_item_set_title(item, title);
    }
    else {
        fs_emu_menu_item_set_title(item, _("Empty"));
    }
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, _("Load"));
    fs_emu_menu_item_set_idata(item, slot);
    fs_emu_menu_item_set_enabled(item, title != NULL);
    fs_emu_menu_item_set_activate_function(item, load_function);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, _("Save"));
    fs_emu_menu_item_set_idata(item, slot);
    fs_emu_menu_item_set_activate_function(item, save_function);

    if (title) {
        free(title);
    }

    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}
#endif

static int load_states_menu_function(fs_emu_menu_item *unused,
        void **result_data) {
    fs_emu_log("load_states_menu_function\n");
    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();
    fs_emu_menu_set_update_function(menu, update_load_states_menu);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, _("Load State"));
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    for (int i = 0; i < NUM_SAVE_SLOTS; i++) {
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_idata(item, i);
        fs_emu_menu_item_set_enabled(
                item, check_save_state_exists(load_slot(i)));
        fs_emu_menu_item_set_activate_function(item,
                //save_state_menu_function);
                load_function);
    }

    char *state_0 = fs_uae_state_0_slot() == 0 ?
            check_save_state(STATE_0_SLOT) : NULL;
    if (state_0) {
        char *title = g_strdup_printf("%s (0)", state_0);
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, title);
        fs_emu_menu_item_set_idata(item, STATE_0_SLOT);
        fs_emu_menu_item_set_activate_function(item, load_function);
        g_free(title);
        g_free(state_0);
    }

    // focus on the last used slot
    menu->index = g_last_save_slot + 1;

    //create_save_state_menu(menu, 1);
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static int save_states_menu_function(fs_emu_menu_item *unused,
        void **result_data) {
    fs_emu_log("save_states_menu_function\n");
    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();
    fs_emu_menu_set_update_function(menu, update_save_states_menu);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, _("Save State"));
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    for (int i = 0; i < NUM_SAVE_SLOTS; i++) {
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_idata(item, i);
        fs_emu_menu_item_set_activate_function(item,
                //save_state_menu_function);
                save_function);
    }

    // focus on the last used slot
    menu->index = g_last_save_slot + 1;

    //create_save_state_menu(menu, 1);
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static void insert_disk(int drive_index, int disk_index) {
    if (disk_index == -1) {
        fs_emu_log("menu: eject disk from drive %d\n", drive_index);
        int action = INPUTEVENT_SPC_EFLOPPY0 + drive_index;
        fs_emu_queue_action(action, 1);
        //fs_emu_queue_action(action, 0);
        return;
    }
    fs_emu_log("menu: insert disk index %d into df%d\n", disk_index,
            drive_index);
    int action = INPUTEVENT_SPC_DISKSWAPPER_0_0;
    action += drive_index * AMIGA_FLOPPY_LIST_SIZE + disk_index;
    fs_emu_queue_action(action, 1);
}

static void insert_cdrom(int drive_index, int disk_index) {
    if (disk_index == -1) {
        fs_emu_log("menu: eject CD from drive %d\n", drive_index);
        amiga_cdrom_set_file(drive_index, "");
        return;
    }
    fs_emu_log("menu: insert CD index %d into drive %d\n", disk_index,
            drive_index);
    char *key = g_strdup_printf("cdrom_image_%d", disk_index);
    char* path = fs_config_get_string(key);
    free(key);
    if (path == NULL) {
        fs_emu_log("no CD at this index in CD-ROM list\n");
    }
    path = fs_uae_expand_path_and_free(path);
    path = fs_uae_resolve_path_and_free(path, FS_UAE_CD_PATHS);
    amiga_cdrom_set_file(drive_index, path);
    free(path);
}

static int df0_function(fs_emu_menu_item *menu_item, void **result_data) {
    insert_disk(0, fs_emu_menu_item_get_idata(menu_item));
    return FS_EMU_MENU_RESULT_CLOSE;
}

static int df1_function(fs_emu_menu_item *menu_item, void **result_data) {
    insert_disk(1, fs_emu_menu_item_get_idata(menu_item));
    return FS_EMU_MENU_RESULT_CLOSE;
}

static int df2_function(fs_emu_menu_item *menu_item, void **result_data) {
    insert_disk(2, fs_emu_menu_item_get_idata(menu_item));
    return FS_EMU_MENU_RESULT_CLOSE;
}

static int df3_function(fs_emu_menu_item *menu_item, void **result_data) {
    insert_disk(3, fs_emu_menu_item_get_idata(menu_item));
    return FS_EMU_MENU_RESULT_CLOSE;
}

static int cd0_function(fs_emu_menu_item *menu_item, void **result_data) {
    insert_cdrom(0, fs_emu_menu_item_get_idata(menu_item));
    return FS_EMU_MENU_RESULT_CLOSE;
}

static void update_disk_menu(fs_emu_menu *menu) {
    fs_emu_menu_item *item = menu->items[1];
    const char *inserted_path = amiga_floppy_get_file(menu->idata);
    fs_emu_menu_item_set_enabled(item, inserted_path[0] != '\0');
    for (int i = 0; i < menu->count - 2; i++) {
        item = menu->items[i + 2];
        //const char *path = amiga_floppy_get_list_entry(i - 1);
        const char *path = amiga_floppy_get_list_entry(i);
        //printf("inserted in %d: %s\n", menu->idata, inserted_path);
        //printf("at          %d: %s\n", i, path);
        //char *key = fs_strdup_printf("floppy_image_%d", i);
        //char* path = fs_config_get_string(key);
        //free(key);
        if (path == NULL) {
            fs_emu_menu_item_set_enabled(item, 0);
            continue;
        }
        if (strcmp(path, "") == 0) {
            fs_emu_menu_item_set_enabled(item, 0);
        }
        else if (strcmp(inserted_path, path) == 0) {
            fs_emu_menu_item_set_enabled(item, 0);
            // FIXME: move somewhere else?
            menu->index = 2 + i;
        }
        else {
            fs_emu_menu_item_set_enabled(item, 1);
        }
        //free(path);
    }
}

static void update_cd_menu(fs_emu_menu *menu) {
    fs_emu_menu_item *item = menu->items[1];
    const char *inserted_path = amiga_cdrom_get_file(menu->idata);
    // FIXME: enable later
    //fs_emu_menu_item_set_enabled(item, inserted_path[0] != '\0');
    for (int i = 0; i < menu->count - 2; i++) {
        item = menu->items[i + 2];
        char *key = g_strdup_printf("cdrom_image_%d", i);
        char* path = fs_config_get_string(key);
        free(key);
        if (path == NULL) {
            fs_emu_menu_item_set_enabled(item, 0);
            continue;
        }
        if (strcmp(inserted_path, path) == 0) {
            fs_emu_menu_item_set_enabled(item, 0);
            // FIXME: move somewhere else?
            menu->index = 2 + i;
        }
        else {
            fs_emu_menu_item_set_enabled(item, 1);
        }
        free(path);
    }
}

static int media_menu_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    int index = fs_emu_menu_item_get_idata(menu_item);
    int drive, type;
    get_drive_for_index(index, &type, &drive);

    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();

    if (type == 0) { // floppy
        fs_emu_log("disk_menu_function for df%d\n");
        char *str;
        menu->idata = drive;
        fs_emu_menu_set_update_function(menu, update_disk_menu);
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        /// TRANSLATORS: This is a menu entry and must not be too long
        str = g_strdup_printf(_("Insert Into DF%d"), drive);
        fs_emu_menu_item_set_title(item, str);
        free(str);
        fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

        for (int i = -1; i < AMIGA_FLOPPY_LIST_SIZE; i++) {
            item = fs_emu_menu_item_new();
            fs_emu_menu_append_item(menu, item);
            if (i == -1) {
                fs_emu_menu_item_set_title(item, _("Eject"));
            }
            else {
                const char *path = amiga_floppy_get_list_entry(i);
                str = get_floppy_label(path);
                fs_emu_menu_item_set_title(item, str);
                free(str);
            }

            //fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_ITEM);
            fs_emu_menu_item_set_idata(item, i);
            if (drive == 0) {
                fs_emu_menu_item_set_activate_function(item, df0_function);
            }
            else if (drive == 1) {
                fs_emu_menu_item_set_activate_function(item, df1_function);
            }
            else if (drive == 2) {
                fs_emu_menu_item_set_activate_function(item, df2_function);
            }
            else if (drive == 3) {
                fs_emu_menu_item_set_activate_function(item, df3_function);
            }
        }
    }
    else if (type == 1) {
        fs_emu_log("cd_menu_function for CD %d\n");
        char *str;
        menu->idata = drive;
        fs_emu_menu_set_update_function(menu, update_cd_menu);
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        /// TRANSLATORS: This is a menu entry and must not be too long
        str = g_strdup_printf(_("Insert Into CD%d"), drive);
        fs_emu_menu_item_set_title(item, str);
        g_free(str);
        fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, _("Eject"));
        fs_emu_menu_item_set_idata(item, -1);
        fs_emu_menu_item_set_activate_function(item, cd0_function);
        // FIXME: Disabled because inserting nothing seems to make it crash,
        // currently -needs to be investigated
        //fs_emu_menu_item_set_enabled(item, 0);

        for (int i = 0; ; i++) {
            // FIXME: GET FROM UAE OPTIONS...?
            char *key = g_strdup_printf("cdrom_image_%d", i);
            char *path = fs_config_get_string(key);
            free(key);
            if (path == NULL) {
                if (i == 0) {
                    // try starting from index 1
                    continue;
                }
                break;
            }
            item = fs_emu_menu_item_new();
            fs_emu_menu_append_item(menu, item);
            str = get_floppy_label(path);
            fs_emu_menu_item_set_title(item, str);
            free(str);
            //fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_ITEM);
            fs_emu_menu_item_set_idata(item, i);
            if (drive == 0) {
                fs_emu_menu_item_set_activate_function(item, cd0_function);
            }
            free(path);
        }
    }
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static void update_input_menu(fs_emu_menu *menu) {
    int port = menu->idata;
    fs_emu_menu_item *item;
    item = menu->items[1];
    const char* s = g_fs_uae_input_ports[port].device;
    if (s[0] == '\0') {
        s = NO_HOST_DEVICE;
    }
    else if (strcmp(s, "KEYBOARD") == 0) {
        s = _("Keyboard");
    }
    else if (strcmp(s, "MOUSE") == 0) {
        s = _("Mouse");
    }
    fs_emu_menu_item_set_title(item, s);

    if (port < 4) {
        item = menu->items[3];
        if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_NONE) {
            fs_emu_menu_item_set_title(item, NO_AMIGA_DEVICE);
        }
        else if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_MOUSE) {
            fs_emu_menu_item_set_title(item, _("Mouse Mode"));
        }
        else if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_DJOY) {
            fs_emu_menu_item_set_title(item, _("Joystick Mode"));
        }
        else if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_CD32JOY) {
            fs_emu_menu_item_set_title(item, _("CD32 Pad Mode"));
        }
        else if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_LIGHTPEN) {
            fs_emu_menu_item_set_title(item, _("Light Pen Mode"));
        }
        else {
            fs_emu_menu_item_set_title(item, "???");
        }

        item = menu->items[4];
        if (g_fs_uae_input_ports[port].autofire_mode) {
            fs_emu_menu_item_set_title(item, _("Auto-Fire is On"));
        }
        else {
            fs_emu_menu_item_set_title(item, _("Auto-Fire is Off"));
        }

        if (menu->count > 5) {
            fs_emu_menu_item_set_title(menu->items[5], fs_uae_auto_mouse(port) ?
                _("Auto-Mouse is On") : _("Auto-Mouse is Off"));
        }
    }
}

static void set_input_port(int port, const char *device, int remove_other)
{
    strncpy(g_fs_uae_input_ports[port].device, device, MAX_DEVICE_NAME_LEN);
    if (remove_other) {
        for (int i = 0; i < FS_UAE_NUM_INPUT_PORTS; i++) {
            if (i == port) {
                continue;
            }
            if (strcmp(g_fs_uae_input_ports[i].device, device) == 0) {
                strcpy(g_fs_uae_input_ports[i].device, "");
            }
        }
    }
}

static int input_device_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    int port = fs_emu_menu_item_get_idata(menu_item);
    int index = port & 0xff;
    port = port >> 8;

    if (index == 255) {
        fs_log("[menu] port %d set device to \"%s\"\n", port, "");
        set_input_port(port, "", 0);
    }
#if 0
    else if (index == 254) {
        fs_log("[menu] port %d set device to \"%s\"\n", port, "MOUSE");
        set_input_port(port, "MOUSE", 1);
    }
    else if (index == 253) {
        fs_log("[menu] port %d set device to \"%s\"\n", port, "KEYBOARD");
        set_input_port(port, "KEYBOARD", 1);
    }
#endif
    else {
        fs_emu_input_device device;
        if (!fs_ml_input_device_get(index, &device)) {
            return FS_EMU_MENU_RESULT_NONE;
        }
        fs_log("[menu] port %d set device to %s\n", port, device.name);
        set_input_port(port, device.name, 1);
    }
    fs_uae_reconfigure_input_ports_host();
    return FS_EMU_MENU_RESULT_BACK;
}

static fs_emu_menu_item *add_host_device_item(
        fs_emu_menu *menu, const char *title, int device_index)
{
    fs_emu_menu_item *item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, title);
    fs_emu_menu_item_set_idata(item, (menu->idata << 8) | device_index);
    fs_emu_menu_item_set_activate_function(item, input_device_function);
    return item;
}

static void update_input_host_menu(fs_emu_menu *menu)
{
    /* Controllers may come and go while the menu is shown: make the list
     * again, with the same device selected. */
    int port = menu->idata;
    int selected = -1;
    if (menu->count > 0) {
        selected = fs_emu_menu_item_get_idata(menu->items[menu->index]) & 0xff;
    }
    for (int i = 0; i < menu->count; i++) {
        fs_unref(menu->items[i]);
    }
    menu->count = 0;
    menu->index = 1;

    fs_emu_menu_item *item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    /// TRANSLATORS: This is a menu entry and must not be too long
    char *str = g_strdup_printf(_("Joystick Port %d Device"), port);
    fs_emu_menu_item_set_title(item, str);
    g_free(str);
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    add_host_device_item(menu, NO_HOST_DEVICE, 255);

    fs_emu_input_device device;
    for (int i = 0; i < FS_ML_INPUT_DEVICES_MAX; i++) {
        if (!fs_ml_input_device_get(i, &device)) {
            continue;
        }
        const char *s = device.name;
        if (strcmp(s, "KEYBOARD") == 0) {
            s = _("Keyboard");
        }
        else if (strcmp(s, "MOUSE") == 0) {
            s = _("Mouse");
        }
        item = add_host_device_item(menu, s, i);
        fs_emu_menu_item_set_enabled(item, !device.disconnected);
        if (selected == -1 ? strcmp(g_fs_uae_input_ports[port].device,
                device.name) == 0 : selected == i) {
            menu->index = menu->count - 1;
        }
    }
}

static int input_host_menu_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    fs_emu_menu *menu = fs_emu_menu_new();
    menu->idata = fs_emu_menu_item_get_idata(menu_item);
    fs_emu_menu_set_update_function(menu, update_input_host_menu);
    update_input_host_menu(menu);
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static int input_type_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    int port = fs_emu_menu_item_get_idata(menu_item);
    int mode = port & 0xff;
    port = port >> 8;
    if (port < 4) {
        fs_log("[menu] port %d set mode to %d\n", port, mode);
        if (mode == AMIGA_JOYPORT_LIGHTPEN && g_fs_uae_input_ports[port].device[0] &&
                g_ascii_strncasecmp(g_fs_uae_input_ports[port].device, "MOUSE", 5) != 0) {
            /* It is moved with the mouse, not with a controller. */
            strcpy(g_fs_uae_input_ports[port].device, "MOUSE");
        }
        g_fs_uae_input_ports[port].new_mode = mode;
        fs_uae_reconfigure_input_ports_amiga();
    }
    else {
        // this is set directly, locally, for custom joystick ("port 4")
        g_fs_uae_input_ports[port].mode = mode;
        g_fs_uae_input_ports[port].new_mode = mode;
        fs_uae_reconfigure_input_ports_host();
    }
    return FS_EMU_MENU_RESULT_BACK;
}

static int input_amiga_menu_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    int port = fs_emu_menu_item_get_idata(menu_item);
    char *str;
    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();
    menu->idata = port;

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    /// TRANSLATORS: This is a menu entry and must not be too long
    str = g_strdup_printf(_("Joystick Port %d Mode"), port);
    fs_emu_menu_item_set_title(item, str);
    g_free(str);
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    int index = 0;

    item = fs_emu_menu_item_new();
    index++;
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_title(item, NO_AMIGA_DEVICE);
    fs_emu_menu_item_set_idata(item, (port << 8) | 0);
    fs_emu_menu_item_set_activate_function(item, input_type_function);
    if (g_fs_uae_input_ports[port].mode == 0) {
        menu->index = index;
    }

    if (port < 2) {
        item = fs_emu_menu_item_new();
        index++;
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, _("Mouse Mode"));
        fs_emu_menu_item_set_idata(item, (port << 8) | AMIGA_JOYPORT_MOUSE);
        fs_emu_menu_item_set_activate_function(item, input_type_function);
        if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_MOUSE) {
            menu->index = index;
        }
    }

    if (port < 4) {
        item = fs_emu_menu_item_new();
        index++;
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, _("Joystick Mode"));
        fs_emu_menu_item_set_idata(item, (port << 8) | AMIGA_JOYPORT_DJOY);
        fs_emu_menu_item_set_activate_function(item, input_type_function);
        if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_DJOY) {
            menu->index = index;
        }
    }

    if (port < 2) {
        item = fs_emu_menu_item_new();
        index++;
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, _("CD32 Pad Mode"));
        fs_emu_menu_item_set_idata(item, (port << 8) | AMIGA_JOYPORT_CD32JOY);
        fs_emu_menu_item_set_activate_function(item, input_type_function);
        if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_CD32JOY) {
            menu->index = index;
        }

        /* Rarely used: only for a port which the configuration gives a pen. */
        if (fs_uae_light_pen_in_config(port)) {
            item = fs_emu_menu_item_new();
            index++;
            fs_emu_menu_append_item(menu, item);
            fs_emu_menu_item_set_title(item, _("Light Pen Mode"));
            fs_emu_menu_item_set_idata(item, (port << 8) | AMIGA_JOYPORT_LIGHTPEN);
            fs_emu_menu_item_set_activate_function(item, input_type_function);
            if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_LIGHTPEN) {
                menu->index = index;
            }
        }
    }

    if (port >= 4) {
        item = fs_emu_menu_item_new();
        index++;
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, _("Custom Mode"));
        fs_emu_menu_item_set_idata(item, (port << 8) | AMIGA_JOYPORT_DJOY);
        fs_emu_menu_item_set_activate_function(item, input_type_function);
        if (g_fs_uae_input_ports[port].mode == AMIGA_JOYPORT_DJOY) {
            menu->index = index;
        }
    }

    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static int input_autofire_function(fs_emu_menu_item *menu_item,
        void **result_data) {
    int port = fs_emu_menu_item_get_idata(menu_item);
    g_fs_uae_input_ports[port].new_autofire_mode = \
            !g_fs_uae_input_ports[port].new_autofire_mode;
    fs_log("[menu] port %d toggle autofire mode %d\n", port,
            g_fs_uae_input_ports[port].new_autofire_mode);
    fs_uae_reconfigure_input_ports_amiga();
    return FS_EMU_MENU_RESULT_NONE;
}

static int input_auto_mouse_function(fs_emu_menu_item *menu_item,
        void **result_data)
{
    int port = fs_emu_menu_item_get_idata(menu_item);
    /* As an input event, for all players in net play. 1: off, 2: on. */
    fs_emu_queue_action(port == 0 ? INPUTEVENT_UAE_PORT_0_AUTO_MOUSE :
                                    INPUTEVENT_UAE_PORT_1_AUTO_MOUSE,
                        fs_uae_auto_mouse(port) ? 1 : 2);
    return FS_EMU_MENU_RESULT_NONE;
}

static int input_menu_function(
        fs_emu_menu_item *menu_item, void **result_data)
{
    int port = fs_emu_menu_item_get_idata(menu_item);
    fs_emu_log("input_menu_function for port %d\n", port);

    char *str;
    fs_emu_menu_item *item;
    fs_emu_menu *menu = fs_emu_menu_new();
    menu->idata = port;
    fs_emu_menu_set_update_function(menu, update_input_menu);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    /// TRANSLATORS: This is a menu entry and must not be too long
    if (port == 0) {
        str = g_strdup_printf(_("Mouse Port"));
    }
    else if (port == 1) {
        str = g_strdup_printf(_("Joystick Port"));
    }
    else {
        str = g_strdup_printf(_("Joystick Port %d"), port);
    }
    fs_emu_menu_item_set_title(item, str);
    g_free(str);
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

    item = fs_emu_menu_item_new();
    fs_emu_menu_append_item(menu, item);
    fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_MENU);
    fs_emu_menu_item_set_idata(item, port);
    fs_emu_menu_item_set_activate_function(item, input_host_menu_function);

    if (port < 4) {
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_title(item, _("Port Settings"));
        fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_HEADING);

        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_type(item, FS_EMU_MENU_ITEM_TYPE_MENU);
        fs_emu_menu_item_set_idata(item, port);
        fs_emu_menu_item_set_activate_function(item, input_amiga_menu_function);

        // autofire option
        item = fs_emu_menu_item_new();
        fs_emu_menu_append_item(menu, item);
        fs_emu_menu_item_set_idata(item, port);
        fs_emu_menu_item_set_activate_function(item, input_autofire_function);

        if (fs_uae_can_change_auto_mouse(port)) {
            item = fs_emu_menu_item_new();
            fs_emu_menu_append_item(menu, item);
            fs_emu_menu_item_set_idata(item, port);
            fs_emu_menu_item_set_activate_function(
                item, input_auto_mouse_function);
        }
    }

    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static void add_input_item(fs_emu_menu *menu, int port)
{
    fs_emu_menu_item *item = add_menu_item(
            menu, "", FS_EMU_MENU_ITEM_TYPE_MENU, input_menu_function);
    fs_emu_menu_item_set_idata(item, port);
    update_input_item(item, port);
}

/* The joystick port first, then the mouse port and the others. */
static int port_at(int position)
{
    return position < 2 ? 1 - position : position;
}

static bool port_is_enabled(int port)
{
    return g_fs_uae_input_ports[port].mode != AMIGA_JOYPORT_NONE;
}

/* The ports which are not in the main menu, because they are disabled. */
static void update_input_options_menu(fs_emu_menu *menu)
{
    menu_selection selection = clear_menu(menu);
    const char *headings[] = {
        _("Joystick Port"),
        _("Mouse Port"),
        /// TRANSLATORS: This is a menu entry and must not be too long
        _("Parallel Joystick Ports"),
        NULL,
        /// TRANSLATORS: This is a menu entry and must not be too long
        _("Custom Joystick Ports"),
    };
    const char *heading = NULL;
    for (int i = 0; i < FS_UAE_NUM_INPUT_PORTS; i++) {
        if (i < 5 && headings[i] != NULL) {
            heading = headings[i];
        }
        int port = port_at(i);
        if (port_is_enabled(port)) {
            continue;
        }
        if (heading != NULL) {
            add_menu_item(menu, heading, FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
            heading = NULL;
        }
        add_input_item(menu, port);
        if (port >= 4) {
            fs_emu_menu_item_set_enabled(menu->items[menu->count - 1], 0);
        }
    }
    if (menu->count == 0) {
        add_menu_item(menu, _("Input Options"),
                      FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    }
    restore_menu_selection(menu, selection);
}

static int input_options_menu_function(
        fs_emu_menu_item *menu_item, void **result_data)
{
    fs_emu_log("input_options_menu_function\n");
    fs_emu_menu *menu = fs_emu_menu_new();
    fs_emu_menu_set_update_function(menu, update_input_options_menu);
    update_input_options_menu(menu);
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

/* A drive with its disk or CD, for instance "DF0: Disk 1". */
static void add_media_item(fs_emu_menu *menu, int index, int type, int drive)
{
    const char *path = type == 0 ?
            amiga_floppy_get_file(drive) : amiga_cdrom_get_file(drive);
    char *title;
    if (path == NULL || *path == 0) {
        /// TRANSLATORS: Empty or nothing
        title = g_strdup_printf(type == 0 ? _("DF%d: Empty") :
                                /// TRANSLATORS: Empty or nothing
                                _("CD%d: Empty"), drive);
    }
    else {
        char *label = get_floppy_label(path);
        title = g_strdup_printf("%s%d: %s", type == 0 ? "DF" : "CD", drive,
                                label);
        free(label);
    }
    fs_emu_menu_item *item = add_menu_item(
            menu, title, FS_EMU_MENU_ITEM_TYPE_MENU, media_menu_function);
    fs_emu_menu_item_set_idata(item, index);
    g_free(title);
}

#define NUM_FLOPPY_DRIVES 4

static bool floppy_drive_is_enabled(int drive)
{
    return drive < amiga_get_num_floppy_drives() &&
            amiga_floppy_get_drive_type(drive) != AMIGA_FLOPPY_DRIVE_NONE;
}

/* The floppy drives this Amiga does not have. */
static int media_options_menu_function(
        fs_emu_menu_item *menu_item, void **result_data)
{
    fs_emu_menu *menu = fs_emu_menu_new();
    add_menu_item(menu, _("Removable Media"),
                  FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    for (int i = 0; i < NUM_FLOPPY_DRIVES; i++) {
        if (floppy_drive_is_enabled(i)) {
            continue;
        }
        char *title = g_strdup_printf("DF%d: %s", i, _("Disabled"));
        fs_emu_menu_item *item = add_menu_item(
                menu, title, FS_EMU_MENU_ITEM_TYPE_ITEM, NULL);
        fs_emu_menu_item_set_enabled(item, 0);
        g_free(title);
    }
    menu->index = menu->count > 1 ? 1 : 0;
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static char *cpu_throttle_title(void)
{
    double throttle = amiga_get_cpu_throttle();
    return throttle < 0 ? g_strdup(_("CPU Throttle: Maximum")) :
        g_strdup_printf(_("CPU Throttle: %.0f"), throttle);
}

static int cpu_throttle_function(fs_emu_menu_item *menu_item,
                                 void **result_data)
{
    fs_emu_queue_action(INPUTEVENT_UAE_CPU_SPEED,
                        fs_emu_menu_item_get_idata(menu_item) & 0xff);
    /* The menu stays, to go on. */
    return FS_EMU_MENU_RESULT_NONE;
}

static void update_cpu_throttle_menu(fs_emu_menu *menu)
{
    char *title = cpu_throttle_title();
    fs_emu_menu_item_set_title(menu->items[0], title);
    g_free(title);
}

static int cpu_throttle_menu_function(fs_emu_menu_item *menu_item,
                                      void **result_data)
{
    static const int steps[] = { 1, -1, 10, -10 };
    fs_emu_menu *menu = fs_emu_menu_new();
    add_menu_item(menu, "", FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    for (int i = 0; i < 4; i++) {
        char *title = g_strdup_printf("%+d", steps[i] * 1000);
        fs_emu_menu_item *item = add_menu_item(
            menu, title, FS_EMU_MENU_ITEM_TYPE_ITEM, cpu_throttle_function);
        g_free(title);
        fs_emu_menu_item_set_idata(
            item, steps[i] * 1000 / AMIGA_CPU_THROTTLE_UNIT);
    }
    /* Not the same for every player in net play. */
    if (!fs_emu_netplay_enabled()) {
        fs_emu_menu_item *item = add_menu_item(
            menu, _("Maximum"), FS_EMU_MENU_ITEM_TYPE_ITEM,
            cpu_throttle_function);
        fs_emu_menu_item_set_idata(item, AMIGA_CPU_SPEED_MAX);
    }
    menu->index = 1;
    update_cpu_throttle_menu(menu);
    fs_emu_menu_set_update_function(menu, update_cpu_throttle_menu);
    *result_data = menu;
    return FS_EMU_MENU_RESULT_MENU;
}

static void add_cpu_speed_item(fs_emu_menu *menu)
{
    if (!amiga_can_change_cpu_throttle()) {
        return;
    }
    char *title = cpu_throttle_title();
    add_menu_item(menu, title, FS_EMU_MENU_ITEM_TYPE_MENU,
                  cpu_throttle_menu_function);
    g_free(title);
}

static void update_main_menu(fs_emu_menu *menu)
{
    fs_emu_log("update_main_menu\n");
    menu_selection selection = clear_menu(menu);
    fs_emu_menu_item *item;
    bool save_states = !fs_config_false(OPTION_SAVE_STATES);

    add_menu_item(menu, _("Emulator Control"),
                  FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    add_menu_item(menu, fs_emu_is_paused() ||
#ifdef WITH_NETPLAY
                  fs_emu_netplay_paused_by_others() ||
#endif
                  false ? _("Resume") : _("Pause"),
                  FS_EMU_MENU_ITEM_TYPE_ITEM, pause_function);
    item = add_menu_item(menu, _("Load State"), FS_EMU_MENU_ITEM_TYPE_ITEM,
                         load_states_menu_function);
    fs_emu_menu_item_set_enabled(item, save_states);
    item = add_menu_item(menu, _("Save State"), FS_EMU_MENU_ITEM_TYPE_ITEM,
                         save_states_menu_function);
    fs_emu_menu_item_set_enabled(item, save_states);

    add_menu_item(menu, _("Amiga Control"),
                  FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    add_menu_item(menu, _("Reset Amiga"), FS_EMU_MENU_ITEM_TYPE_ITEM,
                  reset_menu_function);
    add_cpu_speed_item(menu);

    /* All ports in use. The disabled ones are under More. */
    add_menu_item(menu, _("Input Options"),
                  FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    bool more = false;
    for (int i = 0; i < FS_UAE_NUM_INPUT_PORTS; i++) {
        int port = port_at(i);
        if (port_is_enabled(port)) {
            add_input_item(menu, port);
        } else {
            more = true;
        }
    }
    if (more) {
        add_menu_item(menu, _("More..."), FS_EMU_MENU_ITEM_TYPE_MENU,
                      input_options_menu_function);
    }

    /* The same for the drives. */
    add_menu_item(menu, _("Removable Media"),
                  FS_EMU_MENU_ITEM_TYPE_HEADING, NULL);
    for (int i = 0; ; i++) {
        int type, drive;
        get_drive_for_index(i, &type, &drive);
        if (type == -1) {
            break;
        }
        if (type == 1 || floppy_drive_is_enabled(drive)) {
            add_media_item(menu, i, type, drive);
        }
    }
    more = false;
    for (int i = 0; i < NUM_FLOPPY_DRIVES; i++) {
        more = more || !floppy_drive_is_enabled(i);
    }
    if (more) {
        add_menu_item(menu, _("More..."), FS_EMU_MENU_ITEM_TYPE_MENU,
                      media_options_menu_function);
    }
    restore_menu_selection(menu, selection);
}

static void toggle_video_standard(void)
{
    /* As an input event: in net play all players switch in the same frame. */
    fs_emu_queue_action(INPUTEVENT_UAE_VIDEO_STANDARD, amiga_is_ntsc() ?
            AMIGA_VIDEO_STANDARD_PAL : AMIGA_VIDEO_STANDARD_NTSC);
}

void fs_uae_configure_menu()
{
    fs_emu_log("fs_uae_configure_menu\n");
    fs_emu_menu_set_video_standard_functions(amiga_is_ntsc,
                                             toggle_video_standard);
    fs_emu_menu *menu = fs_emu_menu_new();
    fs_emu_menu_set_update_function(menu, update_main_menu);
    update_main_menu(menu);
    fs_emu_menu_set_current(menu);
}
