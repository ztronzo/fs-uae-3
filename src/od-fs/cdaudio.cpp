#include "sysconfig.h"
#include "sysdeps.h"

#include "zfile.h"
#include "cdaudio.h"
#include "mp3decoder.h"

#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_STDIO
#include "minimp3/minimp3_ex.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DRFLAC_API static
#define DRFLAC_PRIVATE static
#include "dr_libs/dr_flac.h"

#define CD_RATE 44100

/* The two decoders behind one interface: 16-bit frames of 1 or 2 channels. */
class cdaudio_file {
public:
    cdaudio_file(struct zfile *zf, cdaudio_type type) : type(type) {
        zfile_fseek(zf, 0, SEEK_END);
        file_size = zfile_ftell(zf);
        zfile_fseek(zf, 0, SEEK_SET);
        file = zf;
        if (type == CDAUDIO_MP3) {
            io.read = mp3_read;
            io.read_data = this;
            io.seek = mp3_seek;
            io.seek_data = this;
            if (mp3dec_ex_open_cb(&mp3, &io, MP3D_SEEK_TO_SAMPLE) == 0) {
                is_open = true;
                channels = mp3.info.channels;
                rate = mp3.info.hz;
                frames = channels ? mp3.samples / channels : 0;
            }
        } else {
            flac = drflac_open(flac_read, flac_seek, flac_tell, this, NULL);
            if (flac) {
                is_open = true;
                channels = flac->channels;
                rate = flac->sampleRate;
                frames = flac->totalPCMFrameCount;
            }
        }
        if (is_open && (channels < 1 || channels > 2 || rate < 8000)) {
            frames = 0;
        }
    }

    ~cdaudio_file() {
        if (type == CDAUDIO_MP3) {
            if (is_open) {
                mp3dec_ex_close(&mp3);
            }
        } else if (flac) {
            drflac_close(flac);
        }
    }

    /* Returns how many frames were read, always as stereo. */
    int read(int16_t *out, int count) {
        int done;
        if (type == CDAUDIO_MP3) {
            done = (int) (mp3dec_ex_read(&mp3, out, count * channels) /
                          channels);
        } else {
            done = (int) drflac_read_pcm_frames_s16(flac, count, out);
        }
        for (int i = done - 1; channels == 1 && i >= 0; i--) {
            out[i * 2] = out[i * 2 + 1] = out[i];
        }
        return done;
    }

    uint64_t frames = 0;
    int rate = 0;

private:
    static size_t mp3_read(void *buf, size_t size, void *data) {
        return ((cdaudio_file *) data)->read_bytes(buf, size);
    }
    static int mp3_seek(uint64_t position, void *data) {
        return ((cdaudio_file *) data)->seek_to(position) ? 0 : -1;
    }
    static size_t flac_read(void *data, void *buf, size_t size) {
        return ((cdaudio_file *) data)->read_bytes(buf, size);
    }
    static drflac_bool32 flac_seek(void *data, int offset,
                                   drflac_seek_origin origin) {
        cdaudio_file *self = (cdaudio_file *) data;
        uae_s64 base = 0;
        if (origin == DRFLAC_SEEK_CUR) {
            base = zfile_ftell(self->file);
        } else if (origin == DRFLAC_SEEK_END) {
            base = self->file_size;
        }
        return self->seek_to(base + offset);
    }
    static drflac_bool32 flac_tell(void *data, drflac_int64 *position) {
        *position = zfile_ftell(((cdaudio_file *) data)->file);
        return DRFLAC_TRUE;
    }
    size_t read_bytes(void *buf, size_t size) {
        return zfile_fread(buf, 1, size, file);
    }
    bool seek_to(uae_s64 position) {
        if (position < 0 || position > file_size) {
            return false;
        }
        zfile_fseek(file, position, SEEK_SET);
        return true;
    }

    cdaudio_type type;
    struct zfile *file;
    uae_s64 file_size;
    bool is_open = false;
    int channels = 0;
    mp3dec_ex_t mp3;
    mp3dec_io_t io;
    drflac *flac = NULL;
};

uae_s64 cdaudio_get_size(struct zfile *zf, cdaudio_type type)
{
    cdaudio_file *file = new cdaudio_file(zf, type);
    uint64_t frames = file->frames;
    if (frames && file->rate != CD_RATE) {
        write_log(_T("CD: '%s' is %d Hz, converted to %d Hz\n"),
                  zfile_getname(zf), file->rate, CD_RATE);
        frames = frames * CD_RATE / file->rate;
    }
    delete file;
    zfile_fseek(zf, 0, SEEK_SET);
    return frames * 4;
}

void cdaudio_decode(struct zfile *zf, cdaudio_type type, uae_u8 *out,
                    uae_s64 size)
{
    cdaudio_file *file = new cdaudio_file(zf, type);
    int16_t *dst = (int16_t *) out;
    uae_s64 left = size / 4;
    if (file->frames && file->rate == CD_RATE) {
        while (left > 0) {
            int count = file->read(dst, (int) (left < 4096 ? left : 4096));
            if (count <= 0) {
                break;
            }
            dst += count * 2;
            left -= count;
        }
    } else if (file->frames) {
        /* In a straight line between two samples. */
        int16_t in[4096 * 2];
        int16_t a[2] = {}, b[2] = {};
        int count = 0, used = 0;
        uint32_t position = 2 * CD_RATE;
        while (left > 0) {
            while (position >= CD_RATE) {
                if (used == count) {
                    count = file->read(in, 4096);
                    used = 0;
                    if (count <= 0) {
                        left = 0;
                        break;
                    }
                }
                a[0] = b[0];
                a[1] = b[1];
                b[0] = in[used * 2];
                b[1] = in[used * 2 + 1];
                used += 1;
                position -= CD_RATE;
            }
            if (left == 0) {
                break;
            }
            for (int i = 0; i < 2; i++) {
                *dst++ = a[i] + (int64_t) (b[i] - a[i]) * position / CD_RATE;
            }
            position += file->rate;
            left -= 1;
        }
    }
    delete file;
}

mp3decoder::mp3decoder() {
}

mp3decoder::~mp3decoder() {
}

uae_u8 *mp3decoder::get(struct zfile *zf, uae_u8 *out, int size) {
    cdaudio_decode(zf, CDAUDIO_MP3, out, size);
    return out;
}

uae_u32 mp3decoder::getsize(struct zfile *zf) {
    return (uae_u32) cdaudio_get_size(zf, CDAUDIO_MP3);
}
