#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "client.h"
#include "json.hpp"
#include "log.h"
#include "net.h"
#include "server.h"
#include "webview.h"

using json = nlohmann::json;
namespace fs = std::filesystem;

static std::wstring g_logDir;

void KLog(const std::string& line) {
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    std::string dir;
    if (const char* env = getenv("KYN_LOG_DIR")) {
        dir = env;
    } else if (!g_logDir.empty()) {
        dir.assign(g_logDir.begin(), g_logDir.end());
    }
    std::string path = dir.empty() ? std::string("kyn_debug.log") : dir + "\\kyn_debug.log";
    FILE* f = fopen(path.c_str(), "a");
    if (!f) return;
    fprintf(f, "[%llu] %s\n", (unsigned long long)GetTickCount64(), line.c_str());
    fclose(f);
}

static const UINT WM_APP_POST = WM_APP + 1;
static const UINT WM_APP_STEP = WM_APP + 2;

static bool g_captureMode = false;
static std::wstring g_captureDir;

static std::string Base64(const std::string& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, bits = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        bits += 8;
        while (bits >= 0) {
            out.push_back(tbl[(val >> bits) & 0x3F]);
            bits -= 6;
        }
    }
    if (bits > -6) out.push_back(tbl[((val << 8) >> (bits + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

struct App {
    HWND hwnd = nullptr;
    WebView webview;
    Server server;
    Client client;
    std::mutex qmutex;
    std::deque<std::string> queue;
    std::wstring exeDir, webDir, problemsDir, judgeDir, gppPath, userDataDir;
};

static App* g_app = nullptr;

// ---------------------------------------------------------------- paths

static std::wstring ExeDirW() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    fs::path p(std::wstring(buf, n));
    return p.parent_path().wstring();
}

static std::wstring FindUp(const fs::path& start, const std::wstring& rel) {
    fs::path cur = start;
    for (int i = 0; i < 6; ++i) {
        std::error_code ec;
        fs::path cand = cur / rel;
        if (fs::exists(cand, ec)) return fs::weakly_canonical(cand, ec).wstring();
        if (!cur.has_parent_path() || cur.parent_path() == cur) break;
        cur = cur.parent_path();
    }
    return L"";
}

// ---------------------------------------------------------------- UI thread posting

static void PostToUI(const std::string& jsonText) {
    if (!g_app) return;
    {
        std::lock_guard<std::mutex> lk(g_app->qmutex);
        g_app->queue.push_back(jsonText);
    }
    if (g_app->hwnd) PostMessageW(g_app->hwnd, WM_APP_POST, 0, 0);
}

static void HandleWebMessage(const std::string& text) {
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return;
    std::string cmd = j.value("cmd", std::string());
    if (cmd == "log") {
        KLog("JS: " + j.value("msg", std::string()));
        return;
    }
    if (cmd != "send") KLog("cmd=" + cmd);
    if (cmd == "host") {
        int port = std::max(1, std::min(65535, j.value("port", 9527)));
        std::string name = j.value("name", std::string("考生"));
        g_app->client.Disconnect();
        g_app->server.Stop();
        std::string err;
        if (!g_app->server.Start(port, g_app->problemsDir, g_app->judgeDir, g_app->gppPath, err)) {
            PostToUI(json({{"t", "_error"}, {"msg", err}}).dump());
            return;
        }
        g_app->client.Connect("127.0.0.1", port, name,
                              [](const std::string& m) { PostToUI(m); });
    } else if (cmd == "join") {
        std::string ip = j.value("ip", std::string("127.0.0.1"));
        int port = std::max(1, std::min(65535, j.value("port", 9527)));
        std::string name = j.value("name", std::string("考生"));
        g_app->client.Disconnect();
        if (g_app->server.Running()) g_app->server.Stop();
        g_app->client.Connect(ip, port, name, [](const std::string& m) { PostToUI(m); });
    } else if (cmd == "send") {
        if (j.contains("m") && j["m"].is_object()) g_app->client.Send(j["m"].dump());
    } else if (cmd == "leave") {
        g_app->client.Disconnect();
        if (g_app->server.Running()) g_app->server.Stop();
    }
}

// ---------------------------------------------------------------- capture harness (--capture <dir>)

static void RunCaptureStep(int step) {
    App* app = g_app;
    KLog("CaptureStep " + std::to_string(step));
    auto P = [](const wchar_t* n) { return g_captureDir + L"\\" + n; };
    switch (step) {
        case 0: app->webview.CapturePreview(P(L"shot_01_launcher.png")); break;
        case 1: app->webview.ExecuteScript(L"document.getElementById('btn-host').click()"); break;
        case 2: app->webview.CapturePreview(P(L"shot_02_lobby.png")); break;
        case 3: app->webview.ExecuteScript(L"var d=document.getElementById('duration'); d.value='180'; document.getElementById('btn-start').click()"); break;
        case 4: app->webview.CapturePreview(P(L"shot_03_contest.png")); break;
        case 5: app->webview.ExecuteScript(L"window.chrome.webview.postMessage({cmd:'send', m:{t:'sit', seat:2}})"); break;
        case 6: app->webview.CapturePreview(P(L"shot_04_editor.png")); break;
        case 7: {
            static const char* code = "#include <bits/stdc++.h>\nusing namespace std;\nint main(){long long a,b;cin>>a>>b;cout<<a+b<<\"\\n\";return 0;}\n";
            std::string b64 = Base64(code);
            std::wstring js = L"(function(){var t=document.getElementById('ed-text');t.value=atob('";
            js.append(b64.begin(), b64.end());
            js += L"');t.dispatchEvent(new Event('input'));document.getElementById('ed-submit').click();})()";
            app->webview.ExecuteScript(js);
            break;
        }
        case 8: app->webview.CapturePreview(P(L"shot_05_result.png")); break;
        case 9: PostMessageW(app->hwnd, WM_CLOSE, 0, 0); break;
    }
}

// ---------------------------------------------------------------- window proc

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    App* app = g_app;
    switch (msg) {
        case WM_APP_STEP:
            RunCaptureStep((int)wp);
            return 0;
        case WM_SIZE:
            if (app) app->webview.Resize(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_APP_POST: {
            if (!app) return 0;
            std::deque<std::string> batch;
            {
                std::lock_guard<std::mutex> lk(app->qmutex);
                batch.swap(app->queue);
            }
            for (auto& s : batch) app->webview.PostJsonDirect(s);
            return 0;
        }
        case WM_CLOSE:
            KLog("WM_CLOSE");
            if (app) {
                app->client.Disconnect();
                app->server.Stop();
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KLog("WM_DESTROY");
            if (app) app->webview.Close();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- self test

namespace selftest {

struct FakeSock {
    SOCKET s = INVALID_SOCKET;
    std::string buf;

    bool Connect(int port) {
        EnsureWinsock();
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons((u_short)port);
        InetPtonA(AF_INET, "127.0.0.1", &a.sin_addr);
        if (connect(s, (sockaddr*)&a, sizeof(a)) != 0) return false;
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one));
        return true;
    }
    void Send(const json& j) {
        std::string l = j.dump();
        l += '\n';
        SendAll(s, l);
    }
    bool RecvLine(std::string& line, int timeoutMs) {
        ULONGLONG t0 = GetTickCount64();
        for (;;) {
            size_t p = buf.find('\n');
            if (p != std::string::npos) {
                line = buf.substr(0, p);
                buf.erase(0, p + 1);
                return true;
            }
            long long el = (long long)(GetTickCount64() - t0);
            if (el >= timeoutMs) return false;
            fd_set rf;
            FD_ZERO(&rf);
            FD_SET(s, &rf);
            timeval tv{0, (long)(std::min<long long>(50, timeoutMs - el) * 1000)};
            int r = select(0, &rf, nullptr, nullptr, &tv);
            if (r <= 0) continue;
            char tmp[8192];
            int n = recv(s, tmp, sizeof(tmp), 0);
            if (n <= 0) return false;
            buf.append(tmp, (size_t)n);
        }
    }
    // Wait until a message with t == type arrives; buffers others in `pending`.
    bool WaitFor(const std::string& type, json& out, std::vector<json>& pending, int timeoutMs) {
        for (size_t i = 0; i < pending.size(); ++i) {
            if (pending[i].value("t", std::string()) == type) {
                out = pending[i];
                pending.erase(pending.begin() + (long)i);
                return true;
            }
        }
        ULONGLONG t0 = GetTickCount64();
        for (;;) {
            long long el = (long long)(GetTickCount64() - t0);
            if (el >= timeoutMs) return false;
            std::string line;
            if (!RecvLine(line, (int)std::min<long long>(100, timeoutMs - el))) continue;
            json m = json::parse(line, nullptr, false);
            if (m.is_discarded()) continue;
            if (m.value("t", std::string()) == type) {
                out = m;
                return true;
            }
            pending.push_back(m);
        }
    }
    void Close() {
        if (s != INVALID_SOCKET) closesocket(s);
        s = INVALID_SOCKET;
    }
};

static int g_fails = 0;
static void Check(bool ok, const char* what) {
    printf("[%s] %s\n", ok ? " OK " : "FAIL", what);
    fflush(stdout);
    if (!ok) g_fails++;
}

static const char* kCodeA =
    "#include <bits/stdc++.h>\n"
    "using namespace std;\n"
    "int main(){ long long a,b; if(!(cin>>a>>b)) return 0; cout<<a+b<<\"\\n\"; return 0; }\n";
static const char* kCodeB =
    "#include <bits/stdc++.h>\n"
    "using namespace std;\n"
    "int main(){ int n; cin>>n; long long s=0,x; for(int i=0;i<n;i++){cin>>x;s+=x;} cout<<s<<\"\\n\"; }\n";
static const char* kCodeWa =
    "#include <bits/stdc++.h>\n"
    "int main(){ long long a,b; std::cin>>a>>b; std::cout<<a-b<<\"\\n\"; }\n";
static const char* kCodeCe = "int main(){ this is not c++ }\n";

static int Run(const std::wstring& problemsDir, const std::wstring& workDir, const std::wstring& gpp, int port) {
    EnsureWinsock();
    // Test against a private copy of the problem set so we can freely edit it
    // (hot reload / test data changes) without touching the real problems dir.
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path tmpRoot = fs::path(workDir) / L"problems_copy";
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot, ec);
    fs::copy(fs::path(problemsDir), tmpRoot, fs::copy_options::recursive, ec);
    std::wstring pdir = tmpRoot.wstring();

    Server srv;
    std::string err;
    if (!srv.Start(port, pdir, workDir, gpp, err)) {
        printf("server start failed: %s\n", err.c_str());
        return 1;
    }
    printf("server started on port %d\n", port);

    FakeSock host, guest;
    Check(host.Connect(port), "host tcp connect");
    host.Send({{"t", "hello"}, {"name", "Host"}});
    std::vector<json> hp, gp;
    json m;
    Check(host.WaitFor("welcome", m, hp, 3000), "host receives welcome");
    Check(m.value("hostId", 0) == m.value("id", -1), "first player becomes host");

    Check(guest.Connect(port), "guest tcp connect");
    guest.Send({{"t", "hello"}, {"name", "Guest"}});
    Check(guest.WaitFor("welcome", m, gp, 3000), "guest receives welcome");
    int guestId = m.value("id", 0);
    Check(!m["players"].empty() && m["players"][0]["name"] == "Host", "guest sees host in lobby");

    json j;
    Check(host.WaitFor("join", j, hp, 2000) && j["p"]["name"] == "Guest", "host notified of guest join");

    // guest tries to start -> rejected
    guest.Send({{"t", "start"}, {"duration", 60}});
    Check(!guest.WaitFor("contest", j, gp, 500), "non-host cannot start contest");

    host.Send({{"t", "start"}, {"duration", 60}});
    Check(host.WaitFor("contest", j, hp, 2000) && j.value("phase", "") == "running", "contest running after host start");
    Check(guest.WaitFor("contest", j, gp, 2000), "guest receives contest start");

    // position sync
    guest.Send({{"t", "pos"}, {"x", 1.5}, {"y", 0}, {"z", 2.5}, {"yaw", 0.5}});
    bool sawPos = false;
    for (int i = 0; i < 20 && !sawPos; ++i) {
        if (host.WaitFor("state", m, hp, 500)) {
            for (auto& p : m["ps"])
                if (p[0] == guestId && std::abs(p[1].get<double>() - 1.5) < 0.01) sawPos = true;
        }
    }
    Check(sawPos, "state broadcast carries guest position");

    // submission before sitting rejected
    guest.Send({{"t", "submit"}, {"p", 0}, {"code", kCodeA}});
    Check(guest.WaitFor("judgefail", j, gp, 1500), "submit rejected before sitting");

    guest.Send({{"t", "sit"}, {"seat", 3}});
    Check(guest.WaitFor("sitok", j, gp, 1500) && j.value("seat", -1) == 3, "guest sits at seat 3");

    host.Send({{"t", "sit"}, {"seat", 3}});
    Check(host.WaitFor("sitfail", j, hp, 1500), "seat 3 occupied for host");

    // AC on problem A
    guest.Send({{"t", "submit"}, {"p", 0}, {"code", kCodeA}});
    Check(guest.WaitFor("judge", j, gp, 15000), "judge result A arrives");
    Check(j.value("verdict", "") == "AC" && j.value("score", 0) == 100, "problem A accepted, score 100");

    // WA on problem A
    guest.Send({{"t", "submit"}, {"p", 0}, {"code", kCodeWa}});
    Check(guest.WaitFor("judge", j, gp, 15000), "judge result WA arrives");
    Check(j.value("verdict", "") == "WA" && j.value("score", 0) < 100, "wrong answer detected");

    // AC on problem B
    guest.Send({{"t", "submit"}, {"p", 1}, {"code", kCodeB}});
    Check(guest.WaitFor("judge", j, gp, 15000), "judge result B arrives");
    Check(j.value("verdict", "") == "AC" && j.value("score", 0) == 100, "problem B accepted, score 100");

    // CE
    guest.Send({{"t", "submit"}, {"p", 1}, {"code", kCodeCe}});
    Check(guest.WaitFor("judge", j, gp, 15000), "judge result CE arrives");
    Check(j.value("verdict", "") == "CE", "compile error detected");

    // board
    bool boardOk = false;
    for (int i = 0; i < 30 && !boardOk; ++i) {
        if (host.WaitFor("board", m, hp, 500)) {
            for (auto& r : m["rows"])
                if (r["id"] == guestId && r["total"].get<int>() == 200) boardOk = true;
        }
    }
    Check(boardOk, "scoreboard total 200 for guest");

    // host ends contest
    host.Send({{"t", "end"}});
    Check(guest.WaitFor("contest", j, gp, 2000) && j.value("phase", "") == "ended", "host can end contest early");

    // ---- hot reload of problems + test data on the server side ----
    auto writeFile = [](const fs::path& p, const std::string& data) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(data.data(), (std::streamsize)data.size());
    };
    auto readFile = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    const std::string origProblems = readFile(tmpRoot / L"problems.json");
    {
        // Server-side edit: append problem C with its own test point, then reload.
        json pj = json::parse(origProblems);
        pj["problems"].push_back({{"id", "C"}, {"title", "常量"}, {"timeLimit", 1}, {"desc", "输出 5"}});
        writeFile(tmpRoot / L"problems.json", pj.dump(2));
        fs::create_directories(tmpRoot / L"C", ec);
        writeFile(tmpRoot / L"C" / L"1.in", "5\n");
        writeFile(tmpRoot / L"C" / L"1.out", "5\n");

        host.Send({{"t", "reload"}});
        Check(host.WaitFor("problems", m, hp, 3000) && m["list"].size() == 3, "hot reload picks up new problem C");
        Check(guest.WaitFor("problems", m, gp, 3000) && m["list"].size() == 3, "guest receives updated problem list");
    }
    {
        // Restart contest: the new 3-problem list is live, problem C is judgeable.
        host.Send({{"t", "start"}, {"duration", 60}});
        Check(guest.WaitFor("contest", j, gp, 2000) && j.value("phase", "") == "running" && j["problems"].size() == 3,
              "restarted contest carries 3 problems");
        static const char* kCodeC = "#include <iostream>\nint main(){ std::cout << 5 << \"\\n\"; return 0; }\n";
        guest.Send({{"t", "submit"}, {"p", 2}, {"code", kCodeC}});
        Check(guest.WaitFor("judge", j, gp, 15000) && j.value("p", -1) == 2 && j.value("verdict", "") == "AC" &&
                  j.value("score", 0) == 100,
              "new problem C judged AC with server-supplied data");
        bool board100 = false;
        for (int i = 0; i < 300 && !board100; ++i) {
            if (host.WaitFor("board", m, hp, 100)) {
                for (auto& r : m["rows"])
                    if (r["id"] == guestId && r["total"].get<int>() == 100) board100 = true;
            }
        }
        Check(board100, "scoreboard rebuilt for 3 problems (guest 100 after restart)");
    }
    // End again so problems can be edited from the lobby.
    host.Send({{"t", "end"}});
    Check(guest.WaitFor("contest", j, gp, 2000) && j.value("phase", "") == "ended", "contest ends second time");
    {
        // Broken problems.json must be rejected with a message, not crash the server.
        writeFile(tmpRoot / L"problems.json", "{ this is not valid json");
        host.Send({{"t", "reload"}});
        bool toastErr = false;
        for (int i = 0; i < 200 && !toastErr; ++i) {
            if (host.WaitFor("toast", j, hp, 100) && j.value("msg", "").find("失败") != std::string::npos) toastErr = true;
        }
        Check(toastErr, "broken problems.json rejected with error toast");
    }
    // Restore the original problem set on disk: the server should notice by itself.
    writeFile(tmpRoot / L"problems.json", origProblems);
    {
        bool autoOk = false;
        for (int i = 0; i < 60 && !autoOk; ++i) {
            if (guest.WaitFor("problems", m, gp, 150) && m["list"].size() == 2) autoOk = true;
        }
        Check(autoOk, "auto hot reload pushes original 2 problems after file restore");
    }

    // host disconnect -> host transfers
    host.Close();
    Check(guest.WaitFor("host", j, gp, 3000) && j.value("hostId", 0) == guestId, "host transfers on disconnect");

    guest.Close();
    srv.Stop();
    fs::remove_all(tmpRoot, ec);
    printf(g_fails == 0 ? "SELFTEST PASSED\n" : "SELFTEST FAILED (%d)\n", g_fails);
    return g_fails == 0 ? 0 : 1;
}

}  // namespace selftest

// ---------------------------------------------------------------- entry

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int nShow) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool selfTest = false;
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--selftest") == 0) selfTest = true;
        if (wcscmp(argv[i], L"--capture") == 0 && i + 1 < argc) {
            g_captureMode = true;
            g_captureDir = argv[i + 1];
        }
    }
    if (argv) LocalFree(argv);

    g_app = new App();
    App* app = g_app;
    app->exeDir = ExeDirW();
    g_logDir = app->exeDir;

    std::wstring webIndex = FindUp(app->exeDir, L"web\\index.html");
    std::wstring probFile = FindUp(app->exeDir, L"problems\\problems.json");
    std::wstring gpp = FindUp(app->exeDir, L"toolchain\\mingw64\\bin\\g++.exe");
    app->webDir = webIndex.empty() ? L"" : fs::path(webIndex).parent_path().wstring();
    app->problemsDir = probFile.empty() ? L"" : fs::path(probFile).parent_path().wstring();
    app->gppPath = gpp;
    app->judgeDir = (fs::path(app->exeDir) / L"judge_tmp").wstring();
    app->userDataDir = (fs::path(app->exeDir) / L".." / L"udata").lexically_normal().wstring();

    if (selfTest) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        std::wstring logPath = (fs::path(app->exeDir) / L"selftest.log").wstring();
        _wfreopen(logPath.c_str(), L"w", stdout);
        _wfreopen(logPath.c_str(), L"w", stderr);
        setvbuf(stdout, nullptr, _IONBF, 0);
        printf("kyn selftest: web=%ls\nproblems=%ls\ngpp=%ls\n", app->webDir.c_str(), app->problemsDir.c_str(), app->gppPath.c_str());
        int rc = 1;
        if (!app->problemsDir.empty()) rc = selftest::Run(app->problemsDir, app->judgeDir, app->gppPath, 19527);
        return rc;
    }

    if (app->webDir.empty()) {
        MessageBoxW(nullptr, L"找不到 web\\index.html（请保持 kyn.exe 与 web、problems、toolchain 在同一工程目录结构下）", L"Kyn", MB_ICONERROR);
        return 1;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(12, 15, 20));
    wc.lpszClassName = L"KynMainWindow";
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    int w = 1366, h = 860;
    RECT wr{0, 0, w, h};
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    app->hwnd = CreateWindowExW(0, wc.lpszClassName, L"KYN · 3D OI 考场", WS_OVERLAPPEDWINDOW,
                                (sw - ww) / 2, (sh - wh) / 2, ww, wh, nullptr, nullptr, hInst, nullptr);
    if (!app->hwnd) return 1;
    ShowWindow(app->hwnd, nShow);
    UpdateWindow(app->hwnd);

    if (!app->webview.Init(app->hwnd, app->exeDir, app->webDir, app->userDataDir, HandleWebMessage)) {
        return 1;
    }

    if (g_captureMode) {
        CreateDirectoryW(g_captureDir.c_str(), nullptr);
        std::thread([] {
            const int delays[] = {4500, 700, 2500, 700, 2500, 700, 2000, 700, 6000, 1500};
            for (int i = 0; i < 10; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(delays[i]));
                if (!g_app || !g_app->hwnd) break;
                PostMessageW(g_app->hwnd, WM_APP_STEP, i, 0);
            }
        }).detach();
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    app->client.Disconnect();
    app->server.Stop();
    KLog("message loop exited");
    CoUninitialize();
    KLog("bye");
    return 0;
}