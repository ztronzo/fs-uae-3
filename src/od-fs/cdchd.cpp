#include "sysconfig.h"
#include "sysdeps.h"

#include "zfile.h"
#include "threaddep/thread.h"
#include "cdchd.h"
#include "libchdr/chd.h"
#include "libchdr/cdrom.h"
#ifndef CD_FRAME_SIZE
#define CD_FRAME_SIZE (2352 + 96)
#endif

struct cdchd {
    chd_file *file;
    int num_tracks;
    cdchd_track tracks[99];
    int sectors_per_hunk;
    uint32_t num_hunks;
    uint8_t *hunk;
    int64_t hunk_number;
    uae_sem_t sem;
};

static uint64_t file_size(void *data) {
    return zfile_size((struct zfile *) data);
}

static size_t file_read(void *buf, size_t size, size_t count, void *data) {
    return zfile_fread(buf, size, count, (struct zfile *) data);
}

static int file_close(void *data) {
    zfile_fclose((struct zfile *) data);
    return 0;
}

static int file_seek(void *data, int64_t offset, int whence) {
    zfile_fseek((struct zfile *) data, offset, whence);
    return 0;
}

static const core_file_callbacks callbacks = {
    file_size, file_read, file_close, file_seek
};

static int sector_size(const char *type) {
    static const struct { const char *name; int size; } types[] = {
        { "MODE1_RAW", 2352 }, { "MODE1/2352", 2352 },
        { "MODE1", 2048 }, { "MODE1/2048", 2048 },
        { "MODE2_RAW", 2352 }, { "MODE2/2352", 2352 }, { "CDI/2352", 2352 },
        { "MODE2_FORM1", 2048 }, { "MODE2/2048", 2048 },
        { "MODE2_FORM2", 2324 }, { "MODE2/2324", 2324 },
        { "MODE2_FORM_MIX", 2336 },
        { "MODE2", 2336 }, { "MODE2/2336", 2336 },
        { "AUDIO", 2352 },
    };
    for (const auto &t : types) {
        if (strcmp(type, t.name) == 0) {
            return t.size;
        }
    }
    return 0;
}

static bool read_tracks(cdchd *chd) {
    int first = 0;
    for (int i = 0; i < 99; i++) {
        char text[256] = {};
        char type[32] = {}, subtype[32] = {}, pgtype[32] = {}, pgsub[32] = {};
        int number = 0, frames = 0, pregap = 0, postgap = 0;
        uint32_t length = 0;
        if (chd_get_metadata(chd->file, CDROM_TRACK_METADATA2_TAG, i, text,
                             sizeof(text) - 1, &length, NULL, NULL) ==
                CHDERR_NONE) {
            if (sscanf(text, "TRACK:%d TYPE:%31s SUBTYPE:%31s FRAMES:%d "
                       "PREGAP:%d PGTYPE:%31s PGSUB:%31s POSTGAP:%d",
                       &number, type, subtype, &frames, &pregap, pgtype,
                       pgsub, &postgap) != 8) {
                return false;
            }
        } else if (chd_get_metadata(chd->file, CDROM_TRACK_METADATA_TAG, i,
                                    text, sizeof(text) - 1, &length, NULL,
                                    NULL) == CHDERR_NONE) {
            if (sscanf(text, "TRACK:%d TYPE:%31s SUBTYPE:%31s FRAMES:%d",
                       &number, type, subtype, &frames) != 4) {
                return false;
            }
        } else {
            break;
        }
        cdchd_track *track = &chd->tracks[i];
        track->size = sector_size(type);
        if (number != i + 1 || frames <= 0 || frames > 1000000 ||
                pregap < 0 || pregap > 1000000 || postgap < 0 ||
                postgap > 1000000 || track->size == 0) {
            write_log(_T("CHD: unknown track: %s\n"), text);
            return false;
        }
        track->audio = strcmp(type, "AUDIO") == 0;
        track->frames = frames;
        track->pregap = pregap;
        track->pregap_in_file = pregap > 0 && pgtype[0] == 'V';
        track->postgap = postgap;
        track->subcode = strcmp(subtype, "RW_RAW") == 0 ? 1 :
                         strcmp(subtype, "RW") == 0 ? 2 : 0;
        track->first = first;
        /* Every track starts at a multiple of 4 sectors in the file. */
        first += (frames + 3) / 4 * 4;
        chd->num_tracks = i + 1;
    }
    return chd->num_tracks > 0;
}

cdchd *cdchd_open(struct zfile *zf)
{
    cdchd *chd = xcalloc(cdchd, 1);
    chd->hunk_number = -1;
    chd_error error = chd_open_core_file_callbacks(
        &callbacks, zf, CHD_OPEN_READ, NULL, &chd->file);
    if (error != CHDERR_NONE) {
        write_log(_T("CHD: %s\n"), chd_error_string(error));
        xfree(chd);
        return NULL;
    }
    const chd_header *header = chd_get_header(chd->file);
    chd->sectors_per_hunk = header->hunkbytes / CD_FRAME_SIZE;
    chd->num_hunks = header->totalhunks;
    chd->hunk = xmalloc(uint8_t, header->hunkbytes);
    uae_sem_init(&chd->sem, 0, 1);
    if (header->hunkbytes == 0 || header->hunkbytes % CD_FRAME_SIZE != 0 ||
            !read_tracks(chd)) {
        write_log(_T("CHD: this is not an image of a CD\n"));
        cdchd_close(chd);
        return NULL;
    }
    return chd;
}

void cdchd_close(cdchd *chd)
{
    if (chd) {
        /* Closes the zfile too. */
        chd_close(chd->file);
        xfree(chd->hunk);
        uae_sem_destroy(&chd->sem);
        xfree(chd);
    }
}

int cdchd_num_tracks(cdchd *chd)
{
    return chd->num_tracks;
}

const cdchd_track *cdchd_get_track(cdchd *chd, int index)
{
    return &chd->tracks[index];
}

bool cdchd_read(cdchd *chd, int sector, int offset, int size, uae_u8 *out)
{
    if (sector < 0 || offset < 0 || size < 0 ||
            offset + size > CD_FRAME_SIZE) {
        return false;
    }
    uint32_t number = sector / chd->sectors_per_hunk;
    if (number >= chd->num_hunks) {
        return false;
    }
    uae_sem_wait(&chd->sem);
    if (chd->hunk_number != number) {
        chd->hunk_number = number;
        if (chd_read(chd->file, number, chd->hunk) != CHDERR_NONE) {
            write_log(_T("CHD: cannot read sector %d\n"), sector);
            chd->hunk_number = -1;
        }
    }
    bool ok = chd->hunk_number == number;
    if (ok) {
        memcpy(out, chd->hunk + (sector % chd->sectors_per_hunk) *
                    CD_FRAME_SIZE + offset, size);
    }
    uae_sem_post(&chd->sem);
    return ok;
}
