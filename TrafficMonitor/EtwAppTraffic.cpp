#ifndef APP_TRAFFIC_STANDALONE
#include "stdafx.h"
#endif
#include "EtwAppTraffic.h"
#include "AppTrafficStore.h"
#include <vector>
#include <ctime>
#include <exception>

#pragma comment(lib, "advapi32.lib")

namespace
{
    const GUID kProviderGuid = { 0x7DD42A49, 0x5329, 0x4832, { 0x8D, 0xFD, 0x43, 0xD9, 0x79, 0x15, 0x3A, 0x88 } };
    const unsigned __int64 kUnixEpochFileTime = 116444736000000000ULL;
    std::atomic<unsigned long> s_instance{};

    unsigned __int64 FileTimeValue(const FILETIME& time)
    {
        return (static_cast<unsigned __int64>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    }

    std::vector<BYTE> MakeSessionProperties(const std::wstring& name)
    {
        std::vector<BYTE> buffer(sizeof(EVENT_TRACE_PROPERTIES) + (name.size() + 1) * sizeof(wchar_t), 0);
        auto properties = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buffer.data());
        properties->Wnode.BufferSize = static_cast<ULONG>(buffer.size());
        properties->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        properties->Wnode.ClientContext = 1;
        properties->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        properties->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        properties->FlushTimer = 1;
        properties->BufferSize = 128;
        properties->MinimumBuffers = 32;
        properties->MaximumBuffers = 256;
        return buffer;
    }
}

CEtwAppTraffic::CEtwAppTraffic(CAppTrafficStore* store) : m_store(store)
{
    // Never stop another application's session, including an older running build.
    m_session_name = L"TrafficMonitorAppTraffic-" + std::to_wstring(::GetCurrentProcessId()) +
        L"-" + std::to_wstring(++s_instance);
}

CEtwAppTraffic::~CEtwAppTraffic() { Stop(); }

bool CEtwAppTraffic::Start()
{
    if (IsRunning() && IsSessionAlive()) return true;
    Stop();
    if (m_store == nullptr) { m_last_error = L"Traffic store is not available"; return false; }
    m_last_error.clear();
    m_session_events_lost = m_session_buffers_lost = 0;
    auto buffer = MakeSessionProperties(m_session_name);
    ULONG result = ::StartTraceW(&m_session_handle, m_session_name.c_str(),
        reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buffer.data()));
    if (result != ERROR_SUCCESS)
    {
        m_session_handle = 0;
        m_last_error = L"StartTrace failed (" + std::to_wstring(result) + L")";
        return false;
    }
    result = ::EnableTraceEx2(m_session_handle, &kProviderGuid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
        TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr);
    if (result != ERROR_SUCCESS)
    {
        m_last_error = L"EnableTraceEx2 failed (" + std::to_wstring(result) + L")";
        CleanupSession();
        return false;
    }
    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = const_cast<LPWSTR>(m_session_name.c_str());
    // Without RAW_TIMESTAMP, ProcessTrace converts QPC to system FILETIME.
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logfile.EventRecordCallback = &CEtwAppTraffic::EventRecordCallback;
    logfile.BufferCallback = &CEtwAppTraffic::BufferCallback;
    logfile.Context = this;
    m_trace_handle = ::OpenTraceW(&logfile);
    if (m_trace_handle == INVALID_PROCESSTRACE_HANDLE)
    {
        m_last_error = L"OpenTrace failed (" + std::to_wstring(::GetLastError()) + L")";
        CleanupSession();
        return false;
    }
    m_running = true;
    m_consumer_result = ERROR_SUCCESS;
    m_next_flush = ::GetTickCount64() + 500;
    TRACEHANDLE trace = m_trace_handle;
    try
    {
        m_thread = std::thread([this, trace]() mutable
        {
            m_consumer_result = ::ProcessTrace(&trace, 1, nullptr, nullptr);
            try { FlushPending(); }
            catch (...) { ++m_invalid_events; m_consumer_result = ERROR_NOT_ENOUGH_MEMORY; }
            m_running = false;
        });
    }
    catch (const std::exception&)
    {
        m_last_error = L"Cannot create ETW consumer thread";
        Stop();
        return false;
    }
    if (m_started_once) ++m_restarts;
    m_started_once = true;
    return true;
}

void CEtwAppTraffic::Stop()
{
    // A successful session stop flushes its buffers. Let ProcessTrace drain them
    // before closing its handle; cancelling first would discard queued traffic.
    const bool stopped = CleanupSession();
    if (!stopped && m_trace_handle != INVALID_PROCESSTRACE_HANDLE)
    {
        ::CloseTrace(m_trace_handle);
        m_trace_handle = INVALID_PROCESSTRACE_HANDLE;
    }
    if (m_thread.joinable()) m_thread.join();
    if (m_trace_handle != INVALID_PROCESSTRACE_HANDLE)
    {
        ::CloseTrace(m_trace_handle);
        m_trace_handle = INVALID_PROCESSTRACE_HANDLE;
    }
    FlushPending();
    ClearProcessCache();
    m_running = false;
}

bool CEtwAppTraffic::EnsureRunning()
{
    return (IsRunning() && IsSessionAlive()) || Start();
}

bool CEtwAppTraffic::IsSessionAlive()
{
    if (m_session_handle == 0) return false;
    auto buffer = MakeSessionProperties(m_session_name);
    auto properties = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buffer.data());
    if (::ControlTraceW(m_session_handle, m_session_name.c_str(), properties, EVENT_TRACE_CONTROL_QUERY) != ERROR_SUCCESS)
        return false;
    if (properties->EventsLost >= m_session_events_lost)
        m_events_lost += properties->EventsLost - m_session_events_lost;
    if (properties->RealTimeBuffersLost >= m_session_buffers_lost)
        m_buffers_lost += properties->RealTimeBuffersLost - m_session_buffers_lost;
    m_session_events_lost = properties->EventsLost;
    m_session_buffers_lost = properties->RealTimeBuffersLost;
    return true;
}

bool CEtwAppTraffic::CleanupSession()
{
    if (m_session_handle == 0) return true;
    auto buffer = MakeSessionProperties(m_session_name);
    auto properties = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buffer.data());
    const auto result = ::ControlTraceW(m_session_handle, m_session_name.c_str(), properties, EVENT_TRACE_CONTROL_STOP);
    if (properties->EventsLost >= m_session_events_lost)
        m_events_lost += properties->EventsLost - m_session_events_lost;
    if (properties->RealTimeBuffersLost >= m_session_buffers_lost)
        m_buffers_lost += properties->RealTimeBuffersLost - m_session_buffers_lost;
    m_session_handle = 0;
    return result == ERROR_SUCCESS || result == ERROR_WMI_INSTANCE_NOT_FOUND;
}

VOID WINAPI CEtwAppTraffic::EventRecordCallback(PEVENT_RECORD event)
{
    if (event == nullptr || event->UserContext == nullptr) return;
    auto self = static_cast<CEtwAppTraffic*>(event->UserContext);
    // Exceptions must never unwind through ETW's C callback boundary.
    try { self->OnEvent(event); }
    catch (...) { ++self->m_invalid_events; }
}

ULONG WINAPI CEtwAppTraffic::BufferCallback(PEVENT_TRACE_LOGFILEW logfile)
{
    if (logfile != nullptr && logfile->Context != nullptr)
    {
        auto self = static_cast<CEtwAppTraffic*>(logfile->Context);
        try { self->FlushPending(); }
        catch (...) { ++self->m_invalid_events; }
    }
    return TRUE;
}

void CEtwAppTraffic::OnEvent(PEVENT_RECORD event)
{
    if (!::IsEqualGUID(event->EventHeader.ProviderId, kProviderGuid)) return;
    AppTraffic::NetworkEvent traffic;
    const auto result = AppTraffic::DecodeNetworkEvent(event->EventHeader.EventDescriptor.Id,
        event->EventHeader.EventDescriptor.Version, event->UserData, event->UserDataLength, traffic);
    if (result == AppTraffic::DecodeResult::Ignored) return;
    if (result == AppTraffic::DecodeResult::Invalid) { ++m_invalid_events; return; }
    m_observed_bytes[static_cast<size_t>(traffic.protocol)] += traffic.bytes;
    if (result == AppTraffic::DecodeResult::Loopback) { m_loopback_bytes += traffic.bytes; return; }

    const auto timestamp = static_cast<unsigned __int64>(event->EventHeader.TimeStamp.QuadPart);
    const long long epoch = timestamp >= kUnixEpochFileTime ?
        static_cast<long long>((timestamp - kUnixEpochFileTime) / 10000000ULL) : static_cast<long long>(time(nullptr));
    std::wstring path = ResolveImagePath(traffic.pid, timestamp);
    if (path.empty())
    {
        // Keep the bytes visible instead of silently deleting failed attribution.
        path = L"[Unattributed traffic]";
        m_unattributed_bytes += traffic.bytes;
    }
    auto& pending = m_pending[{ epoch / 60 * 60, std::move(path) }];
    if (traffic.upload) pending.up += traffic.bytes;
    else pending.down += traffic.bytes;
    ++m_event_count;
    ++m_pending_events;
    if (m_pending_events >= 4096 || ::GetTickCount64() >= m_next_flush) FlushPending();
}

void CEtwAppTraffic::FlushPending()
{
    while (!m_pending.empty() && m_store != nullptr)
    {
        const auto pending = m_pending.begin();
        m_store->AddTraffic(pending->first.second, pending->second.up, pending->second.down, pending->first.first);
        m_pending.erase(pending);
    }
    m_pending_events = 0;
    m_next_flush = ::GetTickCount64() + 500;
}

std::wstring CEtwAppTraffic::ResolveImagePath(DWORD pid, unsigned __int64 event_time)
{
    const auto now = ::GetTickCount64();
    auto cached = m_path_cache.find(pid);
    if (cached != m_path_cache.end())
    {
        auto& entry = cached->second;
        if (entry.handle == nullptr && now < entry.retry_after) return {};
        if (entry.handle != nullptr)
        {
            FILETIME created{}, exited{}, kernel{}, user{};
            if (::GetProcessTimes(entry.handle, &created, &exited, &kernel, &user))
            {
                const auto exit_time = FileTimeValue(exited);
                if (event_time >= entry.created && (exit_time == 0 || event_time <= exit_time)) return entry.path;
            }
            ::CloseHandle(entry.handle);
        }
        m_path_cache.erase(cached);
    }
    if (m_path_cache.size() >= 4096) ClearProcessCache();
    ProcessEntry entry;
    entry.retry_after = now + 1000;
    entry.handle = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (entry.handle != nullptr)
    {
        FILETIME created{}, exited{}, kernel{}, user{};
        std::vector<wchar_t> name(32768);
        DWORD length = static_cast<DWORD>(name.size());
        if (::GetProcessTimes(entry.handle, &created, &exited, &kernel, &user) &&
            event_time >= FileTimeValue(created) &&
            ::QueryFullProcessImageNameW(entry.handle, 0, name.data(), &length))
        {
            entry.created = FileTimeValue(created);
            entry.path.assign(name.data(), length);
        }
        else
        {
            ::CloseHandle(entry.handle);
            entry.handle = nullptr;
        }
    }
    const std::wstring path = entry.path;
    m_path_cache.emplace(pid, std::move(entry));
    return path;
}

void CEtwAppTraffic::ClearProcessCache()
{
    for (auto& entry : m_path_cache)
        if (entry.second.handle != nullptr) ::CloseHandle(entry.second.handle);
    m_path_cache.clear();
}

CEtwAppTraffic::Diagnostics CEtwAppTraffic::GetDiagnostics() const
{
    Diagnostics diagnostics;
    diagnostics.running = IsRunning();
    diagnostics.events = m_event_count.load();
    diagnostics.lost_events = m_events_lost.load();
    diagnostics.lost_buffers = m_buffers_lost.load();
    diagnostics.unattributed_bytes = m_unattributed_bytes.load();
    diagnostics.invalid_events = m_invalid_events.load();
    diagnostics.loopback_bytes = m_loopback_bytes.load();
    diagnostics.restarts = m_restarts.load();
    diagnostics.consumer_result = m_consumer_result.load();
    for (size_t i = 0; i < diagnostics.observed_bytes.size(); ++i)
        diagnostics.observed_bytes[i] = m_observed_bytes[i].load();
    return diagnostics;
}
