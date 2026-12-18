/* Host replacements and hooks on named routines, and the BIOS services.
 * Every replacement and hook is registered with a one-line reason and
 * listed in docs/hle.md (build/vf4debug --list-hle prints the table the
 * build has). The hardware models are in hw*.c. */
#ifndef VF4_HLE_H
#define VF4_HLE_H

#include "sh4.h"
#include "dispatch.h"
#include <stdio.h>

int hle_init(sh4 *c);
/* a jump or call to an address outside the image (BIOS entry points and
 * the like); returns 1 when it was handled */
int hle_outside(sh4 *c, u32 target, int kind);
void hle_list(FILE *f);

/* the parts */
void hle_boot_install(sh4 *c);      /* hle_boot.c: what the BIOS leaves and offers */
void hle_vectors_write(void);       /* hle_boot.c: the code at the exception vectors */
u32 hle_board_id_word(int with_network);    /* hle_boot.c: the word the DIMM board leaves in low RAM */
void hle_waits_install(sh4 *c);     /* hle_waits.c: the game's waits as jumps of virtual time */
void hle_cull_install(sh4 *c);      /* recomp: hle_cull.c: the game's edge tests, for a wide picture */
/* recomp: the picture's width the game's edge tests are run for (640, the
 * game's own, or wider: hle_cull.c) */
void hle_cull_wide(int width);
void hle_detail(int low);        /* Background detail (section 132): any thread */
/* recomp: hle_music.c: the tune the game loaded last (section 134), any thread: a stage's is
 * HLE_TUNE_STAGE + the game's stage number */
enum { HLE_TUNE_NONE, HLE_TUNE_ATTRACT, HLE_TUNE_SELECT, HLE_TUNE_NAME_ENTRY, HLE_TUNE_ENDING, HLE_TUNE_STAGE = 16 };
void hle_music_install(sh4 *c);
int hle_music_tune(void);
/* recomp: hle_room.c: the dressing room's scene. hle_room_want, hle_room_wanted, hle_room_ready and
 * hle_room_view from any thread; hle_room_frame once per vertical blank on the machine's thread (1 while
 * the room is wanted: *player and *coin are then player 1's controls for this vertical blank) */
/* recomp: hle_locale.c: Shun Di reddens in every region; the game's messages in English when the host
 * asks (hle_locale_language from any thread, hle_locale_frame once a vertical blank on the machine's) */
void hle_locale_install(sh4 *c);
void hle_locale_language(int english_on);
void hle_locale_frame(void);
void hle_room_install(sh4 *c);
void hle_room_want(int want);
/* hle_room_scene: -1 the dressing room (the default); a stage 0 to 31: a plain fight on it that does not
 * end, the fight drawn whole (section 185). Set before hle_room_want(1). */
void hle_room_scene(int stage);
unsigned hle_room_stages(void);
int hle_room_wanted(void);
int hle_room_ready(void);
/* hle_room_seen: the scene has stood since the room was asked for (it stays 1 through a reload).
 * hle_room_look: the card (its 128 bytes; edited 0: as the unit holds it), the character and the card's costume set (0, 1; -1 as worn) the
 * fighter is to show; any thread */
int hle_room_seen(void);
void hle_room_look(const unsigned char *card, int chara, int costume, int edited);
/* hle_room_items: the character's items that work, 250 bytes: the card's set (2), the slot (4), 25 bytes
 * with a bit an item number; then per set 25 bytes, the items of slot 1 that leave slot 2 off. 0 while
 * the room has not read the game's list (any thread) */
int hle_room_items(int chara, unsigned char *out);
/* hle_room_move: the room's fighter plays one of the card's two moves again and again: which 0 (move A)
 * or 1 (move B), version the card's bit; which -1: none (any thread) */
void hle_room_move(int which, int version);
void hle_room_view(float yaw_degrees, float distance, float fov_degrees, float up, float pan_x, float pan_y);
int hle_room_frame(sh4 *c, unsigned *player, int *coin);

/* recomp (test mode): when set, service 0x44 (the BIOS's test menu) calls it
 * with the program to start (PROGRAM_TEST from the game, PROGRAM_MAIN from
 * the test program), and it does not return; unset, the service stops the
 * machine as before */
extern void (*hle_program)(sh4 *c, int program);

/* shared helpers for replacements */
void hle_return_zero(sh4 *c, routine *r);
void hle_return_one(sh4 *c, routine *r);
void hle_nothing(sh4 *c, routine *r);

#endif
