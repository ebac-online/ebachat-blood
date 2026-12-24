// PDF files, read and drawn on the pool. The system's part reads them (doc_*), one thing at a time: g_doc is held around every call.
#include "unix.h"

#define MAX_PAGES 2000
static pthread_mutex_t g_doc = PTHREAD_MUTEX_INITIALIZER;
typedef struct Pdf { int64_t id; int refs; char *path; void *doc; atomic_bool shut; struct Pdf *next; } Pdf;
static pthread_mutex_t g_pdf_mu = PTHREAD_MUTEX_INITIALIZER;
static Pdf *g_pdfs;
static Pdf *pdf_find(int64_t id) { // held until pdf_drop
    pthread_mutex_lock(&g_pdf_mu);
    Pdf *p = g_pdfs;
    while (p && p->id != id) p = p->next;
    if (p) p->refs++;
    pthread_mutex_unlock(&g_pdf_mu);
    return p;
}
static void pdf_drop(Pdf *p) {
    pthread_mutex_lock(&g_pdf_mu); bool last = !--p->refs; pthread_mutex_unlock(&g_pdf_mu);
    if (last) { if (p->doc) { pthread_mutex_lock(&g_doc); doc_close(p->doc); pthread_mutex_unlock(&g_doc); } free(p->path); free(p); }
}
static void pdf_open_job(void *a) {
    Pdf *p = a; int n = 0; float *sizes = NULL;
    pthread_mutex_lock(&g_doc);
    p->doc = doc_open(p->path, &n);
    if (n > MAX_PAGES) n = MAX_PAGES;
    if (p->doc && n > 0) sizes = malloc((size_t)n * 8);
    for (int i = 0; sizes && i < n && !p->shut; i++) {
        float *s = sizes + i * 2;
        // A page whose size makes no sense gets US Letter's.
        if (!doc_size(p->doc, i, s) || !(s[0] > 0 && s[1] > 0 && s[0] < 1e6f && s[1] < 1e6f)) { s[0] = 612; s[1] = 792; }
    }
    pthread_mutex_unlock(&g_doc);
    // A copy that won't open is downloaded again next time, not kept failing; one in use stays through the clean-ups.
    if (sizes) file_age(p->path, true); else if (doc_there()) unlink(p->path);
    eb_push(EB_PDF, p->id, 1, sizes ? n : 0, 0, (uint8_t *)sizes, sizes ? (size_t)n * 8 : 0);
    pdf_drop(p);
}
typedef struct { Pdf *pdf; uint32_t page, w, h; } Draw;
static void pdf_page_job(void *a) {
    Draw *d = a; Pdf *p = d->pdf; size_t size = (size_t)d->w * d->h * 4; uint8_t *px = NULL;
    pthread_mutex_lock(&g_doc);
    bool ok = !p->shut && p->doc && (px = malloc(size)) && doc_draw(p->doc, (int)d->page, (int)d->w, (int)d->h, px), shut = p->shut;
    pthread_mutex_unlock(&g_doc);
    if (!ok || shut) { free(px); px = NULL; }
    if (!shut) eb_push(EB_PDF, p->id, 2, d->page, ((int64_t)d->h << 32) | d->w, px, px ? size : 0);
    pdf_drop(p); free(d);
}
// Opens the PDF at path. EB_PDF comes back with 1, how many pages (0: it can't be read) and their sizes in points.
void eb_pdf_open(int64_t id, const uint8_t *path, size_t n) {
    Pdf *p = calloc(1, sizeof(Pdf));
    if (!p) return;
    p->id = id; p->path = dup8(path, n); p->refs = 2; // the list's and the job's
    pthread_mutex_lock(&g_pdf_mu); p->next = g_pdfs; g_pdfs = p; pthread_mutex_unlock(&g_pdf_mu);
    if (!p->path || !eb_run(0, pdf_open_job, p)) { pdf_drop(p); eb_push(EB_PDF, id, 1, 0, 0, NULL, 0); }
}
// Draws a page w×h: EB_PDF with 2, the page, w | h << 32 and its RGBA, nothing when it can't be drawn.
void eb_pdf_page(int64_t id, uint32_t page, uint32_t w, uint32_t h) {
    Pdf *p = pdf_find(id); Draw *d = p && w && h && w <= 32767 && h <= 32767 && (uint64_t)w * h <= 1u << 26 ? malloc(sizeof(Draw)) : NULL;
    if (d) { *d = (Draw){ p, page, w, h }; if (eb_run(0, pdf_page_job, d)) return; free(d); }
    if (p) pdf_drop(p);
}
void eb_pdf_close(int64_t id) {
    pthread_mutex_lock(&g_pdf_mu);
    Pdf *p = NULL;
    for (Pdf **q = &g_pdfs; *q; q = &(*q)->next) if ((*q)->id == id) { p = *q; *q = p->next; p->shut = true; break; }
    pthread_mutex_unlock(&g_pdf_mu);
    if (p) pdf_drop(p);
}
