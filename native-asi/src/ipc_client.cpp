#include "ipc_client.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <chrono>

namespace leonida::ipc {

PipeClient::~PipeClient() {
    stop();
}

void PipeClient::start(const std::string& plugin_dir, FrameHandler on_frame) {
    if (running_.exchange(true)) return;
    plugin_dir_ = plugin_dir;
    on_frame_ = std::move(on_frame);
    worker_ = std::thread(&PipeClient::io_loop, this);
}

void PipeClient::stop() {
    if (!running_.exchange(false)) return;
    out_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void PipeClient::send_frame(uint8_t opcode, uint32_t corr_id, const std::string& json_payload) {
    if (!running_.load(std::memory_order_relaxed)) return;
    auto raw = encode_json_frame(opcode, corr_id, json_payload);
    std::lock_guard<std::mutex> lk(out_mu_);
    if (out_queue_.size() >= 128) {
        out_queue_.pop_front();
    }
    out_queue_.push_back(std::move(raw));
    out_cv_.notify_one();
}

void PipeClient::maybe_launch_daemon() {
    if (launched_daemon_.exchange(true) || plugin_dir_.empty()) return;
    std::string exe = plugin_dir_ + "\\LeonidaAlive\\leonida-daemon.exe";
    DWORD attr = GetFileAttributesA(exe.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return;

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::string cmd = "\"" + exe + "\"";
    if (CreateProcessA(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

static bool write_all_overlapped(HANDLE hPipe, const uint8_t* data, size_t len, HANDLE hEvent) {
    size_t off = 0;
    while (off < len) {
        OVERLAPPED ov{};
        ov.hEvent = hEvent;
        ResetEvent(hEvent);
        DWORD written = 0;
        BOOL ok = WriteFile(hPipe, data + off, static_cast<DWORD>(len - off), &written, &ov);
        if (!ok) {
            if (GetLastError() == ERROR_IO_PENDING) {
                if (!GetOverlappedResult(hPipe, &ov, &written, TRUE)) return false;
            } else {
                return false;
            }
        }
        if (written == 0) return false;
        off += written;
    }
    return true;
}

static bool read_exact_overlapped(HANDLE hPipe, uint8_t* dst, size_t len, HANDLE hEvent, const std::atomic<bool>& running) {
    size_t off = 0;
    while (off < len && running.load(std::memory_order_relaxed)) {
        OVERLAPPED ov{};
        ov.hEvent = hEvent;
        ResetEvent(hEvent);
        DWORD nread = 0;
        BOOL ok = ReadFile(hPipe, dst + off, static_cast<DWORD>(len - off), &nread, &ov);
        if (!ok) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                while (running.load(std::memory_order_relaxed)) {
                    DWORD w = WaitForSingleObject(hEvent, 100);
                    if (w == WAIT_OBJECT_0) {
                        if (!GetOverlappedResult(hPipe, &ov, &nread, FALSE)) return false;
                        break;
                    }
                    if (w != WAIT_TIMEOUT) return false;
                }
                if (!running.load(std::memory_order_relaxed)) {
                    CancelIoEx(hPipe, &ov);
                    return false;
                }
            } else {
                return false;
            }
        }
        if (nread == 0) return false;
        off += nread;
    }
    return off == len;
}

void PipeClient::io_loop() {
    while (running_.load(std::memory_order_relaxed)) {
        HANDLE hPipe = CreateFileA(
            kPipeName,
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED,
            nullptr
        );
        if (hPipe == INVALID_HANDLE_VALUE) {
            maybe_launch_daemon();
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
            continue;
        }

        HANDLE hReadEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE hWriteEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!hReadEv || !hWriteEv) {
            if (hReadEv) CloseHandle(hReadEv);
            if (hWriteEv) CloseHandle(hWriteEv);
            CloseHandle(hPipe);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }

        connected_.store(true, std::memory_order_relaxed);
        std::atomic<bool> session_alive{true};

        // Send initial HELLO_ASI
        send_frame(OP_HELLO_ASI, 1, R"({"plugin":"LeonidaAlive","abi":"1.7","build":"1.0.2.1"})");

        std::thread writer_thr([&]() {
            while (running_.load(std::memory_order_relaxed) && session_alive.load(std::memory_order_relaxed)) {
                std::vector<uint8_t> pkt;
                {
                    std::unique_lock<std::mutex> lk(out_mu_);
                    out_cv_.wait_for(lk, std::chrono::milliseconds(150), [&]() {
                        return !out_queue_.empty() || !running_.load() || !session_alive.load();
                    });
                    if (!running_.load() || !session_alive.load()) break;
                    if (out_queue_.empty()) continue;
                    pkt = std::move(out_queue_.front());
                    out_queue_.pop_front();
                }
                if (!write_all_overlapped(hPipe, pkt.data(), pkt.size(), hWriteEv)) {
                    session_alive.store(false);
                    break;
                }
            }
        });

        while (running_.load(std::memory_order_relaxed) && session_alive.load(std::memory_order_relaxed)) {
            uint8_t hdr[kFrameHeaderSize]{};
            if (!read_exact_overlapped(hPipe, hdr, kFrameHeaderSize, hReadEv, running_)) {
                break;
            }
            uint32_t len = read_u32_le(hdr);
            if (len > kMaxFramePayload) break;
            Frame f;
            f.opcode = hdr[4];
            f.corr_id = read_u32_le(hdr + 5);
            f.payload.resize(len);
            if (len > 0 && !read_exact_overlapped(hPipe, f.payload.data(), len, hReadEv, running_)) {
                break;
            }
            if (on_frame_) {
                on_frame_(f);
            }
        }

        session_alive.store(false);
        out_cv_.notify_all();
        CancelIoEx(hPipe, nullptr);
        if (writer_thr.joinable()) writer_thr.join();

        connected_.store(false, std::memory_order_relaxed);
        CloseHandle(hReadEv);
        CloseHandle(hWriteEv);
        CloseHandle(hPipe);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
}

} // namespace leonida::ipc
