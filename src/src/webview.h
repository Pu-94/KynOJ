#pragma once
#include <windows.h>
#include <string>
#include <functional>

struct ICoreWebView2Controller;
struct ICoreWebView2;
struct ICoreWebView2Environment;

// Thin wrapper around a WebView2 controller hosted in a plain Win32 window.
// All methods must be called on the UI thread.
class WebView {
public:
    using MessageCallback = std::function<void(const std::string&)>;

    // Loads WebView2Loader.dll from exeDir and starts creating the environment.
    bool Init(HWND hwnd, const std::wstring& exeDir, const std::wstring& webDir,
              const std::wstring& userDataDir, MessageCallback onMessage);

    void PostJsonDirect(const std::string& json);  // UI thread only
    bool ExecuteScript(const std::wstring& js);    // UI thread only
    void CapturePreview(const std::wstring& pngPath);  // async PNG of the web view
    void Resize(int w, int h);
    void Close();

private:
    HWND hwnd_ = nullptr;
    ICoreWebView2Controller* controller_ = nullptr;
    ICoreWebView2* webview_ = nullptr;
    MessageCallback onMessage_;
    std::wstring webDir_;
    bool ready_ = false;

    void OnEnvironmentReady(ICoreWebView2Environment* env);
    void OnControllerReady(ICoreWebView2Controller* controller);
};