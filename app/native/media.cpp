// A video's poster through film.h, and a PDF's pages through Windows.Data.Pdf. All of it runs on the pool, and reads
// what somebody sent: a file it can't make sense of gives no picture.
#include <windows.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <shcore.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.storage.streams.h>
#include <windows.data.pdf.h>
#include <math.h>
#include <stdio.h>
#include "ebwin.h"
#include "film.h"

namespace {

template <class T> struct Com {
    T *p = NULL;
    Com() {}
    Com(const Com &) = delete;
    ~Com() { if (p) p->Release(); }
    T *operator->() { return p; }
    operator T *() { return p; }
    T **out() { if (p) { p->Release(); p = NULL; } return &p; }
};

// Objects outlive the job that made them: the pool's apartment must stay.
INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
BOOL CALLBACK keep_mta(PINIT_ONCE, PVOID, PVOID *) { CO_MTA_USAGE_COOKIE c; CoIncrementMTAUsage(&c); return TRUE; }

bool wic_factory(Com<IWICImagingFactory> &f) { return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(f.out()))); }

// ---------------------------------------------------------------- a video's poster

const ULONGLONG TIMEOUT_MS = 20000;          // past it the video counts as failed
const uint64_t READ_MAX = 64u << 20;         // the most of one video read for its poster
const uint64_t PART_MIN = 256u << 10, PART_MAX = 4u << 20; // after a jump; while it is read through

struct Poster { int64_t id; wchar_t *url, *headers, *cache; uint32_t w, h; };
// A server's file, read with Range requests, all within one deadline and READ_MAX bytes.
struct Remote {
    const Poster *p; ULONGLONG deadline; uint64_t size, spent; uint8_t *part; uint64_t part_at; size_t part_len;
    bool fetch(uint64_t at) {
        ULONGLONG now = GetTickCount64(); uint64_t n = part && at == part_at + part_len ? (uint64_t)part_len * 2 : PART_MIN, total = 0; uint8_t *b = NULL; size_t len = 0;
        if (n > PART_MAX) n = PART_MAX;
        if (now >= deadline || spent >= READ_MAX) return false;
        if (eb_part(p->id, p->url, p->headers, at, n, (int32_t)(deadline - now), &b, &len, &total) != 206 || !len) { free(b); return false; }
        free(part); part = b; part_at = at; part_len = len; spent += len;
        if (total) size = total;
        return true;
    }
};
int remote_read(void *o, int64_t at, uint8_t *to, int n) {
    Remote *r = (Remote *)o; uint64_t from = (uint64_t)at;
    if (!(r->part && from >= r->part_at && from < r->part_at + r->part_len) && !r->fetch(from)) return -1;
    size_t left = (size_t)(r->part_at + r->part_len - from), k = (size_t)n < left ? (size_t)n : left;
    memcpy(to, r->part + (from - r->part_at), k);
    return (int)k;
}
// w×h pixels as a JPEG, with the video's length in a comment before everything else.
uint8_t *encode(uint8_t *bgr, double secs, uint32_t w, uint32_t h, size_t *len) {
    Com<IWICImagingFactory> f; Com<IWICBitmap> bmp; Com<IWICFormatConverter> cv; Com<IStream> st; Com<IWICBitmapEncoder> enc; Com<IWICBitmapFrameEncode> fr; Com<IPropertyBag2> bag;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (!wic_factory(f) || FAILED(f->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGR, w * 4, w * h * 4, bgr, bmp.out()))
        || FAILED(f->CreateFormatConverter(cv.out())) || FAILED(cv->Initialize(bmp, fmt, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))
        || !(st.p = SHCreateMemStream(NULL, 0)) || FAILED(f->CreateEncoder(GUID_ContainerFormatJpeg, NULL, enc.out())) || FAILED(enc->Initialize(st, WICBitmapEncoderNoCache))
        || FAILED(enc->CreateNewFrame(fr.out(), bag.out()))) return NULL;
    PROPBAG2 name = {}; name.pstrName = (LPOLESTR)L"ImageQuality";
    VARIANT q; VariantInit(&q); q.vt = VT_R4; q.fltVal = 0.8f;
    if (bag.p) bag->Write(1, &name, &q);
    STATSTG stat;
    if (FAILED(fr->Initialize(bag)) || FAILED(fr->SetSize(w, h)) || FAILED(fr->SetPixelFormat(&fmt)) || FAILED(fr->WriteSource(cv, NULL)) || FAILED(fr->Commit()) || FAILED(enc->Commit())
        || FAILED(st->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.QuadPart < 4 || stat.cbSize.QuadPart > 16u << 20) return NULL;
    char note[64] = "";
    size_t n = secs > 0 && secs < 1e9 ? (size_t)sprintf_s(note, "\xff\xfe..ebachat-duration=%.3f", secs) : 0, size = (size_t)stat.cbSize.QuadPart;
    if (n) { note[2] = 0; note[3] = (char)(n - 2); }
    uint8_t *out = (uint8_t *)malloc(size + n);
    ULONG got = 0;
    if (!out || FAILED(IStream_Reset(st)) || FAILED(st->Read(out + n, (ULONG)size, &got)) || got != size) { free(out); return NULL; }
    memmove(out, out + n, 2); memcpy(out + 2, note, n);
    *len = size + n;
    return out;
}

void poster_job(void *a) {
    Poster *p = (Poster *)a; uint8_t *jpeg = NULL; size_t len = 0;
    Remote r = {}; r.p = p; r.deadline = GetTickCount64() + TIMEOUT_MS;
    if (p->url && p->headers && r.fetch(0)) { // which says how long the file is, too
        FilmFile f = { &r, (int64_t)r.size, remote_read }; double secs = 0;
        uint8_t *px = film_poster(&f, (int)p->w, (int)p->h, 1, &secs);
        if (px) jpeg = encode(px, secs, p->w, p->h, &len);
        film_free(px);
    }
    free(r.part);
    eb_pic_made(p->id, p->cache ? p->cache : L"", jpeg, len);
    free(p->url); free(p->headers); free(p->cache); free(p);
}

// ---------------------------------------------------------------- PDF

using namespace ABI::Windows::Data::Pdf;
using namespace ABI::Windows::Foundation;
using namespace ABI::Windows::Storage::Streams;

const uint32_t MAX_PAGES = 2000;

struct Pdf { int64_t id; LONG refs; wchar_t *path; IPdfDocument *doc; SRWLOCK mu; bool shut; Pdf *next; };
SRWLOCK g_pdf_mu = SRWLOCK_INIT;
Pdf *g_pdfs;
Pdf *pdf_find(int64_t id) { // held until pdf_drop
    AcquireSRWLockExclusive(&g_pdf_mu);
    Pdf *p = g_pdfs;
    while (p && p->id != id) p = p->next;
    if (p) p->refs++;
    ReleaseSRWLockExclusive(&g_pdf_mu);
    return p;
}
void pdf_drop(Pdf *p) {
    AcquireSRWLockExclusive(&g_pdf_mu);
    bool last = !--p->refs;
    ReleaseSRWLockExclusive(&g_pdf_mu);
    if (last) { if (p->doc) p->doc->Release(); free(p->path); free(p); }
}

// ponytail: looks every other millisecond whether Windows is done; a completion handler if that ever shows.
template <class Op> bool wait(Op *op) {
    Com<IAsyncInfo> i;
    if (FAILED(op->QueryInterface(IID_PPV_ARGS(i.out())))) return false;
    AsyncStatus s = AsyncStatus::Started;
    while (SUCCEEDED(i->get_Status(&s)) && s == AsyncStatus::Started) Sleep(2);
    return s == AsyncStatus::Completed;
}
template <class T> bool factory(const wchar_t *name, T **out) {
    HSTRING_HEADER h; HSTRING s;
    return SUCCEEDED(WindowsCreateStringReference(name, (UINT32)wcslen(name), &h, &s)) && SUCCEEDED(RoGetActivationFactory(s, __uuidof(T), (void **)out));
}

void pdf_open_job(void *a) {
    Pdf *p = (Pdf *)a;
    UINT32 n = 0; float *sizes = NULL;
    {
        Com<IRandomAccessStream> file; Com<IPdfDocumentStatics> make; Com<__FIAsyncOperation_1_Windows__CData__CPdf__CPdfDocument> op;
        if (SUCCEEDED(CreateRandomAccessStreamOnFile(p->path, ABI::Windows::Storage::FileAccessMode_Read, IID_PPV_ARGS(file.out()))) && factory(RuntimeClass_Windows_Data_Pdf_PdfDocument, make.out())
            && SUCCEEDED(make->LoadFromStreamAsync(file, op.out())) && wait(op.p) && SUCCEEDED(op->GetResults(&p->doc)) && p->doc) p->doc->get_PageCount(&n);
    }
    if (n > MAX_PAGES) n = MAX_PAGES;
    if (n) sizes = (float *)malloc(n * 8);
    for (UINT32 i = 0; sizes && i < n && !p->shut; i++) {
        Com<IPdfPage> page; Size s = { 0, 0 };
        if (SUCCEEDED(p->doc->GetPage(i, page.out()))) page->get_Size(&s);
        // Windows counts 96 to the inch, a PDF 72. A page whose size makes no sense gets US Letter's.
        bool sane = s.Width > 0 && s.Height > 0 && s.Width < 1e6f && s.Height < 1e6f;
        sizes[i * 2] = sane ? s.Width * 0.75f : 612; sizes[i * 2 + 1] = sane ? s.Height * 0.75f : 792;
    }
    // A copy that won't open is downloaded again next time, not kept failing; one in use stays through the clean-ups.
    if (!sizes) DeleteFileW(p->path); else eb_file_age(p->path, true);
    eb_push(EB_PDF, p->id, 1, n, 0, (uint8_t *)sizes, sizes ? n * 8 : 0);
    pdf_drop(p);
}

struct Draw { Pdf *pdf; uint32_t page, w, h; };
void pdf_page_job(void *a) {
    Draw *d = (Draw *)a; Pdf *p = d->pdf;
    uint8_t *px = NULL;
    AcquireSRWLockExclusive(&p->mu); // one page of a document at a time
    if (!p->shut && p->doc) {
        Com<IPdfPage> page; Com<IPdfPageRenderOptions> o; Com<IInspectable> any; Com<IRandomAccessStream> mem; Com<IAsyncAction> act; Com<IStream> st;
        Com<IWICImagingFactory> f; Com<IWICBitmapDecoder> dec; Com<IWICBitmapFrameDecode> fr; Com<IWICBitmapScaler> sc; Com<IWICFormatConverter> cv;
        HSTRING_HEADER h1, h2; HSTRING opt, ras;
        const wchar_t *n1 = RuntimeClass_Windows_Data_Pdf_PdfPageRenderOptions, *n2 = RuntimeClass_Windows_Storage_Streams_InMemoryRandomAccessStream;
        size_t size = (size_t)d->w * d->h * 4;
        if (SUCCEEDED(WindowsCreateStringReference(n1, (UINT32)wcslen(n1), &h1, &opt)) && SUCCEEDED(RoActivateInstance(opt, any.out())) && SUCCEEDED(any->QueryInterface(IID_PPV_ARGS(o.out())))
            && SUCCEEDED(WindowsCreateStringReference(n2, (UINT32)wcslen(n2), &h2, &ras)) && SUCCEEDED(RoActivateInstance(ras, any.out())) && SUCCEEDED(any->QueryInterface(IID_PPV_ARGS(mem.out())))
            && SUCCEEDED(p->doc->GetPage(d->page, page.out())) && SUCCEEDED(o->put_DestinationWidth(d->w)) && SUCCEEDED(o->put_DestinationHeight(d->h))
            && SUCCEEDED(o->put_BitmapEncoderId(CLSID_WICBmpEncoder)) && SUCCEEDED(page->RenderWithOptionsToStreamAsync(mem, o, act.out())) && wait(act.p)
            && SUCCEEDED(CreateStreamOverRandomAccessStream(mem, IID_PPV_ARGS(st.out()))) && wic_factory(f)
            && SUCCEEDED(f->CreateDecoderFromStream(st, NULL, WICDecodeMetadataCacheOnDemand, dec.out())) && SUCCEEDED(dec->GetFrame(0, fr.out()))
            // Whatever the screen's density made of it, the size asked for.
            && SUCCEEDED(f->CreateBitmapScaler(sc.out())) && SUCCEEDED(sc->Initialize(fr, d->w, d->h, WICBitmapInterpolationModeFant))
            && SUCCEEDED(f->CreateFormatConverter(cv.out())) && SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))
            && (px = (uint8_t *)malloc(size))) {
            if (FAILED(cv->CopyPixels(NULL, d->w * 4, (UINT)size, px))) { free(px); px = NULL; }
            for (size_t i = 3; px && i < size; i += 4) px[i] = 255; // the page's own white, whatever the BMP says of its alpha
        }
    }
    bool shut = p->shut;
    ReleaseSRWLockExclusive(&p->mu);
    if (shut) free(px);
    else eb_push(EB_PDF, p->id, 2, d->page, ((int64_t)d->h << 32) | d->w, px, px ? (size_t)d->w * d->h * 4 : 0);
    pdf_drop(p); free(d);
}

} // namespace

// A frame of the video at url, cut to w×h and kept at cache; comes back as a picture (EB_PIC), its length before it (EB_FRAME).
extern "C" void eb_poster(int64_t id, const uint8_t *u, size_t un, const uint8_t *hd, size_t hn, const uint8_t *cache, size_t cn, uint32_t w, uint32_t h) {
    Poster *p = (Poster *)calloc(1, sizeof(Poster));
    if (!p) return;
    InitOnceExecuteOnce(&g_once, keep_mta, NULL, NULL);
    p->id = id; p->url = eb_wide(u, un); p->headers = eb_wide(hd, hn); p->cache = eb_wide(cache, cn); p->w = w ? w : 1; p->h = h ? h : 1;
    if (!eb_run(1, poster_job, p)) { free(p->url); free(p->headers); free(p->cache); free(p); eb_push(EB_PIC_FAILED, id, 0, 0, 0, NULL, 0); }
}

// Opens the PDF at path. EB_PDF comes back with 1, how many pages (0: it can't be read) and their sizes in points.
extern "C" void eb_pdf_open(int64_t id, const uint8_t *path, size_t n) {
    Pdf *p = (Pdf *)calloc(1, sizeof(Pdf));
    if (!p) return;
    InitOnceExecuteOnce(&g_once, keep_mta, NULL, NULL);
    p->id = id; p->path = eb_wide(path, n); p->refs = 2; // the list's and the job's
    AcquireSRWLockExclusive(&g_pdf_mu); p->next = g_pdfs; g_pdfs = p; ReleaseSRWLockExclusive(&g_pdf_mu);
    if (!p->path || !eb_run(0, pdf_open_job, p)) { pdf_drop(p); eb_push(EB_PDF, id, 1, 0, 0, NULL, 0); }
}
// Draws a page w×h: EB_PDF with 2, the page, w | h << 32 and its RGBA, nothing when it can't be drawn.
extern "C" void eb_pdf_page(int64_t id, uint32_t page, uint32_t w, uint32_t h) {
    Pdf *p = pdf_find(id); Draw *d = p && w && h && (uint64_t)w * h <= 1u << 26 ? (Draw *)malloc(sizeof(Draw)) : NULL;
    if (d) { *d = { p, page, w, h }; if (eb_run(0, pdf_page_job, d)) return; free(d); }
    if (p) pdf_drop(p);
}
extern "C" void eb_pdf_close(int64_t id) {
    AcquireSRWLockExclusive(&g_pdf_mu);
    Pdf *p = NULL;
    for (Pdf **q = &g_pdfs; *q; q = &(*q)->next) if ((*q)->id == id) { p = *q; *q = p->next; p->shut = true; break; }
    ReleaseSRWLockExclusive(&g_pdf_mu);
    if (p) pdf_drop(p);
}
