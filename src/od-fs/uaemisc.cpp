#include "sysconfig.h"
#include "sysdeps.h"

#include "autoconf.h"
#include "fsdb.h"
#include "options.h"
#include "serial.h"
#include "sleep.h"
#include "uae.h"
#include "xwin.h"
#include "uae/fs.h"
#include "../od-win32/debug_win32.h"

#ifdef WINDOWS
#include <windows.h>
#endif

#ifndef PICASSO96
// just to make ncr_scsi compile. it will not work, of course,
// so do not try to use functions in ncr_scsi
uaecptr p96ram_start;
#endif

#ifdef WINDOWS
#else
// need to fake _timezone because some code from WinUAE depend on it (a
// Windows global variable)
int _timezone;
int _daylight;
#endif

int pause_emulation = 0;
int uaelib_debug = 0;

int sleep_resolution = 1000 / 1;
int pissoff_value = 15000 * CYCLE_UNIT;

//int uaeser_getdatalenght (void) {
//    return uaeser_getdatalength();
//}

void target_default_options (struct uae_prefs *p, int type) {
    //write_log("STUB: target_default_options p=%p type=%d\n", p, type);
    write_log("target_default_options p=%p type=%d\n", p, type);
    // FIXME: move out of here - into a (lib)amiga_ function
    write_log("target_default_options: enabling floppy sounds\n");

    for (int i = 0; i < 4; i++) {
        p->floppyslots[i].dfxclick = 1;
    }

    if (type == 2 || type == 0) {
        // if this isn't set to -1, will caused problems for parallel
        // port joysticks
        p->win32_samplersoundcard = -1;
    }

    p->win32_rtgvblankrate = 0;

#ifdef WORDS_BIGENDIAN
    p->picasso96_modeflags = 0x442;
#else
    p->picasso96_modeflags = 0x212;
#endif

    return;
}

/**
 * sleep_millis_main was introduced to custom.cpp in WinUAE 2.4.0b5.
 * FIXME: what does _main signify here?
 */
void sleep_millis_main (int ms) {
    // FIXME: HOW EXACT MUST THE SLEEP BE?
    //printf("sleep_millis_main %d\n", ms);
    usleep(ms * 1000);
    //uae_msleep(ms);
}

void sleep_millis (int ms) {
    // FIXME: HOW EXACT MUST THE SLEEP BE?
    //printf("sleep_millis %d\n", ms);
    // FIXME: check usage of this for CD32
    usleep(ms * 1000);
    //uae_msleep(ms);
}

void console_out_f(const TCHAR *fmt, ...) {
    va_list arg_ptr;
    va_start(arg_ptr, fmt);
    vprintf(fmt, arg_ptr);
    va_end(arg_ptr);
}

/* FIXME: change void *f to FILE* f */
void f_out(void *f, const TCHAR *format, ...)
{
    if (f == NULL) {
        return;
    }
    va_list arg_ptr;
    va_start(arg_ptr, format);
    vfprintf((FILE*) f, format, arg_ptr);
    va_end(arg_ptr);
}

void console_out (const TCHAR *msg) {
    printf("%s", msg);
}

int console_get_gui (TCHAR *out, int maxlen) {
    STUB("");
    return 0;
}

#ifdef WINDOWS
static void set_console_waiting(bool waiting);
#endif

int console_get(TCHAR *in, int maxlen) {
#ifdef WINDOWS
    set_console_waiting(true);
#endif
    TCHAR *res = fgets(in, maxlen, stdin);
#ifdef WINDOWS
    set_console_waiting(false);
#endif
    if (res == NULL) {
        return -1;
    }
    int len = strlen(in);
    return len - 1;
}

void console_flush(void) {
    fflush(stdout);
}

TCHAR console_getch (void) {
    STUB("");
    return 0;
}

#ifdef WINDOWS

/* FS-UAE is not a console program on Windows, so the debugger needs a console
 * window of its own. */
static bool g_console_allocated;
/* The window which was used before the debugger: gets the focus back. */
static HWND g_window_before_console;

static void size_console(HWND window) {
    HANDLE out = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_EXISTING, 0, NULL);
    if (out != INVALID_HANDLE_VALUE) {
        /* The window cannot be made larger than its text buffer. */
        COORD largest = GetLargestConsoleWindowSize(out);
        COORD buffer = { largest.X > 120 ? largest.X : (SHORT) 120, 9000 };
        SetConsoleScreenBufferSize(out, buffer);
        SMALL_RECT rect = { 0, 0, 0, 0 };
        rect.Right = (largest.X < 120 ? largest.X : 120) - 1;
        rect.Bottom = (largest.Y < 45 ? largest.Y : 45) - 1;
        SetConsoleWindowInfo(out, TRUE, &rect);
        CloseHandle(out);
    }
    LONG_PTR style = GetWindowLongPtr(window, GWL_STYLE);
    SetWindowLongPtr(window, GWL_STYLE,
                     style | WS_MAXIMIZEBOX | WS_THICKFRAME);
    SetWindowPos(window, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE |
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

/* Set while the debugger waits for a command. */
static volatile LONG g_console_waiting;

static void set_console_waiting(bool waiting) {
    InterlockedExchange(&g_console_waiting, waiting ? 1 : 0);
}

static bool key_is_down(int key) {
    return (GetAsyncKeyState(key) & 0x8000) != 0;
}

/* F12+D opens the debugger, and in its window also continues the game: types
 * the command g then. */
static DWORD WINAPI console_keys_thread(LPVOID) {
    /* F12+D can still be down from opening the debugger. */
    bool ready = false;
    while (true) {
        Sleep(15);
        if (!g_console_waiting) {
            ready = false;
            continue;
        }
        bool f12 = key_is_down(VK_F12);
        /* Shift+F12 is the debugger's shortcut in WinUAE. */
        bool d = key_is_down('D') || key_is_down(VK_SHIFT);
        if (!ready) {
            ready = !f12 && !d;
            continue;
        }
        if (!f12 || !d || GetForegroundWindow() != GetConsoleWindow()) {
            continue;
        }
        /* Not before the keys are up, so that the game does not get them. */
        while (key_is_down(VK_F12) || key_is_down('D') ||
                key_is_down(VK_SHIFT)) {
            Sleep(15);
        }
        HANDLE in = CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                OPEN_EXISTING, 0, NULL);
        if (in != INVALID_HANDLE_VALUE) {
            /* Escape removes what is on the line, such as the d. */
            const char chars[3] = { 27, 'g', 13 };
            const WORD keys[3] = { VK_ESCAPE, 'G', VK_RETURN };
            INPUT_RECORD records[6];
            memset(records, 0, sizeof(records));
            for (int i = 0; i < 6; i++) {
                KEY_EVENT_RECORD *key = &records[i].Event.KeyEvent;
                records[i].EventType = KEY_EVENT;
                key->bKeyDown = (i % 2) == 0;
                key->wRepeatCount = 1;
                key->wVirtualKeyCode = keys[i / 2];
                key->uChar.AsciiChar = chars[i / 2];
            }
            DWORD written;
            WriteConsoleInputA(in, records, 6, &written);
            CloseHandle(in);
        }
        ready = false;
    }
    return 0;
}

/* The game continues. */
void console_game_continues(void) {
    HWND window = g_window_before_console;
    g_window_before_console = NULL;
    if (!g_console_allocated || window == NULL || !IsWindow(window)) {
        return;
    }
    if (IsIconic(window)) {
        ShowWindow(window, SW_RESTORE);
    }
    SetForegroundWindow(window);
    Sleep(50);
    if (GetForegroundWindow() == GetConsoleWindow()) {
        /* Windows did not allow it: with the debugger out of the way, the
         * window behind it gets the focus. */
        ShowWindow(GetConsoleWindow(), SW_MINIMIZE);
        SetForegroundWindow(window);
    }
}

void close_console (void) {
    if (!g_console_allocated) {
        return;
    }
    g_console_allocated = false;
    freopen("NUL", "w", stdout);
    freopen("NUL", "r", stdin);
    FreeConsole();
}

extern void activate_console (void) {
    HWND foreground = GetForegroundWindow();
    if (g_window_before_console == NULL && foreground != NULL &&
            foreground != GetConsoleWindow()) {
        DWORD process = 0;
        GetWindowThreadProcessId(foreground, &process);
        if (process == GetCurrentProcessId()) {
            g_window_before_console = foreground;
        }
    }
    if (!g_console_allocated && GetConsoleWindow() == NULL) {
        if (!AllocConsole()) {
            write_log("Could not open a console window (error %d)\n",
                      (int) GetLastError());
            return;
        }
        g_console_allocated = true;
        freopen("CONIN$", "r", stdin);
        freopen("CONOUT$", "w", stdout);
        SetConsoleTitleA("FS-UAE debugger (h = help, F12+D or g = continue, x = continue and close)");
        /* Ctrl+C and the close button would end FS-UAE without saving. */
        SetConsoleCtrlHandler(NULL, TRUE);
        HMENU menu = GetSystemMenu(GetConsoleWindow(), FALSE);
        if (menu != NULL) {
            DeleteMenu(menu, SC_CLOSE, MF_BYCOMMAND);
        }
        size_console(GetConsoleWindow());
        static bool thread_started = false;
        if (!thread_started) {
            thread_started = true;
            HANDLE thread = CreateThread(
                NULL, 0, console_keys_thread, NULL, 0, NULL);
            if (thread != NULL) {
                CloseHandle(thread);
            }
        }
    }
    if (g_console_allocated) {
        if (IsIconic(GetConsoleWindow())) {
            ShowWindow(GetConsoleWindow(), SW_RESTORE);
        }
        SetForegroundWindow(GetConsoleWindow());
    }
}

#else

void close_console (void) {
    STUB("");
}

extern void activate_console (void) {
    STUB("");
}

void console_game_continues(void) {
}

#endif

bool console_isch (void)
{
    STUB("");
    return false;
}

/*
struct uae_filter usedfilter_storage
struct uae_filter *usedfilter = &usedfilter_storage;
*/

//struct uae_prefs currprefs;
/*
uae_u8 *mapped_malloc (size_t s, TCHAR *file)
{
    return xmalloc (uae_u8, s);
}

void mapped_free (uae_u8 *p)
{
    xfree (p);
}
*/

//#include "fsdb.h"
// FIXME: to fsdb_unix.cpp

int my_setcurrentdir (const TCHAR *curdir, TCHAR *oldcur) {
    STUB("curdir=\"%s\" oldcur=\"%s\"", curdir, oldcur);
    return 0;
}

bool my_isfilehidden (const TCHAR *path) {
    STUB("path=\"%s\"", path);
    return 0;
}

void my_setfilehidden (const TCHAR *path, bool hidden) {
    STUB("path=\"%s\" hidden=%d", path, hidden);
}

int target_get_volume_name (struct uaedev_mount_info *mtinf,
        const TCHAR *volumepath, TCHAR *volumename, int size, bool inserted,
        bool fullcheck) {
    STUB("");
    return 0;
}

static char *console_buffer;
static int console_buffer_size;

char *setconsolemode (char *buffer, int maxlen) {
    char *ret = NULL;
    if (buffer) {
        console_buffer = buffer;
        console_buffer_size = maxlen;
    }
    else {
        ret = console_buffer;
        console_buffer = NULL;
    }
    return ret;
}

// writelog
TCHAR* buf_out (TCHAR *buffer, int *bufsize, const TCHAR *format, ...) {
    if (buffer == NULL) {
        return 0;
    }
    va_list parms;
    va_start (parms, format);
    vsnprintf (buffer, (*bufsize) - 1, format, parms);
    va_end (parms);
    *bufsize -= _tcslen (buffer);
    return buffer + _tcslen (buffer);
}

void to_lower (TCHAR *s, int len) {
    for (int i = 0; i < len; i++) {
        s[i] = tolower(s[i]);
    }
}

void to_upper (TCHAR *s, int len) {
    for (int i = 0; i < len; i++) {
        s[i] = toupper(s[i]);
    }
}

TCHAR *target_expand_environment (const TCHAR *path) {
    // FIXME:
    return strdup(path);
}

#if 0
#include <signal.h>
#include "debug.h"
#ifdef __cplusplus_disabled
static RETSIGTYPE sigbrkhandler(...)
#else
static RETSIGTYPE sigbrkhandler (int foo)
#endif
{
#ifdef DEBUGGER
    activate_debugger ();
#endif

#if !defined(__unix) || defined(__NeXT__)
    signal (SIGINT, sigbrkhandler);
#endif
}
#endif

void setup_brkhandler (void)
{
    /*
#if defined(__unix) && !defined(__NeXT__)
    struct sigaction sa;
    sa.sa_handler = sigbrkhandler;
    sa.sa_flags = 0;
#ifdef SA_RESTART
    sa.sa_flags = SA_RESTART;
#endif
    sigemptyset (&sa.sa_mask);
    sigaction (SIGINT, &sa, NULL);
#else
    signal (SIGINT, sigbrkhandler);
#endif
    */
}

void sleep_cpu_wakeup(void)
{
    UAE_LOG_STUB_MAX(10, "");
}
