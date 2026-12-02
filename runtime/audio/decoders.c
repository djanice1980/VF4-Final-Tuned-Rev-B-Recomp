/* The two decoders of the player's own music (runtime/host/music.c; ORIGIN.md), compiled as they came, in a
 * file of their own so that their warnings are not the game's. Both read from memory only: the game loads
 * the file with SDL, which knows every system's file names. */
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
