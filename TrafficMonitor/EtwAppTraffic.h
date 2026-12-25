#pragma once
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <string>
#include <map>
#include <thread>
#include <atomic>
#include <array>
#include "AppTrafficEvent.h"

class CAppTrafficStore;

class CEtwAppTraffic
{
public:
    struct Diagnostics
    {
        bool running{};
        unsigned __int64 events{}, lost_events{}, lost_buffers{}, unattributed_bytes{};
        unsigned __int64 invalid_events{}, loopback_bytes{}, restarts{};
        std::array<unsigned __int64, 4> observed_bytes{};
        ULONG consumer_result{};
    };

    explicit CEtwAppTraffic(CAppTrafficStore* store);
    ~CEtwAppTraffic();
    CEtwAppTraffic(const CEtwAppTraffic&) = delete;
    CEtwAppTraffic& operator=(const CEtwAppTraffic&) = delete;

    // Lifecycle methods are called only by the owning UI thread.
    bool Start();
    void Stop();
    bool EnsureRunning();
    bool IsRunning() const { return m_running.load(); }
    bool IsSessionAlive();
    const std::wstring& GetLastError() const { return m_last_error; }
    const std::wstring& GetSessionName() const { return m_session_name; }
    unsigned __int64 EventCount() const { return m_event_count.load(); }
    Diagnostics GetDiagnostics() const;

private:
    friend struct AppTrafficTestAccess;
    static VOID WINAPI EventRecordCallback(PEVENT_RECORD event);
    static ULONG WINAPI BufferCallback(PEVENT_TRACE_LOGFILEW logfile);
    void OnEvent(PEVENT_RECORD event);
    std::wstring ResolveImagePath(DWORD pid, unsigned __int64 event_time);
    void FlushPending();
    void ClearProcessCache();
    bool CleanupSession();

    struct ProcessEntry
    {
        HANDLE handle{};
        std::wstring path;
        unsigned __int64 created{}, retry_after{};
    };
    struct PendingTraffic { unsigned __int64 up{}, down{}; };

    CAppTrafficStore* m_store{};
    std::wstring m_session_name;
    TRACEHANDLE m_session_handle{};
    TRACEHANDLE m_trace_handle{ INVALID_PROCESSTRACE_HANDLE };
    std::thread m_thread;
    std::atomic<bool> m_running{ false };
    std::wstring m_last_error;
    std::map<DWORD, ProcessEntry> m_path_cache;
    std::map<std::pair<long long, std::wstring>, PendingTraffic> m_pending;
    unsigned __int64 m_next_flush{};
    size_t m_pending_events{};
    ULONG m_session_events_lost{}, m_session_buffers_lost{};
    bool m_started_once{};

    std::atomic<unsigned __int64> m_event_count{}, m_events_lost{}, m_buffers_lost{};
    std::atomic<unsigned __int64> m_unattributed_bytes{}, m_invalid_events{}, m_loopback_bytes{}, m_restarts{};
    std::array<std::atomic<unsigned __int64>, 4> m_observed_bytes{};
    std::atomic<ULONG> m_consumer_result{};
};
