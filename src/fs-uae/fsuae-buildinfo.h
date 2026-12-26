/*
 * The build's identity: its version and origin, and the build header at the top of the log file.
 * See fsuae-buildinfo.c.
 */

#ifndef FSUAE_BUILDINFO_H
#define FSUAE_BUILDINFO_H

#ifdef __cplusplus
extern "C" {
#endif

// The version FS-UAE shows, such as 3.3.0 or 3.3.0-dev.20261126T1656+g0123456789.
const char *fsuae_buildinfo_get_version(void);

// "FS-UAE version <version>", the first line of the build header.
const char *fsuae_buildinfo_get_version_string(void);

// Who made the build, such as "Unofficial build".
const char *fsuae_buildinfo_get_origin(void);

// The name of this modified FS-UAE for people: FS-UAE 3.3 with the changes for AmigaLive. The version
// above stays in the form that the dist scripts check.
#define FSUAE_EDITION "3.3b"

// Prints the build header to stdout and logs it (to the log file, at its top when called first).
void fsuae_buildinfo_log_header(void);

#ifdef __cplusplus
}
#endif

#endif // FSUAE_BUILDINFO_H
