#include "webview.h"
#include "log.h"
#include <objbase.h>
#include <shlwapi.h>
#include <cstdio>
#include <WebView2.h>

namespace {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const wchar_t* s, int len) {
    if (!s || len <= 0) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s, len, nullptr, 0, nullptr, nullptr);
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, len, &out[0], n, nullptr, nullptr);
    return out;
}


#define KYN_COM_IMPL(Iface)                                                              \
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref_); } \
    ULONG STDMETHODCALLTYPE Release() override {                                          \
        LONG r = InterlockedDecrement(&ref_);                                            \
        if (r == 0) delete this;                                                         \
        return (ULONG)r;                                                                 \
    }                                                                                    \
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {         \
        if (!ppv) return E_POINTER;                                                      \
        if (riid == IID_IUnknown || riid == IID_##Iface) {                           \
            *ppv = static_cast<Iface*>(this);                                            \
            AddRef();                                                                    \
            return S_OK;                                                                 \
        }                                                                                \
        *ppv = nullptr;                                                                  \
        return E_NOINTERFACE;                                                            \
    }                                                                                    \
    LONG ref_ = 1;

struct EnvCompletedHandler : ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
    std::function<HRESULT(HRESULT, ICoreWebView2Environment*)> fn;
    KYN_COM_IMPL(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
    virtual ~EnvCompletedHandler() = default;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        return fn ? fn(hr, env) : S_OK;
    }
};

struct ControllerCompletedHandler : ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    std::function<HRESULT(HRESULT, ICoreWebView2Controller*)> fn;
    KYN_COM_IMPL(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
    virtual ~ControllerCompletedHandler() = default;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* c) override {
        return fn ? fn(hr, c) : S_OK;
    }
};

struct MessageReceivedHandler : ICoreWebView2WebMessageReceivedEventHandler {
    std::function<HRESULT(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*)> fn;
    KYN_COM_IMPL(ICoreWebView2WebMessageReceivedEventHandler)
    virtual ~MessageReceivedHandler() = default;
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        return fn ? fn(sender, args) : S_OK;
    }
};

struct NavigationCompletedHandler : ICoreWebView2NavigationCompletedEventHandler {
    std::function<HRESULT(HRESULT, ICoreWebView2NavigationCompletedEventArgs*)> fn;
    KYN_COM_IMPL(ICoreWebView2NavigationCompletedEventHandler)
    virtual ~NavigationCompletedHandler() = default;
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2NavigationCompletedEventArgs* args) override {
        (void)sender;
        HRESULT hr = S_OK;
        return fn ? fn(hr, args) : S_OK;
    }
};

struct CaptureCompletedHandler : ICoreWebView2CapturePreviewCompletedHandler {
    IStream* stream = nullptr;
    KYN_COM_IMPL(ICoreWebView2CapturePreviewCompletedHandler)
    virtual ~CaptureCompletedHandler() = default;
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr) override {
        KLog("CaptureCompleted hr=" + std::to_string((long)hr));
        if (stream) {
            stream->Release();
            stream = nullptr;
        }
        return S_OK;
    }
};

}  // namespace

bool WebView::Init(HWND hwnd, const std::wstring& exeDir, const std::wstring& webDir,
                   const std::wstring& userDataDir, MessageCallback onMessage) {
    hwnd_ = hwnd;
    webDir_ = webDir;
    onMessage_ = std::move(onMessage);

    HMODULE mod = LoadLibraryW((exeDir + L"\\WebView2Loader.dll").c_str());
    if (!mod) {
        MessageBoxW(hwnd, L"找不到 WebView2Loader.dll（应与 kyn.exe 位于同一目录）", L"Kyn", MB_ICONERROR);
        return false;
    }
    using PFN_CreateEnv = HRESULT(STDAPICALLTYPE*)(
        PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
    auto createEnv = (PFN_CreateEnv)GetProcAddress(mod, "CreateCoreWebView2EnvironmentWithOptions");
    if (!createEnv) {
        MessageBoxW(hwnd, L"WebView2Loader.dll 缺少 CreateCoreWebView2EnvironmentWithOptions", L"Kyn", MB_ICONERROR);
        return false;
    }

    auto* handler = new EnvCompletedHandler();
    handler->fn = [this](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
        if (FAILED(hr) || !env) {
            MessageBoxW(hwnd_,
                        L"WebView2 初始化失败。请确认系统已安装 Microsoft Edge WebView2 Runtime。",
                        L"Kyn", MB_ICONERROR);
            PostQuitMessage(1);
            return S_OK;
        }
        OnEnvironmentReady(env);
        return S_OK;
    };
    HRESULT hr = createEnv(nullptr, userDataDir.c_str(), nullptr, handler);
    KLog("createEnv hr=" + std::to_string((long)hr));
    handler->Release();
    if (FAILED(hr)) {
        MessageBoxW(hwnd_, L"创建 WebView2 环境失败（可能未安装 WebView2 Runtime）", L"Kyn", MB_ICONERROR);
        return false;
    }
    return true;
}

void WebView::OnEnvironmentReady(ICoreWebView2Environment* env) {
    KLog("OnEnvironmentReady");
    auto* h = new ControllerCompletedHandler();
    h->fn = [this](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
        if (FAILED(hr) || !c) {
            MessageBoxW(hwnd_, L"创建 WebView2 窗口控制器失败", L"Kyn", MB_ICONERROR);
            PostQuitMessage(1);
            return S_OK;
        }
        OnControllerReady(c);
        return S_OK;
    };
    env->CreateCoreWebView2Controller(hwnd_, h);
    h->Release();
}

void WebView::OnControllerReady(ICoreWebView2Controller* controller) {
    KLog("OnControllerReady");
    // Keep our own reference: after the completion handler returns, WebView2
    // may drop the controller it passed in. Without AddRef controller_ dangles
    // and the next put_Bounds (WM_SIZE) crashes the process.
    controller->AddRef();
    if (controller_) controller_->Release();
    controller_ = controller;
    ICoreWebView2* wv = nullptr;
    if (FAILED(controller_->get_CoreWebView2(&wv)) || !wv) return;
    webview_ = wv;

    ICoreWebView2Settings* st = nullptr;
    if (SUCCEEDED(webview_->get_Settings(&st)) && st) {
        st->put_IsStatusBarEnabled(FALSE);
        st->put_AreDefaultContextMenusEnabled(FALSE);
        st->put_AreDevToolsEnabled(TRUE);
        st->put_IsZoomControlEnabled(FALSE);
        st->put_IsWebMessageEnabled(TRUE);
        st->Release();
    }

    auto* mh = new MessageReceivedHandler();
    mh->fn = [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
        LPWSTR json = nullptr;
        if (SUCCEEDED(args->get_WebMessageAsJson(&json)) && json) {
            std::string msg = WideToUtf8(json, (int)wcslen(json));
            // Position updates arrive ~20x per second: don't write them to the debug log.
            if (msg.find("\"t\":\"pos\"") == std::string::npos) KLog("WebMessage in: " + msg.substr(0, 200));
            if (onMessage_) onMessage_(msg);
            CoTaskMemFree(json);
        }
        return S_OK;
    };
    EventRegistrationToken tok{};
    webview_->add_WebMessageReceived(mh, &tok);
    mh->Release();

    auto* nh = new NavigationCompletedHandler();
    nh->fn = [this](HRESULT hr, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
        BOOL ok = FALSE;
        COREWEBVIEW2_WEB_ERROR_STATUS st = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
        if (args) {
            args->get_IsSuccess(&ok);
            args->get_WebErrorStatus(&st);
        }
        KLog("NavigationCompleted hr=" + std::to_string((long)hr) + " success=" + std::to_string((int)ok) +
             " status=" + std::to_string((int)st));
        return S_OK;
    };
    EventRegistrationToken ntok{};
    webview_->add_NavigationCompleted(nh, &ntok);
    nh->Release();

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    controller_->put_Bounds(rc);
    controller_->put_IsVisible(TRUE);
    BOOL vis = FALSE;
    controller_->get_IsVisible(&vis);
    KLog("Controller visible=" + std::to_string((int)vis) + " hwndVisible=" +
         std::to_string((int)IsWindowVisible(hwnd_)) + " client=" + std::to_string(rc.right) + "x" + std::to_string(rc.bottom) +
         " hwnd=" + std::to_string((unsigned long long)(size_t)hwnd_));

    // SetVirtualHostNameToFolderMapping lives on ICoreWebView2_3.
    ICoreWebView2_3* wv3 = nullptr;
    HRESULT hr = webview_->QueryInterface(IID_ICoreWebView2_3, (void**)&wv3);
    if (SUCCEEDED(hr) && wv3) {
        hr = wv3->SetVirtualHostNameToFolderMapping(
            L"kyn.local", webDir_.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
        wv3->Release();
        if (FAILED(hr)) {
            wchar_t buf[256];
            swprintf(buf, 256, L"映射本地页面目录失败 (0x%08lX): %ls", (unsigned long)hr, webDir_.c_str());
            MessageBoxW(hwnd_, buf, L"Kyn", MB_ICONERROR);
        }
        HRESULT nhr = webview_->Navigate(L"https://kyn.local/index.html");
        KLog("Navigate hr=" + std::to_string((long)nhr) + " webDir=" + std::string(webDir_.begin(), webDir_.end()));
    } else {
        MessageBoxW(hwnd_, L"当前 WebView2 Runtime 版本过旧（缺少虚拟域名映射接口）。", L"Kyn", MB_ICONERROR);
        PostQuitMessage(1);
        return;
    }
    ready_ = true;
}

void WebView::PostJsonDirect(const std::string& json) {
    if (!webview_) return;
    std::wstring w = Utf8ToWide(json);
    webview_->PostWebMessageAsJson(w.c_str());
}

bool WebView::ExecuteScript(const std::wstring& js) {
    if (!webview_) return false;
    HRESULT hr = webview_->ExecuteScript(js.c_str(), nullptr);
    KLog("ExecuteScript hr=" + std::to_string((long)hr));
    return SUCCEEDED(hr);
}

void WebView::CapturePreview(const std::wstring& pngPath) {
    if (!webview_) return;
    IStream* stream = nullptr;
    HRESULT hr = SHCreateStreamOnFileEx(pngPath.c_str(),
                                        STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
                                        FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &stream);
    KLog("CapturePreview stream hr=" + std::to_string((long)hr));
    if (FAILED(hr) || !stream) return;
    auto* h = new CaptureCompletedHandler();
    h->stream = stream;
    HRESULT hr2 = webview_->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream, h);
    KLog("CapturePreview call hr=" + std::to_string((long)hr2));
    h->Release();
}

void WebView::Resize(int w, int h) {
    if (!ready_ || !controller_) return;
    RECT rc{0, 0, w, h};
    controller_->put_Bounds(rc);
}

void WebView::Close() {
    KLog("WebView::Close controller=" + std::to_string((unsigned long long)(size_t)controller_) +
         " webview=" + std::to_string((unsigned long long)(size_t)webview_));
    ready_ = false;
    if (controller_) {
        controller_->Close();
        KLog("controller closed");
        controller_->Release();
        controller_ = nullptr;
    }
    if (webview_) {
        webview_->Release();
        webview_ = nullptr;
    }
    KLog("WebView::Close done");
}