/* cxx.c - the C++ library pieces the program imports (GCC 4.0 libstdc++ of iPhone OS 2):
 * operator new / delete, std::string (copy-on-write), the red-black tree under std::map /
 * std::set, and the exception-handling entry points.
 *
 * std::string = one pointer to its characters; in front of them is the shared header
 *   [-12] length  [-8] capacity  [-4] reference count (-1 = not shareable, 0 = one owner, n = n+1 owners)
 * The program's inline code reads the length at [-12] itself, so this layout is fixed.
 */
#include "objc.h"

u32 gstatic(u32 n);

void I___Znwm(Cpu *c) { c->r[0] = gmalloc(c->r[0]); }
void I___Znam(Cpu *c) { c->r[0] = gmalloc(c->r[0]); }
void I___ZdlPv(Cpu *c) { gfree(c->r[0]); }
void I___ZdaPv(Cpu *c) { gfree(c->r[0]); }
void I___ZSt17__throw_bad_allocv(Cpu *c) { (void)c; fatal("C++ bad_alloc"); }
void I___ZSt20__throw_length_errorPKc(Cpu *c) { fatal("C++ length_error: %s", gptr(c->r[0])); }
void I___ZSt20__throw_out_of_rangePKc(Cpu *c) { fatal("C++ out_of_range: %s", gptr(c->r[0])); }

/* ---------------------------------------------------------------- std::string */
static u32 empty_rep;                          /* the shared empty string's header (never freed) */
static u32 empty_chars(void) {
    if (!empty_rep) { empty_rep = gstatic(16); }
    return empty_rep + 12;
}
#define LEN(p) MR32((p) - 12)
#define CAP(p) MR32((p) - 8)
#define REF(p) MR32((p) - 4)

static u32 rep_new(u32 cap) {                  /* -> chars of a new header with this capacity, length 0 */
    if (cap == 0) return empty_chars();
    u32 r = gmalloc(12 + cap + 1);
    MW32(r, 0); MW32(r + 4, cap); MW32(r + 8, 0); MW8(r + 12, 0);
    return r + 12;
}
static void rep_set_len(u32 p, u32 n) { if (p != empty_chars()) { MW32(p - 12, n); MW8(p + n, 0); } }
static void rep_drop(u32 p) {
    if (!p || p == empty_chars()) return;
    s32 r = (s32)REF(p);
    if (r <= 0) gfree(p - 12);
    else MW32(p - 4, (u32)(r - 1));
}
static u32 rep_make(const char *s, u32 n) { u32 p = rep_new(n); if (n) { memcpy(gptr(p), s, n); rep_set_len(p, n); } return p; }
static u32 rep_share(u32 p) {                  /* a copy constructor's new pointer */
    if (p == empty_chars()) return p;
    s32 r = (s32)REF(p);
    if (r >= 0) { MW32(p - 4, (u32)(r + 1)); return p; }
    return rep_make(gptr(p), LEN(p));           /* not shareable: copy */
}
static u32 str_p(u32 obj) { u32 p = MR32(obj); return p ? p : empty_chars(); }

void I___ZNSsC2Ev(Cpu *c) { MW32(c->r[0], empty_chars()); }
void I___ZNSsC1EPKcRKSaIcE(Cpu *c) { u32 s = c->r[1]; MW32(c->r[0], rep_make(gptr(s), gstrlen(s))); }
void I___ZNSsC1ERKSs(Cpu *c) { MW32(c->r[0], rep_share(str_p(c->r[1]))); }
void I___ZNSsC1ERKSsmm(Cpu *c) {               /* (this, const string &s, pos, n) */
    u32 p = str_p(c->r[1]), pos = c->r[2], n = c->r[3], len = LEN(p);
    if (pos > len) fatal("std::string: position %u past the end (%u)", pos, len);
    if (n > len - pos) n = len - pos;
    MW32(c->r[0], rep_make(gptr(p + pos), n));
}
void I___ZNSsD2Ev(Cpu *c) { rep_drop(str_p(c->r[0])); }
static void leak(u32 obj) {                    /* make the string's own unshared copy, and mark it not shareable */
    u32 p = str_p(obj);
    if (p == empty_chars()) { u32 q = rep_new(1); MW32(obj, q); MW32(q - 4, (u32)-1); return; }
    if ((s32)REF(p) > 0) { u32 q = rep_make(gptr(p), LEN(p)); rep_drop(p); MW32(obj, q); p = q; }
    MW32(p - 4, (u32)-1);
}
void I___ZNSs12_M_leak_hardEv(Cpu *c) { leak(c->r[0]); }
void I___ZNSs2atEm(Cpu *c) {
    u32 p = str_p(c->r[0]); if (c->r[1] >= LEN(p)) fatal("std::string::at(%u), length %u", c->r[1], LEN(p));
    leak(c->r[0]); c->r[0] = str_p(c->r[0]) + c->r[1];
}
void I___ZNSs3endEv(Cpu *c) { leak(c->r[0]); u32 p = str_p(c->r[0]); c->r[0] = p + LEN(p); }
void I___ZNSs6appendEPKcm(Cpu *c) {            /* (this, const char *s, n) -> this */
    u32 obj = c->r[0], s = c->r[1], n = c->r[2], p = str_p(obj), len = LEN(p);
    if (n) {
        char *tmp = hmalloc(n);                /* (s may point into this string) */
        memcpy(tmp, gptr(s), n);
        if (p == empty_chars() || (s32)REF(p) > 0 || CAP(p) < len + n) {
            u32 cap = len + n; if (p != empty_chars() && cap < 2 * CAP(p)) cap = 2 * CAP(p);
            u32 q = rep_new(cap); memcpy(gptr(q), gptr(p), len);
            rep_drop(p); p = q; MW32(obj, p);
        }
        memcpy(gptr(p + len), tmp, n);
        rep_set_len(p, len + n);
        if ((s32)REF(p) < 0) MW32(p - 4, 0);
    }
    c->r[0] = obj;
}
void I___ZNSs6assignERKSs(Cpu *c) {
    u32 obj = c->r[0], p = str_p(obj), q = str_p(c->r[1]);
    if (p != q) { u32 n = rep_share(q); rep_drop(p); MW32(obj, n); }
    c->r[0] = obj;
}
static int cmp_n(const char *a, u32 na, const char *b, u32 nb) {
    u32 n = na < nb ? na : nb; int r = memcmp(a, b, n);
    return r ? r : (int)na - (int)nb;
}
void I___ZNKSs7compareEPKc(Cpu *c) { u32 p = str_p(c->r[0]); c->r[0] = (u32)cmp_n(gptr(p), LEN(p), gptr(c->r[1]), gstrlen(c->r[1])); }
void I___ZNKSs7compareERKSs(Cpu *c) { u32 p = str_p(c->r[0]), q = str_p(c->r[1]); c->r[0] = (u32)cmp_n(gptr(p), LEN(p), gptr(q), LEN(q)); }

/* ---------------------------------------------------------------- red-black tree (libstdc++ tree.cc)
 * node: [0] color (0 red, 1 black)  [4] parent  [8] left  [12] right
 * header: color red, parent = root, left = leftmost, right = rightmost */
#define COLOR(n) MR32(n)
#define PARENT(n) MR32((n) + 4)
#define LEFT(n) MR32((n) + 8)
#define RIGHT(n) MR32((n) + 12)
#define SET_COLOR(n, v) MW32(n, v)
#define SET_PARENT(n, v) MW32((n) + 4, v)
#define SET_LEFT(n, v) MW32((n) + 8, v)
#define SET_RIGHT(n, v) MW32((n) + 12, v)
enum { RED = 0, BLACK = 1 };

static u32 tree_increment(u32 x) {
    if (RIGHT(x)) { x = RIGHT(x); while (LEFT(x)) x = LEFT(x); }
    else { u32 y = PARENT(x); while (x == RIGHT(y)) { x = y; y = PARENT(y); } if (RIGHT(x) != y) x = y; }
    return x;
}
static u32 tree_decrement(u32 x) {
    if (COLOR(x) == RED && PARENT(PARENT(x)) == x) x = RIGHT(x);
    else if (LEFT(x)) { u32 y = LEFT(x); while (RIGHT(y)) y = RIGHT(y); x = y; }
    else { u32 y = PARENT(x); while (x == LEFT(y)) { x = y; y = PARENT(y); } x = y; }
    return x;
}
void I___ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base(Cpu *c) { c->r[0] = tree_increment(c->r[0]); }
void I___ZSt18_Rb_tree_decrementPSt18_Rb_tree_node_base(Cpu *c) { c->r[0] = tree_decrement(c->r[0]); }

static void rotate_left(u32 x, u32 root_slot) {
    u32 y = RIGHT(x);
    SET_RIGHT(x, LEFT(y));
    if (LEFT(y)) SET_PARENT(LEFT(y), x);
    SET_PARENT(y, PARENT(x));
    if (x == MR32(root_slot)) MW32(root_slot, y);
    else if (x == LEFT(PARENT(x))) SET_LEFT(PARENT(x), y);
    else SET_RIGHT(PARENT(x), y);
    SET_LEFT(y, x); SET_PARENT(x, y);
}
static void rotate_right(u32 x, u32 root_slot) {
    u32 y = LEFT(x);
    SET_LEFT(x, RIGHT(y));
    if (RIGHT(y)) SET_PARENT(RIGHT(y), x);
    SET_PARENT(y, PARENT(x));
    if (x == MR32(root_slot)) MW32(root_slot, y);
    else if (x == RIGHT(PARENT(x))) SET_RIGHT(PARENT(x), y);
    else SET_LEFT(PARENT(x), y);
    SET_RIGHT(y, x); SET_PARENT(x, y);
}

void I___ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_(Cpu *c) {   /* (bool insert_left, x, p, header&) */
    int insert_left = c->r[0] & 0xFF; u32 x = c->r[1], p = c->r[2], header = c->r[3], root = header + 4;
    SET_PARENT(x, p); SET_LEFT(x, 0); SET_RIGHT(x, 0); SET_COLOR(x, RED);
    if (insert_left) {
        SET_LEFT(p, x);
        if (p == header) { SET_PARENT(header, x); SET_RIGHT(header, x); }
        else if (p == LEFT(header)) SET_LEFT(header, x);
    } else {
        SET_RIGHT(p, x);
        if (p == RIGHT(header)) SET_RIGHT(header, x);
    }
    while (x != MR32(root) && COLOR(PARENT(x)) == RED) {
        u32 xpp = PARENT(PARENT(x));
        if (PARENT(x) == LEFT(xpp)) {
            u32 y = RIGHT(xpp);
            if (y && COLOR(y) == RED) { SET_COLOR(PARENT(x), BLACK); SET_COLOR(y, BLACK); SET_COLOR(xpp, RED); x = xpp; }
            else {
                if (x == RIGHT(PARENT(x))) { x = PARENT(x); rotate_left(x, root); }
                SET_COLOR(PARENT(x), BLACK); SET_COLOR(xpp, RED); rotate_right(xpp, root);
            }
        } else {
            u32 y = LEFT(xpp);
            if (y && COLOR(y) == RED) { SET_COLOR(PARENT(x), BLACK); SET_COLOR(y, BLACK); SET_COLOR(xpp, RED); x = xpp; }
            else {
                if (x == LEFT(PARENT(x))) { x = PARENT(x); rotate_right(x, root); }
                SET_COLOR(PARENT(x), BLACK); SET_COLOR(xpp, RED); rotate_left(xpp, root);
            }
        }
    }
    SET_COLOR(MR32(root), BLACK);
}

void I___ZSt28_Rb_tree_rebalance_for_erasePSt18_Rb_tree_node_baseRS_(Cpu *c) {   /* (z, header&) -> the node to free */
    u32 z = c->r[0], header = c->r[1], root = header + 4, leftmost = header + 8, rightmost = header + 12;
    u32 y = z, x = 0, x_parent = 0;
    if (!LEFT(y)) x = RIGHT(y);
    else if (!RIGHT(y)) x = LEFT(y);
    else { y = RIGHT(y); while (LEFT(y)) y = LEFT(y); x = RIGHT(y); }
    if (y != z) {
        SET_PARENT(LEFT(z), y); SET_LEFT(y, LEFT(z));
        if (y != RIGHT(z)) {
            x_parent = PARENT(y);
            if (x) SET_PARENT(x, PARENT(y));
            SET_LEFT(PARENT(y), x);
            SET_RIGHT(y, RIGHT(z)); SET_PARENT(RIGHT(z), y);
        } else x_parent = y;
        if (MR32(root) == z) MW32(root, y);
        else if (LEFT(PARENT(z)) == z) SET_LEFT(PARENT(z), y);
        else SET_RIGHT(PARENT(z), y);
        SET_PARENT(y, PARENT(z));
        u32 t = COLOR(y); SET_COLOR(y, COLOR(z)); SET_COLOR(z, t);
        y = z;
    } else {
        x_parent = PARENT(y);
        if (x) SET_PARENT(x, PARENT(y));
        if (MR32(root) == z) MW32(root, x);
        else if (LEFT(PARENT(z)) == z) SET_LEFT(PARENT(z), x);
        else SET_RIGHT(PARENT(z), x);
        if (MR32(leftmost) == z) {
            if (!RIGHT(z)) MW32(leftmost, PARENT(z));
            else { u32 m = x; while (LEFT(m)) m = LEFT(m); MW32(leftmost, m); }
        }
        if (MR32(rightmost) == z) {
            if (!LEFT(z)) MW32(rightmost, PARENT(z));
            else { u32 m = x; while (RIGHT(m)) m = RIGHT(m); MW32(rightmost, m); }
        }
    }
    if (COLOR(y) != RED) {
        while (x != MR32(root) && (!x || COLOR(x) == BLACK)) {
            if (x == LEFT(x_parent)) {
                u32 w = RIGHT(x_parent);
                if (COLOR(w) == RED) { SET_COLOR(w, BLACK); SET_COLOR(x_parent, RED); rotate_left(x_parent, root); w = RIGHT(x_parent); }
                if ((!LEFT(w) || COLOR(LEFT(w)) == BLACK) && (!RIGHT(w) || COLOR(RIGHT(w)) == BLACK)) { SET_COLOR(w, RED); x = x_parent; x_parent = PARENT(x_parent); }
                else {
                    if (!RIGHT(w) || COLOR(RIGHT(w)) == BLACK) { SET_COLOR(LEFT(w), BLACK); SET_COLOR(w, RED); rotate_right(w, root); w = RIGHT(x_parent); }
                    SET_COLOR(w, COLOR(x_parent)); SET_COLOR(x_parent, BLACK);
                    if (RIGHT(w)) SET_COLOR(RIGHT(w), BLACK);
                    rotate_left(x_parent, root); break;
                }
            } else {
                u32 w = LEFT(x_parent);
                if (COLOR(w) == RED) { SET_COLOR(w, BLACK); SET_COLOR(x_parent, RED); rotate_right(x_parent, root); w = LEFT(x_parent); }
                if ((!RIGHT(w) || COLOR(RIGHT(w)) == BLACK) && (!LEFT(w) || COLOR(LEFT(w)) == BLACK)) { SET_COLOR(w, RED); x = x_parent; x_parent = PARENT(x_parent); }
                else {
                    if (!LEFT(w) || COLOR(LEFT(w)) == BLACK) { SET_COLOR(RIGHT(w), BLACK); SET_COLOR(w, RED); rotate_left(w, root); w = LEFT(x_parent); }
                    SET_COLOR(w, COLOR(x_parent)); SET_COLOR(x_parent, BLACK);
                    if (LEFT(w)) SET_COLOR(LEFT(w), BLACK);
                    rotate_right(x_parent, root); break;
                }
            }
        }
        if (x) SET_COLOR(x, BLACK);
    }
    c->r[0] = y;
}

/* ---------------------------------------------------------------- exceptions (SjLj)
 * Functions with try / catch or cleanups register a "function context" on entry and remove it
 * on exit; that list is kept here. Throwing is not supported yet: nothing in a normal game
 * should throw, and if something does the page shows where. */
static u32 sjlj_top;
void I___Unwind_SjLj_Register(Cpu *c) { MW32(c->r[0], sjlj_top); sjlj_top = c->r[0]; }
void I___Unwind_SjLj_Unregister(Cpu *c) { sjlj_top = MR32(c->r[0]); }
void I___Unwind_SjLj_Resume(Cpu *c) { fatal("a C++ / Objective-C exception went through the game (%x) - not supported yet", c->r[0]); }
void I____cxa_begin_catch(Cpu *c) { (void)c; fatal("C++ catch - not supported yet"); }
void I____cxa_end_catch(Cpu *c) { (void)c; }
void I____cxa_rethrow(Cpu *c) { (void)c; fatal("C++ rethrow - not supported yet"); }
void I____gxx_personality_sj0(Cpu *c) { (void)c; fatal("personality routine called"); }
void I____objc_personality_v0(Cpu *c) { (void)c; fatal("personality routine called"); }
