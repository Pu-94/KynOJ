#include "client.h"
#include "net.h"
#include "json.hpp"

#include <algorithm>
#include <vector>

using json = nlohmann::json;

Client::~Client() { Disconnect(); }

void Client::Connect(const std::string& ip, int port, const std::string& name, MsgCallback onMsg) {
    EnsureWinsock();
    Disconnect();
    stop_ = false;
    connected_ = false;
    onMsg_ = std::move(onMsg);
    th_ = std::thread(&Client::Run, this, ip, port, name);
}

void Client::Disconnect() {
    stop_ = true;
    SOCKET s = INVALID_SOCKET;
    {
        std::lock_guard<std::mutex> lk(m_);
        s = sock_;
    }
    if (s != INVALID_SOCKET) {
        shutdown(s, SD_BOTH);
        closesocket(s);
        std::lock_guard<std::mutex> lk(m_);
        if (sock_ == s) sock_ = INVALID_SOCKET;
    }
    if (th_.joinable()) th_.join();
    connected_ = false;
}

void Client::Send(const std::string& jsonLine) {
    std::lock_guard<std::mutex> lk(m_);
    if (sock_ == INVALID_SOCKET) return;
    std::string line = jsonLine;
    line += '\n';
    SendAll(sock_, line);
}

void Client::Run(std::string ip, int port, std::string name) {
    auto notify = [this](const json& j) {
        if (onMsg_) onMsg_(j.dump());
    };

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        notify({{"t", "_error"}, {"msg", "创建套接字失败"}});
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    bool parsed = InetPtonA(AF_INET, ip.c_str(), &addr.sin_addr) == 1;
    if (!parsed) {
        closesocket(s);
        notify({{"t", "_error"}, {"msg", "IP 地址格式不正确：" + ip}});
        return;
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    connect(s, (sockaddr*)&addr, sizeof(addr));
    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(s, &wfds);
    timeval tv{4, 0};
    int sel = select(0, nullptr, &wfds, nullptr, &tv);
    int soerr = 0;
    int slen = sizeof(soerr);
    getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &slen);
    if (sel <= 0 || soerr != 0) {
        closesocket(s);
        if (!stop_) notify({{"t", "_error"}, {"msg", "无法连接到 " + ip + ":" + std::to_string(port)}});
        return;
    }
    nb = 0;
    ioctlsocket(s, FIONBIO, &nb);
    {
        std::lock_guard<std::mutex> lk(m_);
        if (stop_) {
            closesocket(s);
            return;
        }
        sock_ = s;
    }
    connected_ = true;
    Send(json({{"t", "hello"}, {"name", name}}).dump());

    std::string buf;
    bool dropped = false;
    while (!stop_) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        timeval tv2{0, 100000};
        int r = select(0, &rfds, nullptr, nullptr, &tv2);
        if (r < 0) {
            dropped = true;
            break;
        }
        if (r == 0) continue;
        char tmp[8192];
        int n = recv(s, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buf.append(tmp, (size_t)n);
            for (;;) {
                size_t pos = buf.find('\n');
                if (pos == std::string::npos) break;
                std::string line = buf.substr(0, pos);
                buf.erase(0, pos + 1);
                if (!line.empty() && onMsg_) onMsg_(line);
            }
        } else if (n == 0) {
            dropped = true;
            break;
        } else {
            int e = WSAGetLastError();
            if (e != WSAEWOULDBLOCK) {
                dropped = true;
                break;
            }
        }
    }
    {
        std::lock_guard<std::mutex> lk(m_);
        if (sock_ == s) sock_ = INVALID_SOCKET;
    }
    closesocket(s);
    connected_ = false;
    if (!stop_ && dropped) {
        notify({{"t", "_disconnect"}, {"msg", "与服务器的连接已断开"}});
    }
}