/* unlock.c - "Unlock all songs" (the page's setting): opens every song with the game's own methods, as if
 * it had been earned. -[SKInformationData openMusic:] sets the "open" bit of a song, readMusic: the "seen"
 * bit (so the game does not announce 15 new songs). The game keeps these in memory and writes them to
 * its save when it next saves. Called by the page once the game is running (after its save is loaded). */
#include "objc.h"

WASM_EXPORT(unlock_all_songs) int unlock_all_songs(void) {
    u32 cls = class_named("SKInformationData");
    if (!cls) return -1;
    u32 info = msg(cls, "getInstance");
    if (!info) return -1;
    int opened = 0;
    for (u32 i = 0; i < 25; i++) {                 /* the 25 songs (26, 27: "Lesson by DJ", the tutorial) */
        if (msg(info, "isOpenMusic:", i) & 1) continue;
        msg(info, "openMusic:", i);
        msg(info, "readMusic:", i);
        opened++;
    }
    LOG("[songs] unlock all: %d songs opened", opened);
    return opened;
}
