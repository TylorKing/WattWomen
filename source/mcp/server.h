// The Model Context Protocol server: an AI's way to the meter and to saved logs.
// Answers are short plain-text tables, to cost the AI little. Nothing is ever
// written to the meter.
#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "../core/annotations.h"
#include "../core/protocol.h"
#include "../core/session.h"
#include "link.h"

namespace um::mcp {

struct Arguments;  // of one tool call

class Server {
public:
    explicit Server(std::unique_ptr<Link> link);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // One JSON-RPC message in, the reply out. Notifications get none.
    std::optional<std::string> handle(std::string_view message);

private:
    enum class State { Idle, Connecting, Connected, Lost };
    // The readings a question is about: the recording, or a saved log.
    struct Data {
        History history;
        Annotations marks;
        std::string title;
    };

    std::string call(const std::string& tool, const Arguments& arguments);
    std::string scan(const Arguments& arguments);
    std::string connect(const Arguments& arguments);
    std::string disconnect();
    std::string status();
    std::string statistics(const Arguments& arguments);
    std::string series(const Arguments& arguments);
    std::string mark(const Arguments& arguments);
    std::string save(const Arguments& arguments);

    Data data(const Arguments& arguments);
    void on_data(const std::vector<std::uint8_t>& bytes);
    void on_lost(std::string error);

    std::mutex mutex_;  // guards everything the meter's threads touch
    std::condition_variable changed_;
    State state_ = State::Idle;
    std::string lost_;
    Device device_;
    FrameAssembler assembler_;
    ReportGate gate_;
    Session session_;
    Annotations marks_;
    std::vector<Device> found_;  // by the last scan
    std::unique_ptr<Link> link_;
};

}  // namespace um::mcp
