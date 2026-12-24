#pragma once
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <string>
#include <map>
#include <thread>
#include <mutex>
#include <atomic>

class CAppTrafficStore;

// Consumes the Microsoft-Windows-Kernel-Network real-time ETW session and
// attributes TCP byte counts to the owning process image.
//
// Requires administrator (SeSystemProfilePrivilege).
class CEtwAppTraffic
{
public:
    explicit CEtwAppTraffic(CAppTrafficStore* store);
    ~CEtwAppTraffic();

    bool Start();
    void Stop();
    bool IsRunning() const { return m_running.load(); }
    // True while our trace session is still registered with ETW. The session can
    // be closed by another tool (or by the system), which silently stops all
    // collection until the session is re-created.
    bool IsSessionAlive();
    const std::wstring& GetLastError() const { return m_last_error; }
    unsigned __int64 EventCount() const { return m_event_count.load(); }

private:
    static VOID WINAPI EventRecordCallback(PEVENT_RECORD pEvent);
    void OnEvent(PEVENT_RECORD pEvent);
    std::wstring ResolveImagePath(DWORD pid);
    void CleanupSession();

    CAppTrafficStore* m_store{};
    TRACEHANDLE m_session_handle{ 0 };
    TRACEHANDLE m_trace_handle{ INVALID_PROCESSTRACE_HANDLE };
    std::thread m_thread;
    std::atomic<bool> m_running{ false };
    std::wstring m_last_error;

    std::mutex m_cache_mutex;
    std::map<DWORD, std::wstring> m_path_cache;
    std::atomic<unsigned __int64> m_event_count{ 0 };
};
