/* link.c - the program's tables, handed over by the page (web/translate.js) when it starts.
 * The page reads the player's own program file, translates it to WebAssembly in the browser and
 * calls link_set() for each value below before load_exe(). This runtime holds none of the program. */
#include "host.h"

FuncEntry *func_table; int func_count;          /* sorted by address; fn = index in the shared function table */
SegEntry *seg_table; int seg_count;
BindEntry *bind_table; int bind_count;
ImportEntry *import_table; int import_count;     /* fn = index in the shared function table (an I_ function or a placeholder) */
u32 exe_size, exe_crc32, mod_init_addr, mod_init_count;
u32 main_addr, addr_igl3D_RenderAllScenes, addr_iglSprite_RenderAll, addr_iglDebugFont_RenderAllImpl, addr_s_RunOnGameThread, addr_s_InputThreadExec;
u32 objc_classlist_addr, objc_classlist_count, objc_catlist_addr, objc_catlist_count, objc_selrefs_addr, objc_selrefs_count;

/* key names (the page passes these strings: no fixed numbering to keep in step) */
WASM_EXPORT(link_set) int link_set(const char *key, u32 v) {
    static const struct { const char *k; void *p; } keys[] = {
        { "func_table", &func_table }, { "func_count", &func_count }, { "seg_table", &seg_table }, { "seg_count", &seg_count },
        { "bind_table", &bind_table }, { "bind_count", &bind_count }, { "import_table", &import_table }, { "import_count", &import_count },
        { "exe_size", &exe_size }, { "exe_crc32", &exe_crc32 }, { "mod_init_addr", &mod_init_addr }, { "mod_init_count", &mod_init_count },
        { "main_addr", &main_addr }, { "addr_igl3D_RenderAllScenes", &addr_igl3D_RenderAllScenes }, { "addr_iglSprite_RenderAll", &addr_iglSprite_RenderAll },
        { "addr_iglDebugFont_RenderAllImpl", &addr_iglDebugFont_RenderAllImpl }, { "addr_s_RunOnGameThread", &addr_s_RunOnGameThread },
        { "addr_s_InputThreadExec", &addr_s_InputThreadExec },
        { "objc_classlist_addr", &objc_classlist_addr }, { "objc_classlist_count", &objc_classlist_count },
        { "objc_catlist_addr", &objc_catlist_addr }, { "objc_catlist_count", &objc_catlist_count },
        { "objc_selrefs_addr", &objc_selrefs_addr }, { "objc_selrefs_count", &objc_selrefs_count },
    };
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(keys[i].k, key)) { *(u32 *)keys[i].p = v; return 1; }
    LOG("[link] unknown key %s", key);
    return 0;
}

/* placeholders the page makes for imports not written yet call this (once-only log per name) */
WASM_EXPORT(missing_import_named) void missing_import_named(Cpu *c, const char *name, int *seen) { void missing_import(Cpu *, const char *, int *); missing_import(c, name, seen); }
