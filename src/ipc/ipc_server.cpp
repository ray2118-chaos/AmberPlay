#include "ipc/ipc_server.h"
#include "recorder.h"
#include <sddl.h>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <filesystem>
#include <algorithm>

namespace gsr {

IpcServer::IpcServer() = default;

IpcServer::~IpcServer() {
    Stop();
}

void IpcServer::BindRecorder(Recorder* recorder) {
    m_recorder = recorder;
}

bool IpcServer::Start(const std::wstring& pipeName) {
    if (m_running.load()) return true;

    m_pipeName = pipeName;
    m_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_running = true;

    m_thread = std::thread(&IpcServer::ServerThreadFunc, this);
    std::wcout << L"[+] [IpcServer] Named pipe server started at: " << m_pipeName << std::endl;
    return true;
}

void IpcServer::Stop() {
    if (!m_running.load()) return;
    m_running = false;

    if (m_stopEvent) {
        SetEvent(m_stopEvent);
    }

    if (m_thread.joinable()) {
        m_thread.join();
    }

    if (m_stopEvent) {
        CloseHandle(m_stopEvent);
        m_stopEvent = nullptr;
    }
}

std::string IpcServer::HandleLine(const std::string& line) {
    std::string trimmed = line;
    while (!trimmed.empty() && (trimmed.back() == '\r' || trimmed.back() == '\n' || trimmed.back() == ' ')) {
        trimmed.pop_back();
    }
    if (trimmed.empty()) return "ERR: Empty command\n";

    std::string cmd, args;
    size_t space = trimmed.find(' ');
    if (space != std::string::npos) {
        cmd = trimmed.substr(0, space);
        args = trimmed.substr(space + 1);
    } else {
        cmd = trimmed;
    }

    // Custom user handler has priority if provided
    if (m_handler) {
        std::string customResp = m_handler(cmd, args);
        if (!customResp.empty()) return customResp;
    }

    if (cmd == "PING") {
        return "PONG\n";
    }

    if (!m_recorder) {
        return "ERR: No recorder bound\n";
    }

    if (cmd == "START_RECORD") {
        if (m_recorder->IsRecording()) {
            return "ERR: Already recording\n";
        }
        RecorderSettings s = m_settingsProvider ? m_settingsProvider() : RecorderSettings{};
        if (!m_settingsProvider) {
            s.fps = 60;
            s.bitrateMbps = 50;
            s.codec = VideoCodec::HEVC;
            s.captureAudio = true;
            s.captureCursor = true;
        }
        std::string safePath;
        if (!args.empty()) {
            // Security: reject arbitrary paths, UNC paths, traversal, and disallowed extensions
            if (args.find("..") != std::string::npos || args.rfind("\\\\", 0) == 0 || args.rfind("//", 0) == 0) {
                return "ERR: Invalid output path\n";
            }
            std::filesystem::path requested = std::filesystem::u8path(args);
            auto extU8 = requested.extension().u8string();
            std::string ext(reinterpret_cast<const char*>(extU8.data()), extU8.size());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)::tolower(c); });
            if (ext != ".mp4" && ext != ".mkv" && ext != ".mov" && ext != ".webm" && ext != ".ts") {
                return "ERR: Output file must end in .mp4, .mkv, .mov, .webm, or .ts\n";
            }
            std::filesystem::path baseDir;
            if (!s.outputDirectory.empty()) {
                baseDir = std::filesystem::path(s.outputDirectory);
            } else {
                wchar_t up[MAX_PATH] = L"";
                GetEnvironmentVariableW(L"USERPROFILE", up, MAX_PATH);
                baseDir = std::filesystem::path(up) / L"Videos" / L"AmberPlay";
            }
            std::error_code ec;
            std::filesystem::path canonBase = std::filesystem::weakly_canonical(baseDir, ec);
            std::filesystem::path target = requested.is_absolute() ? requested : (baseDir / requested);
            std::filesystem::path canonTarget = std::filesystem::weakly_canonical(target, ec);
            std::wstring baseStr = canonBase.wstring();
            std::wstring tgtStr = canonTarget.wstring();
            if (!baseStr.empty() && baseStr.back() != L'\\' && baseStr.back() != L'/') baseStr += L'\\';
            if (ec || tgtStr.size() < baseStr.size() || _wcsnicmp(tgtStr.c_str(), baseStr.c_str(), baseStr.size()) != 0) {
                return "ERR: Output path must be inside the configured Videos directory\n";
            }
            auto safeU8 = canonTarget.u8string();
            safePath.assign(reinterpret_cast<const char*>(safeU8.data()), safeU8.size());
        }
        bool ok = m_recorder->Start(s, safePath);
        return ok ? ("OK: Recording started (" + m_recorder->GetCurrentFilePath() + ")\n")
                  : ("ERR: " + (m_recorder->GetLastError().empty() ? "Failed to start" : m_recorder->GetLastError()) + "\n");
    }

    if (cmd == "PAUSE_RECORD") {
        return m_recorder->Pause() ? "OK: Recording paused\n" : "ERR: Cannot pause\n";
    }

    if (cmd == "RESUME_RECORD") {
        return m_recorder->Resume() ? "OK: Recording resumed\n" : "ERR: Cannot resume\n";
    }

    if (cmd == "STOP_RECORD") {
        if (!m_recorder->IsRecording()) {
            return "ERR: Not recording\n";
        }
        std::string path = m_recorder->GetCurrentFilePath();
        bool ok = m_recorder->Stop();
        return ok ? ("OK: Recording saved (" + path + ")\n") : "ERR: Failed to stop\n";
    }

    if (cmd == "START_REPLAY") {
        int seconds = 30;
        if (!args.empty()) {
            try { seconds = std::clamp(std::stoi(args), 5, 1200); } catch (...) {}
        }
        RecorderSettings s = m_settingsProvider ? m_settingsProvider() : RecorderSettings{};
        if (!m_settingsProvider) {
            s.fps = 60;
            s.bitrateMbps = 50;
            s.codec = VideoCodec::HEVC;
            s.captureAudio = true;
        }
        bool ok = m_recorder->StartReplayBuffer(s, seconds);
        return ok ? "OK: Replay buffer started\n"
                  : ("ERR: " + (m_recorder->GetLastError().empty() ? "Failed to start replay buffer" : m_recorder->GetLastError()) + "\n");
    }

    if (cmd == "STOP_REPLAY") {
        if (!m_recorder->IsReplayBufferActive()) {
            return "ERR: Replay buffer not active\n";
        }
        bool ok = m_recorder->StopReplayBuffer();
        return ok ? "OK: Replay buffer stopped\n" : "ERR: Failed to stop replay buffer\n";
    }

    if (cmd == "SAVE_REPLAY") {
        int seconds = 0;
        if (!args.empty()) {
            try { seconds = std::stoi(args); } catch (...) {}
            if (seconds < 0) seconds = 0;
        }
        bool ok = m_recorder->SaveInstantReplay(seconds);
        return ok ? "OK: Replay save dispatched\n" : "ERR: Failed to save replay\n";
    }

    if (cmd == "GET_STATUS") {
        auto jsonEscape = [](const std::string& in) -> std::string {
            std::string out;
            out.reserve(in.size() + 8);
            for (char c : in) {
                if (c == '\\') out += "\\\\";
                else if (c == '"') out += "\\\"";
                else if (c == '\n') out += "\\n";
                else if (c == '\r') out += "\\r";
                else if (c == '\t') out += "\\t";
                else out += c;
            }
            return out;
        };
        std::ostringstream ss;
        ss << "{"
           << "\"is_recording\":" << (m_recorder->IsRecording() ? "true" : "false") << ","
           << "\"is_replay\":" << (m_recorder->IsReplayBufferActive() ? "true" : "false") << ","
           << "\"duration\":" << std::fixed << std::setprecision(2) << m_recorder->GetDurationSeconds() << ","
           << "\"replay_duration\":" << std::fixed << std::setprecision(2) << m_recorder->GetReplayBufferDuration() << ","
           << "\"file\":\"" << jsonEscape(m_recorder->GetCurrentFilePath()) << "\""
           << "}\n";
        return ss.str();
    }

    return "ERR: Unknown command: " + cmd + "\n";
}

static bool CreateCurrentUserPipeSD(SECURITY_ATTRIBUTES& sa, PSECURITY_DESCRIPTOR& outSd) {
    outSd = nullptr;
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return false;

    DWORD len = 0;
    GetTokenInformation(hToken, TokenUser, nullptr, 0, &len);
    std::vector<BYTE> buf(len);
    std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
    if (len > 0 && GetTokenInformation(hToken, TokenUser, buf.data(), len, &len)) {
        TOKEN_USER* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
        LPWSTR sidStr = nullptr;
        if (ConvertSidToStringSidW(tu->User.Sid, &sidStr) && sidStr) {
            sddl += L"(A;;GA;;;";
            sddl += sidStr;
            sddl += L")";
            LocalFree(sidStr);
        }
    }
    CloseHandle(hToken);

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &outSd, nullptr)) {
        outSd = nullptr;
        return false;
    }
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = outSd;
    sa.bInheritHandle = FALSE;
    return true;
}

void IpcServer::ServerThreadFunc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    SECURITY_ATTRIBUTES sa{};
    PSECURITY_DESCRIPTOR pSd = nullptr;
    if (!CreateCurrentUserPipeSD(sa, pSd)) {
        std::cerr << "[-] [IpcServer] Failed to create pipe security descriptor; refusing to start." << std::endl;
        CoUninitialize();
        return;
    }

    while (m_running.load()) {
        HANDLE hPipe = CreateNamedPipeW(
            m_pipeName.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            4,
            4096,
            4096,
            0,
            &sa
        );

        if (hPipe == INVALID_HANDLE_VALUE) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            continue;
        }

        OVERLAPPED ovConnect{};
        ovConnect.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

        BOOL connected = ConnectNamedPipe(hPipe, &ovConnect);
        if (!connected) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                HANDLE events[2] = { ovConnect.hEvent, m_stopEvent };
                DWORD waitRes = WaitForMultipleObjects(2, events, FALSE, INFINITE);

                if (waitRes == WAIT_OBJECT_0 + 1) { // Stop requested
                    CancelIo(hPipe);
                    CloseHandle(ovConnect.hEvent);
                    CloseHandle(hPipe);
                    break;
                }
            } else if (err != ERROR_PIPE_CONNECTED) {
                CloseHandle(ovConnect.hEvent);
                CloseHandle(hPipe);
                continue;
            }
        }

        CloseHandle(ovConnect.hEvent);

        if (!m_running.load()) {
            CloseHandle(hPipe);
            break;
        }

        // Read request from connected client
        char buffer[2048] = {};
        DWORD bytesRead = 0;
        OVERLAPPED ovRead{};
        ovRead.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

        BOOL readOk = ReadFile(hPipe, buffer, sizeof(buffer) - 1, &bytesRead, &ovRead);
        if (!readOk && GetLastError() == ERROR_IO_PENDING) {
            HANDLE events[2] = { ovRead.hEvent, m_stopEvent };
            DWORD waitRes = WaitForMultipleObjects(2, events, FALSE, 3000);
            if (waitRes == WAIT_OBJECT_0) {
                GetOverlappedResult(hPipe, &ovRead, &bytesRead, FALSE);
            } else {
                // Cancel pending overlapped read before closing event / leaving stack frame
                CancelIoEx(hPipe, &ovRead);
                GetOverlappedResult(hPipe, &ovRead, &bytesRead, TRUE);
                bytesRead = 0;
            }
        }
        CloseHandle(ovRead.hEvent);

        if (bytesRead > 0) {
            buffer[bytesRead] = '\0';
            std::string response = HandleLine(buffer);
            DWORD bytesWritten = 0;
            WriteFile(hPipe, response.c_str(), (DWORD)response.size(), &bytesWritten, nullptr);
            FlushFileBuffers(hPipe);
        }

        DisconnectNamedPipe(hPipe);
        CloseHandle(hPipe);
    }

    if (pSd) LocalFree(pSd);
    CoUninitialize();
}

} // namespace gsr

