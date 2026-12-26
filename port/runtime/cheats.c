/* cheats.c: the cheats the port adds, switched in the port's menu (osd.c, the CHEATS page). A cheat is one line of the table and
   what it does is applied once a frame (cheat_frame, from game_frame), by writing the game's own values where the game keeps
   them: the same values the console's Action Replay / GameShark codes for this game write. A choice is kept beside the memory
   card's files, not in the game's save.
   PORT_CHEATS=key,key switches cheats on for a run (the tests), whatever the file says; PORT_WATCH=addr,addr prints the words
   at those console addresses every 60 frames (finding where the game keeps a value) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port.h"

#define U16(a) (*(volatile uint16_t *)(uintptr_t)(uint32_t)(a))
#define U32(a) (*(volatile uint32_t *)(uintptr_t)(uint32_t)(a))

enum { HEALTH, CREDITS, CHARGE, CHARGE2, SCORE, SCORE2, TIME, UNLOCK, CHEATS };
static const struct { const char *key, *label; } cheats[CHEATS] = {
    [HEALTH]  = {"health", "INFINITE HEALTH"},
    [CREDITS] = {"continues", "INFINITE CONTINUES"},
    [CHARGE]  = {"charge", "QUICK CHARGE P1"},
    [CHARGE2] = {"charge2", "QUICK CHARGE P2"},
    [SCORE]   = {"score", "MAX SCORE: PLAYER 1"},
    [SCORE2]  = {"score2", "MAX SCORE: PLAYER 2"},
    [TIME]    = {"time", "INFINITE TIME"},
    [UNLOCK]  = {"unlock", "UNLOCK ALL"},
};
static uint8_t on[CHEATS];
static int loaded;

int cheat_count(void) { return CHEATS; }
const char *cheat_label(int i) { return cheats[i].label; }

static FILE *file(const char *mode)
{
    char path[1200];
    snprintf(path, sizeof path, "%s/.cheats", port_vmu_folder());
    return fopen(path, mode);
}

static void load(void)
{
    char key[16];
    int v, seen[CHEATS] = {0};
    loaded = 1;
    FILE *f = file("r");
    if (f) {
        while (fscanf(f, "%15s %d", key, &v) == 2)
            for (int i = 0; i < CHEATS; i++)
                if (!strcmp(key, cheats[i].key))
                    on[i] = v != 0, seen[i] = 1;
        fclose(f);
    }
    if (!seen[CHARGE2]) on[CHARGE2] = on[CHARGE];             /* the one cheat that was both players' */
    if (!seen[SCORE2]) on[SCORE2] = on[SCORE];
    const char *e = getenv("PORT_CHEATS");
    for (int i = 0; e && i < CHEATS; i++) {
        const char *at = strstr(e, cheats[i].key);
        if (at && (at == e || at[-1] == ',') && (at[strlen(cheats[i].key)] == ',' || !at[strlen(cheats[i].key)]))
            on[i] = 1;
    }
}

int cheat_get(int i)
{
    if (!loaded)
        load();
    return on[i];
}

void cheat_set(int i, int v)
{
    if (!loaded)
        load();
    on[i] = v != 0;
    FILE *f = file("w");
    if (!f)
        return;
    for (int k = 0; k < CHEATS; k++)
        fprintf(f, "%s %d\n", cheats[k].key, on[k]);
    fclose(f);
}

/* the game's values, at the console addresses of this disc (the Action Replay / GameShark codes found for the game are for another build:
   the same records 0x1900 lower). A player's record: health in the low half of the word at +0 (100 is full; the high half is the most),
   the shot's charge as a word (0x00020096 is a full charge) and the score as a word (99,999,999 the most). Player 2's score is
   0x1A8 past player 1's and its charge 0x98 past (as the codes put them); player 2's health is not known yet, so that cheat is
   player 1's only. Continues in hand: the HUD's "CONTINUE REST" */
#define HEALTH_P1   0x8C1551F4u
#define HEALTH_P2   (HEALTH_P1 + 0x1A8)   /* in 2P the one shared life, kept in step in both records */
#define CHARGE_P1   0x8C1550E4u
#define SCORE_P1    0x8C15521Cu
#define SCORE_P2    (SCORE_P1 + 0x1A8u)
#define CHARGE_P2   (CHARGE_P1 + 0x98u)
#define CONTINUES   0x8C1777A8u
/* UNLOCK ALL: what the game's own start-up writes when a button is held at power-on (the code in FUN_8c010000's region: 0x8C1177BC & 0x2000):
   the progress flags of both players' records, 0x1BFF for the first and 0x0BFF for the second (the stage clears, 0x800 for the extra time
   attack, 0x1000 for the expert mode), and the expert mode's own byte. The menu's greyed entries (EXPERT 1P PLAY, EXTRA TIME ATTACK)
   and the extra stage follow from these. The game has no characters to unlock; its two secret codes give in-game cheats (0x8C07FB56/7) */
#define PROGRESS    0x8C1DA960u
#define EXPERT_OPEN 0x8C0A949Cu
#define STAGE_TIME  0x8C117718u    /* the stage timer in frames, one less each frame (2852 is 47.53 s on the screen) */

void cheat_frame(void)
{
    static unsigned n;
    if (!loaded)
        load();
    if (on[HEALTH]) {
        if (U16(HEALTH_P2)) U16(HEALTH_P2) = 100;
        if (U16(HEALTH_P1)) U16(HEALTH_P1) = 100;                  /* a player at 0 is out and is left alone */
    }
    if (on[CREDITS])
        U32(CONTINUES) = 5;
    if (on[CHARGE])
        U32(CHARGE_P1) = 0x00020096u;
    if (on[CHARGE2])
        U32(CHARGE_P2) = 0x00020096u;
    if (on[TIME]) {                                              /* a tick down by one is put back; a new stage sets its own value */
        static int32_t last;
        int32_t cur = (int32_t)U32(STAGE_TIME);
        if (cur == last - 1 && cur > 0)
            U32(STAGE_TIME) = (uint32_t)last;
        else
            last = cur;
    }
    if (on[UNLOCK]) {
        U32(PROGRESS) |= 0x1BFFu;
        U32(PROGRESS + 4) |= 0x0BFFu;
        *(volatile uint8_t *)(uintptr_t)EXPERT_OPEN = 1;
    }
    if (on[SCORE])
        U32(SCORE_P1) = 99999999u;
    if (on[SCORE2])
        U32(SCORE_P2) = 99999999u;
    const char *w = getenv("PORT_WATCH");
    if (w && ++n % 60 == 0) {
        fprintf(stderr, "watch %u:", n / 60);
        for (const char *p = w; *p;) {
            char *end;
            unsigned long a = strtoul(p, &end, 16);
            fprintf(stderr, " %08lX=%08X", a, U32(a));
            p = *end ? end + 1 : end;
        }
        fprintf(stderr, "\n");
    }
}
