// SVG pictures through Direct2D's own SVG support, in software, over a WIC bitmap.
#include <windows.h>
#include <d2d1_3.h>
#include <dwrite.h>
#include <wincodec.h>
#include <shlwapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <string>

static ID2D1Factory *factory;
static IWICImagingFactory *wic;
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK start(PINIT_ONCE, PVOID, PVOID *) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory), NULL, (void **)&factory);
    CoCreateInstance(CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    return TRUE;
}
template <class T> struct Com {
    T *p = NULL;
    ~Com() { if (p) p->Release(); }
    T *operator->() { return p; }
};

// Direct2D knows no `rgba(…)`: `fill="rgba(1, 2, 3, 0.4)"` becomes `fill="rgb(1, 2, 3)" fill-opacity="0.4"`.
static std::string plain_colors(const char *p, size_t n) {
    std::string s(p, n);
    // Pictures inside a drawing are never read, embedded ones either: a small file could unpack into gigabytes.
    for (size_t at = 0; (at = s.find("image", at)) != std::string::npos; at++) if (at && strchr("<:/", s[at - 1])) s[at] = 'I';
    for (size_t at = 0; (at = s.find("=\"rgba(", at)) != std::string::npos;) {
        size_t from = at, name = at, end = s.find(')', at), comma = s.rfind(',', end);
        while (name && (isalpha((unsigned char)s[name - 1]) || s[name - 1] == '-')) name--;
        at += 7;
        if (end == std::string::npos || comma == std::string::npos || comma < at || s.compare(end, 2, ")\"")) continue;
        std::string prop = s.substr(name, from - name), a = s.substr(comma + 1, end - comma - 1);
        prop = prop == "stop-color" ? "stop" : prop;
        s = s.substr(0, from) + "=\"rgb(" + s.substr(from + 7, comma - from - 7) + ")\" " + prop + "-opacity=\"" + a + s.substr(end + 1);
    }
    return s;
}

// The bitmap's pixels as straight RGBA.
static bool take(IWICBitmap *bmp, uint32_t w, uint32_t h, uint8_t *out) {
    if (FAILED(bmp->CopyPixels(NULL, w * 4, w * h * 4, out))) return false;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        uint8_t *p = out + i * 4, b = p[0], a = p[3];
        if (!a) { p[0] = p[1] = p[2] = 0; continue; }
        p[0] = (uint8_t)((p[2] * 255 + a / 2) / a);
        p[1] = (uint8_t)((p[1] * 255 + a / 2) / a);
        p[2] = (uint8_t)((b * 255 + a / 2) / a);
    }
    return true;
}

// An emoji as Segoe UI Emoji colours it, from the left edge of w×h with its baseline at `base`; `ink` (0xRRGGBB) for what has no colours, as a flag's letters.
extern "C" int32_t eb_emoji_draw(const uint8_t *s, size_t n, float em, uint32_t w, uint32_t h, float base, uint32_t ink, uint8_t *out, size_t size) {
    InitOnceExecuteOnce(&once, start, NULL, NULL);
    wchar_t t[64]; int k = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)(n < 192 ? n : 192), t, 64);
    if (!factory || !wic || k <= 0 || !w || !h || w > 1024 || h > 1024 || size < (size_t)w * h * 4) return 0;
    static IDWriteFactory *dw;
    if (!dw && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&dw))) return 0;
    Com<IWICBitmap> bmp; Com<ID2D1RenderTarget> rt; Com<IDWriteTextFormat> f; Com<IDWriteTextLayout> l; Com<ID2D1SolidColorBrush> br; DWRITE_LINE_METRICS m; DWRITE_TEXT_METRICS tm; UINT32 lines = 0;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp.p)) || FAILED(factory->CreateWicBitmapRenderTarget(bmp.p, props, &rt.p)) ||
        FAILED(dw->CreateTextFormat(L"Segoe UI Emoji", NULL, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, em, L"", &f.p)) ||
        FAILED(dw->CreateTextLayout(t, k, f.p, 4096, 4096, &l.p)) || FAILED(l->GetLineMetrics(&m, 1, &lines)) || FAILED(l->GetMetrics(&tm)) || FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(ink), &br.p))) return 0;
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    // The text had a narrower place for it: a font without this emoji measured it.
    if (tm.width > w) rt->SetTransform(D2D1::Matrix3x2F::Scale(w / tm.width, w / tm.width, D2D1::Point2F(0, base)));
    rt->DrawTextLayout(D2D1::Point2F(0, base - m.baseline), l.p, br.p, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    return SUCCEEDED(rt->EndDraw()) && take(bmp.p, w, h, out);
}

// Draws the document fitted into w×h, straight RGBA. False when it isn't an SVG that can be drawn.
extern "C" bool eb_svg_draw(const uint8_t *svg, size_t n, uint32_t w, uint32_t h, uint8_t *out) {
    InitOnceExecuteOnce(&once, start, NULL, NULL);
    if (!factory || !wic || !w || !h || w > 8192 || h > 8192 || n > (2u << 20)) return false;
    Com<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp.p))) return false;
    Com<ID2D1RenderTarget> rt;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(factory->CreateWicBitmapRenderTarget(bmp.p, props, &rt.p))) return false;
    Com<ID2D1DeviceContext5> dc;
    if (FAILED(rt->QueryInterface(IID_PPV_ARGS(&dc.p)))) return false;
    Com<IStream> in;
    std::string text = plain_colors((const char *)svg, n);
    in.p = SHCreateMemStream((const BYTE *)text.data(), (UINT)text.size());
    if (!in.p) return false;
    Com<ID2D1SvgDocument> doc;
    if (FAILED(dc->CreateSvgDocument(in.p, D2D1::SizeF((float)w, (float)h), &doc.p))) return false;
    Com<ID2D1SvgElement> root;
    doc->GetRoot(&root.p);
    if (!root.p) return false;
    // The picture's own size becomes the drawing's box: with a viewBox it scales into the viewport.
    float vw = (float)w, vh = (float)h;
    D2D1_SVG_VIEWBOX vb;
    D2D1_SVG_LENGTH lw, lh;
    bool boxed = SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &vb, sizeof vb)) && vb.width > 0 && vb.height > 0;
    if (!boxed && SUCCEEDED(root->GetAttributeValue(L"width", &lw)) && SUCCEEDED(root->GetAttributeValue(L"height", &lh)) && lw.value > 0 && lh.value > 0) {
        vb.x = vb.y = 0; vb.width = lw.value; vb.height = lh.value;
        root->SetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &vb, sizeof vb);
    }
    root->RemoveAttribute(L"width");
    root->RemoveAttribute(L"height");
    doc->SetViewportSize(D2D1::SizeF(vw, vh));
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->DrawSvgDocument(doc.p);
    if (FAILED(dc->EndDraw())) return false;
    return take(bmp.p, w, h, out);
}

// The document's own size: its viewBox, else its width and height, else 300×150.
extern "C" bool eb_svg_size(const uint8_t *svg, size_t n, float *w, float *h) {
    InitOnceExecuteOnce(&once, start, NULL, NULL);
    *w = 300; *h = 150;
    if (!factory || !wic || n > (2u << 20)) return false;
    Com<IWICBitmap> bmp;
    if (FAILED(wic->CreateBitmap(1, 1, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp.p))) return false;
    Com<ID2D1RenderTarget> rt;
    if (FAILED(factory->CreateWicBitmapRenderTarget(bmp.p, D2D1::RenderTargetProperties(), &rt.p))) return false;
    Com<ID2D1DeviceContext5> dc;
    if (FAILED(rt->QueryInterface(IID_PPV_ARGS(&dc.p)))) return false;
    Com<IStream> in;
    in.p = SHCreateMemStream(svg, (UINT)n);
    Com<ID2D1SvgDocument> doc;
    if (!in.p || FAILED(dc->CreateSvgDocument(in.p, D2D1::SizeF(1, 1), &doc.p))) return false;
    Com<ID2D1SvgElement> root;
    doc->GetRoot(&root.p);
    if (!root.p) return false;
    D2D1_SVG_LENGTH lw, lh;
    D2D1_SVG_VIEWBOX vb;
    if (SUCCEEDED(root->GetAttributeValue(L"width", &lw)) && SUCCEEDED(root->GetAttributeValue(L"height", &lh)) &&
        lw.units == D2D1_SVG_LENGTH_UNITS_NUMBER && lh.units == D2D1_SVG_LENGTH_UNITS_NUMBER && lw.value > 0 && lh.value > 0) {
        *w = lw.value; *h = lh.value;
    } else if (SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX, &vb, sizeof vb)) && vb.width > 0 && vb.height > 0) {
        *w = vb.width; *h = vb.height;
    }
    return true;
}
