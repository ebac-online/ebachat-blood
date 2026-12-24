// For ../unix/copies.c: the system's own is there from Android 13 on.
#pragma once
#include <dlfcn.h>
#include <stdio.h>
#include <unwind.h>
struct Trace { void **to; int n, max; };
static _Unwind_Reason_Code trace_step(struct _Unwind_Context *c, void *a) { struct Trace *t = a; if (t->n == t->max) return _URC_END_OF_STACK; t->to[t->n++] = (void *)_Unwind_GetIP(c); return _URC_NO_REASON; }
static inline int backtrace(void **to, int max) { struct Trace t = { to, 0, max }; _Unwind_Backtrace(trace_step, &t); return t.n; }
static inline void backtrace_symbols_fd(void *const *p, int n, int fd) {
    for (int i = 0; i < n; i++) { Dl_info d = { 0 }; dladdr(p[i], &d); dprintf(fd, "%s(%s+0x%zx) [%p]\n", d.dli_fname ? d.dli_fname : "?", d.dli_sname ? d.dli_sname : "", d.dli_fbase ? (size_t)((char *)p[i] - (char *)d.dli_fbase) : 0, p[i]); }
}
