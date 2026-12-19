#include "server.h"
#include "net.h"
#include "json.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

using json = nlohmann::json;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

const int kSeatCols = 5;
const int kSeatRows = 4;
const int kNumSeats = kSeatCols * kSeatRows;

float SeatX(int seat) { return -8.0f + (float)(seat % kSeatCols) * 4.0f; }
float SeatZ(int seat) { return -4.5f + (float)(seat / kSeatCols) * 3.0f; }

std::string ReadAll(const std::wstring& path) {
    std::ifstream ifs(fs::path(path), std::ios::binary);
    if (!ifs) return "";
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::string NormOut(std::string s) {
    std::string out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t e = s.find('\n', i);
        if (e == std::string::npos) e = s.size();
        std::string line = s.substr(i, e - i);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        out += line;
        out += '\n';
        if (e == s.size()) break;
        i = e + 1;
    }
    while (!out.empty() && out.back() == '\n') out.pop_back();
    return out;
}

// Runs a child process with redirected stdio. inFile empty => NUL as stdin.
bool RunProcess(const std::wstring& cmd, const std::wstring& cwd, int timeoutMs,
                const std::wstring& inFile, const std::wstring& outFile, const std::wstring& errFile,
                DWORD& exitCode, bool& timedOut, double& elapsedMs) {
    exitCode = 0;
    timedOut = false;
    elapsedMs = 0;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE hIn = CreateFileW(inFile.empty() ? L"NUL" : inFile.c_str(), GENERIC_READ,
                             FILE_SHARE_READ, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hOut = CreateFileW(outFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hErr = errFile.empty() ? hOut
                                  : CreateFileW(errFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                                &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hIn == INVALID_HANDLE_VALUE || hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE) {
        if (hIn != INVALID_HANDLE_VALUE) CloseHandle(hIn);
        if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
        if (hErr != INVALID_HANDLE_VALUE && hErr != hOut) CloseHandle(hErr);
        return false;
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = hIn;
    si.hStdOutput = hOut;
    si.hStdError = hErr;
    PROCESS_INFORMATION pi{};
    std::wstring cmdBuf = cmd;
    auto t0 = Clock::now();
    BOOL ok = CreateProcessW(nullptr, &cmdBuf[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    if (!ok) {
        CloseHandle(hIn);
        CloseHandle(hOut);
        if (hErr != hOut) CloseHandle(hErr);
        return false;
    }
    DWORD w = WaitForSingleObject(pi.hProcess, (DWORD)timeoutMs);
    if (w == WAIT_TIMEOUT) {
        timedOut = true;
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 1000);
    }
    GetExitCodeProcess(pi.hProcess, &exitCode);
    elapsedMs = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(hIn);
    CloseHandle(hOut);
    if (hErr != hOut) CloseHandle(hErr);
    return true;
}

std::string SanitizeName(std::string n) {
    std::string out;
    for (unsigned char c : n) {
        if (c >= 0x20 && c != 0x7f) out += (char)c;
    }
    if (out.size() > 24) {
        out.resize(24);
        while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back();
        if (!out.empty() && ((unsigned char)out.back() & 0x80)) out.pop_back();
    }
    if (out.empty()) out = "考生";
    return out;
}

float Round3(float v) { return std::round(v * 1000.0f) / 1000.0f; }

// Content fingerprint of problems.json (FNV-1a 64). Using content rather than
// mtime so edits are noticed even on filesystems with coarse timestamp granularity.
uint64_t HashProblemsFile(const std::wstring& path) {
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return 0;
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : data) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    h ^= (uint64_t)data.size() + 0x9e3779b97f4a7c15ULL;
    return h ? h : 1;  // 0 is reserved for "file missing"
}

}  // namespace

struct SPlayer {
    int id = 0;
    SOCKET sock = INVALID_SOCKET;
    std::string name;
    std::string buf;
    float x = -2.0f, y = 0, z = 8.2f, yaw = 0;
    int seat = -1;
    bool dead = false;
    Clock::time_point accepted = Clock::now();
};

struct Job {
    int pid;
    int prob;
    std::string name;
    std::string code;
    std::string probId;   // snapshot taken at submit time so the problem list
    int timeLimitMs = 1000;  // can be hot-reloaded without racing the judge thread
};

struct JResult {
    int pid;
    std::string name;
    int prob;
    std::string verdict;
    int score;
    double timeMs;
    std::string detail;
};

struct Server::Impl {
    SOCKET listen_ = INVALID_SOCKET;
    std::thread th_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> running_{false};
    std::vector<SPlayer> players_;
    int nextId_ = 1;
    int hostId_ = 0;

    std::string phase_ = "lobby";
    int duration_ = 1800;
    Clock::time_point endTime_;
    int lastLeft_ = -1;
    json problems_ = json::array();
    std::unordered_map<int, std::vector<int>> scores_;
    std::wstring problemsDirW_;
    std::wstring workDirW_;
    std::wstring gppW_;
    uint64_t probHash_ = 0;

    std::wstring ProblemsJsonPath() const {
        return (fs::path(problemsDirW_) / L"problems.json").wstring();
    }

    // Reads + validates problems.json and its test data from disk (server side only;
    // clients receive everything over the wire, so each problem's files can be
    // edited on the server machine at any time).
    bool LoadProblemsFromDisk(json& out, std::string& err) const {
        std::ifstream f{fs::path(ProblemsJsonPath())};
        if (!f) {
            err = "找不到题库文件 problems.json";
            return false;
        }
        json j;
        try {
            f >> j;
        } catch (const std::exception& e) {
            err = std::string("problems.json 解析失败：") + e.what();
            return false;
        }
        if (!j.is_object() || !j.contains("problems") || !j["problems"].is_array()) {
            err = "problems.json 需要形如 {\"problems\":[ ... ]}";
            return false;
        }
        json list = j["problems"];
        if (list.empty()) {
            err = "题库为空，至少需要 1 道题";
            return false;
        }
        for (size_t i = 0; i < list.size(); ++i) {
            const json& it = list[i];
            if (!it.is_object()) {
                err = "第 " + std::to_string(i + 1) + " 题不是对象";
                return false;
            }
            std::string id = it.contains("id") && it["id"].is_string() ? it["id"].get<std::string>() : "";
            if (id.empty()) {
                err = "第 " + std::to_string(i + 1) + " 题缺少 id";
                return false;
            }
            if (!it.contains("title") || !it["title"].is_string() || !it.contains("desc") || !it["desc"].is_string()) {
                err = "题目 " + id + " 缺少 title 或 desc";
                return false;
            }
            if (it.contains("timeLimit") && !it["timeLimit"].is_number()) {
                err = "题目 " + id + " 的 timeLimit 必须是数字（秒）";
                return false;
            }
            std::wstring wid(id.begin(), id.end());
            fs::path pdir = fs::path(problemsDirW_) / wid;
            int pts = 0;
            for (int t = 1;; ++t) {
                std::error_code ec;
                if (!fs::exists(pdir / (std::to_wstring(t) + L".in"), ec)) break;
                if (!fs::exists(pdir / (std::to_wstring(t) + L".out"), ec)) {
                    err = "题目 " + id + " 缺少 " + std::to_string(t) + ".out";
                    return false;
                }
                pts++;
            }
            if (pts == 0) {
                err = "题目 " + id + " 缺少测试数据（problems\\" + id + "\\1.in / 1.out …）";
                return false;
            }
        }
        out = list;
        return true;
    }

    void ApplyProblems(const json& list) {
        problems_ = list;
        for (auto& kv : scores_) kv.second.resize(problems_.size(), 0);
        Broadcast({{"t", "problems"}, {"list", problems_}});
        BroadcastBoard();
    }

    // Re-reads problems.json + test data without restarting the server.
    bool ReloadProblems(bool announce) {
        probHash_ = HashProblemsFile(ProblemsJsonPath());
        json list;
        std::string err;
        if (!LoadProblemsFromDisk(list, err)) {
            SendTo(hostId_, {{"t", "toast"}, {"msg", "题库重载失败：" + err}});
            return false;
        }
        if (list != problems_) {
            ApplyProblems(list);
            SendTo(hostId_, {{"t", "toast"}, {"msg", "题库已更新：共 " + std::to_string(problems_.size()) + " 题"}});
        } else if (announce) {
            SendTo(hostId_, {{"t", "toast"}, {"msg", "题库无变化：共 " + std::to_string(problems_.size()) + " 题"}});
        }
        return true;
    }

    // Judge thread
    std::thread jth_;
    std::mutex jm_;
    std::condition_variable jcv_;
    std::vector<Job> jobs_;
    bool jstop_ = false;
    std::mutex rm_;
    std::vector<JResult> results_;
    int seq_ = 0;

    // ---------- helpers ----------
    SPlayer* Find(int id) {
        for (auto& p : players_)
            if (p.id == id) return &p;
        return nullptr;
    }

    void SendJson(SOCKET s, const json& j) {
        if (s == INVALID_SOCKET) return;
        std::string line = j.dump();
        line += '\n';
        SendAll(s, line);
    }

    void SendTo(int id, const json& j) {
        if (auto* p = Find(id)) SendJson(p->sock, j);
    }

    void Broadcast(const json& j, int exceptId = -1) {
        std::string line = j.dump();
        line += '\n';
        for (auto& p : players_) {
            if (p.id == 0 || p.dead || p.id == exceptId || p.sock == INVALID_SOCKET) continue;
            SendAll(p.sock, line);
        }
    }

    int LeftSeconds() const {
        if (phase_ != "running") return 0;
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(endTime_ - Clock::now()).count();
        if (ms <= 0) return 0;
        return (int)((ms + 999) / 1000);
    }

    json BoardRows() const {
        json rows = json::array();
        for (auto& p : players_) {
            if (p.id == 0 || p.dead) continue;
            json sc = json::array();
            int total = 0;
            auto it = scores_.find(p.id);
            for (size_t i = 0; i < problems_.size(); ++i) {
                int v = (it != scores_.end() && i < it->second.size()) ? it->second[i] : 0;
                sc.push_back(v);
                total += v;
            }
            rows.push_back({{"id", p.id}, {"name", p.name}, {"total", total}, {"scores", sc}});
        }
        std::sort(rows.begin(), rows.end(), [](const json& a, const json& b) {
            if (a["total"] != b["total"]) return a["total"].get<int>() > b["total"].get<int>();
            return a["id"].get<int>() < b["id"].get<int>();
        });
        return rows;
    }

    void BroadcastBoard() {
        Broadcast({{"t", "board"}, {"rows", BoardRows()}});
    }

    void BroadcastState() {
        json ps = json::array();
        for (auto& p : players_) {
            if (p.id == 0 || p.dead) continue;
            ps.push_back(json::array({p.id, Round3(p.x), Round3(p.y), Round3(p.z), Round3(p.yaw), p.seat}));
        }
        Broadcast({{"t", "state"}, {"ps", ps}});
    }

    // ---------- connection handling ----------
    void AcceptAll() {
        for (;;) {
            sockaddr_in a{};
            int alen = sizeof(a);
            SOCKET c = accept(listen_, (sockaddr*)&a, &alen);
            if (c == INVALID_SOCKET) break;
            int one = 1;
            setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one));
            SPlayer p;
            p.sock = c;
            p.accepted = Clock::now();
            players_.push_back(std::move(p));
        }
    }

    void MarkDead(SPlayer& p) {
        if (p.dead) return;
        p.dead = true;
    }

    void RemoveDead() {
        bool removed = false;
        for (auto& p : players_) {
            if (p.dead && p.sock != INVALID_SOCKET) {
                closesocket(p.sock);
                p.sock = INVALID_SOCKET;
            }
        }
        for (size_t i = 0; i < players_.size();) {
            SPlayer& p = players_[i];
            bool stale = (p.id == 0 && Clock::now() - p.accepted > std::chrono::seconds(15));
            if (p.dead || stale) {
                if (p.id != 0) {
                    Broadcast({{"t", "leave"}, {"id", p.id}, {"name", p.name}});
                    scores_.erase(p.id);
                    removed = true;
                    if (p.id == hostId_) {
                        hostId_ = 0;
                        for (auto& q : players_)
                            if (q.id != 0 && !q.dead) { hostId_ = q.id; break; }
                        if (hostId_ != 0) Broadcast({{"t", "host"}, {"hostId", hostId_}});
                    }
                }
                players_.erase(players_.begin() + (long)i);
            } else {
                ++i;
            }
        }
        if (removed) BroadcastBoard();
    }

    void ReadPlayer(size_t idx) {
        SPlayer& p = players_[idx];
        char buf[8192];
        int n = recv(p.sock, buf, sizeof(buf), 0);
        if (n > 0) {
            p.buf.append(buf, (size_t)n);
            if (p.buf.size() > 4 * 1024 * 1024) {
                MarkDead(p);
                return;
            }
            for (;;) {
                size_t pos = p.buf.find('\n');
                if (pos == std::string::npos) break;
                std::string line = p.buf.substr(0, pos);
                p.buf.erase(0, pos + 1);
                if (!line.empty()) HandleMessage(idx, line);
                if (players_[idx].dead) break;
            }
        } else if (n == 0) {
            MarkDead(p);
        } else {
            int e = WSAGetLastError();
            if (e != WSAEWOULDBLOCK) MarkDead(p);
        }
    }

    // ---------- game messages ----------
    void HandleHello(SPlayer& p, const json& j) {
        if (p.id != 0) return;
        p.id = nextId_++;
        p.name = SanitizeName(j.value("name", std::string("考生")));
        scores_[p.id] = std::vector<int>(problems_.size(), 0);
        if (hostId_ == 0) hostId_ = p.id;

        json w;
        w["t"] = "welcome";
        w["id"] = p.id;
        w["hostId"] = hostId_;
        w["phase"] = phase_;
        w["duration"] = duration_;
        w["left"] = LeftSeconds();
        w["problems"] = problems_;
        w["board"] = BoardRows();
        json pl = json::array();
        for (auto& q : players_)
            if (q.id != 0 && !q.dead && q.id != p.id) pl.push_back({{"id", q.id}, {"name", q.name}});
        w["players"] = pl;
        SendJson(p.sock, w);

        Broadcast({{"t", "join"}, {"p", {{"id", p.id}, {"name", p.name}}}}, p.id);
    }

    void HandleSit(SPlayer& p, const json& j) {
        int seat = j.value("seat", -1);
        if (seat < 0 || seat >= kNumSeats) {
            SendTo(p.id, {{"t", "sitfail"}, {"msg", "无效的机位"}});
            return;
        }
        for (auto& q : players_) {
            if (q.id != 0 && !q.dead && q.id != p.id && q.seat == seat) {
                SendTo(p.id, {{"t", "sitfail"}, {"msg", "该机位已被占用"}});
                return;
            }
        }
        p.seat = seat;
        p.x = SeatX(seat);
        p.z = SeatZ(seat) + 0.78f;
        p.y = 0;
        p.yaw = 0;
        SendTo(p.id, {{"t", "sitok"}, {"seat", seat}});
    }

    void HandleStand(SPlayer& p) {
        if (p.seat >= 0) {
            p.z = SeatZ(p.seat) + 1.65f;
            p.seat = -1;
        }
        SendTo(p.id, {{"t", "standok"}});
    }

    void StartContest(SPlayer& p, const json& j) {
        if (p.id != hostId_) {
            SendTo(p.id, {{"t", "toast"}, {"msg", "只有房主可以开始比赛"}});
            return;
        }
        if (phase_ == "running") return;
        // Pick up any edits made to problems.json / test data on the server machine.
        probHash_ = HashProblemsFile(ProblemsJsonPath());
        {
            json list;
            std::string err;
            if (!LoadProblemsFromDisk(list, err)) {
                SendTo(p.id, {{"t", "toast"}, {"msg", "无法开始：题库加载失败 — " + err}});
                return;
            }
            if (list != problems_) {
                problems_ = list;
                SendTo(p.id, {{"t", "toast"}, {"msg", "已加载最新题库：共 " + std::to_string(problems_.size()) + " 题"}});
            }
        }
        int dur = j.value("duration", 1800);
        dur = std::max(10, std::min(dur, 4 * 3600));
        duration_ = dur;
        phase_ = "running";
        endTime_ = Clock::now() + std::chrono::seconds(dur);
        lastLeft_ = dur;
        scores_.clear();
        for (auto& q : players_)
            if (q.id != 0) scores_[q.id] = std::vector<int>(problems_.size(), 0);
        json m;
        m["t"] = "contest";
        m["phase"] = "running";
        m["duration"] = dur;
        m["left"] = dur;
        m["problems"] = problems_;
        Broadcast(m);
        BroadcastBoard();
    }

    void FinishContest() {
        if (phase_ != "running") return;
        phase_ = "ended";
        lastLeft_ = -1;
        Broadcast({{"t", "contest"}, {"phase", "ended"}});
        BroadcastBoard();
    }

    void HandleSubmit(SPlayer& p, const json& j) {
        if (phase_ != "running") {
            SendTo(p.id, {{"t", "judgefail"}, {"msg", "当前不在比赛时间内"}});
            return;
        }
        if (p.seat < 0) {
            SendTo(p.id, {{"t", "judgefail"}, {"msg", "请先入座后再提交"}});
            return;
        }
        int prob = j.value("p", -1);
        std::string code = j.value("code", std::string());
        if (prob < 0 || prob >= (int)problems_.size() || code.size() > 256 * 1024) {
            SendTo(p.id, {{"t", "judgefail"}, {"msg", "提交内容无效"}});
            return;
        }
        {
            std::lock_guard<std::mutex> lk(jm_);
            if (jobs_.size() >= 16) {
                SendTo(p.id, {{"t", "judgefail"}, {"msg", "评测队列已满，请稍后再试"}});
                return;
            }
            const json& pr = problems_[prob];
            std::string probId = pr.contains("id") && pr["id"].is_string() ? pr["id"].get<std::string>() : "";
            int tlMs = pr.value("timeLimit", 1) * 1000;
            if (tlMs < 100) tlMs = 1000;
            jobs_.push_back(Job{p.id, prob, p.name, code, probId, tlMs});
        }
        jcv_.notify_one();
        SendTo(p.id, {{"t", "submitok"}, {"p", prob}});
    }

    void HandleMessage(size_t idx, const std::string& line) {
        SPlayer& p = players_[idx];
        json j = json::parse(line, nullptr, false);
        if (j.is_discarded() || !j.is_object()) return;
        std::string t = j.value("t", std::string());
        if (t == "hello") {
            HandleHello(p, j);
            return;
        }
        if (p.id == 0) return;  // must say hello first
        if (t == "pos") {
            p.x = std::max(-11.6f, std::min(11.6f, j.value("x", p.x)));
            p.z = std::max(-8.6f, std::min(8.6f, j.value("z", p.z)));
            p.y = std::max(0.0f, std::min(3.0f, j.value("y", p.y)));
            p.yaw = j.value("yaw", p.yaw);
        } else if (t == "sit") {
            HandleSit(p, j);
        } else if (t == "stand") {
            HandleStand(p);
        } else if (t == "start") {
            StartContest(p, j);
        } else if (t == "end") {
            if (p.id == hostId_) FinishContest();
        } else if (t == "submit") {
            HandleSubmit(p, j);
        } else if (t == "reload") {
            if (p.id != hostId_) {
                SendTo(p.id, {{"t", "toast"}, {"msg", "只有房主可以重载题库"}});
            } else if (phase_ == "running") {
                SendTo(p.id, {{"t", "toast"}, {"msg", "比赛进行中不能重载题库，请先结束本场比赛"}});
            } else {
                ReloadProblems(true);
            }
        }
    }

    // ---------- judge ----------
    JResult Evaluate(const Job& job) {
        JResult res;
        res.pid = job.pid;
        res.name = job.name;
        res.prob = job.prob;
        res.verdict = "WA";
        res.score = 0;
        res.timeMs = 0;
        auto fail = [&](const std::string& v, const std::string& d) {
            res.verdict = v;
            res.detail = d;
            return res;
        };
        if (gppW_.empty()) return fail("CE", "评测机不可用：未找到 g++");
        if (job.prob < 0 || job.prob >= (int)problems_.size()) return fail("CE", "无效题目");
        if (job.probId.empty()) return fail("CE", "无效题目");
        std::wstring probId(job.probId.begin(), job.probId.end());
        int tlMs = job.timeLimitMs > 0 ? job.timeLimitMs : 1000;

        std::error_code ec;
        fs::create_directories(fs::path(workDirW_), ec);
        std::wstring tag = std::to_wstring(job.pid) + L"_" + std::to_wstring(++seq_);
        fs::path jd = fs::path(workDirW_) / tag;
        fs::create_directories(jd, ec);
        std::wstring src = (jd / L"main.cpp").wstring();
        std::wstring exe = (jd / L"main.exe").wstring();
        {
            std::ofstream ofs(fs::path(src), std::ios::binary | std::ios::trunc);
            ofs.write(job.code.data(), (std::streamsize)job.code.size());
        }

        std::wstring cmd = L"\"" + gppW_ + L"\" -O2 -std=c++17 -pipe -o \"" + exe + L"\" \"" + src + L"\"";
        std::wstring logf = (jd / L"compile.log").wstring();
        DWORD code = 0;
        bool timedOut = false;
        double ms = 0;
        bool launched = RunProcess(cmd, jd.wstring(), 20000, L"", logf, logf, code, timedOut, ms);
        if (!launched || code != 0) {
            std::string log = ReadAll(logf);
            if (log.size() > 800) log = log.substr(0, 800) + "...";
            return fail("CE", timedOut ? "编译超时" : ("编译错误：\n" + log));
        }

        fs::path pdir = fs::path(problemsDirW_) / fs::path(probId);
        int total = 0, passed = 0;
        double maxMs = 0;
        std::string verdict = "AC";
        std::string firstFail;
        for (int t = 1;; ++t) {
            std::wstring inF = (pdir / (std::to_wstring(t) + L".in")).wstring();
            std::wstring ansF = (pdir / (std::to_wstring(t) + L".out")).wstring();
            if (!fs::exists(fs::path(inF))) break;
            total++;
            std::wstring outF = (jd / (L"out" + std::to_wstring(t) + L".txt")).wstring();
            std::wstring errF = (jd / (L"err" + std::to_wstring(t) + L".txt")).wstring();
            DWORD rc = 0;
            bool to = false;
            double tms = 0;
            bool ok = RunProcess(L"\"" + exe + L"\"", jd.wstring(), tlMs + 300, inF, outF, errF, rc, to, tms);
            if (!ok) {
                if (verdict == "AC") {
                    verdict = "RE";
                    firstFail = "测试点 #" + std::to_string(t) + "：无法启动程序";
                }
                continue;
            }
            if (tms > maxMs) maxMs = tms;
            if (to) {
                if (verdict == "AC") {
                    verdict = "TLE";
                    firstFail = "测试点 #" + std::to_string(t) + "：超出时限 " +
                                std::to_string(tlMs / 1000.0) + "s";
                }
                continue;
            }
            if (rc != 0) {
                if (verdict == "AC") {
                    verdict = "RE";
                    firstFail = "测试点 #" + std::to_string(t) + "：运行时错误（退出码 " + std::to_string(rc) + "）";
                }
                continue;
            }
            std::string got = NormOut(ReadAll(outF));
            std::string want = NormOut(ReadAll(ansF));
            if (got == want) {
                passed++;
            } else if (verdict == "AC") {
                verdict = "WA";
                firstFail = "测试点 #" + std::to_string(t) + "：答案错误";
            }
        }
        if (total == 0) return fail("CE", "题目缺少测试数据");
        res.verdict = verdict;
        res.score = (int)std::lround(100.0 * passed / total);
        res.timeMs = maxMs;
        char buf[256];
        if (passed == total) {
            snprintf(buf, sizeof(buf), "通过全部 %d 个测试点 · 最长用时 %.0f ms", total, maxMs);
        } else {
            snprintf(buf, sizeof(buf), "通过 %d/%d 个测试点 · %s", passed, total, firstFail.c_str());
        }
        res.detail = buf;
        return res;
    }

    void JudgeLoop() {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lk(jm_);
                jcv_.wait(lk, [&] { return jstop_ || !jobs_.empty(); });
                if (jstop_ && jobs_.empty()) return;
                job = std::move(jobs_.front());
                jobs_.erase(jobs_.begin());
            }
            JResult r = Evaluate(job);
            {
                std::lock_guard<std::mutex> lk(rm_);
                results_.push_back(std::move(r));
            }
        }
    }

    void DrainJudgeResults() {
        std::vector<JResult> rs;
        {
            std::lock_guard<std::mutex> lk(rm_);
            rs.swap(results_);
        }
        if (rs.empty()) return;
        for (auto& r : rs) {
            auto it = scores_.find(r.pid);
            if (it != scores_.end() && r.prob >= 0 && r.prob < (int)it->second.size())
                it->second[r.prob] = std::max(it->second[r.prob], r.score);
            json m;
            m["t"] = "judge";
            m["pid"] = r.pid;
            m["name"] = r.name;
            m["p"] = r.prob;
            m["verdict"] = r.verdict;
            m["score"] = r.score;
            m["detail"] = r.detail;
            m["timeMs"] = r.timeMs;
            Broadcast(m);
        }
        BroadcastBoard();
    }

    // ---------- main loop ----------
    void Run() {
        auto lastState = Clock::now();
        auto lastProbCheck = Clock::now();
        while (!stop_) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listen_, &rfds);
            SOCKET maxfd = listen_;
            for (auto& p : players_) {
                if (p.id != 0 || p.sock != INVALID_SOCKET) {
                    if (p.sock != INVALID_SOCKET) {
                        FD_SET(p.sock, &rfds);
                        if (p.sock > maxfd) maxfd = p.sock;
                    }
                }
            }
            timeval tv{0, 20000};
            int r = select(0, &rfds, nullptr, nullptr, &tv);
            if (r > 0) {
                if (FD_ISSET(listen_, &rfds)) AcceptAll();
                for (size_t i = 0; i < players_.size(); ++i) {
                    SPlayer& p = players_[i];
                    if (p.dead || p.sock == INVALID_SOCKET) continue;
                    if (FD_ISSET(p.sock, &rfds)) ReadPlayer(i);
                }
            }
            DrainJudgeResults();
            RemoveDead();

            auto now = Clock::now();
            if (phase_ == "running") {
                int left = LeftSeconds();
                if (left <= 0) {
                    FinishContest();
                } else if (left != lastLeft_) {
                    lastLeft_ = left;
                    Broadcast({{"t", "timer"}, {"left", left}});
                }
            }
            // Hot-reload problems.json when it changes on the server machine.
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastProbCheck).count() >= 500) {
                lastProbCheck = now;
                if (phase_ != "running" && HashProblemsFile(ProblemsJsonPath()) != probHash_) {
                    ReloadProblems(false);
                }
            }
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastState).count() >= 66) {
                lastState = now;
                BroadcastState();
            }
        }
    }
};

Server::Server() = default;
Server::~Server() { Stop(); }

bool Server::Start(int port, const std::wstring& problemsDir, const std::wstring& workDir,
                   const std::wstring& gppPath, std::string& err) {
    EnsureWinsock();
    if (impl_ && impl_->running_) return true;

    auto im = std::make_unique<Impl>();
    fs::path pjson = fs::path(problemsDir) / "problems.json";
    std::ifstream f(pjson);
    if (!f) {
        err = "找不到题库文件：" + pjson.string();
        return false;
    }
    try {
        json j = json::parse(f);
        im->problems_ = j.value("problems", json::array());
    } catch (const std::exception& e) {
        err = std::string("题库 problems.json 解析失败：") + e.what();
        return false;
    }
    if (im->problems_.empty()) {
        err = "题库为空";
        return false;
    }
    im->problemsDirW_ = problemsDir;
    im->workDirW_ = workDir;
    im->gppW_ = gppPath;
    im->probHash_ = HashProblemsFile((fs::path(problemsDir) / L"problems.json").wstring());

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        err = "创建套接字失败";
        return false;
    }
    BOOL opt = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (char*)&opt, sizeof(opt));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((u_short)port);
    if (bind(s, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        err = "端口 " + std::to_string(port) + " 绑定失败（可能已被占用）";
        closesocket(s);
        return false;
    }
    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        err = "监听端口失败";
        closesocket(s);
        return false;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    im->listen_ = s;
    im->stop_ = false;
    im->running_ = true;

    Impl* raw = im.get();
    im->th_ = std::thread([raw] { raw->Run(); });
    im->jth_ = std::thread([raw] { raw->JudgeLoop(); });
    impl_ = std::move(im);
    (void)port;
    return true;
}

void Server::Stop() {
    if (!impl_) return;
    impl_->stop_ = true;
    if (impl_->th_.joinable()) impl_->th_.join();
    {
        std::lock_guard<std::mutex> lk(impl_->jm_);
        impl_->jstop_ = true;
    }
    impl_->jcv_.notify_all();
    if (impl_->jth_.joinable()) impl_->jth_.join();
    if (impl_->listen_ != INVALID_SOCKET) {
        closesocket(impl_->listen_);
        impl_->listen_ = INVALID_SOCKET;
    }
    for (auto& p : impl_->players_)
        if (p.sock != INVALID_SOCKET) closesocket(p.sock);
    impl_->players_.clear();
    impl_->running_ = false;
    impl_.reset();
}

bool Server::Running() const { return impl_ && impl_->running_; }