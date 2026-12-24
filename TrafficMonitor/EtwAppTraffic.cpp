#include "stdafx.h"
#include "EtwAppTraffic.h"
#include "AppTrafficStore.h"
#include <vector>
#include <cstring>

#pragma comment(lib, "advapi32.lib")

namespace
{
    const wchar_t* kSessionName = L"TrafficMonitorAppTraffic";

    // Microsoft-Windows-Kernel-Network, verified against `logman query providers`:
    // {7DD42A49-5329-4832-8DFD-43D979153A88} (note the 3rd field is 0x4832)
    const GUID kProviderGuid = { 0x7DD42A49, 0x5329, 0x4832, { 0x8D, 0xFD, 0x43, 0xD9, 0x79, 0x15, 0x3A, 0x88 } };

    // Event ids of the KERNEL_NETWORK_TASK_TCPIP family.
    // User data layout (both families): ULONG PID @0, ULONG size @4.
    // 10 = TCP IPv4 send, 11 = TCP IPv4 recv,
    // 12 = TCP IPv6 send, 13 = TCP IPv6 recv.
    enum
    {
        EV_TCPV4_SEND = 10,
        EV_TCPV4_RECV = 11,
        EV_TCPV6_SEND = 12,
        EV_TCPV6_RECV = 13
    };

    // Reject absurd single-event sizes: guards against a layout change or a
    // malformed record silently poisoning the totals.
    const ULONG kMaxSingleEventBytes = 256UL * 1024UL * 1024UL;

    std::vector<BYTE> MakeSessionProperties()
    {
        const size_t name_bytes = (wcslen(kSessionName) + 1) * sizeof(wchar_t);
        const size_t total = sizeof(EVENT_TRACE_PROPERTIES) + name_bytes;
        std::vector<BYTE> buf(total, 0);
        auto props = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buf.data());
        props->Wnode.BufferSize = static_cast<ULONG>(total);
        props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        props->Wnode.ClientContext = 1;
        props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        props->FlushTimer = 1;
        props->BufferSize = 64;         // KB per buffer
        props->MinimumBuffers = 8;
        props->MaximumBuffers = 64;
        return buf;
    }
}

CEtwAppTraffic::CEtwAppTraffic(CAppTrafficStore* store)
    : m_store(store)
{
}

CEtwAppTraffic::~CEtwAppTraffic()
{
    Stop();
}

bool CEtwAppTraffic::Start()
{
    if (m_running.load())
        return true;
    if (m_store == nullptr)
    {
        m_last_error = L"store is null";
        return false;
    }

    m_last_error.clear();

    {
        std::vector<BYTE> buf = MakeSessionProperties();
        auto props = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buf.data());
        ULONG rc = ::StartTraceW(&m_session_handle, kSessionName, props);
        if (rc == ERROR_ALREADY_EXISTS)
        {
            // stale session from an earlier crash: stop it and retry once
            std::vector<BYTE> stop_buf = MakeSessionProperties();
            ::ControlTraceW(0, kSessionName, reinterpret_cast<PEVENT_TRACE_PROPERTIES>(stop_buf.data()), EVENT_TRACE_CONTROL_STOP);
            buf = MakeSessionProperties();
            props = reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buf.data());
            rc = ::StartTraceW(&m_session_handle, kSessionName, props);
        }
        if (rc != ERROR_SUCCESS)
        {
            m_last_error = L"StartTrace failed, code=" + std::to_wstring(rc);
            m_session_handle = 0;
            return false;
        }
    }

    ULONG rc = ::EnableTraceEx2(m_session_handle, &kProviderGuid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                               TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr);
    if (rc != ERROR_SUCCESS)
    {
        m_last_error = L"EnableTraceEx2 failed, code=" + std::to_wstring(rc);
        CleanupSession();
        return false;
    }

    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = const_cast<LPWSTR>(kSessionName);
    logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    logfile.EventRecordCallback = &CEtwAppTraffic::EventRecordCallback;
    logfile.Context = this;

    m_trace_handle = ::OpenTraceW(&logfile);
    if (m_trace_handle == INVALID_PROCESSTRACE_HANDLE)
    {
        m_last_error = L"OpenTrace failed, code=" + std::to_wstring(::GetLastError());
        CleanupSession();
        return false;
    }

    m_running = true;
    m_thread = std::thread([this]()
    {
        TRACEHANDLE h = m_trace_handle;
        ::ProcessTrace(&h, 1, nullptr, nullptr);
        m_running = false;
    });

    return true;
}

void CEtwAppTraffic::Stop()
{
    if (m_trace_handle != INVALID_PROCESSTRACE_HANDLE)
    {
        ::CloseTrace(m_trace_handle);
        m_trace_handle = INVALID_PROCESSTRACE_HANDLE;
    }

    if (m_thread.joinable())
        m_thread.join();

    CleanupSession();
    m_running = false;
}

bool CEtwAppTraffic::IsSessionAlive()
{
    if (m_session_handle == 0)
        return false;
    std::vector<BYTE> buf = MakeSessionProperties();
    ULONG rc = ::ControlTraceW(m_session_handle, kSessionName,
        reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buf.data()), EVENT_TRACE_CONTROL_QUERY);
    return rc == ERROR_SUCCESS;
}

void CEtwAppTraffic::CleanupSession()
{
    if (m_session_handle != 0)
    {
        std::vector<BYTE> buf = MakeSessionProperties();
        ::ControlTraceW(m_session_handle, kSessionName, reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buf.data()), EVENT_TRACE_CONTROL_STOP);
        m_session_handle = 0;
    }
    else
    {
        // handle already gone but the session may still be registered
        std::vector<BYTE> buf = MakeSessionProperties();
        ::ControlTraceW(0, kSessionName, reinterpret_cast<PEVENT_TRACE_PROPERTIES>(buf.data()), EVENT_TRACE_CONTROL_STOP);
    }
}

VOID WINAPI CEtwAppTraffic::EventRecordCallback(PEVENT_RECORD pEvent)
{
    if (pEvent == nullptr)
        return;
    auto self = reinterpret_cast<CEtwAppTraffic*>(pEvent->UserContext);
    if (self != nullptr)
        self->OnEvent(pEvent);
}

void CEtwAppTraffic::OnEvent(PEVENT_RECORD pEvent)
{
    if (pEvent->UserData == nullptr)
        return;
    if (pEvent->UserDataLength < 8)
        return;

    const USHORT id = pEvent->EventHeader.EventDescriptor.Id;
    bool is_send = false;
    switch (id)
    {
    case EV_TCPV4_SEND:
    case EV_TCPV6_SEND:
        is_send = true;
        break;
    case EV_TCPV4_RECV:
    case EV_TCPV6_RECV:
        is_send = false;
        break;
    default:
        return;
    }

    const BYTE* data = static_cast<const BYTE*>(pEvent->UserData);
    ULONG pid = 0;
    ULONG bytes = 0;
    std::memcpy(&pid, data, sizeof(pid));
    std::memcpy(&bytes, data + 4, sizeof(bytes));

    if (pid == 0 || bytes == 0 || bytes > kMaxSingleEventBytes)
        return;

    std::wstring path = ResolveImagePath(pid);
    if (path.empty())
        return;

    if (is_send)
        m_store->AddTraffic(path, bytes, 0);
    else
        m_store->AddTraffic(path, 0, bytes);

    m_event_count.fetch_add(1);
}

std::wstring CEtwAppTraffic::ResolveImagePath(DWORD pid)
{
    {
        std::lock_guard<std::mutex> lock(m_cache_mutex);
        auto it = m_path_cache.find(pid);
        if (it != m_path_cache.end())
            return it->second;
    }

    std::wstring path;
    HANDLE h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h != nullptr)
    {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
        if (::QueryFullProcessImageNameW(h, 0, buf, &size) && size > 0)
            path.assign(buf, size);
        ::CloseHandle(h);
    }

    {
        std::lock_guard<std::mutex> lock(m_cache_mutex);
        if (m_path_cache.size() > 4096)
            m_path_cache.clear();
        m_path_cache[pid] = path;
    }
    return path;
}
