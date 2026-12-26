#ifndef UAE_OD_FS_CDAUDIO_H
#define UAE_OD_FS_CDAUDIO_H

/* Compressed audio tracks of cue files, as 44.1 kHz stereo CD audio. */

enum cdaudio_type { CDAUDIO_MP3, CDAUDIO_FLAC };

/* Bytes of CD audio in the file, or 0 when it cannot be read. */
uae_s64 cdaudio_get_size(struct zfile *zf, cdaudio_type type);
/* Decodes the file. What is missing at the end stays as it was. */
void cdaudio_decode(struct zfile *zf, cdaudio_type type, uae_u8 *out,
                    uae_s64 size);

#endif
