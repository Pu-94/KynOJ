#pragma once
#include <string>
#include <memory>

// Authoritative LAN server for the KYN exam room: room state, seating, contest
// timer, scoreboard and local judging (g++). Runs its own network + judge threads.
class Server {
public:
    Server();
    ~Server();

    bool Start(int port, const std::wstring& problemsDir, const std::wstring& workDir,
               const std::wstring& gppPath, std::string& err);
    void Stop();
    bool Running() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};