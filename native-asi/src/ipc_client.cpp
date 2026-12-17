#include "ipc_client.h"
#include "logger.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <chrono>
#include <cstdio>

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
    if (connected_.load(std::memory_order_relaxed)) {
        auto raw = encode_json_frame(OP_SELF_SHUTDOWN, 0, R"({"reason":"asi_shutdown"})");
        std::lock_guard<std::mutex> lk(out_mu_);
        out_queue_.push_back(std::move(raw));
    }
    out_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    if (child_proc_) {
        HANDLE hProc = reinterpret_cast<HANDLE>(child_proc_);
        if (WaitForSingleObject(hProc, 900) == WAIT_TIMEOUT) {
            leonida::log_line("WARN", "leonida-daemon did not exit within 900ms; terminating child pid=%lu", child_pid_);
            TerminateProcess(hProc, 0);
        }
        CloseHandle(hProc);
        child_proc_ = nullptr;
        child_pid_ = 0;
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

void PipeClient::kill_stale_daemons(unsigned long keep_pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32 pe{};
    pe.dwSize = sizeof(pe);
    if (Process32First(snap, &pe)) {
        do {
            if (_stricmp(pe.szExeFile, "leonida-daemon.exe") == 0) {
                if (keep_pid != 0 && pe.th32ProcessID == keep_pid) continue;
                HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID);
                if (h) {
                    leonida::log_line("INFO", "Terminating stale leonida-daemon.exe pid=%lu", static_cast<unsigned long>(pe.th32ProcessID));
                    TerminateProcess(h, 0);
                    WaitForSingleObject(h, 500);
                    CloseHandle(h);
                }
            }
        } while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
}

void PipeClient::maybe_launch_daemon(bool force_restart) {
    if (force_restart) {
        launched_daemon_.store(false);
    }
    if (launched_daemon_.exchange(true) || plugin_dir_.empty()) return;
    if (force_restart) {
        kill_stale_daemons(0);
    }
    if (child_proc_) {
        HANDLE hOld = reinterpret_cast<HANDLE>(child_proc_);
        CloseHandle(hOld);
        child_proc_ = nullptr;
        child_pid_ = 0;
    }

    std::string exe = plugin_dir_ + "\\LeonidaAlive\\leonida-daemon.exe";
    DWORD attr = GetFileAttributesA(exe.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        leonida::log_line("WARN", "Daemon binary not found at %s", exe.c_str());
        return;
    }

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    char cmdBuf[1024]{};
    std::snprintf(cmdBuf, sizeof(cmdBuf), "\"%s\" --parent-pid %lu", exe.c_str(), static_cast<unsigned long>(GetCurrentProcessId()));
    if (CreateProcessA(exe.c_str(), cmdBuf, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        child_pid_ = pi.dwProcessId;
        child_proc_ = reinterpret_cast<void*>(pi.hProcess);
        leonida::log_line("INFO", "Started leonida-daemon.exe pid=%lu (parent=%lu)", child_pid_, static_cast<unsigned long>(GetCurrentProcessId()));
    } else {
        leonida::log_line("ERROR", "CreateProcessA failed for leonida-daemon.exe err=%lu", static_cast<unsigned long>(GetLastError()));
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

static bool hello_version_matches(const std::string& json) {
    std::string needle = std::string("\"version\":\"") + kModVersion + "\"";
    if (json.find(needle) != std::string::npos) return true;
    std::string needle2 = std::string("\"version\": \"") + kModVersion + "\"";
    return json.find(needle2) != std::string::npos;
}

void PipeClient::io_loop() {
    while (running_.load(std::memory_order_relaxed)) {
        if (restart_requested_.exchange(false)) {
            maybe_launch_daemon(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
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
            ++connect_failures_;
            if (connect_failures_ == 1) {
                maybe_launch_daemon(false);
            } else if (connect_failures_ >= 4) {
                leonida::log_line("WARN", "IPC pipe unavailable after %d attempts; restarting daemon", connect_failures_);
                connect_failures_ = 0;
                maybe_launch_daemon(true);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(700));
            continue;
        }

        connect_failures_ = 0;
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

        char helloBuf[256]{};
        std::snprintf(helloBuf, sizeof(helloBuf),
                      R"({"plugin":"LeonidaAlive","abi":"1.7","build":"1.0.2.1","version":"%s","parent_pid":%lu})",
                      kModVersion, static_cast<unsigned long>(GetCurrentProcessId()));
        send_frame(OP_HELLO_ASI, 1, helloBuf);

        std::thread writer_thr([&]() {
            while (session_alive.load(std::memory_order_relaxed)) {
                std::vector<uint8_t> pkt;
                {
                    std::unique_lock<std::mutex> lk(out_mu_);
                    out_cv_.wait_for(lk, std::chrono::milliseconds(150), [&]() {
                        return !out_queue_.empty() || !session_alive.load();
                    });
                    if (out_queue_.empty()) {
                        if (!running_.load() || !session_alive.load()) break;
                        continue;
                    }
                    pkt = std::move(out_queue_.front());
                    out_queue_.pop_front();
                }
                if (!write_all_overlapped(hPipe, pkt.data(), pkt.size(), hWriteEv)) {
                    session_alive.store(false);
                    break;
                }
                if (!running_.load() && out_queue_.empty()) {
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
            if (f.opcode == OP_HELLO_DAEMON) {
                std::string body(f.payload.begin(), f.payload.end());
                if (!hello_version_matches(body)) {
                    leonida::log_line("WARN", "Daemon version mismatch (%s != %s); requesting self_shutdown", body.c_str(), kModVersion);
                    send_frame(OP_SELF_SHUTDOWN, 0, R"({"reason":"version_mismatch"})");
                    restart_requested_.store(true);
                    std::this_thread::sleep_for(std::chrono::milliseconds(120));
                    session_alive.store(false);
                    break;
                }
                leonida::log_line("INFO", "Connected to leonida-daemon %s", kModVersion);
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
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
    }
}

} // namespace leonida::ipc
