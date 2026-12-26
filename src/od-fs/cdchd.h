#ifndef UAE_OD_FS_CDCHD_H
#define UAE_OD_FS_CDCHD_H

/* CD images in the CHD format (compressed, made with chdman createcd). */

struct cdchd_track {
    bool audio;
    int size; /* bytes per sector */
    int frames; /* sectors in the file, with the pregap when it is there */
    int pregap;
    bool pregap_in_file;
    int postgap;
    int subcode; /* 0 = none, 1 = interleaved, 2 = not interleaved */
    int first; /* the first sector in the file */
};

struct cdchd;

cdchd *cdchd_open(struct zfile *zf);
void cdchd_close(cdchd *chd);
int cdchd_num_tracks(cdchd *chd);
const cdchd_track *cdchd_get_track(cdchd *chd, int index);
/* Part of a sector (2352 bytes, and its subchannels: 96 bytes). Can be called
 * by several threads. */
bool cdchd_read(cdchd *chd, int sector, int offset, int size, uae_u8 *out);

#endif
