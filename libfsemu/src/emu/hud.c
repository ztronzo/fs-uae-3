/* libfsemu - a library with emulator support functions
 * Copyright (C) 2011 Frode Solheim <frode-code@fengestad.no>
 *
 * This library is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or (at
 * your option) any later version.
 *
 * This library is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this library; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "hud.h"
#include <fs/emu.h>
#include <fs/emu/options.h>
#include <fs/emu/render.h>
#include <fs/emu/video.h>
#include <fs/conf.h>
#include <fs/glib.h>
#include <fs/thread.h>
#include "libfsemu.h"
#include "render.h"
#include "menu.h"
#include "font.h"
#include "netplay.h"
#include <string.h>
#include <stdlib.h>

#ifdef USE_OPENGL
#include <fs/ml/opengl.h>
#endif
 
#define MAX_VISIBLE_TIME (10 * 1000 * 1000)
#define DEFAULT_DURATION (10 * 1000 * 1000)

static int g_notification_duration = DEFAULT_DURATION;
char g_fs_emu_chat_string[FSE_MAX_CHAT_STRING_LENGTH + 1] = {};
static int g_fs_emu_chat_string_pos = 0;
static int g_fs_emu_chat_mode = 0;
static int64_t g_last_line_time = 0;
int g_fs_emu_hud_mode = 0;

typedef struct message_t {
    int type;
    int64_t time;
    int64_t show_until;
    char *text;
} message_t;

int g_fs_emu_dialog_waiting = 0;
bool g_fse_waiting_chat = true;
static GQueue *g_console_lines = NULL;
static fs_mutex *g_console_mutex = NULL;

void fse_init_hud_early(void)
{
    FSE_INIT_ONCE();
    g_console_mutex = fs_mutex_create();
    g_console_lines = g_queue_new();
}

void fse_init_hud_after_config(void)
{
    FSE_INIT_ONCE();
    g_notification_duration = fs_config_get_int_clamped(
            OPTION_NOTIFICATION_DURATION, 0, 60 * 1000);
    if (g_notification_duration == FS_CONFIG_NONE) {
        g_notification_duration = DEFAULT_DURATION;
    } else {
        g_notification_duration *= 1000;
    }
}

int fs_emu_hud_in_chat_mode(void)
{
    return g_fs_emu_chat_mode;
}

void fs_emu_hud_enable_chat_mode(void)
{
    g_fs_emu_chat_mode = 1;
    g_fs_emu_hud_mode = 1;
}

void fse_notify(uint32_t type, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    char *buffer = g_strdup_vprintf(format, ap);
    va_end(ap);
    int len = strlen(buffer);
    // strip trailing newline, if any
    if (len > 0 && buffer[len - 1] == '\n') {
        buffer[len - 1] = '\0';
    }
    fs_log("%s\n", buffer);

    fs_mutex_lock(g_console_mutex);

    if (type != 0) {
       message_t *line = g_queue_peek_head(g_console_lines);
       if (line && line->type == type) {
           free(line->text);
           line->text = buffer;
           line->time = fs_emu_monotonic_time();
           line->show_until = line->time + g_notification_duration;
           g_last_line_time = MAX(line->show_until, line->show_until);
           fs_mutex_unlock(g_console_mutex);
           return;
       }
    }

    message_t *line = malloc(sizeof(message_t));
    //printf("new console line at %p\n", line);
    line->type = type;
    line->text = buffer;
    line->time = fs_emu_monotonic_time();
    line->show_until = line->time + g_notification_duration;
    g_last_line_time = MAX(line->show_until, line->show_until);

    g_queue_push_head(g_console_lines, line);
    fs_mutex_unlock(g_console_mutex);
}

void fs_emu_hud_add_console_line(const char *text, int flags)
{
    if (g_console_mutex == NULL) {
        // Console is not initialized. Can happen if warnings are issued from
        // device helper.
        return;
    }
    message_t *line = malloc(sizeof(message_t));
    line->type = 0;
    line->text = g_strdup(text);
    line->time = fs_emu_monotonic_time();
    line->show_until = line->time + DEFAULT_DURATION;
    g_last_line_time = MAX(line->show_until, line->show_until);

    fs_mutex_lock(g_console_mutex);
    g_queue_push_head(g_console_lines, line);
    fs_mutex_unlock(g_console_mutex);
}

void fs_emu_hud_add_chat_message(const char *text, const char *player)
{
    char *line;
    if (text[0] == 1) {
        line = g_strdup_printf("* %s taunts: %s", player, text);
    }
    else {
        line = g_strdup_printf("<%s> %s", player, text);
    }
    fs_emu_hud_add_console_line(line, 0);
    free(line);
}

void fs_emu_netplay_say(const char *text)
{
#ifdef WITH_NETPLAY
    fs_emu_send_netplay_message(text);
    //char *line = fs_strdup_printf("<%s> %s",
     //       fs_emu_get_netplay_tag(-1), text);
    //fs_emu_add_console_line(line, 0);
    //g_free(line);
    fs_emu_hud_add_chat_message(text, fs_emu_get_netplay_tag(-1));
#endif
}

static void process_command(const char* text)
{
    if (text[0] == '\0') {
        return;
    }
    fs_log("process_command: %s\n", g_fs_emu_chat_string);
    if (text[0] != '/') {
        fs_emu_netplay_say(text);
    }
}

int fs_emu_hud_handle_chat_input(fs_emu_event *event)
{
    fs_mutex_lock(g_console_mutex);
    if (event->type == FS_ML_KEYDOWN) {
        int key_code = event->key.keysym.sym;
        if (key_code == FS_ML_KEY_RETURN) {
            fs_mutex_unlock(g_console_mutex);
            process_command(g_fs_emu_chat_string);
            fs_mutex_lock(g_console_mutex);
            g_fs_emu_chat_string_pos = 0;
            g_fs_emu_chat_string[g_fs_emu_chat_string_pos] = 0;
        } else if (key_code == FS_ML_KEY_ESCAPE) {
            g_fs_emu_chat_mode = 0;
            g_fs_emu_hud_mode = 0;
            g_fs_emu_chat_string_pos = 0;
            g_fs_emu_chat_string[g_fs_emu_chat_string_pos] = 0;
        } else if (key_code == FS_ML_KEY_TAB) {
            g_fs_emu_chat_mode = 0;
            g_fs_emu_hud_mode = 0;
            // hide all messages when dismissing the hud
            //g_last_line_time = 0;
        } else if (key_code == FS_ML_KEY_BACKSPACE) {
            if (g_fs_emu_chat_string_pos > 0) {
                g_fs_emu_chat_string_pos--;
                g_fs_emu_chat_string[g_fs_emu_chat_string_pos] = 0;
            }
        }
    }
    if (event->type == FS_ML_TEXTINPUT) {
        if (g_fs_emu_chat_string_pos < FSE_MAX_CHAT_STRING_LENGTH - 1 &&
                event->text.text[0] >= 32 &&
                ((unsigned char) event->text.text[0]) < 128) {
            g_fs_emu_chat_string[g_fs_emu_chat_string_pos] = \
                event->text.text[0];
            g_fs_emu_chat_string_pos++;
            g_fs_emu_chat_string[g_fs_emu_chat_string_pos] = '\0';
        }
    }
#ifdef USE_SDL2
        //printf("FIXME: no hud text input with SDL 2 yet");
#else
        //printf("%d\n", event->key.keysym.unicode);
        /*
        if (g_fs_emu_chat_string_pos < FSE_MAX_CHAT_STRING_LENGTH - 1 &&
                event->key.keysym.unicode >= 32 &&
                event->key.keysym.unicode < 128) {
            g_fs_emu_chat_string[g_fs_emu_chat_string_pos] =
                    (char) event->key.keysym.unicode;
            g_fs_emu_chat_string_pos++;
            g_fs_emu_chat_string[g_fs_emu_chat_string_pos] = '\0';
        }
        */
#endif
    //}
    //fs_log("chat: %s\n", g_fs_emu_chat_string);
    fs_mutex_unlock(g_console_mutex);
    return 1;
}

#define MAX_VISIBLE_LINES 12

void fse_render_hud_chat(void)
{
    GList *link;
    int k;

    //fs_emu_assert_gui_lock();
    fs_mutex_lock(g_console_mutex);
    int64_t now = fs_emu_monotonic_time();

    int64_t time_diff = now - g_last_line_time;
    //if (time_diff > MAX_VISIBLE_TIME && !g_fs_emu_chat_mode) {
    if (time_diff >= 0 && !g_fs_emu_chat_mode) {
        fs_mutex_unlock(g_console_mutex);
        return;
    }

    // FIXME: IMPLEMENT A MAX NUMBER OF LINES
    // FIXME: IMPLEMENT SCROLLING / PAGE_UP / PAGE DOWN

    /*
    int total_height = 0;
    GList *link = g_queue_peek_head_link(g_console_lines);
    int k = 0;
    while (link) {
        message_t *line = (message_t *) link->data;
        total_height += 40;

        GList* link2 = link;
        link = link->next;
        k++;
        //g_queue_delete_link(g_console_lines, link2);
        if (k == MAX_VISIBLE_LINES) {
            break;
        }
    }
    */

    /*
    if (total_height == 0 && !g_fs_emu_chat_mode) {
        return;
    }
    */

    fs_gl_ortho_hd();
#if 0
    fs_gl_blending(1);
    fs_gl_texturing(0);

    if (total_height > 0) {
        fs_gl_color4f(0.0, 0.0, 0.0, 0.5);
        glBegin(GL_QUADS);
        glVertex2f(0, 60);
        glVertex2f(1920, 60);
        glVertex2f(1920, 60 + total_height);
        glVertex2f(0, 60 + total_height);
        glEnd();
        glBegin(GL_QUADS);
        glVertex2f(0, 60 + total_height);
        glVertex2f(1920, 60 + total_height);
        fs_gl_color4f(0.0, 0.0, 0.0, 0.0);
        glVertex2f(1920, 60 + total_height + 50);
        glVertex2f(0, 60 + total_height + 50);
        glEnd();
    }

    fs_gl_color4f(0.0, 0.0, 0.0, 0.0);
    glBegin(GL_QUADS);
    glVertex2f(0, 0);
    glVertex2f(1920, 0);
    fs_gl_color4f(0.0, 0.0, 0.0, 0.5);
    glVertex2f(1920, 60);
    glVertex2f(0, 60);
    glEnd();
#endif

    if (g_fs_emu_chat_mode) {
        fs_gl_blending(1);
        fs_gl_texturing(0);
        fs_gl_color4f(0.0, 0.3, 0.5, 0.75);

#ifdef USE_GLES
        GLfloat vert[] = {
            0, 0,
            1920, 0,
            1920, 60,
            0, 60
        };

        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(2, GL_FLOAT, 0, vert);
        glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
        glDisableClientState(GL_VERTEX_ARRAY);
#else
        glBegin(GL_QUADS);
        glVertex2f(0, 0);
        glVertex2f(1920, 0);
        glVertex2f(1920, 60);
        glVertex2f(0, 60);
        glEnd();
#endif
    }

    fs_emu_font *font = fs_emu_font_get_menu();
    int tx;
    int ty;
    int tw;
    if (g_fs_emu_chat_mode) {
        tx = 65;
        ty = 13;
        tw = fs_emu_font_render(font, "Input:", tx, ty, 1.0, 1.0, 1.0, 1.0);
        tx += tw + 20;
        fs_emu_font_render(font, g_fs_emu_chat_string,
                tx, ty, 1.0, 1.0, 1.0, 1.0);
    }

    tx = 65;
    ty = 65;

    link = g_queue_peek_head_link(g_console_lines);
    k = 0;
    while (link) {
        message_t *line = (message_t *) link->data;
        if (!g_fs_emu_chat_mode && now - line->time > MAX_VISIBLE_TIME) {
            // when not in chat mode, only show lines for a brief period
            // of time
            break;
        }
        fs_emu_font_render_with_outline(font, line->text,
                tx, ty, 1.0, 1.0, 1.0, 1.0, 0.0, 0.0, 0.0, 0.5, 2.0);
        ty += 40;
        link = link->next;
        k++;
        if (k == MAX_VISIBLE_LINES) {
            break;
        }
    }
    fs_mutex_unlock(g_console_mutex);
}

void fse_clear_chat_input(void)
{
    fs_mutex_lock(g_console_mutex);
    g_fs_emu_chat_string_pos = 0;
    g_fs_emu_chat_string[0] = '\0';
    fs_mutex_unlock(g_console_mutex);
}

#ifdef WITH_NETPLAY

static void render_box(float x1, float y1, float x2, float y2, float r,
                       float g, float b, float a)
{
    fs_gl_blending(1);
    fs_gl_texturing(0);
    fs_gl_color4f(r * a, g * a, b * a, a);
#ifdef USE_GLES
    GLfloat vert[] = { x1, y1, x2, y1, x2, y2, x1, y2 };
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, vert);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glDisableClientState(GL_VERTEX_ARRAY);
#else
    glBegin(GL_QUADS);
    glVertex2f(x1, y1);
    glVertex2f(x2, y1);
    glVertex2f(x2, y2);
    glVertex2f(x1, y2);
    glEnd();
#endif
}

/* As many characters of the text as fit, up to a space when there is one. */
static int fitting_length(fs_emu_font *font, const char *text, int width)
{
    char buffer[256];
    int length = 0;
    int space = 0;
    while (text[length] && length < (int) sizeof(buffer) - 1) {
        buffer[length] = text[length];
        buffer[length + 1] = '\0';
        int w = 0;
        fs_emu_font_measure(font, buffer, &w, NULL);
        if (w > width) {
            return space > 0 ? space : length > 0 ? length : 1;
        }
        length += 1;
        if (text[length] == ' ') {
            space = length;
        }
    }
    return length;
}

#define WAITING_LINES 13
#define LINE_HEIGHT 40

void fse_render_waiting_screen(const char *title)
{
    fs_emu_font *font = fs_emu_font_get_menu();
    const float left = 160, right = 1920 - 160, top = 960, bottom = 180;
    const float list_right = 700;
    int connected = 0, players = 0, start_in = 0;
    bool info = fse_netplay_waiting_info(&connected, &players, &start_in);

    fs_gl_ortho_hd();
    render_box(0, 0, 1920, 1080, 0.0, 0.0, 0.0, 0.6);
    render_box(left, bottom, right, top, 0.0, 0.25, 0.5, 1.0);
    render_box(left, top - 80, right, top, 0.0, 0.4, 0.75, 1.0);
    fs_emu_font_render(font, title, left + 40, top - 58, 1, 1, 1, 1);

    float y = top - 140;
    char *text;
    if (info) {
        text = g_strdup_printf("%d of %d players", connected, players);
    } else {
        text = g_strdup("Waiting for players");
    }
    fs_emu_font_render(font, text, left + 40, y, 1, 1, 1, 1);
    g_free(text);
    y -= 60;
    for (int i = 0; info && i < players && i < MAX_PLAYERS; i++) {
        fs_emu_player *player = g_fs_emu_players + i;
        text = g_strdup_printf("%d", i + 1);
        fs_emu_font_render(font, text, left + 40, y, 0.45, 0.6, 0.75, 1);
        g_free(text);
        if (player->tag[0]) {
            text = g_strdup_printf("%s%s", player->tag,
                    i == g_fs_emu_netplay_player ? " (you)" : "");
            fs_emu_font_render(font, text, left + 90, y, 1, 1, 1, 1);
            g_free(text);
            if (player->ping) {
                text = g_strdup_printf("%d ms", player->ping);
                int width = 0;
                fs_emu_font_measure(font, text, &width, NULL);
                /* Bad for net play from about 100 ms. */
                bool slow = player->ping >= 100;
                fs_emu_font_render(font, text, list_right - 40 - width, y,
                                   1, slow ? 0.7 : 1, slow ? 0.3 : 1, 1);
                g_free(text);
            }
        } else {
            fs_emu_font_render(font, "waiting...", left + 90, y,
                               0.45, 0.6, 0.75, 1);
        }
        y -= 50;
    }

    fs_emu_font_render(font, "Use the Tab key to", left + 40, bottom + 75,
                       0.6, 0.8, 0.95, 1);
    fs_emu_font_render(font, "toggle the chat", left + 40,
                       bottom + 35, 0.6, 0.8, 0.95, 1);

    /* The chat: the newest line is at the bottom. */
    const float chat_left = list_right, chat_right = right - 20;
    render_box(chat_left, bottom + 20, chat_right, top - 100,
               0.0, 0.12, 0.25, 1.0);
    if (g_fse_waiting_chat) {
        render_box(chat_left, bottom + 20, chat_right, bottom + 80,
                   0.0, 0.4, 0.75, 1.0);
    }
    const int width = chat_right - chat_left - 40;
    fs_mutex_lock(g_console_mutex);
    const char *input = g_fs_emu_chat_string;
    if (!g_fse_waiting_chat) {
        fs_emu_font_render(font, "Chat is off - press Tab to write",
                           chat_left + 20, bottom + 35, 0.45, 0.6, 0.75, 1);
    } else if (input[0]) {
        /* The end of a long line. */
        int w = 0;
        text = g_strdup_printf("%s_", input);
        const char *part = text;
        fs_emu_font_measure(font, part, &w, NULL);
        while (w > width && part[1]) {
            part += 1;
            fs_emu_font_measure(font, part, &w, NULL);
        }
        fs_emu_font_render(font, part, chat_left + 20, bottom + 35,
                           1, 1, 1, 1);
        g_free(text);
    } else {
        fs_emu_font_render(font, "Write to the other players...",
                           chat_left + 20, bottom + 35, 0.6, 0.8, 0.95, 1);
    }
    y = bottom + 100;
    int lines = 0;
    GList *link = g_queue_peek_head_link(g_console_lines);
    while (link && lines < WAITING_LINES) {
        const char *message = ((message_t *) link->data)->text;
        /* Long lines go on in the next line. */
        int starts[8], lengths[8], count = 0, pos = 0;
        while (message[pos] && count < 8) {
            starts[count] = pos;
            lengths[count] = fitting_length(font, message + pos, width);
            pos += lengths[count];
            while (message[pos] == ' ') {
                pos += 1;
            }
            count += 1;
        }
        for (int i = count - 1; i >= 0 && lines < WAITING_LINES; i--) {
            text = g_strndup(message + starts[i], lengths[i]);
            fs_emu_font_render(font, text, chat_left + 20, y, 1, 1, 1, 1);
            g_free(text);
            y += LINE_HEIGHT;
            lines += 1;
        }
        link = link->next;
    }
    fs_mutex_unlock(g_console_mutex);

    fs_emu_font_render(font, "F10: Leave", left, bottom - 60, 1, 1, 1, 1);
    text = NULL;
    if (info && connected >= 2 && connected < players) {
        text = start_in > 0 ?
            g_strdup_printf("You can start without the others in %d s",
                            start_in) :
            g_strdup_printf("F6: Start now with %d players", connected);
    }
    if (text) {
        int w = 0;
        fs_emu_font_measure(font, text, &w, NULL);
        fs_emu_font_render(font, text, right - w, bottom - 60, 1, 1, 1, 1);
        g_free(text);
    }
}

#else

void fse_render_waiting_screen(const char *title)
{
}

#endif

void fse_render_hud(void)
{
    if (g_fs_emu_dialog_waiting) {
        /* The waiting screen has the chat. */
        return;
    }
    fs_gl_ortho_hd();
    fse_render_hud_chat();
}
