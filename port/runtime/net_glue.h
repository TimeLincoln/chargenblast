/*
 * net_glue.h  What net_play.c needs of the game: its buttons, its state and its settings (netplay.cpp, rollback.cpp).
 * net_play.c came from a port of an arcade game; the names it calls by are kept, so that its fixes carry over.
 */

#ifndef NET_GLUE_H
#define NET_GLUE_H

#include <stdio.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* a player's pad in 48 bits: the buttons held (16), the aim stick's two axes (signed bytes) and the two triggers' travel (0-255),
       from the low bits up (platform.c's net_pack / net_unpack) */
    uint64_t player[2];
    int coin, test;         /* unused */
} HOST_INPUT;

/* A line on stderr. The text is made where it is written (not by a function that takes variable arguments on to vsnprintf: a build that
   keeps the game's calling convention, as Windows' does, cannot pass its list on to the C library) */
void host_log_text(const char* text);
#define host_log(...) do { char host_log_line_[700]; snprintf(host_log_line_, sizeof host_log_line_, __VA_ARGS__); host_log_text(host_log_line_); } while (0)
const char* config_get(const char* key);    /* a netplay setting, NULL when it has no value */

/* one frame of the game's logic with these buttons; again: a frame run before, so nothing is drawn or heard */
void net_run_frame(const HOST_INPUT* in, int frame, int again);
int net_can_roll(void);         /* the game is where frames can be run again: a running match */
uint64_t net_build_id(void);    /* the same on both sides when the programs are */
uint64_t game_data_id(void);    /* and when their game data are */

/* the settings the sides start from: each side's sent to the other before the first frame */
#define NET_SHARE_MOST 4096
int net_share_out(unsigned char* to);                   /* this side's: their size */
int net_share_in(const unsigned char* from, int size, int host);  /* the other side's; 0 when they can't be used */

/* the state, kept in GekkoNet's buffers */
typedef struct NET_STATE STATE;
int state_init(void);
unsigned state_most(void);
void state_tag(STATE* s, int frame);
int state_tag_of(const STATE* s);
int state_kept(const STATE* s);
void state_save(STATE* s);
int state_load(const STATE* s);
uint32_t state_checksum(const STATE* s);
uint32_t state_sum_now(void);

#ifdef __cplusplus
}
#endif
#endif
