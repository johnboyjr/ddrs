/* objc.h - our Objective-C runtime (objc.c) and the Apple classes written for it.
 *
 * Objects, classes and selectors are in guest memory in the iPhone OS 2 (Objective-C 2.0,
 * 32-bit) layouts, so the program's own code reads them as it always did:
 *   object:      isa (class) at +0, then instance variables
 *   class_t:     isa (metaclass) +0, superclass +4, cache +8, vtable +12, data (class_ro_t) +16
 *   class_ro_t:  flags +0, instanceStart +4, instanceSize +8, ivarLayout +12, name +16,
 *                baseMethods +20, baseProtocols +24, ivars +28, weakIvarLayout +32, properties +36
 *   method_list: entsize +0, count +4, then { SEL name, char *types, IMP imp } (12 bytes each)
 *   ivar_list:   entsize +0, count +4, then { u32 *offset, name, type, alignment, size } (20 bytes)
 *   SEL:         the address of its name (a C string); one address per name (sel_intern)
 * The Apple classes (NSObject, NSString, UIView ...) are made the same way, with methods whose
 * IMP is a "native" address (mem.c) that runs C code here.
 */
#pragma once
#include "host.h"

typedef void (*NativeFn)(Cpu *c);
typedef struct { const char *cls; char kind; const char *sel; NativeFn fn; } NativeMethod;   /* kind '-' or '+' */
typedef struct { const char *name, *super; u32 size; } NativeClass;

extern Cpu *cpu;                               /* the one CPU (the program runs single-threaded here) */

u32 sel_intern(const char *name);              /* SEL for a name */
const char *sel_name(u32 sel);
u32 class_named(const char *name);             /* class_t address, or 0 */
const char *class_name(u32 cls);
u32 obj_class(u32 obj);
int is_kind_of(u32 obj, u32 cls);
u32 class_super(u32 cls);
u32 class_instance_size(u32 cls);
u32 lookup_imp(u32 cls, u32 sel);
u32 native_addr(const char *cls, const char *sel);           /* objc.c */
u32 objc_swap_imp(const char *cls, const char *sel, u32 imp); /* returns the old IMP */              /* 0 if none */

/* calling the program (or ourselves) from C: send a message with up to 6 32-bit arguments */
u32 msg(u32 obj, const char *sel, ...);        /* arguments: u32 ... terminated by nothing: count by selector colons */
u32 msgv(u32 obj, u32 sel, int n, const u32 *args);
u32 guest_call(u32 fn, int n, const u32 *args); /* call a guest function (C calling convention) */
u64 guest_call64(u32 fn, int n, const u32 *args);

/* objects of our classes keep their C-side data here (by object address) */
void *native_data(u32 obj);
void set_native_data(u32 obj, void *p);

u32 obj_alloc(u32 cls);                        /* +alloc */
u32 obj_retain(u32 obj);
void obj_release(u32 obj);
u32 obj_autorelease(u32 obj);
u32 retain_count(u32 obj);

u32 ivar_offset(u32 cls, const char *name);    /* instance variable by name (for nib outlets), or ~0 */

void objc_init(void);                          /* after the program is loaded */
void objc_register_natives(const NativeClass *classes, int nc, const NativeMethod *methods, int nm);

/* returning from a native method */
static inline void ret(Cpu *c, u32 v) { c->r[0] = v; }
static inline void ret64(Cpu *c, u64 v) { c->r[0] = (u32)v; c->r[1] = (u32)(v >> 32); }
static inline void retf(Cpu *c, float f) { union { float f; u32 u; } x; x.f = f; c->r[0] = x.u; }   /* softfp: floats in core registers */
static inline float argf(Cpu *c, int n) { union { float f; u32 u; } x; x.u = arg(c, n); return x.f; }
static inline u32 fbits(float f) { union { float f; u32 u; } x; x.f = f; return x.u; }
#define SELF (c->r[0])
#define ARG(n) arg(c, (n) + 2)                 /* method argument n (after self and _cmd) */
#define ARGF(n) argf(c, (n) + 2)
