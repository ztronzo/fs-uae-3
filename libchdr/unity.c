/* libchdr 0.3.0 (https://github.com/rtissera/libchdr, revision 72db197) as one
 * file, for FS-UAE: reads CHD files. zlib is the one of the system. */
#define CHDR_SYSTEM_ZLIB
#define WANT_RAW_DATA_SECTOR 1
#define WANT_SUBCODE 1
#define VERIFY_BLOCK_CRC 1
#define CHD_EXPORT
#define ZSTDLIB_VISIBLE ZSTDLIB_HIDDEN
#define ZSTDERRORLIB_VISIBLE ZSTDERRORLIB_HIDDEN

#include "deps/lzma-26.02/src/LzmaDec.c"
#include "deps/zstd-1.6.0/zstddeclib.c"

#include "src/libchdr_bitstream.c"
#include "src/libchdr_cdrom.c"
#include "src/libchdr_chd.c"
#include "src/libchdr_codec_avhuff.c"
#include "src/libchdr_codec_cdfl.c"
#include "src/libchdr_codec_cdlz.c"
#include "src/libchdr_codec_cdzl.c"
#include "src/libchdr_codec_cdzs.c"
#include "src/libchdr_codec_flac.c"
#include "src/libchdr_codec_huff.c"
#include "src/libchdr_codec_lzma.c"
#include "src/libchdr_codec_zlib.c"
#include "src/libchdr_codec_zstd.c"
#include "src/libchdr_flac.c"
#include "src/libchdr_huffman.c"
