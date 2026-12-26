Example: path/to/cue_or_iso

If you are emulating CD32 or CDTV, you specify the path to the CD-ROM image
here. These images are supported:

- CUE with BIN files. Audio tracks can also be WAVE, MP3 or FLAC files:
  `FILE "track02.mp3" MP3` or `FILE "track02.flac" FLAC`.
- CHD: one compressed file with the whole CD, without loss. It is made from a
  CUE with `chdman createcd -i game.cue -o game.chd` (a program of MAME).
- ISO, and CCD and MDS.

MP3 files should have a header with their exact length, as LAME writes it.
Without one a track is a few hundredths of a second longer than on the CD, and
so all tracks after it start later.

In net play every player needs the same files.

Code:

    pass
