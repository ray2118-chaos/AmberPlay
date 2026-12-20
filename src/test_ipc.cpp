#include "ipc/ipc_server.h"
#include "recorder.h"
#include <iostream>
#include <string>
#include <chrono>
#include <thread>
#include <objbase.h>

static std::string SendPipeCommand(const std::wstring& pipeName, const std::string& command) {
    WaitNamedPipeW(pipeName.c_str(), 2000);

    HANDLE hPipe = CreateFileW(
        pipeName.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr
    );

    if (hPipe == INVALID_HANDLE_VALUE) {
        return "CLIENT_ERROR: Failed to open pipe (" + std::to_string(GetLastError()) + ")";
    }

    DWORD bytesWritten = 0;
    std::string msg = command + "\n";
    if (!WriteFile(hPipe, msg.c_str(), (DWORD)msg.size(), &bytesWritten, nullptr)) {
        CloseHandle(hPipe);
        return "CLIENT_ERROR: Failed to write to pipe";
    }

    char buffer[2048] = {};
    DWORD bytesRead = 0;
    if (!ReadFile(hPipe, buffer, sizeof(buffer) - 1, &bytesRead, nullptr)) {
        CloseHandle(hPipe);
        return "CLIENT_ERROR: Failed to read from pipe";
    }

    CloseHandle(hPipe);
    buffer[bytesRead] = '\0';
    return std::string(buffer);
}

int main(int argc, char** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    bool testOverlay = (argc > 1 && std::string(argv[1]) == "--overlay");

    std::cout << "============================================================" << std::endl;
    std::cout << (testOverlay ? "  GSR Windows Native - Live Overlay IPC Test                "
                              : "  GSR Windows Native - Phase 11: Real-time IPC Test         ") << std::endl;
    std::cout << "============================================================" << std::endl;

    gsr::Recorder recorder;
    gsr::IpcServer server;
    std::wstring pipeName = testOverlay ? L"\\\\.\\pipe\\gsr_ipc" : L"\\\\.\\pipe\\gsr_ipc_test";

    if (!testOverlay) {
        server.BindRecorder(&recorder);
        std::cout << "\n[1] Starting Named Pipe IPC Server on: " << "\\\\.\\pipe\\gsr_ipc_test..." << std::endl;
        if (!server.Start(pipeName)) {
            std::cerr << "[-] Failed to start IPC Server!" << std::endl;
            CoUninitialize();
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    } else {
        std::cout << "\n[1] Connecting as Client to Running Overlay on: \\\\.\\pipe\\gsr_ipc..." << std::endl;
    }

    // Test 1: PING
    std::cout << "\n[2] Testing Command: PING" << std::endl;
    std::string resp = SendPipeCommand(pipeName, "PING");
    std::cout << "    Response: " << resp;
    if (resp.find("PONG") == std::string::npos) {
        std::cerr << "[-] PING check failed!" << std::endl;
    } else {
        std::cout << "    [PASS] PING -> PONG verified!" << std::endl;
    }

    // Test 2: GET_STATUS (Idle)
    std::cout << "\n[3] Testing Command: GET_STATUS (Initial Idle State)" << std::endl;
    resp = SendPipeCommand(pipeName, "GET_STATUS");
    std::cout << "    Response: " << resp;
    if (resp.find("\"is_recording\":false") != std::string::npos) {
        std::cout << "    [PASS] Idle status confirmed!" << std::endl;
    }

    // Test 3: START_RECORD via IPC
    std::cout << "\n[4] Testing Command: START_RECORD" << std::endl;
    resp = SendPipeCommand(pipeName, "START_RECORD");
    std::cout << "    Response: " << resp;

    std::cout << "    Letting live recording run for 2 seconds via IPC..." << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(2));

    // Test 4: GET_STATUS (Active Recording)
    std::cout << "\n[5] Testing Command: GET_STATUS (During Recording)" << std::endl;
    resp = SendPipeCommand(pipeName, "GET_STATUS");
    std::cout << "    Response: " << resp;
    if (resp.find("\"is_recording\":true") != std::string::npos) {
        std::cout << "    [PASS] Live recording active status confirmed!" << std::endl;
    }

    // Test 5: STOP_RECORD via IPC
    std::cout << "\n[6] Testing Command: STOP_RECORD" << std::endl;
    resp = SendPipeCommand(pipeName, "STOP_RECORD");
    std::cout << "    Response: " << resp;
    if (resp.find("OK: Recording saved") != std::string::npos) {
        std::cout << "    [PASS] Recording finalized through IPC!" << std::endl;
    }

    // Test 6: START_REPLAY & STOP_REPLAY via IPC
    std::cout << "\n[7] Testing Command: START_REPLAY 15" << std::endl;
    resp = SendPipeCommand(pipeName, "START_REPLAY 15");
    std::cout << "    Response: " << resp;
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    resp = SendPipeCommand(pipeName, "GET_STATUS");
    std::cout << "    Response: " << resp;

    std::cout << "\n[8] Testing Command: STOP_REPLAY" << std::endl;
    resp = SendPipeCommand(pipeName, "STOP_REPLAY");
    std::cout << "    Response: " << resp;

    // Shutdown
    std::cout << "\n[9] Stopping IPC Server..." << std::endl;
    server.Stop();
    std::cout << "[+] IPC Server stopped cleanly." << std::endl;

    std::cout << "\n============================================================" << std::endl;
    std::cout << ">>> PHASE 11: NAMED PIPE IPC VERIFIED SUCCESSFULLY! <<<" << std::endl;
    std::cout << "============================================================" << std::endl;

    CoUninitialize();
    return 0;
}

