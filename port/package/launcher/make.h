// make.h: makes the game from the player's disc, in a thread of its own (make.c): the kit's Python runs make_game.py and the launcher reads
// the lines it prints.
#pragma once
#include <SDL3/SDL.h>
#include <stdbool.h>

#define FOLDER_MAX 2048
#define PATH_SIZE 4096

extern char kit[FOLDER_MAX], home[FOLDER_MAX]; // the package's kit folder (read only), the game's folder

// Looking for the disc: the maker reads the boot file of each .gdi and .cue image in a folder (and the folders in it), or of the file given, and
// says which is the right game. find_state: FIND_FOUND with the image's path, FIND_NONE with what is wrong with one that has the game's name
// (or "" if there is no image).
enum { FIND_BUSY, FIND_FOUND, FIND_NONE };
void find_start(const char *place);
int find_state(char *found, size_t size, char *wrong, size_t wsize);

enum { MAKE_BUSY, MAKE_DONE, MAKE_FAILED };
void make_start(const char *disc, bool wide);
int make_state(int *percent, char *said, size_t size);
void make_stop(void); // stops its program (the maker, or the look for the disc) and waits for it
