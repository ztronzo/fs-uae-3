#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <fs/emu.h>
#include <fs/emu/audio.h>
#include <fs/emu/options.h>
#include <fs/emu/render.h>
#include <fs/i18n.h>

#include "menu.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dialog.h"
#include "font.h"
#include "libfsemu.h"
#include "render.h"
#include "texture.h"
#include "theme.h"
#include "video.h"

#ifdef USE_OPENGL
#include <fs/ml/opengl.h>
#endif

#define ITEM_SPACING 46
#define GROUP_SPACING 20
#define SIDEBAR_START_Y   (1080 - 90 - 50)
#define SIDEBAR_END_Y     16

/* Seconds before a long title slides, and pixels per second. */
#define TITLE_SLIDE_WAIT  1.0
#define TITLE_SLIDE_SPEED 300.0
#define TITLE_RIGHT_MARGIN 24

/* Seconds before up / down repeats, and between the first repeats. */
#define REPEAT_DELAY 0.35
#define REPEAT_INTERVAL 0.11
#define REPEAT_MIN_INTERVAL 0.035
#define REPEAT_PAGE_INTERVAL 0.25
#define REPEAT_ACCELERATION 0.88

static fs_emu_font *g_font_title = NULL;
static fs_emu_font *g_font_menu = NULL;

static fs_emu_menu* g_menu = NULL;
static fs_emu_menu* g_top_menu = NULL;
static GList* g_menu_stack = NULL;
static int g_top_menu_focus = 0;

// FIXME: set to 0 later
int g_fs_emu_menu_mode = 0;

static int g_update_current_menu = 0;
int g_fs_emu_resume_on_menu_exit = 0;

void fs_emu_menu_update_current()
{
    g_update_current_menu = 1;
}

fs_emu_font *fs_emu_font_get_title()
{
    return g_font_title;
}

fs_emu_font *fs_emu_font_get_menu()
{
    return g_font_menu;
}

int fs_emu_menu_or_dialog_is_active()
{
    return g_fs_emu_menu_mode || fs_emu_in_dialog_mode();
}

static fs_emu_menu *fs_emu_menu_get_current()
{
    return g_menu;
}

static void select_next(void)
{
    if (g_menu == NULL) {
        return;
    }
    int index = g_menu->index + 1;
    while (index < g_menu->count) {
        if (g_menu->items[index]->type == FS_EMU_MENU_ITEM_TYPE_HEADING) {
            index++;
            continue;
        }
        g_menu->index = index;
        break;
    }
}

static fs_emu_dialog *g_quit_dialog = NULL;
static bool g_quit_requested = false;

void fs_emu_request_quit(void)
{
    if (fs_config_get_boolean(OPTION_CONFIRM_QUIT) != 1) {
        fs_emu_quit();
        return;
    }
    fs_emu_acquire_gui_lock();
    if (g_quit_dialog != NULL) {
        /* Asked already, and the window was closed once more. */
        fs_emu_release_gui_lock();
        fs_log("quit requested again\n");
        fs_emu_quit();
        return;
    }
    fs_log("asking whether to quit\n");
    g_quit_dialog = fs_emu_dialog_create(
            _("Quit?"), _("Quit"), _("Continue"));
    fs_emu_dialog_set_line(g_quit_dialog, 1, _("Enter / fire button: Quit"));
    fs_emu_dialog_set_line(g_quit_dialog, 2, _("Escape: Continue"));
    fs_emu_dialog_show(g_quit_dialog);
    fs_emu_release_gui_lock();
}

/* After an action was sent to the current dialog. */
static void check_quit_dialog(void)
{
    fs_emu_acquire_gui_lock();
    int result = g_quit_dialog ? fs_emu_dialog_result(g_quit_dialog) : 0;
    if (result) {
        fs_emu_dialog_dismiss(g_quit_dialog);
        fs_emu_dialog_destroy(g_quit_dialog);
        g_quit_dialog = NULL;
    }
    fs_emu_release_gui_lock();
    if (result == DIALOG_RESULT_AFFIRMATIVE) {
        fs_emu_quit();
    }
}

static int on_quit(fs_emu_menu_item* item, void **result_data)
{
    fs_emu_log("on_quit selected from menu\n");
    /* The dialog cannot be shown now, the gui lock is held. */
    g_quit_requested = true;
    return FS_EMU_MENU_RESULT_NONE;
}

static int on_volume(fs_emu_menu_item* item, void **result_data)
{
    fs_emu_log("on_volume selected from menu\n");
    //fs_emu_toggle_mute();
    fs_emu_volume_control(-1);
    return FS_EMU_MENU_RESULT_NONE;
}

static int on_aspect(fs_emu_menu_item* item, void **result_data)
{
    fs_emu_log("on_aspect selected from menu\n");
    // fs_emu_video_set_aspect_correction(!fs_emu_video_get_aspect_correction());'
    fse_cycle_stretch_mode();
    /* Set old variable as well */
    fs_emu_video_set_aspect_correction(fse_stretch_mode() != FSE_STRETCH_FILL_SCREEN);
    return FS_EMU_MENU_RESULT_NONE;
}

static int (*g_is_ntsc)(void);
static void (*g_toggle_ntsc)(void);

void fs_emu_menu_set_video_standard_functions(int (*is_ntsc)(void),
                                              void (*toggle)(void))
{
    g_is_ntsc = is_ntsc;
    g_toggle_ntsc = toggle;
}

static int on_video_standard(fs_emu_menu_item *item, void **result_data)
{
    fs_emu_log("on_video_standard selected from menu\n");
    if (g_toggle_ntsc) {
        g_toggle_ntsc();
    }
    return FS_EMU_MENU_RESULT_NONE;
}

void fse_toggle_always_on_top(void)
{
    bool on_top = !fs_ml_always_on_top();
    fs_emu_log("always on top: %d\n", on_top);
    fs_ml_set_always_on_top(on_top);
    fse_notify(0, on_top ? _("Window always on top: on") :
                           _("Window always on top: off"));
}

static int on_always_on_top(fs_emu_menu_item *item, void **result_data)
{
    fse_toggle_always_on_top();
    return FS_EMU_MENU_RESULT_NONE;
}

static int go_back_in_menu_stack(void)
{
    if (g_menu_stack != NULL) {
        fs_unref(g_menu);
        GList* last = g_list_last(g_menu_stack);
        g_menu = last->data;
        g_menu_stack = g_list_delete_link(g_menu_stack, last);
        if (g_menu->update) {
            g_menu->update(g_menu);
        }
        return 1;
    }
    return 0;
}

/* How far below the item before it an item is. */
static int item_distance(fs_emu_menu *menu, int index)
{
    if (menu->items[index]->type == FS_EMU_MENU_ITEM_TYPE_HEADING) {
        return ITEM_SPACING + GROUP_SPACING;
    }
    return ITEM_SPACING;
}

static void select_previous(void)
{
    for (int i = g_menu->index - 1; i >= 0; i--) {
        if (g_menu->items[i]->type != FS_EMU_MENU_ITEM_TYPE_HEADING) {
            g_menu->index = i;
            break;
        }
    }
}

/* Moves by as many items as are visible at once, or to the first or last
 * item. Direction is -1 (up) or 1 (down). */
static void select_page(int direction)
{
    int distance = 0;
    while (true) {
        int last_index = g_menu->index;
        if (direction > 0) {
            select_next();
        } else {
            select_previous();
        }
        if (g_menu->index == last_index) {
            return;
        }
        int upper = MIN(last_index, g_menu->index);
        int lower = MAX(last_index, g_menu->index);
        for (int i = upper + 1; i <= lower; i++) {
            distance += item_distance(g_menu, i);
        }
        if (distance > SIDEBAR_START_Y - SIDEBAR_END_Y) {
            g_menu->index = last_index;
            return;
        }
    }
}

/* Up, down, page up or page down, while it is held. */
static int g_held_action = 0;
static int64_t g_held_next_time = 0;
static double g_held_interval = 0.0;

/* Option menu_scroll_speed, 1.0 is normal. */
static double scroll_speed(void)
{
    static double speed = 0.0;
    if (speed == 0.0) {
        int percent = fs_config_get_int_clamped(
                OPTION_MENU_SCROLL_SPEED, 25, 400);
        speed = percent == FS_CONFIG_NONE ? 1.0 : percent / 100.0;
    }
    return speed;
}

static void update_held_action(int action, int state)
{
    if (state == 0) {
        if (action == g_held_action) {
            g_held_action = 0;
        }
        return;
    }
    g_held_action = 0;
    bool page = action == ACTION_MENU_PAGE_UP ||
            action == ACTION_MENU_PAGE_DOWN;
    if (page || action == ACTION_MENU_UP || action == ACTION_MENU_DOWN) {
        g_held_action = action;
        g_held_interval = (page ? REPEAT_PAGE_INTERVAL : REPEAT_INTERVAL) /
                scroll_speed();
        g_held_next_time = fs_get_monotonic_time() + REPEAT_DELAY * 1000000;
    }
}

/* Moves on while one of them is held, up and down faster and faster. Called for every
 * frame the menu is shown. */
static void repeat_held_action(void)
{
    static int64_t last_time = 0;
    int64_t now = fs_get_monotonic_time();
    if (now - last_time > 250000) {
        /* The menu was closed in the meantime, and the release not seen. */
        g_held_action = 0;
    }
    last_time = now;
    if (g_held_action == 0 || now < g_held_next_time || g_menu == NULL ||
            g_top_menu_focus || fs_emu_dialog_get_current()) {
        return;
    }
    if (g_held_action == ACTION_MENU_DOWN) {
        select_next();
    } else if (g_held_action == ACTION_MENU_PAGE_UP) {
        select_page(-1);
    } else if (g_held_action == ACTION_MENU_PAGE_DOWN) {
        select_page(1);
    } else {
        /* Stops at the first item, and does not go to the top menu. */
        select_previous();
    }
    g_held_next_time = now + g_held_interval * 1000000;
    if (g_held_action == ACTION_MENU_UP || g_held_action == ACTION_MENU_DOWN) {
        g_held_interval = MAX(g_held_interval * REPEAT_ACCELERATION,
                              REPEAT_MIN_INTERVAL / scroll_speed());
    }
}

void fs_emu_menu_function(int action, int state)
{
    update_held_action(action, state);
    if (fs_emu_handle_local_action(action, state)) {
        fs_log("menu shortcut intercepted by action handling\n");
        return;
    }

    fs_emu_acquire_gui_lock();
    fs_emu_dialog *dialog = fs_emu_dialog_get_current();
    if (dialog) {
        fs_emu_dialog_handle_action(action, state);
        fs_emu_release_gui_lock();
        check_quit_dialog();
        return;
    }

    if (state == 0 || g_menu == NULL) {
        fs_emu_release_gui_lock();
        return;
    }

    //printf("fs_emu_menu_function %d %d\n", action, state);
    // we now lock the video render mutex so we do not change rendering
    // state while actually rendering the menu

    // FIXME: Render mutex lock is deprecated
    fs_emu_video_render_mutex_lock();
    if (action == ACTION_MENU_UP) {
        if (g_top_menu_focus) {

        } else {
            int last_index = g_menu->index;
            int index = g_menu->index - 1;
            while (index >= 0) {
                if (g_menu->items[index]->type == \
                        FS_EMU_MENU_ITEM_TYPE_HEADING) {
                    index--;
                    continue;
                }
                g_menu->index = index;
                break;
            }
            if (g_menu->index == last_index) {
                /* We were already at the top-most selectable item, so
                 * we move focus to the top menu. */
                g_top_menu_focus = 1;
            }
        }
    } else if (action == ACTION_MENU_DOWN) {
        if (g_top_menu_focus) {
            g_top_menu_focus = 0;
        }
        else {
            select_next();
        }
    } else if (action == ACTION_MENU_PAGE_UP) {
        if (!g_top_menu_focus) {
            select_page(-1);
        }
    } else if (action == ACTION_MENU_PAGE_DOWN) {
        g_top_menu_focus = 0;
        select_page(1);
    } else if (action == ACTION_MENU_LEFT) {
        if (g_top_menu_focus) {
            if (g_top_menu->index == 0) {
                // special case: skip clock
                g_top_menu->index = 2;
            }
            else if (g_top_menu->index < g_top_menu->count - 1) {
                g_top_menu->index++;
            }
        }
    } else if (action == ACTION_MENU_RIGHT) {
        if (g_top_menu_focus) {
            if (g_top_menu->index == 2) {
                // special case: skip clock
                g_top_menu->index = 0;
            }
            else if (g_top_menu->index > 0) {
                g_top_menu->index--;
            }
        }
    } else if (action == ACTION_MENU_BACK) {
        go_back_in_menu_stack();
    } else if (action == ACTION_MENU_START) {
        fs_emu_menu_toggle();
    } else if (action == ACTION_MENU_ESCAPE) {
        if (!go_back_in_menu_stack()) {
            // no more menus to back out of, go out of menu mode instead
            fs_emu_menu_toggle();
            // hack to clear button input state
            fs_emu_clear_menu_input_states(FS_ML_KEY_ESCAPE);
        }
    } else if (action == ACTION_MENU_PRIMARY) {
        if (g_top_menu_focus) {
            if (g_top_menu->items[g_top_menu->index]->activate) {
                void *result_data = NULL;
                g_top_menu->items[g_top_menu->index]->activate(
                        g_top_menu->items[g_top_menu->index], &result_data);
            }
        } else {
            fs_emu_menu_item *item = g_menu->items[g_menu->index];
            if (item->activate && !item->disabled) {
                void *result_data;
                int result = item->activate(item, &result_data);
                if (result & FS_EMU_MENU_RESULT_CLOSE) {
                    // FIXME: closing the menu here may mean that the state
                    // for the enter key (if it was used to activate an
                    // item) will not be properly reset, disabling for now
                    fs_emu_menu_toggle();
                    fs_emu_clear_menu_input_states(FS_ML_KEY_RETURN);
                    //if (g_menu->update) {
                    //    g_menu->update(g_menu);
                    //}
                }
                if (result & FS_EMU_MENU_RESULT_MENU) {
                    g_menu_stack = g_list_append(g_menu_stack, g_menu);
                    g_menu = result_data;
                    if (g_menu->update) {
                        g_menu->update(g_menu);
                    }
                    while(g_menu->index < g_menu->count - 1 && \
                            g_menu->items[g_menu->index]->type == \
                            FS_EMU_MENU_ITEM_TYPE_HEADING) {
                        select_next();
                    }
                }
                if (result & FS_EMU_MENU_RESULT_UPDATE) {
                    if (g_menu->update) {
                        g_menu->update(g_menu);
                    }
                }
                if (result & FS_EMU_MENU_RESULT_BACK) {
                    go_back_in_menu_stack();
                }
                if (result & FS_EMU_MENU_RESULT_ROOT) {
                    while (g_menu_stack) {
                        go_back_in_menu_stack();
                    }
                }
            }
        }
    }
    fs_emu_video_render_mutex_unlock();
    fs_emu_release_gui_lock();
    if (g_quit_requested) {
        g_quit_requested = false;
        fs_emu_request_quit();
    }
}

void fs_emu_menu_set_current(fs_emu_menu *menu)
{
#if 0
    fs_emu_log("fs_emu_menu_set_current %p\n", menu);
#endif
    g_menu = menu;
    if (g_menu->items[g_menu->index]->type == FS_EMU_MENU_ITEM_TYPE_HEADING) {
        select_next();
    }
}

static void fs_emu_menu_destroy(void* ptr)
{
    fs_log("fs_emu_menu_destroy\n");
    fs_emu_menu* menu = ptr;
    for (int i = 0; i < menu->count; i++) {
        fs_unref(menu->items[i]);
    }
    free(menu);
}

fs_emu_menu *fs_emu_menu_new()
{
    fs_emu_menu *menu = malloc(sizeof(fs_emu_menu));
    memset(menu, 0, sizeof(fs_emu_menu));
    fs_ref_initialize(menu, fs_emu_menu_destroy);
    return menu;
}

static void fs_emu_menu_item_destroy(void* ptr)
{
    //fs_log("fs_emu_menu_item_destroy\n");
    fs_emu_menu_item* item = ptr;
    /*
    if (image->data) {
        free(image->data);
    }
    */
    if (item->title) {
        free(item->title);
    }
    free(item);
}

fs_emu_menu_item *fs_emu_menu_item_new()
{
    fs_emu_menu_item *item = malloc(sizeof(fs_emu_menu_item));
    memset(item, 0, sizeof(fs_emu_menu_item));
    fs_ref_initialize(item, fs_emu_menu_item_destroy);
    return item;
}

void fs_emu_menu_append_item(fs_emu_menu *menu, fs_emu_menu_item *item)
{
    if (menu->count == FS_EMU_MENU_MAX_ITEMS) {
        fs_log("WARNING: Too many menu items, ignoring one\n");
        return;
    }
    menu->items[menu->count] = item;
    menu->count += 1;
}

fs_emu_menu_item *fs_emu_menu_item_at(fs_emu_menu *menu, int index)
{
    //return (fs_emu_menu_item *) g_list_nth_data(menu->items, index);
    return menu->items[index];
}

static int fs_emu_menu_item_count(fs_emu_menu *menu)
{
    //return (fs_emu_menu_item *) g_list_length(menu->items);
    return menu->count;
}

void fs_emu_menu_item_set_type(fs_emu_menu_item *item, int type)
{
    item->type = type;
}

void fs_emu_menu_item_set_enabled(fs_emu_menu_item *item, int enabled)
{
    item->disabled = !enabled;
}

void fs_emu_menu_item_set_title(fs_emu_menu_item *item, const char* title)
{
    if (item->title) {
        free(item->title);
    }
    item->title = g_strdup(title);
}

int fs_emu_menu_item_get_idata(fs_emu_menu_item *item)
{
    return item->idata;
}

void *fs_emu_menu_item_get_pdata(fs_emu_menu_item *item)
{
    return item->pdata;
}

void fs_emu_menu_item_set_idata(fs_emu_menu_item *item, int idata)
{
    item->idata = idata;
}

void fs_emu_menu_item_set_pdata(fs_emu_menu_item *item, void *pdata)
{
    item->pdata = pdata;
}

void fs_emu_menu_set_update_function(fs_emu_menu *menu,
        void (*function)(fs_emu_menu* menu))
{
    menu->update = function;
}

void fs_emu_menu_item_set_activate_function(fs_emu_menu_item *item,
        int (*function)(fs_emu_menu_item* menu_item, void **result))
{
    item->activate = function;
}

/* The font of option menu_font: the name of an included font, or the path to
 * an image. NULL when there is none, or it cannot be used. */
static fs_emu_font *load_configured_menu_font(void)
{
    const char *name = fs_config_get_const_string(OPTION_MENU_FONT);
    if (name == NULL || name[0] == '\0') {
        return NULL;
    }
    fs_emu_font *font = NULL;
    if (g_file_test(name, G_FILE_TEST_IS_REGULAR)) {
        font = fs_emu_font_new_from_file(name);
    } else {
        char *data = NULL;
        int data_size = 0;
        char *path = g_strdup_printf("menu_fonts/%s.png", name);
        if (fs_get_program_data(path, &data, &data_size) == 0) {
            font = fs_emu_font_new_from_data(data, data_size);
        }
        g_free(path);
    }
    if (font == NULL || font->image == NULL || font->h == 0) {
        fs_emu_warning(_("Could not load menu font: %s"), name);
        return NULL;
    }
    return font;
}

static void initialize(void)
{
    static int initialized = 0;
    if (initialized == 1) {
        return;
    }
    initialized = 1;
    fs_emu_log("initializing menu\n");

    char *data;
    int data_size;
    int error;
    data = NULL;
    data_size = 0;
    error = fs_get_program_data("title_font.png", &data, &data_size);
    if (error != 0) {
        fs_emu_warning("Error %d loading title_font.png\n", error);
    }
    g_font_title = fs_emu_font_new_from_data(data, data_size);
    g_font_menu = load_configured_menu_font();
    if (g_font_menu == NULL) {
        data = NULL;
        data_size = 0;
        error = fs_get_program_data("menu_font.png", &data, &data_size);
        if (error != 0) {
            fs_emu_warning("Error %d loading menu_font.png\n", error);
        }
        g_font_menu = fs_emu_font_new_from_data(data, data_size);
    }
#if 0
    char *path;
    path = fs_emu_theme_get_resource_path("title_font.png");
    g_font_title = fs_emu_font_new_from_file(path);
    free(path);
    path = fs_emu_theme_get_resource_path("menu_font.png");
    g_font_menu = fs_emu_font_new_from_file(path);
    free(path);
#endif

    g_top_menu = fs_emu_menu_new();
    fs_emu_menu_item *item;
    // close item
    item = fs_emu_menu_item_new();
    fs_emu_menu_item_set_activate_function(item, on_quit);
    fs_emu_menu_append_item(g_top_menu, item);
    // clock item
    item = fs_emu_menu_item_new();
    //g_top_menu = g_list_append(g_top_menu, item);
    fs_emu_menu_append_item(g_top_menu, item);
    // volume item
    item = fs_emu_menu_item_new();
    fs_emu_menu_item_set_activate_function(item, on_aspect);
    //g_top_menu = g_list_append(g_top_menu, item);
    fs_emu_menu_append_item(g_top_menu, item);
    // aspect item
    item = fs_emu_menu_item_new();
    fs_emu_menu_item_set_activate_function(item, on_volume);
    //g_top_menu = g_list_append(g_top_menu, item);
    fs_emu_menu_append_item(g_top_menu, item);
    // PAL / NTSC item
    item = fs_emu_menu_item_new();
    fs_emu_menu_item_set_activate_function(item, on_video_standard);
    fs_emu_menu_append_item(g_top_menu, item);
    // always on top item
    item = fs_emu_menu_item_new();
    fs_emu_menu_item_set_activate_function(item, on_always_on_top);
    fs_emu_menu_append_item(g_top_menu, item);
}

void fs_emu_menu_init_opengl()
{
    initialize();
}

#define HEADING_TEXT_LEFT (1920 - 560 + 40 + 20 - 28)
#define ITEM_TEXT_LEFT    (1920 - 560 + 40 + 20)
/* Items to keep visible after (and before) the selected one. */
#define SCROLL_MARGIN     3

/* Scrolls as little as possible to show the selected item with some of the
 * items around it. A menu which fits is never scrolled. */
static void update_scroll(fs_emu_menu *menu)
{
    int first = MAX(0, menu->index - SCROLL_MARGIN);
    int last = MIN(menu->count - 1, menu->index + SCROLL_MARGIN);
    int offset = 0;
    int first_offset = 0;
    int last_offset = 0;
    for (int i = 0; i < menu->count; i++) {
        if (i > 0) {
            offset += item_distance(menu, i);
        }
        if (i == first) {
            first_offset = offset;
        }
        if (i == last) {
            last_offset = offset;
        }
    }
    int height = SIDEBAR_START_Y - SIDEBAR_END_Y;
    menu->scroll = MAX(menu->scroll, last_offset - height);
    menu->scroll = MIN(menu->scroll, first_offset);
    menu->scroll = MIN(menu->scroll, MAX(0, offset - height));
}

/* A title which is too long for the sidebar slides to its end and back while
 * it is selected. Returns how far it is moved to the left now. */
static float selected_title_offset(fs_emu_menu *menu, int text_left)
{
    static fs_emu_menu *last_menu = NULL;
    static int last_index = -1;
    static char *last_title = NULL;
    static int64_t start_time = 0;

    const char *title = menu->items[menu->index]->title;
    if (title == NULL) {
        return 0.0;
    }
    int64_t now = fs_get_monotonic_time();
    if (menu != last_menu || menu->index != last_index ||
            last_title == NULL || strcmp(title, last_title) != 0) {
        last_menu = menu;
        last_index = menu->index;
        g_free(last_title);
        last_title = g_strdup(title);
        start_time = now;
    }

    int width = 0;
    fs_emu_font_measure(g_font_menu, title, &width, NULL);
    int distance = text_left + width + TITLE_RIGHT_MARGIN - 1920;
    if (distance <= 0) {
        return 0.0;
    }
    /* A constant speed, to the end and back, with a pause at both ends. */
    double speed = TITLE_SLIDE_SPEED * scroll_speed();
    double slide = distance / speed;
    double t = fmod((now - start_time) / 1000000.0,
                    2 * (TITLE_SLIDE_WAIT + slide));
    bool back = t >= TITLE_SLIDE_WAIT + slide;
    if (back) {
        t -= TITLE_SLIDE_WAIT + slide;
    }
    double moved = MAX(0.0, t - TITLE_SLIDE_WAIT) * speed;
    return back ? distance - moved : moved;
}

static void render_sidebar_item(int mode, int sel, fs_emu_menu *menu,
        int index, int y)
{
    int selected = (menu->index == index) && !g_top_menu_focus;
    fs_emu_menu_item *item = fs_emu_menu_item_at(menu, index);
    if (sel != selected) {
        return;
    }
    //int x = 1400;
    //int x = 1920 - 560 + 40;
    //int xpadd = 20;
    double r = g_fs_emu_theme.item_color[0];
    double g = g_fs_emu_theme.item_color[1];
    double b = g_fs_emu_theme.item_color[2];
    double alpha = g_fs_emu_theme.item_color[3];

    int text_left = ITEM_TEXT_LEFT;

    if (item->type == FS_EMU_MENU_ITEM_TYPE_HEADING) {
        text_left = HEADING_TEXT_LEFT;
        //alpha = 0.4;

        //r = 0.0;
        //g = 1.0 * 0x99 / 0xff;
        //b = 1.0 * 0xcc / 0xff;
        r = g_fs_emu_theme.heading_color[0];
        g = g_fs_emu_theme.heading_color[1];
        b = g_fs_emu_theme.heading_color[2];
        alpha = g_fs_emu_theme.heading_color[3];

        if (mode == 1) {
            int x = 0;
            fs_emu_font_measure(g_font_menu, item->title, &x, NULL);
            x += text_left + 12;
            fs_gl_blending(1);
            fs_emu_draw_texture_with_size(TEXTURE_HEADING_BG,
                    x, y + 14, 1920 - x, 32);
        }
    } else {
        if (selected) {
            if (mode == 0) {
                fs_gl_blending(1);
                fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
                fs_emu_draw_texture_with_size(TEXTURE_ITEM_BACKGROUND,
                        1920 - 540 + 13, y - 8, 540, 76);
            }
        }
        if (item->disabled) {
            //fs_gl_color4f(1.0, 1.0, 1.0, 0.3);
            r = r * 0.25;
            g = g * 0.25;
            b = b * 0.25;
            alpha = alpha * 0.25;
        }
    }
    if (mode == 1) {
        float x = text_left;
        if (selected) {
            x -= selected_title_offset(menu, text_left);
        }
        fs_emu_font_render_clipped(g_font_menu, item->title, x, y + 14,
                r, g, b, alpha, text_left - 12);
        /*
        if (selected) {
            fs_emu_texture_render(g_tex_menu_fade_selected_item,
                    1920 - g_tex_menu_fade_selected_item->width, y - 20);
        }
        else {
            fs_emu_texture_render(g_tex_menu_fade_item,
                    1920 - g_tex_menu_fade_item->width, y - 20);
        }
        */
    }

    if (mode == 0) {
        /*
        if (item->type == FS_EMU_MENU_ITEM_TYPE_MENU) {
            if (!item->disabled) {
                //fs_emu_font_render(g_font_title, ">", 1880, y + 12, 0.7);
                fs_emu_texture_render(g_tex_menu_arrow,
                        1920 - g_tex_menu_arrow->width, y - 20);
            }
        }
        */
    }
}

static void render_sidebar(int mode)
{
    //printf("-- render sidebar mode = %d\n", mode);
    fs_emu_menu *menu = fs_emu_menu_get_current();
    if (!menu) {
        return;
    }
    if (mode == 0) {
        if (g_update_current_menu) {
            g_update_current_menu = 0;
            if (menu->update) {
                menu->update(g_menu);
            }
        }
    }
    if (mode == 0) {
        update_scroll(menu);
    }
    /* Render unselected items, then the selected item */
    for (int sel = 0; sel < 2; sel++) {
        int y = SIDEBAR_START_Y + menu->scroll;
        for (int i = 0; i < menu->count; i++) {
            if (i > 0) {
                y -= item_distance(menu, i);
            }
            if (y > SIDEBAR_START_Y || y < SIDEBAR_END_Y) {
                continue;
            }
            render_sidebar_item(mode, sel, menu, i, y);
        }
    }
}

static void render_top_item_background(
        int selected, int x, int y, int w, int h)
{
    if (!selected) {
        return;
    }
    fs_gl_blending(1);
    fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
    fs_emu_draw_texture_with_size(TEXTURE_TOP_ITEM_BG, x, y, w, h);
}

static void render_top_item(int mode, int index)
{
    int selected = g_top_menu_focus && index == g_top_menu->index;

    int x = 1920;
    int y = 1080 - 60; // textures are 64 px high, but transparent on the
                       // the edges
    x = x - 80;

    if (index == 0) {
        // close
        if (mode == 0) {
            //fs_emu_texture_render(top_item_left, 1920 - 72, 1080 - 90);
            render_top_item_background(selected, x, y, 80, 60);
            //fs_gl_texturing(0);
            //fs_gl_texturing(1);
            fs_gl_blending(1);
            fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
            fs_emu_draw_texture(TEXTURE_CLOSE, x + 8, y - 2);
        }
        return;
    }

    x = x - 148;

    if (index == 1) {
        // clock
        if (mode == 1) {
            time_t t = time(NULL);
            struct tm *tm_struct = localtime(&t);
            char strbuf[6];
            strftime(strbuf, 6, "%H:%M", tm_struct);
            //strftime(strbuf, 6, "00:00", tm_struct);
            int w = 0;
            fs_emu_font_measure(g_font_title, strbuf, &w, NULL);
            //fs_log("%d\n", w);
            //int rx = 1920 - 20 - 72; // - 20;
            //int ry = 1080 - 60 + (60 - g_font_title->h) / 2;
            fs_emu_font_render(g_font_title, strbuf,
                    x + 148 - 20 - w , 1080 - 60 + (60 - g_font_title->h) / 2,
                    1.0, 1.0, 1.0, 1.0);
        }
        return;
    }

    x = x - 80;

    if (index == 2) {
        if (mode == 0) {
            int texture = TEXTURE_STRETCH;
            if (fse_stretch_mode() == FSE_STRETCH_ASPECT) {
                texture = TEXTURE_ASPECT;
                if (fse_pixel_aspect() == 1.0) {
                    texture = TEXTURE_STRETCH_NONE;
                }
            } else if (fse_stretch_mode() == FSE_STRETCH_NONE) {
                texture = TEXTURE_STRETCH_NONE;
            }
            render_top_item_background(selected, x, y, 80, 60);
            fs_gl_blending(1);
            fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
            fs_emu_draw_texture(texture, x + 8, y - 2);
        }
        return;
    }

    x = x - 80;

    if (index == 3) {
        if (mode == 0) {
            int texture = TEXTURE_VOLUME;
            if (fse_audio_muted(FS_EMU_AUDIO_MASTER)) {
                texture = TEXTURE_VOLUME_MUTED;
            }
            render_top_item_background(selected, x, y, 80, 60);
            fs_gl_blending(1);
            fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
            fs_emu_draw_texture(texture, x + 8, y - 2);
        }
        return;
    }

    x = x - 112;

    if (index == 4) {
        if (mode == 0 && g_is_ntsc) {
            render_top_item_background(selected, x, y, 112, 60);
            fs_gl_blending(1);
            fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
            fs_emu_draw_texture(g_is_ntsc() ? TEXTURE_VIDEO_NTSC :
                                TEXTURE_VIDEO_PAL, x + 8, y - 2);
        }
        return;
    }

    x = x - 80;

    if (index == 5) {
        if (mode == 0) {
            render_top_item_background(selected, x, y, 80, 60);
            fs_gl_blending(1);
            fs_gl_color4f(1.0, 1.0, 1.0, 1.0);
            fs_emu_draw_texture(fs_ml_always_on_top() ? TEXTURE_ON_TOP :
                                TEXTURE_ON_TOP_OFF, x + 8, y - 2);
        }
        return;
    }
}

void fs_emu_menu_render(double transition)
{
    repeat_held_action();
    initialize();
    fs_gl_ortho_hd();

    glPushMatrix();
    glTranslatef((1.0 - transition) * 600, 0, 0);
    fs_gl_blending(1);
    fs_gl_color4f(1.0, 1.0, 1.0, 1.0);

    fs_emu_draw_texture_with_size(TEXTURE_TITLE_BG, 0, 1080 - 60, 1920, 60);
    fs_emu_draw_texture_with_size(
                TEXTURE_TITLE_FADE, 0, 1080 - 60 - 256, 1920, 256);

    fs_emu_draw_texture(TEXTURE_SIDEBAR_EDGE, 1920 - 600, 0);
    fs_emu_draw_texture_with_size(TEXTURE_SIDEBAR, 1920 - 600 + 50, 0,
            600 - 50, 1020);
    render_sidebar(0);
    render_sidebar(1);
    glPopMatrix();

    glPushMatrix();
    glTranslatef(0, (1.0 - transition) * 60.0, 0);
    /*
    glTranslatef(0, (1.0 - transition) * g_tex_top_background->height, 0);
    fs_emu_set_texture(g_tex_top_background);
    fs_emu_render_texture_with_size(g_tex_top_background, 0,
            1080 - g_tex_top_background->height, 1920,
            g_tex_top_background->height);
    */

    for (int i = 0; i < g_top_menu->count; i++) {
        render_top_item(0, i);
    }

    const char *title;
    if (g_fs_emu_title) {
        title = g_fs_emu_title;
    }
    else {
        title = fs_get_application_name();
    }
    int x = 20;
    fs_emu_draw_texture(TEXTURE_LOGO_32, x, 1080 - 60 + (60 - 32) / 2);
    x += 32 + 20;
    int w = fs_emu_font_render(g_font_title, title,
            x, 1080 - 60 + (60 - g_font_title->h) / 2, 1.0, 1.0, 1.0, 1.0);
    if (g_fs_emu_sub_title) {
        fs_emu_font_render(g_font_title, g_fs_emu_sub_title,
                x + w + 20, 1080 - 60 + (60 - g_font_title->h) / 2,
                0.5, 0.5, 0.5, 0.5);
    }
    for (int i = 0; i < g_top_menu->count; i++) {
        render_top_item(1, i);
    }

    glPopMatrix();
}

static bool did_have_input_grab_before_menu;

static void enter_menu(void)
{
    fs_emu_log("EMU: Enter menu\n");

    // go back to top-level menu
    while (g_menu_stack) {
        go_back_in_menu_stack();
    }

    // Automatically pause emulation if not already paused and configured
    if (!fs_emu_is_paused() &&
#ifdef WITH_NETPLAY
        !fs_emu_netplay_paused_by_others() &&
#endif
        fs_config_get_boolean("menu_auto_pause") == 1)
	{
        fs_emu_pause(1);
		g_fs_emu_resume_on_menu_exit = 1;  // Force resume on exit
	}

    g_fs_emu_menu_mode = 1;
    if (g_menu) {
        if (g_menu->update) {
            g_menu->update(g_menu);
        }
    }
    did_have_input_grab_before_menu = fs_emu_input_grab();
    fs_emu_set_input_grab_and_visibility(false, 0);
}

static void leave_menu(void)
{
    fs_emu_log("EMU: Leave menu\n");
    g_fs_emu_menu_mode = 0;
    fs_emu_set_input_grab(did_have_input_grab_before_menu);
	
    // Automatically unpause emulation - but only if it was automatically
	// paused when we first entered the menu (and hasn't changed since)	
    if (g_fs_emu_resume_on_menu_exit == 1 && fs_emu_is_paused() && fs_config_get_boolean("menu_auto_pause") == 1)
        fs_emu_pause(0);
}

bool fs_emu_menu_mode(void)
{
    return g_fs_emu_menu_mode;
}

void fs_emu_set_menu_mode(bool mode)
{
    if (mode && !fs_emu_menu_mode()) {
        enter_menu();
    } else if (!mode && fs_emu_menu_mode()) {
        leave_menu();
    }
}
