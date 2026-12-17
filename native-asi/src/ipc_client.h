#pragma once
#include "../include/ipc_protocol.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace leonida::ipc {

class PipeClient {
public:
    using FrameHandler = std::function<void(const Frame&)>;

    PipeClient() = default;
    ~PipeClient();

    void start(const std::string& plugin_dir, FrameHandler on_frame);
    void stop();

    void send_frame(uint8_t opcode, uint32_t corr_id, const std::string& json_payload);
    bool is_connected() const { return connected_.load(std::memory_order_relaxed); }

private:
    void io_loop();
    void maybe_launch_daemon(bool force_restart = false);
    void kill_stale_daemons(unsigned long keep_pid = 0);

    std::string plugin_dir_;
    FrameHandler on_frame_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> launched_daemon_{false};
    std::atomic<bool> restart_requested_{false};
    unsigned long child_pid_ = 0;
    void* child_proc_ = nullptr;
    int connect_failures_ = 0;

    std::mutex out_mu_;
    std::condition_variable out_cv_;
    std::deque<std::vector<uint8_t>> out_queue_;

    std::thread worker_;
};

} // namespace leonida::ipc
