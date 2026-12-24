// A video's poster through Media Foundation, and a PDF's pages through Windows.Data.Pdf. All of it runs on the pool, and reads
// what somebody sent: a file it can't make sense of gives no picture.
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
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

const double AT = 0.1;                      // Mattermost's POSTER_SEEK_SECONDS
const ULONGLONG TIMEOUT_MS = 20000;         // past it the video counts as failed
const uint64_t READ_MAX = 64u << 20;        // the most of one video read for its poster
const uint64_t PIXELS_MAX = 4096 * 4096;
const double DARK = 40, FLAT = 12;          // a fade or a black screen; one flat colour

// A server's file as a stream: read with Range requests, all within one deadline and READ_MAX bytes.
struct Remote final : IStream {
    LONG refs = 1;
    SRWLOCK mu = SRWLOCK_INIT;
    int64_t id; const wchar_t *url, *headers;
    ULONGLONG deadline;
    uint64_t pos = 0, size = 0, spent = 0;
    uint8_t *part = NULL; uint64_t part_at = 0; size_t part_len = 0;

    // The part of the file with byte `at`: small after a jump, larger while it is read through.
    bool fetch(uint64_t at) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline || spent >= READ_MAX) return false;
        uint64_t n = part && at == part_at + part_len ? (uint64_t)part_len * 2 : 256u << 10, total = 0;
        if (n > 4u << 20) n = 4u << 20;
        uint8_t *p = NULL; size_t len = 0;
        if (eb_part(id, url, headers, at, n, (int32_t)(deadline - now), &p, &len, &total) != 206 || !len) { free(p); return false; }
        free(part); part = p; part_at = at; part_len = len; spent += len;
        if (total) size = total;
        return true;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        *out = iid == __uuidof(IStream) || iid == __uuidof(ISequentialStream) || iid == __uuidof(IUnknown) ? this : NULL;
        if (*out) AddRef();
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { LONG n = InterlockedDecrement(&refs); if (!n) { free(part); delete this; } return n; }
    HRESULT STDMETHODCALLTYPE Read(void *out, ULONG n, ULONG *got) override {
        AcquireSRWLockExclusive(&mu);
        ULONG k = 0; bool ok = true;
        while (k < n && pos < size) {
            if (!part || pos < part_at || pos >= part_at + part_len) { ok = fetch(pos); if (!ok) break; }
            size_t at = (size_t)(pos - part_at), m = part_len - at;
            if (m > n - k) m = n - k;
            memcpy((uint8_t *)out + k, part + at, m); k += (ULONG)m; pos += m;
        }
        ReleaseSRWLockExclusive(&mu);
        if (got) *got = k;
        return !ok ? E_FAIL : k == n ? S_OK : S_FALSE;
    }
    HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER d, DWORD from, ULARGE_INTEGER *now) override {
        AcquireSRWLockExclusive(&mu);
        int64_t base = from == STREAM_SEEK_SET ? 0 : from == STREAM_SEEK_CUR ? (int64_t)pos : (int64_t)size;
        bool ok = d.QuadPart >= -base && d.QuadPart <= INT64_MAX - base;
        if (ok) pos = (uint64_t)(base + d.QuadPart);
        if (now) now->QuadPart = pos;
        ReleaseSRWLockExclusive(&mu);
        return ok ? S_OK : STG_E_INVALIDFUNCTION;
    }
    HRESULT STDMETHODCALLTYPE Stat(STATSTG *s, DWORD) override { memset(s, 0, sizeof *s); s->type = STGTY_STREAM; s->cbSize.QuadPart = size; s->grfMode = STGM_READ; return S_OK; }
    HRESULT STDMETHODCALLTYPE Write(const void *, ULONG, ULONG *) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
    HRESULT STDMETHODCALLTYPE CopyTo(IStream *, ULARGE_INTEGER, ULARGE_INTEGER *, ULARGE_INTEGER *) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Revert() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Clone(IStream **) override { return E_NOTIMPL; }
};

// Media Foundation is missing from Windows N: asked for by name, so that the app starts there.
struct Mf {
    decltype(&MFStartup) startup;
    decltype(&MFCreateAttributes) attributes;
    decltype(&MFCreateMediaType) media_type;
    decltype(&MFCreateMFByteStreamOnStream) stream;
    decltype(&MFCreateSourceReaderFromByteStream) reader;
    bool ok;
} g_mf;
INIT_ONCE g_mf_once = INIT_ONCE_STATIC_INIT;
BOOL CALLBACK mf_init(PINIT_ONCE, PVOID, PVOID *) {
    HMODULE a = LoadLibraryExW(L"mfplat.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32), b = LoadLibraryExW(L"mfreadwrite.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!a || !b) return TRUE;
    g_mf.startup = (decltype(g_mf.startup))GetProcAddress(a, "MFStartup");
    g_mf.attributes = (decltype(g_mf.attributes))GetProcAddress(a, "MFCreateAttributes");
    g_mf.media_type = (decltype(g_mf.media_type))GetProcAddress(a, "MFCreateMediaType");
    g_mf.stream = (decltype(g_mf.stream))GetProcAddress(a, "MFCreateMFByteStreamOnStream");
    g_mf.reader = (decltype(g_mf.reader))GetProcAddress(b, "MFCreateSourceReaderFromByteStream");
    g_mf.ok = g_mf.startup && g_mf.attributes && g_mf.media_type && g_mf.stream && g_mf.reader && SUCCEEDED(g_mf.startup(MF_VERSION, MFSTARTUP_LITE));
    return TRUE;
}

struct Shot { uint8_t *bgr = NULL; UINT w = 0, h = 0; double mean = 0, spread = -1; bool good() { return mean >= DARK && spread >= FLAT; } };

// The key frame shown at `at` seconds. False when there is none or it is one already tried.
bool shot_at(IMFSourceReader *r, double at, ULONGLONG deadline, LONGLONG *tried, int n, Shot &s) {
    PROPVARIANT v; PropVariantInit(&v); v.vt = VT_I8; v.hVal.QuadPart = (LONGLONG)(at * 1e7);
    if (FAILED(r->SetCurrentPosition(GUID_NULL, v))) return false;
    Com<IMFSample> sample;
    LONGLONG when = 0;
    while (!sample.p) {
        DWORD flags = 0;
        if (GetTickCount64() >= deadline || FAILED(r->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, &flags, &when, sample.out()))
            || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) return false;
    }
    for (int i = 0; i < n; i++) if (tried[i] == when) return false;
    tried[n] = when;
    // The size may differ from the one the file names: asked for after the frame.
    Com<IMFMediaType> t; Com<IMFMediaBuffer> buf;
    UINT32 w = 0, h = 0, step = 0;
    if (FAILED(r->GetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, t.out())) || FAILED(MFGetAttributeSize(t.p, MF_MT_FRAME_SIZE, &w, &h))) return false;
    if (!w || !h || w > 16384 || h > 16384 || (uint64_t)w * h > PIXELS_MAX || FAILED(sample->ConvertToContiguousBuffer(buf.out()))) return false;
    LONG stride = SUCCEEDED(t->GetUINT32(MF_MT_DEFAULT_STRIDE, &step)) ? (LONG)step : (LONG)w * 4;
    // The part of the frame meant to be seen: a coder's frame is whole blocks.
    UINT x = 0, y = 0, vw = w, vh = h;
    MFVideoArea area;
    if (SUCCEEDED(t->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8 *)&area, sizeof area, NULL)) && area.Area.cx > 0 && area.Area.cy > 0 && area.OffsetX.value >= 0 && area.OffsetY.value >= 0
        && (UINT)area.OffsetX.value + (UINT)area.Area.cx <= w && (UINT)area.OffsetY.value + (UINT)area.Area.cy <= h) { x = area.OffsetX.value; y = area.OffsetY.value; vw = area.Area.cx; vh = area.Area.cy; }
    BYTE *p = NULL; DWORD len = 0;
    if (FAILED(buf->Lock(&p, NULL, &len))) return false;
    size_t row = (size_t)(stride < 0 ? -stride : stride);
    bool ok = row >= (size_t)w * 4 && len >= row * h && (s.bgr = (uint8_t *)malloc((size_t)vw * vh * 4));
    if (ok) {
        for (UINT i = 0; i < vh; i++) memcpy(s.bgr + (size_t)i * vw * 4, p + row * (stride < 0 ? h - 1 - (y + i) : y + i) + (size_t)x * 4, (size_t)vw * 4);
        s.w = vw; s.h = vh;
        double sum = 0, squares = 0, k = 0;
        for (size_t i = 0; i < (size_t)vw * vh; i += 7) { const uint8_t *c = s.bgr + i * 4; double l = 0.114 * c[0] + 0.587 * c[1] + 0.299 * c[2]; sum += l; squares += l * l; k++; }
        s.mean = sum / k; double d = squares / k - s.mean * s.mean; s.spread = d > 0 ? sqrt(d) : 0;
    }
    buf->Unlock();
    return ok;
}

// The poster's picture: the frame at 0.1 s, or, when that is dark or flat (a fade-in), the first further on that looks like something.
bool pick(Remote *f, ULONGLONG deadline, Shot &best, double *secs) {
    Com<IMFByteStream> bytes; Com<IMFAttributes> a; Com<IMFSourceReader> r; Com<IMFMediaType> want;
    if (!f->fetch(0) || !f->size) return false;
    if (FAILED(g_mf.stream(f, bytes.out())) || FAILED(g_mf.attributes(a.out(), 1)) || FAILED(a->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE))
        || FAILED(g_mf.reader(bytes, a, r.out())) || FAILED(r->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE))
        || FAILED(r->SetStreamSelection((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE)) || FAILED(g_mf.media_type(want.out()))
        || FAILED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) || FAILED(want->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32))
        || FAILED(r->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, want))) return false;
    PROPVARIANT v; PropVariantInit(&v);
    if (SUCCEEDED(r->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v)) && v.vt == VT_UI8) *secs = (double)v.uhVal.QuadPart / 1e7;
    PropVariantClear(&v);
    LONGLONG tried[4]; int n = 0;
    if (!shot_at(r, AT, deadline, tried, n++, best)) return false;
    bool known = *secs > 0;
    double tries[] = { known ? *secs * 0.1 : 1, known ? *secs * 0.25 : 3, known ? *secs * 0.5 : 0 };
    for (double at : tries) {
        if (best.good()) break;
        if (known ? at <= AT + 0.4 : at <= 0) continue;
        Shot s;
        // Out of time or of the file: the best so far will do.
        if (!shot_at(r, at, deadline, tried, n, s)) continue;
        n++;
        if (s.good() || s.spread > best.spread) { free(best.bgr); best = s; } else free(s.bgr);
    }
    return true;
}

// The frame cut to fill w×h, as a JPEG with the video's length in a comment before everything else.
uint8_t *encode(const Shot &s, double secs, uint32_t w, uint32_t h, size_t *len) {
    Com<IWICImagingFactory> f; Com<IWICBitmap> bmp; Com<IWICBitmapScaler> sc; Com<IWICBitmapClipper> cut; Com<IWICFormatConverter> cv;
    Com<IStream> st; Com<IWICBitmapEncoder> enc; Com<IWICBitmapFrameEncode> fr; Com<IPropertyBag2> bag;
    double k = fmax((double)w / s.w, (double)h / s.h);
    UINT sw = (UINT)fmax(w, s.w * k + 0.5), sh = (UINT)fmax(h, s.h * k + 0.5);
    WICRect box = { (INT)(sw - w) / 2, (INT)(sh - h) / 2, (INT)w, (INT)h };
    WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
    if (!wic_factory(f) || FAILED(f->CreateBitmapFromMemory(s.w, s.h, GUID_WICPixelFormat32bppBGR, s.w * 4, s.w * s.h * 4, s.bgr, bmp.out()))
        || FAILED(f->CreateBitmapScaler(sc.out())) || FAILED(sc->Initialize(bmp, sw, sh, WICBitmapInterpolationModeHighQualityCubic))
        || FAILED(f->CreateBitmapClipper(cut.out())) || FAILED(cut->Initialize(sc, &box))
        || FAILED(f->CreateFormatConverter(cv.out())) || FAILED(cv->Initialize(cut, fmt, WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom))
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

struct Poster { int64_t id; wchar_t *url, *headers, *cache; uint32_t w, h; };
void poster_job(void *a) {
    Poster *p = (Poster *)a;
    InitOnceExecuteOnce(&g_mf_once, mf_init, NULL, NULL);
    uint8_t *jpeg = NULL; size_t len = 0;
    if (g_mf.ok && p->url && p->headers) {
        Remote *f = new Remote; Shot s; double secs = 0;
        f->id = p->id; f->url = p->url; f->headers = p->headers; f->deadline = GetTickCount64() + TIMEOUT_MS;
        if (pick(f, f->deadline, s, &secs)) jpeg = encode(s, secs, p->w, p->h, &len);
        free(s.bgr);
        // Media Foundation's own threads may still hold the stream, whose address goes now: nothing more is read.
        AcquireSRWLockExclusive(&f->mu); f->deadline = 0; ReleaseSRWLockExclusive(&f->mu);
        f->Release();
    }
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
