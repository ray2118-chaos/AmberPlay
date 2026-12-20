#pragma once
#include <string>
#include <thread>
#include <atomic>
#include <functional>
#include <windows.h>

namespace gsr {

class Recorder;
struct RecorderSettings;

class IpcServer {
public:
    using CommandHandler = std::function<std::string(const std::string& cmd, const std::string& args)>;
    using SettingsProvider = std::function<RecorderSettings()>;

    IpcServer();
    ~IpcServer();

    bool Start(const std::wstring& pipeName = L"\\\\.\\pipe\\gsr_ipc");
    void Stop();

    void SetCommandHandler(CommandHandler handler) { m_handler = handler; }
    void SetSettingsProvider(SettingsProvider provider) { m_settingsProvider = std::move(provider); }
    void BindRecorder(Recorder* recorder);

    bool IsRunning() const { return m_running.load(); }
    const std::wstring& GetPipeName() const { return m_pipeName; }

private:
    void ServerThreadFunc();
    std::string HandleLine(const std::string& line);

    std::wstring m_pipeName;
    std::thread m_thread;
    std::atomic<bool> m_running{ false };
    HANDLE m_stopEvent = nullptr;
    Recorder* m_recorder = nullptr;
    CommandHandler m_handler;
    SettingsProvider m_settingsProvider;
};

} // namespace gsr

