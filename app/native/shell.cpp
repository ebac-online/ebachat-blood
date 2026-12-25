// The app among the system's things: who it is, one copy at a time, the icon by the clock, the badge on
// the taskbar, toasts, starting with Windows, windows of their own processes, what a crash leaves behind.
#include <windows.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shellscalingapi.h>
#include <propkey.h>
#include <propvarutil.h>
#include <roapi.h>
#include <wrl.h>
#include <wrl/wrappers/corewrappers.h>
#include <dwrite.h>
#include <windows.ui.notifications.h>
#include <windows.data.xml.dom.h>
#include <fcntl.h>
#include <io.h>
#include <math.h>
#include <stdio.h>
#include <string>
#include <vector>
extern "C" {
#include "ebwin.h"
}

using namespace Microsoft::WRL;
using Wrappers::HStringReference;
namespace N = ABI::Windows::UI::Notifications;
namespace X = ABI::Windows::Data::Xml::Dom;
namespace F = ABI::Windows::Foundation;
typedef std::wstring W;
extern "C" HWND eb_main_hwnd(void);

#define NAME L"EBAChat"           // what people read
#define LINK_NAME L"EBAChat Blood" // the shortcut and the Run value: the Rust client on the same computer owns "EBAChat"
#define MARK L"EBAChatWindow"     // a property of the app's own windows
static const wchar_t RUN_KEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

static W wide(const uint8_t *s, size_t n) { wchar_t *w = n ? eb_wide(s, n) : NULL; W r = w ? w : L""; free(w); return r; }
static W env(const wchar_t *k) { wchar_t b[2048]; DWORD n = GetEnvironmentVariableW(k, b, 2048); return n && n < 2048 ? W(b, n) : W(); }
static uint64_t fnv(const void *p, size_t n) { uint64_t h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; i++) h = (h ^ ((const uint8_t *)p)[i]) * 0x100000001b3ull; return h; }
static W hex(const W &s) { wchar_t b[24]; swprintf_s(b, 24, L"%016llx", fnv(s.data(), s.size() * 2)); return b; }
static W exe_path() { wchar_t b[MAX_PATH * 2]; DWORD n = GetModuleFileNameW(NULL, b, MAX_PATH * 2); return W(b, n < MAX_PATH * 2 ? n : 0); }
static W exe_dir() { W e = exe_path(); size_t i = e.rfind(L'\\'); return i == W::npos ? L"." : e.substr(0, i); }

// ---------------------------------------------------------------- who this program is

static W g_id = L"EbacMessenger.Desktop.Blood";
static bool g_main_copy = true; // of the user, not one on a session file of its own (EBACHAT_SESSION)
static bool g_speaks = true;    // has an icon by the clock, toasts and sounds; a hidden test run (EB_HIDDEN) asks for them with EBACHAT_SHELL=1
static bool g_popout;
static HANDLE g_only;

static W shell_class() { return g_id + L".Tray"; }

// The copy already running comes to the front.
static bool wake_running() {
    HWND h = FindWindowW(shell_class().c_str(), NULL); DWORD pid = 0;
    if (!h) return false;
    GetWindowThreadProcessId(h, &pid);
    if (pid) AllowSetForegroundWindow(pid);
    return PostMessageW(h, WM_APP + 2, 0, 0) != 0;
}

// Before the first window. 0: another copy runs, it has been called to the front and this one is to end.
extern "C" int32_t eb_shell_identity(int32_t popout) {
    W session = env(L"EBACHAT_SESSION");
    if (session.empty()) session = env(L"EBAC_MESSENGER_SESSION");
    g_speaks = env(L"EB_HIDDEN").empty() || !env(L"EBACHAT_SHELL").empty();
    g_popout = popout != 0;
    g_main_copy = session.empty();
    if (!g_main_copy) {
        size_t n = 0; char *s = eb_utf8(session.c_str(), (int)session.size(), &n); wchar_t b[24];
        swprintf_s(b, 24, L".%016llx", fnv(s ? s : "", s ? n : 0)); free(s);
        g_id += b;
    }
    SetCurrentProcessExplicitAppUserModelID(g_id.c_str());
    if (popout || !g_speaks) return 1;
    // A copy that is just ending still holds the mutex for a moment; one that is starting has no window yet.
    for (int i = 0; i < 30; i++) {
        g_only = CreateMutexW(NULL, FALSE, (L"Local\\" + g_id).c_str());
        if (!g_only || GetLastError() != ERROR_ALREADY_EXISTS) return 1;
        if (wake_running()) return 0;
        CloseHandle(g_only); g_only = NULL;
        Sleep(100);
    }
    return 1;
}
extern "C" int32_t eb_is_main_copy(void) { return g_main_copy; }
extern "C" int32_t eb_speaks(void) { return g_speaks; }

// One window of the session tells the news: the main one, and once it is gone the first pop-out that asks.
extern "C" int32_t eb_is_teller(void) {
    static HANDLE m; static bool mine;
    if (!m) m = CreateMutexW(NULL, FALSE, (L"Local\\" + g_id + L".news").c_str());
    if (!mine && m) { DWORD r = WaitForSingleObject(m, 0); mine = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED; }
    return mine || !m;
}

// ---------------------------------------------------------------- the shortcut, starting with Windows

static W shortcut_path() { PWSTR p = NULL; W r; if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, NULL, &p))) r = W(p) + L"\\" LINK_NAME L".lnk"; CoTaskMemFree(p); return r; }

// Toasts show the name and the icon of the shortcut that carries the same id.
extern "C" int32_t eb_shortcut(int32_t on) {
    W lnk = shortcut_path(), exe = exe_path();
    if (lnk.empty() || exe.empty()) return 0;
    if (!on) { bool ok = DeleteFileW(lnk.c_str()); SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, lnk.c_str(), NULL); return ok; }
    HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED); bool ok = false;
    {
        ComPtr<IShellLinkW> l; ComPtr<IPropertyStore> st; ComPtr<IPersistFile> f; PROPVARIANT v;
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) && SUCCEEDED(l->SetPath(exe.c_str()))
            && SUCCEEDED(l->SetWorkingDirectory(exe_dir().c_str())) && SUCCEEDED(l->SetIconLocation(exe.c_str(), 0)) && SUCCEEDED(l.As(&st)) && SUCCEEDED(InitPropVariantFromString(g_id.c_str(), &v))) {
            ok = SUCCEEDED(st->SetValue(PKEY_AppUserModel_ID, v)) && SUCCEEDED(st->Commit()) && SUCCEEDED(l.As(&f)) && SUCCEEDED(f->Save(lnk.c_str(), TRUE));
            PropVariantClear(&v);
        }
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    if (ok) SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, lnk.c_str(), NULL);
    return ok;
}
// -1 asks, 0 turns off, 1 turns on. Answers 1 on, 0 off, or minus the system's error.
extern "C" int32_t eb_autostart(int32_t set) {
    if (set < 0) return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, LINK_NAME, RRF_RT_REG_SZ, NULL, NULL, NULL) == ERROR_SUCCESS;
    if (!g_main_copy) return -(int32_t)ERROR_ACCESS_DENIED;
    if (!set) { LSTATUS r = RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, LINK_NAME); return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND ? 0 : -(int32_t)r; }
    W cmd = L"\"" + exe_path() + L"\" --autostart";
    LSTATUS r = RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, LINK_NAME, REG_SZ, cmd.c_str(), (DWORD)((cmd.size() + 1) * 2));
    return r == ERROR_SUCCESS ? 1 : -(int32_t)r;
}
// An error of the system in its own words.
extern "C" int64_t eb_error_text(int32_t code, uint8_t *out, size_t n) {
    wchar_t b[512]; DWORD k = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, (DWORD)code, 0, b, 512, NULL);
    while (k && (b[k - 1] == L'\n' || b[k - 1] == L'\r')) k--;
    size_t u = 0; char *s = eb_utf8(b, (int)k, &u); if (s && u <= n) memcpy(out, s, u); else u = 0; free(s); return (int64_t)u;
}
static W toast_key() { return L"Software\\Classes\\AppUserModelId\\" + g_id; }
static DWORD WINAPI enroll(void *p) {
    W icon = *(W *)p; delete (W *)p;
    if (g_main_copy) { eb_shortcut(1); if (eb_autostart(-1) == 1) eb_autostart(1); }
    RegSetKeyValueW(HKEY_CURRENT_USER, toast_key().c_str(), L"DisplayName", REG_SZ, NAME, sizeof NAME);
    RegSetKeyValueW(HKEY_CURRENT_USER, toast_key().c_str(), L"IconUri", REG_SZ, icon.c_str(), (DWORD)((icon.size() + 1) * 2));
    return 0;
}

// ---------------------------------------------------------------- the badge

static const float POP[] = { 0.18f, 0.42f, 0.66f, 0.85f, 0.97f, 1.03f, 1.01f, 1.0f };
#define POPS 8
static float clamp1(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static HBITMAP dib(int w, int h, uint32_t **px) {
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    return CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)px, NULL, 0);
}
static HICON icon_of(HBITMAP color, int w, int h) {
    HBITMAP mask = CreateBitmap(w, h, 1, 1, NULL); ICONINFO ii = { TRUE, 0, 0, mask, color };
    HICON i = CreateIconIndirect(&ii);
    DeleteObject(mask); DeleteObject(color);
    return i;
}
// How much ink lies at x, y once the text has been moved by dx, dy.
static float ink_at(const uint8_t *cov, int s, float dx, float dy, int x, int y) {
    float sx = x - dx, sy = y - dy, x0 = floorf(sx), y0 = floorf(sy), fx = sx - x0, fy = sy - y0;
    auto at = [&](float px, float py) { return px < 0 || py < 0 || px >= s || py >= s ? 0.0f : cov[(int)py * s + (int)px] / 255.0f; };
    return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
}
// The taskbar button's: a red disc in a dark ring, the number centred by its ink.
static HICON badge_icon(const W &label, float scale) {
    const int S = 32; uint32_t *px = NULL; HDC dc = CreateCompatibleDC(NULL); HBITMAP bmp = dib(S, S, &px);
    if (!bmp) { DeleteDC(dc); return NULL; }
    HGDIOBJ old = SelectObject(dc, bmp);
    if (label != L"\u2022" && scale >= 0.85f) {
        HFONT f = CreateFontW(label.size() < 2 ? -25 : label.size() == 2 ? -20 : -14, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, f); RECT rc = { 0, 0, S, S };
        SetTextColor(dc, 0xffffff); SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, label.c_str(), (int)label.size(), &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(f);
    }
    GdiFlush();
    uint8_t cov[S * S]; int x0 = S, x1 = -1, y0 = S, y1 = -1;
    for (int i = 0; i < S * S; i++) { cov[i] = (uint8_t)px[i]; if (cov[i] >= 128) { int x = i % S, y = i / S; if (x < x0) x0 = x; if (x > x1) x1 = x; if (y < y0) y0 = y; if (y > y1) y1 = y; } }
    float c = S / 2.0f, dx = x1 < 0 ? 0 : c - (x0 + x1 + 1) / 2.0f, dy = y1 < 0 ? 0 : c - (y0 + y1 + 1) / 2.0f;
    float ring = fminf(c * scale, c), disc = fminf((c - 2) * scale, (c - 2) * 1.03f);
    for (int i = 0; i < S * S; i++) {
        float d = hypotf(i % S + 0.5f - c, i / S + 0.5f - c), outer = clamp1(ring - d + 0.5f), inner = clamp1(disc - d + 0.5f), t = ink_at(cov, S, dx, dy, i % S, i / S) * inner;
        auto ch = [&](float r, float k) { float b = r + (k - r) * (outer > 0 ? inner / outer : 0); return (uint32_t)lroundf(b + (255 - b) * t); };
        px[i] = (uint32_t)lroundf(outer * 255) << 24 | ch(30, 224) << 16 | ch(12, 30) << 8 | ch(52, 90);
    }
    SelectObject(dc, old); DeleteDC(dc);
    return icon_of(bmp, S, S);
}
// The icon by the clock while its dot grows.
static HICON dotted(HICON base, float scale) {
    ICONINFO ii = {}; BITMAP bm = {}; HICON out = NULL;
    if (!GetIconInfo(base, &ii)) return NULL;
    if (ii.hbmColor && GetObjectW(ii.hbmColor, sizeof bm, &bm) && bm.bmWidth > 0 && bm.bmWidth <= 256 && bm.bmHeight > 0 && bm.bmHeight <= 256) {
        int w = bm.bmWidth, h = bm.bmHeight; uint32_t *px = NULL; HBITMAP bmp = dib(w, h, &px); HDC dc = CreateCompatibleDC(NULL);
        BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        if (bmp && GetDIBits(dc, ii.hbmColor, 0, h, px, &bi, DIB_RGB_COLORS) == h) {
            float u = w / 1024.0f, r = 210 * u * scale, cut = r + 44 * u * fminf(scale, 1);
            for (int i = 0; i < w * h; i++) {
                float d = hypotf(i % w + 0.5f - 814 * u, i / w + 0.5f - 210 * u), da = (px[i] >> 24) / 255.0f * clamp1(d - cut + 0.5f), a = clamp1(r - d + 0.5f), oa = a + da * (1 - a);
                auto ch = [&](int sh, float s) { return (uint32_t)lroundf((s * a + ((px[i] >> sh) & 255) * da * (1 - a)) / oa); };
                px[i] = oa <= 0 ? 0 : (uint32_t)lroundf(oa * 255) << 24 | ch(16, 224) << 16 | ch(8, 30) << 8 | ch(0, 90);
            }
            out = icon_of(bmp, w, h);
        } else if (bmp) DeleteObject(bmp);
        DeleteDC(dc);
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return out;
}

// ---------------------------------------------------------------- the shell's own thread

enum { M_TRAY = WM_APP + 1, M_WAKE, M_BADGE, M_TOAST, M_CLEAR, M_SETTING, M_STOP };
struct Badge { W label, tip; int state; bool pop; };
struct Note { W id, group, title, body; };
struct Shown { W group; ComPtr<N::IToastNotification> toast; };

static HANDLE g_thread, g_ready;
static HWND g_shell;
static volatile LONG g_tray_up, g_blocked;
static UINT g_taskbar_created;
static HICON g_plain, g_dot;
static Badge g_badge;
static int g_pop = POPS; // the frame of the growing badge shown now
static ComPtr<ITaskbarList3> g_bar;
static ComPtr<N::IToastNotificationManagerStatics> g_toasts;
static ComPtr<N::IToastNotifier> g_notifier;
static std::vector<Shown> g_shown; // kept alive: a toast let go of tells nobody of its click

static void tray(DWORD op) {
    if (!g_speaks || g_popout) return;
    HICON frame = g_badge.state && g_pop < POPS - 1 ? dotted(g_plain, POP[g_pop]) : NULL;
    NOTIFYICONDATAW d = {}; d.cbSize = sizeof d; d.hWnd = g_shell; d.uID = 1; d.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; d.uCallbackMessage = M_TRAY;
    d.hIcon = frame ? frame : g_badge.state ? g_dot : g_plain;
    wcsncpy_s(d.szTip, g_badge.tip.empty() ? NAME : g_badge.tip.c_str(), _TRUNCATE);
    if (Shell_NotifyIconW(op, &d) && op == NIM_ADD) InterlockedExchange(&g_tray_up, 1);
    if (frame) DestroyIcon(frame);
}
static void overlay() {
    HWND h = eb_main_hwnd();
    if (!h || g_popout) return;
    if (!g_bar && (FAILED(CoCreateInstance(CLSID_TaskbarList, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_bar))) || FAILED(g_bar->HrInit()))) { g_bar.Reset(); return; }
    HICON i = g_badge.label.empty() ? NULL : badge_icon(g_badge.label, POP[g_pop < POPS ? g_pop : POPS - 1]);
    g_bar->SetOverlayIcon(h, i, i ? (g_badge.label + L" unread").c_str() : L"");
    if (i) DestroyIcon(i);
}

static W xml(const W &s, size_t max) {
    W o;
    for (size_t i = 0; i < s.size() && i < max; i++) {
        wchar_t c = s[i];
        if (c == L'&') o += L"&amp;"; else if (c == L'<') o += L"&lt;"; else if (c == L'>') o += L"&gt;";
        else if (IS_HIGH_SURROGATE(c)) { if (i + 1 < s.size() && IS_LOW_SURROGATE(s[i + 1])) { o += c; o += s[++i]; } }
        else if ((c >= 0x20 || c == L'\n') && !IS_LOW_SURROGATE(c) && c < 0xfffe) o += c;
    }
    return o;
}
static bool toasts_on() {
    if (g_notifier) return true;
    if (!g_toasts && FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager).Get(), IID_PPV_ARGS(&g_toasts)))) return false;
    return SUCCEEDED(g_toasts->CreateToastNotifierWithId(HStringReference(g_id.c_str()).Get(), &g_notifier));
}
static ComPtr<N::IToastNotificationHistory> history() {
    ComPtr<N::IToastNotificationManagerStatics2> s2; ComPtr<N::IToastNotificationHistory> h;
    if (toasts_on() && SUCCEEDED(g_toasts.As(&s2))) s2->get_History(&h);
    return h;
}
static void show_toast(const Note &n) {
    if (!toasts_on()) return;
    ComPtr<IInspectable> insp; ComPtr<X::IXmlDocument> doc; ComPtr<X::IXmlDocumentIO> io; ComPtr<N::IToastNotificationFactory> make; ComPtr<N::IToastNotification> t; ComPtr<N::IToastNotification2> t2;
    // The app plays its own sound.
    W text = L"<toast><visual><binding template=\"ToastGeneric\"><text>" + xml(n.title, 200) + L"</text><text>" + xml(n.body, 600) + L"</text></binding></visual><audio silent=\"true\"/></toast>";
    if (FAILED(RoActivateInstance(HStringReference(RuntimeClass_Windows_Data_Xml_Dom_XmlDocument).Get(), &insp)) || FAILED(insp.As(&doc)) || FAILED(insp.As(&io)) || FAILED(io->LoadXml(HStringReference(text.c_str()).Get()))
        || FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_UI_Notifications_ToastNotification).Get(), IID_PPV_ARGS(&make))) || FAILED(make->CreateToastNotification(doc.Get(), &t))) return;
    W tag = hex(n.id), group = hex(n.group);
    if (SUCCEEDED(t.As(&t2))) { t2->put_Tag(HStringReference(tag.c_str()).Get()); t2->put_Group(HStringReference(group.c_str()).Get()); if (!env(L"EB_HIDDEN").empty()) t2->put_SuppressPopup(true); } // a test's goes straight to the notification centre
    size_t k = 0; char *id8 = eb_utf8(n.id.c_str(), (int)n.id.size(), &k); std::string id(id8 ? id8 : "", id8 ? k : 0); free(id8);
    typedef F::ITypedEventHandler<N::ToastNotification *, IInspectable *> Clicked;
    auto on = Callback<Implements<RuntimeClassFlags<ClassicCom>, Clicked, FtmBase>>([id](N::IToastNotification *, IInspectable *) -> HRESULT { eb_push_text(EB_TOAST, 0, 1, id.c_str()); return S_OK; });
    EventRegistrationToken token; t->add_Activated(on.Get(), &token);
    if (FAILED(g_notifier->Show(t.Get()))) return;
    g_shown.push_back({ group, t });
    if (g_shown.size() > 100) g_shown.erase(g_shown.begin());
}
static void ask_setting() {
    N::NotificationSetting s = N::NotificationSetting_Enabled;
    LONG off = toasts_on() && SUCCEEDED(g_notifier->get_Setting(&s)) && s != N::NotificationSetting_Enabled;
    if (InterlockedExchange(&g_blocked, off) != off) eb_push(EB_TOAST, 0, 2, 0, 0, NULL, 0);
}

// The menu's place: above and right of the pointer, turned over where the screen ends.
static void menu_asked() {
    POINT p; MONITORINFO mi = {}; mi.cbSize = sizeof mi; UINT dx = 96, dy = 96;
    GetCursorPos(&p);
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(m, &mi)) return;
    if (FAILED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &dx, &dy)) || !dx) dx = 96;
    LONG w = MulDiv(160, dx, 96), h = MulDiv(70, dx, 96); RECT r = mi.rcWork;
    LONG x = p.x + w > r.right ? p.x - w : p.x, y = p.y - h < r.top ? p.y : p.y - h;
    x = max(min(x, r.right - w), r.left); y = max(min(y, r.bottom - h), r.top);
    eb_push(EB_TRAY, 0, 2, x, y, NULL, 0);
}
static LRESULT CALLBACK shell_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case M_TRAY: if (LOWORD(lp) == WM_LBUTTONUP) eb_push(EB_TRAY, 0, 1, 0, 0, NULL, 0); else if (LOWORD(lp) == WM_RBUTTONUP) menu_asked(); return 0;
        case M_WAKE: eb_push(EB_TRAY, 0, 1, 0, 0, NULL, 0); return 0;
        case M_BADGE: {
            Badge *b = (Badge *)lp;
            if (b) { g_badge = *b; g_pop = b->pop && b->state ? 0 : POPS; if (g_pop < POPS) SetTimer(h, 1, 40, NULL); else KillTimer(h, 1); delete b; }
            tray(NIM_MODIFY); overlay();
            return 0; }
        case WM_TIMER:
            if (wp == 1) { if (++g_pop >= POPS) { g_pop = POPS; KillTimer(h, 1); } tray(NIM_MODIFY); overlay(); }
            else if (wp == 2) { tray(NIM_ADD); if (g_tray_up) KillTimer(h, 2); } // no taskbar yet: Windows is still starting
            return 0;
        case M_TOAST: { Note *n = (Note *)lp; show_toast(*n); delete n; return 0; }
        case M_CLEAR: {
            W *g = (W *)lp; W k = hex(*g); delete g;
            for (size_t i = g_shown.size(); i-- > 0;) if (g_shown[i].group == k) { g_notifier->Hide(g_shown[i].toast.Get()); g_shown.erase(g_shown.begin() + i); } // from the screen too
            if (auto hist = history()) hist->RemoveGroupWithId(HStringReference(k.c_str()).Get(), HStringReference(g_id.c_str()).Get());
            return 0; }
        case M_SETTING: ask_setting(); return 0;
        case M_STOP: { NOTIFYICONDATAW d = {}; d.cbSize = sizeof d; d.hWnd = h; d.uID = 1; Shell_NotifyIconW(NIM_DELETE, &d); PostQuitMessage(0); return 0; }
    }
    if (msg && msg == g_taskbar_created) { tray(NIM_ADD); overlay(); return 0; }
    return DefWindowProcW(h, msg, wp, lp);
}
static HICON load_icon(int id) { return (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(id), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0); } // icons.rc
static DWORD WINAPI shell_run(void *) {
    RoInitialize(RO_INIT_SINGLETHREADED);
    W cls = shell_class(); WNDCLASSW wc = {}; wc.lpfnWndProc = shell_proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = cls.c_str();
    // A pop-out's has no name anyone looks for.
    if (g_popout) { cls += L".Popout"; wc.lpszClassName = cls.c_str(); }
    RegisterClassW(&wc);
    g_plain = load_icon(1); g_dot = load_icon(2);
    if (!g_dot) g_dot = g_plain;
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    HWND h = CreateWindowExW(0, cls.c_str(), cls.c_str(), WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    g_shell = h;
    if (h && g_speaks && !g_popout) { tray(NIM_ADD); if (!g_tray_up) SetTimer(h, 2, 2000, NULL); }
    SetEvent(g_ready);
    if (h && g_speaks) ask_setting();
    MSG m;
    while (h && GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    g_shown.clear(); g_notifier.Reset(); g_toasts.Reset(); g_bar.Reset();
    RoUninitialize();
    return 0;
}
// `icon`: the app's picture for toasts, in a place of its own.
extern "C" void eb_shell_start(const uint8_t *icon, size_t n) {
    // A hidden test run registers nothing with the system; a copy on a session of its own (another account) only its toasts' name.
    if (env(L"EB_HIDDEN").empty() && !g_popout) CloseHandle(CreateThread(NULL, 0, enroll, new W(wide(icon, n)), 0, NULL));
    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, shell_run, NULL, 0, NULL);
    if (g_thread) WaitForSingleObject(g_ready, 3000);
}
extern "C" void eb_shell_stop(void) {
    if (g_shell) PostMessageW(g_shell, M_STOP, 0, 0);
    if (g_thread) WaitForSingleObject(g_thread, 2000);
}
extern "C" int32_t eb_tray_up(void) { return env(L"EB_HIDDEN") == L"tray" || g_tray_up != 0; } // a hidden test run may pretend to have one
static void post(UINT m, void *p) { if (!g_shell || !PostMessageW(g_shell, m, 0, (LPARAM)p)) { if (m == M_BADGE) delete (Badge *)p; else if (m == M_TOAST) delete (Note *)p; else if (m == M_CLEAR) delete (W *)p; } }
// A hidden test run says what it would have shown.
static void hidden_says(const char *what, const uint8_t *s, size_t n) { if (!env(L"EB_HIDDEN").empty()) { fprintf(stderr, "%s: %.*s\n", what, (int)n, (const char *)s); fflush(stderr); } }
// The label on the taskbar's button ("" none), the words over the icon by the clock, whether that one has its dot.
extern "C" void eb_badge(const uint8_t *label, size_t ln, const uint8_t *tip, size_t tn, int32_t state, int32_t pop) { hidden_says("badge", label, ln); post(M_BADGE, new Badge{ wide(label, ln), wide(tip, tn), state, pop != 0 }); }
// The taskbar made the window's button anew: its badge is gone.
extern "C" void eb_badge_again(void) { if (g_shell) PostMessageW(g_shell, M_BADGE, 0, 0); }
extern "C" void eb_toast(const uint8_t *id, size_t in, const uint8_t *group, size_t gn, const uint8_t *title, size_t tn, const uint8_t *body, size_t bn) {
    hidden_says("toast", group, gn);
    if (g_speaks) post(M_TOAST, new Note{ wide(id, in), wide(group, gn), wide(title, tn), wide(body, bn) });
}
extern "C" void eb_toast_clear(const uint8_t *group, size_t n) { hidden_says("clear", group, n); if (g_speaks) post(M_CLEAR, new W(wide(group, n))); }
// As last asked; asks again, and a change comes as an EB_TOAST of 2.
extern "C" int32_t eb_toasts_blocked(void) { if (g_speaks && g_shell) PostMessageW(g_shell, M_SETTING, 0, 0); return g_blocked; }

// The ink of a character in Segoe UI Emoji for a size of `em` device pixels, in whole ones from the left of its cell
// and from the baseline: left, top, width, height. 0 when the font has no such character.
extern "C" int32_t eb_emoji_box(uint32_t cp, float em, float *out, size_t n) {
    static IDWriteFontFace *face; static bool tried;
    if (!tried) {
        tried = true;
        ComPtr<IDWriteFactory> f; ComPtr<IDWriteFontCollection> all; ComPtr<IDWriteFontFamily> fam; ComPtr<IDWriteFont> font; UINT32 i; BOOL there = FALSE;
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &f)) && SUCCEEDED(f->GetSystemFontCollection(&all)) &&
            SUCCEEDED(all->FindFamilyName(L"Segoe UI Emoji", &i, &there)) && there && SUCCEEDED(all->GetFontFamily(i, &fam)) &&
            SUCCEEDED(fam->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font))) font->CreateFontFace(&face);
    }
    UINT16 g = 0; DWRITE_GLYPH_METRICS m; DWRITE_FONT_METRICS fm;
    if (n < 4 || !face || FAILED(face->GetGlyphIndices(&cp, 1, &g)) || !g || FAILED(face->GetDesignGlyphMetrics(&g, 1, &m, FALSE))) return 0;
    face->GetMetrics(&fm);
    float k = em / fm.designUnitsPerEm;
    float l = floorf(m.leftSideBearing * k), r = ceilf(((float)m.advanceWidth - m.rightSideBearing) * k);
    float t = floorf((m.topSideBearing - (float)m.verticalOriginY) * k), b = ceilf(((float)m.advanceHeight - m.bottomSideBearing - (float)m.verticalOriginY) * k);
    out[0] = l; out[1] = t; out[2] = r - l; out[3] = b - t;
    return r > l && b > t;
}

// ---------------------------------------------------------------- the app's windows in other processes

// Another copy of this program with these arguments; answers its process, 0 when it did not start.
extern "C" int64_t eb_spawn(const uint8_t *args, size_t n) {
    W exe = exe_path(), cmd = L"\"" + exe + L"\" " + wide(args, n); STARTUPINFOW si = {}; si.cb = sizeof si; PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), &cmd[0], NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) return 0;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return pi.dwProcessId;
}
struct Find { DWORD pid; HWND h; };
static BOOL CALLBACK find_window(HWND h, LPARAM p) {
    Find *f = (Find *)p; DWORD pid = 0;
    if (GetWindowThreadProcessId(h, &pid) && pid == f->pid && GetPropW(h, MARK)) { f->h = h; return FALSE; }
    return TRUE;
}
extern "C" void eb_mark_window(HWND h) { SetPropW(h, MARK, (HANDLE)1); }
// Says something to the app's window in that process; 0 when there is none any more.
extern "C" int32_t eb_tell(int64_t pid, const uint8_t *text, size_t n) {
    Find f = { (DWORD)pid, NULL };
    if (!pid || n > 4096) return 0;
    EnumWindows(find_window, (LPARAM)&f);
    if (!f.h) return 0;
    AllowSetForegroundWindow((DWORD)pid);
    COPYDATASTRUCT c = { EB_TELL, (DWORD)n, (void *)text }; DWORD_PTR r = 0;
    return n == 0 || SendMessageTimeoutW(f.h, WM_COPYDATA, 0, (LPARAM)&c, SMTO_ABORTIFHUNG, 2000, &r) != 0;
}
extern "C" int32_t eb_pid(void) { return (int32_t)GetCurrentProcessId(); }

// ---------------------------------------------------------------- what a crash leaves behind

static wchar_t g_crash[MAX_PATH * 2];
static void put_text(const wchar_t *path, const char *s) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL); DWORD d;
    if (f != INVALID_HANDLE_VALUE) { WriteFile(f, s, (DWORD)strlen(s), &d, NULL); CloseHandle(f); }
}
static size_t stamp(char *b, size_t n, const FILETIME *at) {
    FILETIME l; SYSTEMTIME t;
    if (at && FileTimeToLocalFileTime(at, &l) && FileTimeToSystemTime(&l, &t)) {} else GetLocalTime(&t);
    return (size_t)snprintf(b, n, "Time: %04d-%02d-%02d %02d:%02d:%02d\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}
static LONG WINAPI crashed(EXCEPTION_POINTERS *e) {
    // The memory may be broken: nothing but the stack from here on.
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return EXCEPTION_CONTINUE_SEARCH;
    char b[2048]; size_t n = stamp(b, sizeof b, NULL); uintptr_t base = (uintptr_t)GetModuleHandleW(NULL), at = (uintptr_t)e->ExceptionRecord->ExceptionAddress;
    n += snprintf(b + n, sizeof b - n, "exception %08lx at %s%llx\nbacktrace:\n", e->ExceptionRecord->ExceptionCode, at > base ? "app.exe+" : "", (unsigned long long)(at > base ? at - base : at));
    void *fr[32]; USHORT k = CaptureStackBackTrace(0, 32, fr, NULL);
    for (USHORT i = 0; i < k && n + 40 < sizeof b; i++) n += snprintf(b + n, sizeof b - n, "  +%llx\n", (unsigned long long)((uintptr_t)fr[i] - base));
    put_text(g_crash, b);
    if (g_shell && g_tray_up) { NOTIFYICONDATAW d = {}; d.cbSize = sizeof d; d.hWnd = g_shell; d.uID = 1; Shell_NotifyIconW(NIM_DELETE, &d); }
    return EXCEPTION_CONTINUE_SEARCH;
}
// A trap writes its words to stderr and ends the process: with nobody reading it, they go to a file here,
// and the next start makes `last-panic.txt` of what an ended copy left.
extern "C" void eb_crash_file(const uint8_t *dir, size_t n) {
    W d = wide(dir, n), last = d + L"\\last-panic.txt";
    wcsncpy_s(g_crash, last.c_str(), _TRUNCATE);
    SetUnhandledExceptionFilter(crashed);
    SHCreateDirectoryExW(NULL, d.c_str(), NULL);
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((d + L"\\stderr-*.txt").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            W p = d + L"\\" + fd.cFileName; char b[8300]; DWORD got = 0;
            HANDLE f = CreateFileW(p.c_str(), GENERIC_READ | DELETE, 0, NULL, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, NULL); // refused while its owner lives
            if (f == INVALID_HANDLE_VALUE) continue;
            size_t k = stamp(b, 100, &fd.ftLastWriteTime);
            ReadFile(f, b + k, 8192, &got, NULL); b[k + got] = 0;
            CloseHandle(f);
            if (strstr(b, "blood trap")) put_text(last.c_str(), b);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    if (err && err != INVALID_HANDLE_VALUE && GetFileType(err) != FILE_TYPE_UNKNOWN) return;
    wchar_t name[40]; swprintf_s(name, 40, L"\\stderr-%lu.txt", GetCurrentProcessId());
    HANDLE f = CreateFileW((d + name).c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char b[64]; DWORD put; int k = snprintf(b, 64, "program at %p\n", (void *)GetModuleHandleW(NULL)); // the backtrace is in addresses
    WriteFile(f, b, (DWORD)k, &put, NULL);
    SetStdHandle(STD_ERROR_HANDLE, f);
    int no = _open_osfhandle((intptr_t)f, _O_BINARY); // the C library keeps a stderr of its own
    if (no >= 0) _dup2(no, 2);
}
extern "C" int32_t eb_exists(const uint8_t *path, size_t n) { return GetFileAttributesW(wide(path, n).c_str()) != INVALID_FILE_ATTRIBUTES; }
// "Windows 11 Pro 24H2 (26100.1)" for the report.
extern "C" int64_t eb_os_name(uint8_t *out, size_t n) {
    static const wchar_t K[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"; wchar_t name[128] = L"Windows", ver[32] = L"", build[32] = L"", b[256]; DWORD z, ubr = 0;
    z = sizeof name; RegGetValueW(HKEY_LOCAL_MACHINE, K, L"ProductName", RRF_RT_REG_SZ, NULL, name, &z);
    z = sizeof ver; RegGetValueW(HKEY_LOCAL_MACHINE, K, L"DisplayVersion", RRF_RT_REG_SZ, NULL, ver, &z);
    z = sizeof build; RegGetValueW(HKEY_LOCAL_MACHINE, K, L"CurrentBuildNumber", RRF_RT_REG_SZ, NULL, build, &z);
    z = sizeof ubr; RegGetValueW(HKEY_LOCAL_MACHINE, K, L"UBR", RRF_RT_REG_DWORD, NULL, &ubr, &z);
    if (_wtoi(build) >= 22000 && !wcsncmp(name, L"Windows 10", 10)) name[9] = L'1'; // the registry still says 10
    int k = swprintf_s(b, 256, L"%s %s (%s.%lu)", name, ver, build, ubr);
    size_t u = 0; char *s = eb_utf8(b, k, &u); if (s && u <= n) memcpy(out, s, u); else u = 0; free(s); return (int64_t)u;
}
extern "C" int64_t eb_file_time(const uint8_t *path, size_t n) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(wide(path, n).c_str(), GetFileExInfoStandard, &d)) return 0;
    return (int64_t)(((uint64_t)d.ftLastWriteTime.dwHighDateTime << 32 | d.ftLastWriteTime.dwLowDateTime) / 10000) - 11644473600000ll;
}
