#pragma once
#include <winsock2.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// Network client: one background thread owns a blocking TCP socket, frames
// newline-delimited JSON and forwards raw lines to a callback.
class Client {
public:
    using MsgCallback = std::function<void(const std::string&)>;

    Client() = default;
    ~Client();

    void Connect(const std::string& ip, int port, const std::string& name, MsgCallback onMsg);
    void Send(const std::string& jsonLine);
    void Disconnect();
    bool Connected() const { return connected_.load(); }

private:
    void Run(std::string ip, int port, std::string name);

    std::thread th_;
    std::mutex m_;
    SOCKET sock_ = INVALID_SOCKET;
    std::atomic<bool> stop_{false};
    std::atomic<bool> connected_{false};
    MsgCallback onMsg_;
};