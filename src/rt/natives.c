/* natives.c - all the Apple classes we provide, registered in one list (superclasses first). */
#include "objc.h"
extern const NativeClass foundation_classes[], uikit_classes[];
extern const int foundation_nclasses, uikit_nclasses;
extern const NativeMethod foundation_methods[], uikit_methods[], image_methods[], foundation2_methods[];
extern const int foundation_nmethods, uikit_nmethods, image_nmethods, foundation2_nmethods;

void natives_register_all(void) {
    const NativeMethod *ml[] = { foundation_methods, uikit_methods, image_methods, foundation2_methods };
    const int mn[] = { foundation_nmethods, uikit_nmethods, image_nmethods, foundation2_nmethods };
    int nc = foundation_nclasses + uikit_nclasses, nm = 0;
    for (int i = 0; i < 4; i++) nm += mn[i];
    NativeClass *c = hmalloc(sizeof(NativeClass) * (u32)nc);
    NativeMethod *m = hmalloc(sizeof(NativeMethod) * (u32)nm);
    memcpy(c, foundation_classes, sizeof(NativeClass) * (u32)foundation_nclasses);
    memcpy(c + foundation_nclasses, uikit_classes, sizeof(NativeClass) * (u32)uikit_nclasses);
    for (int i = 0, k = 0; i < 4; i++) { memcpy(m + k, ml[i], sizeof(NativeMethod) * (u32)mn[i]); k += mn[i]; }
    objc_register_natives(c, nc, m, nm);
}
