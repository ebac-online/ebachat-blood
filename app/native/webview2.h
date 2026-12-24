// WebView2's interfaces, as much of them as web.cpp calls, in the order of their tables: made from webview2-com-sys' bindings.
// A method without its arguments is one we never call. Getters and setters lose their get_/put_: Uri(), SetUri().
#pragma once
#include <unknwn.h>

typedef struct { BYTE A, R, G, B; } COREWEBVIEW2_COLOR;
#define M(name, ...) virtual HRESULT STDMETHODCALLTYPE name(__VA_ARGS__) = 0;

struct ICoreWebView2EnvironmentOptions; struct ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler;
struct ICoreWebView2CreateCoreWebView2ControllerCompletedHandler; struct ICoreWebView2Environment; struct ICoreWebView2Environment2;
struct ICoreWebView2Environment3; struct ICoreWebView2Environment4; struct ICoreWebView2Environment5; struct ICoreWebView2Environment6;
struct ICoreWebView2Environment7; struct ICoreWebView2Environment8; struct ICoreWebView2Environment9; struct ICoreWebView2Environment10;
struct ICoreWebView2ControllerOptions; struct ICoreWebView2ControllerOptions2; struct ICoreWebView2ControllerOptions3; struct ICoreWebView2Controller;
struct ICoreWebView2; struct ICoreWebView2_2; struct ICoreWebView2_3; struct ICoreWebView2_4; struct ICoreWebView2Settings;
struct ICoreWebView2Settings2; struct ICoreWebView2Settings3; struct ICoreWebView2Settings4; struct ICoreWebView2Settings5;
struct ICoreWebView2Settings6; struct ICoreWebView2NavigationStartingEventHandler; struct ICoreWebView2NavigationStartingEventArgs;
struct ICoreWebView2WebMessageReceivedEventHandler; struct ICoreWebView2WebMessageReceivedEventArgs;
struct ICoreWebView2NewWindowRequestedEventHandler; struct ICoreWebView2NewWindowRequestedEventArgs; struct ICoreWebView2DownloadStartingEventHandler;
struct ICoreWebView2DownloadStartingEventArgs; struct ICoreWebView2WebResourceRequestedEventHandler; struct ICoreWebView2WebResourceRequestedEventArgs;
struct ICoreWebView2WebResourceRequest; struct ICoreWebView2HttpRequestHeaders; struct ICoreWebView2Deferral;
struct ICoreWebView2CookieManager; struct ICoreWebView2Cookie;

struct DECLSPEC_UUID("2fde08a8-1e9a-4766-8c05-95a9ceb9d1c5") ICoreWebView2EnvironmentOptions : IUnknown {
    M(AdditionalBrowserArguments, LPWSTR *)
    M(SetAdditionalBrowserArguments, LPCWSTR)
    M(Language, LPWSTR *)
    M(SetLanguage, LPCWSTR)
    M(TargetCompatibleBrowserVersion, LPWSTR *)
    M(SetTargetCompatibleBrowserVersion, LPCWSTR)
    M(AllowSingleSignOnUsingOSPrimaryAccount, BOOL *)
    M(SetAllowSingleSignOnUsingOSPrimaryAccount, BOOL)
};
struct DECLSPEC_UUID("4e8a3389-c9d8-4bd2-b6b5-124fee6cc14d") ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler : IUnknown {
    M(Invoke, HRESULT, ICoreWebView2Environment *)
};
struct DECLSPEC_UUID("6c4819f3-c9b7-4260-8127-c9f5bde7f68c") ICoreWebView2CreateCoreWebView2ControllerCompletedHandler : IUnknown {
    M(Invoke, HRESULT, ICoreWebView2Controller *)
};
struct DECLSPEC_UUID("b96d755e-0319-4e92-a296-23436f46a1fc") ICoreWebView2Environment : IUnknown {
    M(CreateCoreWebView2Controller)
    M(CreateWebResourceResponse, IStream *body, int status, LPCWSTR reason, LPCWSTR headers, IUnknown **)
    M(BrowserVersionString) M(add_NewBrowserVersionAvailable) M(remove_NewBrowserVersionAvailable)
};
struct DECLSPEC_UUID("41f3632b-5ef4-404f-ad82-2d606c5a9a21") ICoreWebView2Environment2 : ICoreWebView2Environment {
    M(CreateWebResourceRequest)
};
struct DECLSPEC_UUID("80a22ae3-be7c-4ce2-afe1-5a50056cdeeb") ICoreWebView2Environment3 : ICoreWebView2Environment2 {
    M(CreateCoreWebView2CompositionController) M(CreateCoreWebView2PointerInfo)
};
struct DECLSPEC_UUID("20944379-6dcf-41d6-a0a0-abc0fc50de0d") ICoreWebView2Environment4 : ICoreWebView2Environment3 {
    M(GetAutomationProviderForWindow)
};
struct DECLSPEC_UUID("319e423d-e0d7-4b8d-9254-ae9475de9b17") ICoreWebView2Environment5 : ICoreWebView2Environment4 {
    M(add_BrowserProcessExited) M(remove_BrowserProcessExited)
};
struct DECLSPEC_UUID("e59ee362-acbd-4857-9a8e-d3644d9459a9") ICoreWebView2Environment6 : ICoreWebView2Environment5 {
    M(CreatePrintSettings)
};
struct DECLSPEC_UUID("43c22296-3bbd-43a4-9c00-5c0df6dd29a2") ICoreWebView2Environment7 : ICoreWebView2Environment6 {
    M(UserDataFolder)
};
struct DECLSPEC_UUID("d6eb91dd-c3d2-45e5-bd29-6dc2bc4de9cf") ICoreWebView2Environment8 : ICoreWebView2Environment7 {
    M(add_ProcessInfosChanged) M(remove_ProcessInfosChanged) M(GetProcessInfos)
};
struct DECLSPEC_UUID("f06f41bf-4b5a-49d8-b9f6-fa16cd29f274") ICoreWebView2Environment9 : ICoreWebView2Environment8 {
    M(CreateContextMenuItem)
};
struct DECLSPEC_UUID("ee0eb9df-6f12-46ce-b53f-3f47b9c928e0") ICoreWebView2Environment10 : ICoreWebView2Environment9 {
    M(CreateCoreWebView2ControllerOptions, ICoreWebView2ControllerOptions **)
    M(CreateCoreWebView2ControllerWithOptions, HWND, ICoreWebView2ControllerOptions *, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *)
    M(CreateCoreWebView2CompositionControllerWithOptions)
};
struct DECLSPEC_UUID("12aae616-8ccb-44ec-bcb3-eb1831881635") ICoreWebView2ControllerOptions : IUnknown {
    M(ProfileName) M(SetProfileName) M(IsInPrivateModeEnabled)
    M(SetIsInPrivateModeEnabled, BOOL)
};
struct DECLSPEC_UUID("06c991d8-9e7e-11ed-a8fc-0242ac120002") ICoreWebView2ControllerOptions2 : ICoreWebView2ControllerOptions {
    M(ScriptLocale) M(SetScriptLocale)
};
struct DECLSPEC_UUID("b32b191a-8998-57ca-b7cb-e04617e4ce4a") ICoreWebView2ControllerOptions3 : ICoreWebView2ControllerOptions2 {
    M(DefaultBackgroundColor)
    M(SetDefaultBackgroundColor, COREWEBVIEW2_COLOR)
};
struct DECLSPEC_UUID("4d00c0d1-9434-4eb6-8078-8697a560334f") ICoreWebView2Controller : IUnknown {
    M(IsVisible)
    M(SetIsVisible, BOOL)
    M(Bounds)
    M(SetBounds, RECT)
    M(ZoomFactor) M(SetZoomFactor) M(add_ZoomFactorChanged) M(remove_ZoomFactorChanged) M(SetBoundsAndZoomFactor)
    M(MoveFocus, int)
    M(add_MoveFocusRequested) M(remove_MoveFocusRequested) M(add_GotFocus) M(remove_GotFocus) M(add_LostFocus) M(remove_LostFocus) M(add_AcceleratorKeyPressed)
    M(remove_AcceleratorKeyPressed) M(ParentWindow) M(SetParentWindow) M(NotifyParentWindowPositionChanged) M(Close)
    M(CoreWebView2, ICoreWebView2 **)
};
struct DECLSPEC_UUID("76eceacb-0462-4d94-ac83-423a6793775e") ICoreWebView2 : IUnknown {
    M(Settings, ICoreWebView2Settings **)
    M(Source)
    M(Navigate, LPCWSTR)
    M(NavigateToString, LPCWSTR)
    M(add_NavigationStarting, ICoreWebView2NavigationStartingEventHandler *, INT64 *)
    M(remove_NavigationStarting) M(add_ContentLoading) M(remove_ContentLoading) M(add_SourceChanged) M(remove_SourceChanged) M(add_HistoryChanged)
    M(remove_HistoryChanged) M(add_NavigationCompleted) M(remove_NavigationCompleted) M(add_FrameNavigationStarting) M(remove_FrameNavigationStarting)
    M(add_FrameNavigationCompleted) M(remove_FrameNavigationCompleted) M(add_ScriptDialogOpening) M(remove_ScriptDialogOpening) M(add_PermissionRequested)
    M(remove_PermissionRequested) M(add_ProcessFailed) M(remove_ProcessFailed)
    M(AddScriptToExecuteOnDocumentCreated, LPCWSTR, IUnknown *)
    M(RemoveScriptToExecuteOnDocumentCreated)
    M(ExecuteScript, LPCWSTR, IUnknown *)
    M(CapturePreview) M(Reload) M(PostWebMessageAsJson) M(PostWebMessageAsString)
    M(add_WebMessageReceived, ICoreWebView2WebMessageReceivedEventHandler *, INT64 *)
    M(remove_WebMessageReceived) M(CallDevToolsProtocolMethod) M(BrowserProcessId) M(CanGoBack) M(CanGoForward) M(GoBack) M(GoForward) M(GetDevToolsProtocolEventReceiver)
    M(Stop)
    M(add_NewWindowRequested, ICoreWebView2NewWindowRequestedEventHandler *, INT64 *)
    M(remove_NewWindowRequested) M(add_DocumentTitleChanged) M(remove_DocumentTitleChanged) M(DocumentTitle) M(AddHostObjectToScript) M(RemoveHostObjectFromScript)
    M(OpenDevToolsWindow) M(add_ContainsFullScreenElementChanged) M(remove_ContainsFullScreenElementChanged) M(ContainsFullScreenElement)
    M(add_WebResourceRequested, ICoreWebView2WebResourceRequestedEventHandler *, INT64 *)
    M(remove_WebResourceRequested)
    M(AddWebResourceRequestedFilter, LPCWSTR, int)
    M(RemoveWebResourceRequestedFilter) M(add_WindowCloseRequested) M(remove_WindowCloseRequested)
};
struct DECLSPEC_UUID("9e8f0cf8-e670-4b5e-b2bc-73e061e3184c") ICoreWebView2_2 : ICoreWebView2 {
    M(add_WebResourceResponseReceived) M(remove_WebResourceResponseReceived) M(NavigateWithWebResourceRequest) M(add_DOMContentLoaded) M(remove_DOMContentLoaded)
    M(CookieManager, ICoreWebView2CookieManager **)
    M(Environment)
};
struct DECLSPEC_UUID("177cd9e7-b6f5-451a-94a0-5d7a3a4c4141") ICoreWebView2CookieManager : IUnknown {
    M(CreateCookie, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, ICoreWebView2Cookie **)
    M(CopyCookie) M(GetCookies)
    M(AddOrUpdateCookie, ICoreWebView2Cookie *)
    M(DeleteCookie) M(DeleteCookies) M(DeleteCookiesWithDomainAndPath) M(DeleteAllCookies)
};
struct DECLSPEC_UUID("ad26d6be-1486-43e6-bf87-a2034006ca21") ICoreWebView2Cookie : IUnknown {
    M(Name) M(Value) M(SetValue) M(Domain) M(Path) M(Expires) M(SetExpires) M(IsHttpOnly)
    M(SetIsHttpOnly, BOOL)
    M(SameSite) M(SetSameSite) M(IsSecure)
    M(SetIsSecure, BOOL)
    M(IsSession)
};
struct DECLSPEC_UUID("a0d6df20-3b92-416d-aa0c-437a9c727857") ICoreWebView2_3 : ICoreWebView2_2 {
    M(TrySuspend) M(Resume) M(IsSuspended) M(SetVirtualHostNameToFolderMapping) M(ClearVirtualHostNameToFolderMapping)
};
struct DECLSPEC_UUID("20d02d59-6df2-42dc-bd06-f98a694b1302") ICoreWebView2_4 : ICoreWebView2_3 {
    M(add_FrameCreated) M(remove_FrameCreated)
    M(add_DownloadStarting, ICoreWebView2DownloadStartingEventHandler *, INT64 *)
    M(remove_DownloadStarting)
};
struct DECLSPEC_UUID("e562e4f0-d7fa-43ac-8d71-c05150499f00") ICoreWebView2Settings : IUnknown {
    M(IsScriptEnabled)
    M(SetIsScriptEnabled, BOOL)
    M(IsWebMessageEnabled) M(SetIsWebMessageEnabled) M(AreDefaultScriptDialogsEnabled) M(SetAreDefaultScriptDialogsEnabled) M(IsStatusBarEnabled)
    M(SetIsStatusBarEnabled, BOOL)
    M(AreDevToolsEnabled)
    M(SetAreDevToolsEnabled, BOOL)
    M(AreDefaultContextMenusEnabled)
    M(SetAreDefaultContextMenusEnabled, BOOL)
    M(AreHostObjectsAllowed)
    M(SetAreHostObjectsAllowed, BOOL)
    M(IsZoomControlEnabled)
    M(SetIsZoomControlEnabled, BOOL)
    M(IsBuiltInErrorPageEnabled) M(SetIsBuiltInErrorPageEnabled)
};
struct DECLSPEC_UUID("ee9a0f68-f46c-4e32-ac23-ef8cac224d2a") ICoreWebView2Settings2 : ICoreWebView2Settings {
    M(UserAgent) M(SetUserAgent)
};
struct DECLSPEC_UUID("fdb5ab74-af33-4854-84f0-0a631deb5eba") ICoreWebView2Settings3 : ICoreWebView2Settings2 {
    M(AreBrowserAcceleratorKeysEnabled) M(SetAreBrowserAcceleratorKeysEnabled)
};
struct DECLSPEC_UUID("cb56846c-4168-4d53-b04f-03b6d6796ff2") ICoreWebView2Settings4 : ICoreWebView2Settings3 {
    M(IsPasswordAutosaveEnabled) M(SetIsPasswordAutosaveEnabled) M(IsGeneralAutofillEnabled) M(SetIsGeneralAutofillEnabled)
};
struct DECLSPEC_UUID("183e7052-1d03-43a0-ab99-98e043b66b39") ICoreWebView2Settings5 : ICoreWebView2Settings4 {
    M(IsPinchZoomEnabled)
    M(SetIsPinchZoomEnabled, BOOL)
};
struct DECLSPEC_UUID("11cb3acd-9bc8-43b8-83bf-f40753714f87") ICoreWebView2Settings6 : ICoreWebView2Settings5 {
    M(IsSwipeNavigationEnabled)
    M(SetIsSwipeNavigationEnabled, BOOL)
};
struct DECLSPEC_UUID("9adbe429-f36d-432b-9ddc-f8881fbd76e3") ICoreWebView2NavigationStartingEventHandler : IUnknown {
    M(Invoke, ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *)
};
struct DECLSPEC_UUID("5b495469-e119-438a-9b18-7604f25f2e49") ICoreWebView2NavigationStartingEventArgs : IUnknown {
    M(Uri, LPWSTR *)
    M(IsUserInitiated) M(IsRedirected) M(RequestHeaders) M(Cancel)
    M(SetCancel, BOOL)
    M(NavigationId)
};
struct DECLSPEC_UUID("57213f19-00e6-49fa-8e07-898ea01ecbd2") ICoreWebView2WebMessageReceivedEventHandler : IUnknown {
    M(Invoke, ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *)
};
struct DECLSPEC_UUID("0f99a40c-e962-4207-9e92-e3d542eff849") ICoreWebView2WebMessageReceivedEventArgs : IUnknown {
    M(Source) M(WebMessageAsJson)
    M(TryGetWebMessageAsString, LPWSTR *)
};
struct DECLSPEC_UUID("d4c185fe-c81c-4989-97af-2d3fa7ab5651") ICoreWebView2NewWindowRequestedEventHandler : IUnknown {
    M(Invoke, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *)
};
struct DECLSPEC_UUID("34acb11c-fc37-4418-9132-f9c21d1eafb9") ICoreWebView2NewWindowRequestedEventArgs : IUnknown {
    M(Uri, LPWSTR *)
    M(SetNewWindow) M(NewWindow)
    M(SetHandled, BOOL)
    M(Handled) M(IsUserInitiated) M(GetDeferral) M(WindowFeatures)
};
struct DECLSPEC_UUID("efedc989-c396-41ca-83f7-07f845a55724") ICoreWebView2DownloadStartingEventHandler : IUnknown {
    M(Invoke, ICoreWebView2 *, ICoreWebView2DownloadStartingEventArgs *)
};
struct DECLSPEC_UUID("e99bbe21-43e9-4544-a732-282764eafa60") ICoreWebView2DownloadStartingEventArgs : IUnknown {
    M(DownloadOperation) M(Cancel)
    M(SetCancel, BOOL)
    M(ResultFilePath) M(SetResultFilePath) M(Handled) M(SetHandled) M(GetDeferral)
};
struct DECLSPEC_UUID("ab00b74c-15f1-4646-80e8-e76341d25d71") ICoreWebView2WebResourceRequestedEventHandler : IUnknown {
    M(Invoke, ICoreWebView2 *, ICoreWebView2WebResourceRequestedEventArgs *)
};
struct DECLSPEC_UUID("453e667f-12c7-49d4-be6d-ddbe7956f57a") ICoreWebView2WebResourceRequestedEventArgs : IUnknown {
    M(Request, ICoreWebView2WebResourceRequest **)
    M(Response)
    M(SetResponse, IUnknown *)
    M(GetDeferral, ICoreWebView2Deferral **)
    M(ResourceContext)
};
struct DECLSPEC_UUID("97055cd4-512c-4264-8b5f-e3f446cea6a5") ICoreWebView2WebResourceRequest : IUnknown {
    M(Uri, LPWSTR *)
    M(SetUri) M(Method) M(SetMethod) M(Content) M(SetContent)
    M(Headers, ICoreWebView2HttpRequestHeaders **)
};
struct DECLSPEC_UUID("e86cac0e-5523-465c-b536-8fb9fc8c8c60") ICoreWebView2HttpRequestHeaders : IUnknown {
    M(GetHeader, LPCWSTR, LPWSTR *)
    M(GetHeaders) M(Contains) M(SetHeader) M(RemoveHeader) M(GetIterator)
};
struct DECLSPEC_UUID("c10e7f7b-b585-46f0-a623-8befbf3e4ee0") ICoreWebView2Deferral : IUnknown {
    M(Complete)
};
#undef M

extern "C" HRESULT STDAPICALLTYPE CreateCoreWebView2EnvironmentWithOptions(PCWSTR browser, PCWSTR data, ICoreWebView2EnvironmentOptions *, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *);
