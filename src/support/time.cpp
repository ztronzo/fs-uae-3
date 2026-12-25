#include "sysconfig.h"
#include "sysdeps.h"
#include "uae/time.h"
#include "custom.h"
#include "options.h"
#include "events.h"
#include "uae.h"

// #ifdef _WIN32
// #define USE_LEGACY_WIN32_TIME_FUNCTIONS 1
// #else
#define USE_GLIB_TIME_FUNCTIONS 1
// #endif

#ifdef USE_GLIB_TIME_FUNCTIONS

#include <glib.h>

static gint64 uae_time_epoch;

uae_time_t uae_time(void)
{
	int64_t t = g_get_monotonic_time() - uae_time_epoch;
	// Will overflow in 49.71 days. Whether that is a problem depends on usage.
	// Should go through all old uses of read_processor_time / uae_time and
	// make sure to use overflow-safe code or move to 64-bit timestamps.
	return (uae_time_t) t;
}

// Since GLib 2.53.3, g_get_monotonic times uses QueryPerformanceCounter on
// Windows. So we can now use this on all platforms.
// I don't think the value can be negative, but resolution is high enough that
// we don't need to care about signed/unsigned, so we just use int64_t.

int64_t uae_time_us(void)
{
	// We subtrach epoch here so that this function uses the same epoch as
	// the 32-bit uae_time legacy function. Maybe not necessary.
	return g_get_monotonic_time() - uae_time_epoch;
}

#if 0
// Don't think we need this kind of precision in slirp_uae
int64_t uae_time_ns(void)
{
#ifdef _WIN32

else
	// FIXME: Should probably copy time functions from Glib if neccessary to
	// get nanosecond precision, so that we can use the macOS nanosecond
	// implementation, and then use the same code for the usec one (except
	// dividing by 1000) so that the timers are compatible (same epoch).
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
#endif
}
#endif

void uae_time_calibrate(void)
{

}

void uae_time_init(void)
{
	if (uae_time_epoch == 0) {
		uae_time_epoch = g_get_monotonic_time();
	}
}

#endif // USE_GLIB_TIME_FUNCTIONS

#ifdef USE_LEGACY_WIN32_TIME_FUNCTIONS

#include <process.h>

static int userdtsc = 0;
static int qpcdivisor = 0;

static frame_time_t read_processor_time_qpf(void)
{
	LARGE_INTEGER counter;
	frame_time_t t;
	QueryPerformanceCounter(&counter);
	if (qpcdivisor == 0)
		t = (frame_time_t) (counter.LowPart);
	else
		t = (frame_time_t) (counter.QuadPart >> qpcdivisor);
	if (!t)
		t++;
	return t;
}

static frame_time_t read_processor_time_rdtsc(void)
{
	frame_time_t foo = 0;
#if defined(X86_MSVC_ASSEMBLY)
	frame_time_t bar;
	__asm
	{
		rdtsc
			mov foo, eax
			mov bar, edx
	}
	/* very high speed CPU's RDTSC might overflow without this.. */
	foo >>= 6;
	foo |= bar << 26;
	if (!foo)
		foo++;
#endif
	return foo;
}

uae_time_t uae_time(void)
{
	uae_time_t t;
#if 0
	static int cnt;

	cnt++;
	if (cnt > 1000000) {
		write_log(_T("**************\n"));
		cnt = 0;
	}
#endif
	if (userdtsc)
		t = read_processor_time_rdtsc();
	else
		t = read_processor_time_qpf();
	return t;
}

uae_u32 read_system_time(void)
{
	return GetTickCount();
}

static volatile int dummythread_die;

static void _cdecl dummythread(void *dummy)
{
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
	while (!dummythread_die);
}

static uae_u64 win32_read_processor_time(void)
{
#if defined(X86_MSVC_ASSEMBLY)
	uae_u32 foo, bar;
	__asm
	{
		cpuid
			rdtsc
			mov foo, eax
			mov bar, edx
	}
	return (((uae_u64)bar) << 32) | foo;
#else
	return 0;
#endif
}

static void figure_processor_speed_rdtsc(void)
{
	static int freqset;
	uae_u64 clockrate;
	int oldpri;
	HANDLE th;

	if (freqset)
		return;
	th = GetCurrentThread ();
	freqset = 1;
	oldpri = GetThreadPriority(th);
	SetThreadPriority(th, THREAD_PRIORITY_HIGHEST);
	dummythread_die = -1;
	_beginthread(&dummythread, 0, 0);
	sleep_millis(500);
	clockrate = win32_read_processor_time();
	sleep_millis(500);
	clockrate = (win32_read_processor_time() - clockrate) * 2;
	dummythread_die = 0;
	SetThreadPriority(th, oldpri);
	write_log(_T("CLOCKFREQ: RDTSC %.2fMHz\n"), clockrate / 1000000.0);
	syncbase = clockrate >> 6;
}

static void figure_processor_speed_qpf(void)
{
	LARGE_INTEGER freq;
	static LARGE_INTEGER freq2;
	uae_u64 qpfrate;

	if (!QueryPerformanceFrequency (&freq))
		return;
	if (freq.QuadPart == freq2.QuadPart)
		return;
	freq2.QuadPart = freq.QuadPart;
	qpfrate = freq.QuadPart;
	/* limit to 10MHz */
	qpcdivisor = 0;
	while (qpfrate >= 10000000) {
		qpfrate >>= 1;
		qpcdivisor++;
	}
	write_log(_T("CLOCKFREQ: QPF %.2fMHz (%.2fMHz, DIV=%d)\n"),
		  freq.QuadPart / 1000000.0,
		  qpfrate / 1000000.0, 1 << qpcdivisor);
	syncbase = (int) qpfrate;
}

void uae_time_calibrate(void)
{
	if (userdtsc) {
		figure_processor_speed_rdtsc();
	}
	if (!userdtsc) {
		figure_processor_speed_qpf();
	}
}

void uae_time_use_rdtsc(bool enable)
{
	userdtsc = enable;
}

void uae_time_init(void)
{
	static bool initialized = false;
	if (initialized) {
		return;
	}
	static SYSTEM_INFO si;
	GetSystemInfo(&si);
	if (si.dwNumberOfProcessors > 1) {
		userdtsc = 0;
	}
	uae_time_calibrate();
	initialized = true;
}

#endif // USE_WIN32_TIME_FUNCTIONS

#ifdef FSUAE

// The clock in deterministic mode (net play): starts at the same time for all
// players, and moves with the emulated frames instead of the host's clock.
// The start is a time every Amiga program accepts: 1994-01-01 12:00.

#define DETERMINISTIC_START_TIME 757425600
#define AMIGA_EPOCH 252460800

static int64_t deterministic_usec;

// Once for every emulated vertical blank.
void uae_deterministic_time_vsync(double hz)
{
	// PAL and NTSC, rounded so that it is the same number on every computer.
	int rate = (int) (hz + 0.5);
	if (rate < 10 || rate > 200) {
		rate = 50;
	}
	deterministic_usec += 1000000 / rate;
}

int64_t uae_deterministic_unix_time(void)
{
	return DETERMINISTIC_START_TIME + deterministic_usec / 1000000;
}

void uae_deterministic_amiga_time(int *days, int *mins, int *ticks)
{
	int t = (int) (uae_deterministic_unix_time() - AMIGA_EPOCH);
	*days = t / (24 * 60 * 60);
	t %= 24 * 60 * 60;
	*mins = t / 60;
	*ticks = (t % 60) * 50 + (int) (deterministic_usec % 1000000 / 20000);
}

#endif
