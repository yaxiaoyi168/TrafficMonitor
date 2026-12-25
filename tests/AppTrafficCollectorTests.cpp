#include "EtwAppTraffic.h"
#include "AppTrafficStore.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
#include <winhttp.h>
#include <stdexcept>

#pragma comment(lib, "winhttp.lib")

namespace fs = std::filesystem;

static void Check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct AppTrafficTestAccess
{
    static void Replay(CEtwAppTraffic& collector, unsigned short id, DWORD pid,
        DWORD bytes, long long epoch, bool loopback = false, unsigned char version = 0)
    {
        std::array<BYTE, 80> payload{};
        std::memcpy(payload.data(), &pid, 4);
        std::memcpy(payload.data() + 4, &bytes, 4);
        payload[8] = loopback ? 127 : 32;
        payload[12] = 10;
        payload[24] = 32;
        EVENT_RECORD event{};
        event.EventHeader.ProviderId = { 0x7dd42a49, 0x5329, 0x4832, { 0x8d, 0xfd, 0x43, 0xd9, 0x79, 0x15, 0x3a, 0x88 } };
        event.EventHeader.ProcessId = 0; // Attribution must use the payload, not this field.
        event.EventHeader.EventDescriptor.Id = id;
        event.EventHeader.EventDescriptor.Version = version;
        event.EventHeader.TimeStamp.QuadPart = epoch * 10000000LL + 116444736000000000LL;
        event.UserData = payload.data();
        event.UserDataLength = static_cast<USHORT>(payload.size());
        collector.OnEvent(&event);
    }

    static void Flush(CEtwAppTraffic& collector) { collector.FlushPending(); }

    static void CheckCache(CEtwAppTraffic& collector, unsigned __int64 event_time)
    {
        const auto pid = ::GetCurrentProcessId();
        collector.ClearProcessCache();
        CEtwAppTraffic::ProcessEntry negative;
        negative.retry_after = ::GetTickCount64() + 1000;
        collector.m_path_cache.emplace(pid, std::move(negative));
        Check(collector.ResolveImagePath(pid, event_time).empty(), "negative cache is bounded");
        collector.m_path_cache.at(pid).retry_after = 0;
        Check(!collector.ResolveImagePath(pid, event_time).empty(), "failed PID lookup must retry");
        Check(collector.ResolveImagePath(pid, 1).empty(), "old event must not be charged to a reused PID");
        collector.ClearProcessCache();
    }
};

static std::string Read(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
}

static void StoreTests(const fs::path& root)
{
    // A pinned UTC clock makes midnight and retention tests independent of runner timezone.
    long long now = 1798157100;
    const std::wstring app = L"C:\\apps\\downloader.exe";
    const auto file = root / L"\u6d41\u91cf\u5386\u53f2.dat";
    {
        CAppTrafficStore store(file.wstring(), [&] { return now; });
        store.Load();
        store.AddTraffic(app, 10, 100, now - 23 * 3600);
        store.AddTraffic(app, 20, 200, now - 25 * 3600);
        store.AddTraffic(app, 30, 300, now - 8 * 86400);
        store.AddTraffic(app, 40, 400, now - 31 * 86400);
        Check(store.Query(1).size() == 1 && store.Query(1)[0].Total() == 110,
            "24 hours must cross midnight and exclude 25-hour-old bytes");
        Check(store.Query(7)[0].Total() == 330, "seven-day rolling window");
        Check(store.Query(30)[0].Total() == 660, "thirty-day retention");
        Check(store.Save(), "Unicode filename must save");
        const auto initial_size = fs::file_size(file);
        Check(store.Save() && fs::file_size(file) == initial_size, "clean saves must not append duplicates");
        store.AddTraffic(app, 1, 2);
        Check(store.Save() && Read(file).find("\nS\t") != std::string::npos,
            "normal saves must append only absolute changed-bucket snapshots");
    }
    {
        CAppTrafficStore loaded(file.wstring(), [&] { return now; });
        loaded.Load();
        Check(loaded.Query(30)[0].Total() == 663, "absolute snapshots must replace, not double-count prior bytes");
        now += 32 * 86400;
        loaded.AddTraffic(app, 0, 7);
        Check(loaded.RecordCount() == 1 && loaded.Query(30)[0].Total() == 7,
            "expiration must also run during collection");
    }

    const auto legacy = root / L"legacy.dat";
    {
        std::ofstream out(legacy, std::ios::binary);
        out << "# TrafficMonitor app traffic v1\n20261225\tC:\\apps\\old.exe\t11\t222\n";
    }
    tm day{};
    day.tm_year = 126; day.tm_mon = 11; day.tm_mday = 25; day.tm_hour = 12; day.tm_isdst = -1;
    const long long legacy_now = static_cast<long long>(mktime(&day));
    {
        CAppTrafficStore store(legacy.wstring(), [=] { return legacy_now; });
        store.Load();
        Check(store.HasLegacyData(1) && store.Query(1)[0].Total() == 233, "v1 must migrate without loss");
        Check(store.Save(), "v1 migration must save");
        Check(Read(legacy.wstring() + L".v1.bak").find("20261225\t") != std::string::npos,
            "migration must preserve the original v1 file");
    }
    {
        CAppTrafficStore store(legacy.wstring(), [=] { return legacy_now; });
        store.Load();
        Check(store.HasLegacyData(1) && store.Query(1)[0].Total() == 233,
            "migrated daily records must remain explicitly legacy after restart");
    }

    const auto retry = root / L"retry.dat";
    fs::create_directory(retry);
    {
        CAppTrafficStore store(retry.wstring());
        store.AddTraffic(app, 13, 17);
        Check(!store.Save() && !store.GetLastError().empty(), "failed replacement must be visible");
        fs::remove(retry);
        Check(store.Save() && store.GetLastError().empty(), "failed save must retain dirty state and retry");
    }
    {
        CAppTrafficStore store(retry.wstring());
        store.Load();
        Check(store.Query(1)[0].Total() == 30, "failed save retry must not lose bytes");
    }

    const auto future = root / L"future.dat";
    const std::string unknown = "# TrafficMonitor app traffic v99\nDO NOT OVERWRITE\n";
    { std::ofstream out(future, std::ios::binary); out << unknown; }
    {
        CAppTrafficStore store(future.wstring());
        store.Load();
        store.AddTraffic(app, 1, 2);
        Check(!store.Save() && Read(future) == unknown, "unknown format must be write protected");
    }
    Check(Read(future) == unknown, "destructor must not overwrite unreadable history");

    const auto interrupted = root / L"interrupted.dat";
    {
        CAppTrafficStore store(interrupted.wstring());
        store.AddTraffic(app, 15, 25);
        Check(store.Save(), "prepare interrupted journal");
    }
    {
        std::ofstream out(interrupted, std::ios::app | std::ios::binary);
        const auto minute = static_cast<long long>(time(nullptr)) / 60 * 60;
        out << "S\t" << minute << "\tC:\\apps\\downloader.exe\t1\t2";
    }
    {
        CAppTrafficStore store(interrupted.wstring());
        store.Load();
        Check(store.Query(1)[0].Total() == 40 && store.RejectedRecordCount() == 1,
            "interrupted append without a newline must not replace valid counters");
    }

    const auto malformed = root / L"malformed.dat";
    { std::ofstream out(malformed); out << "# TrafficMonitor app traffic v1\n20261225\tapp.exe\t-1\t2\nbad\n"; }
    {
        CAppTrafficStore store(malformed.wstring(), [=] { return legacy_now; });
        store.Load();
        Check(store.RejectedRecordCount() == 2 && store.Query(30).empty(), "bad counters must not wrap");
        Check(store.Save() && fs::exists(malformed.wstring() + L".recovery.bak"),
            "malformed source must be backed up before rewrite");
    }

    const auto concurrent = root / L"concurrent.dat";
    {
        CAppTrafficStore store(concurrent.wstring());
        std::thread producer([&] { for (int i = 0; i < 20000; ++i) store.AddTraffic(app, 3, 7); });
        std::thread saver([&] { for (int i = 0; i < 20; ++i) Check(store.Save(), "concurrent save"); });
        producer.join();
        saver.join();
        Check(store.Save(), "final concurrent save");
    }
    CAppTrafficStore loaded(concurrent.wstring());
    loaded.Load();
    Check(loaded.Query(1)[0].Total() == 200000, "saving while collecting must not clear new dirty data");
    std::cout << "PASS: rolling windows, retention, Unicode, migration, write protection, save retry, concurrency\n";
}

static void CollectorTests(const fs::path& root)
{
    const long long now = static_cast<long long>(time(nullptr)) + 5;
    CAppTrafficStore store((root / L"replayed.dat").wstring(), [=] { return now; });
    CEtwAppTraffic collector(&store);
    const auto event_time = static_cast<unsigned __int64>(now) * 10000000ULL + 116444736000000000ULL;
    AppTrafficTestAccess::CheckCache(collector, event_time);
    for (const unsigned short id : { 10, 11, 26, 27, 42, 43, 58, 59 })
        AppTrafficTestAccess::Replay(collector, id, ::GetCurrentProcessId(), 100 + id, now);
    for (const unsigned short id : { 12, 13, 14, 28, 29 })
        AppTrafficTestAccess::Replay(collector, id, ::GetCurrentProcessId(), 999999, now);
    AppTrafficTestAccess::Replay(collector, 11, ::GetCurrentProcessId(), 999999, now, true);
    AppTrafficTestAccess::Replay(collector, 11, ::GetCurrentProcessId(), 999999, now, false, 99);
    AppTrafficTestAccess::Replay(collector, 43, 0xfffffffe, 1000, now);
    AppTrafficTestAccess::Flush(collector);
    const auto items = store.Query(1);
    Check(items.size() == 2, "real callback must charge payload PID and keep unknown bytes");
    const auto known = std::find_if(items.begin(), items.end(), [](const auto& item)
    { return item.exe_path != L"[Unattributed traffic]"; });
    Check(known != items.end() && known->up_bytes == 536 && known->down_bytes == 540,
        "all TCP/UDP IPv4/IPv6 events must reach the store exactly once");
    const auto health = collector.GetDiagnostics();
    Check(health.events == 9 && health.unattributed_bytes == 1000 && health.invalid_events == 1 &&
        health.loopback_bytes == 999999, "collector diagnostic counters");
    Check(health.observed_bytes[1] == 253 && health.observed_bytes[3] == 317, "IPv6 diagnostics");
    Check(store.Save(), "callback output must persist");
    CAppTrafficStore loaded(store.GetFilePath(), [=] { return now; });
    loaded.Load();
    unsigned __int64 up = 0, down = 0;
    loaded.QueryTotal(1, up, down);
    Check(up == 536 && down == 1540, "callback bytes must survive persistence");
    std::cout << "PASS: production EVENT_RECORD -> PID -> batch -> store -> disk replay, all eight events\n";
}

struct HttpHandle
{
    HINTERNET value{};
    ~HttpHandle() { if (value) ::WinHttpCloseHandle(value); }
};

static unsigned __int64 DownloadFixture()
{
    HttpHandle session{ ::WinHttpOpen(L"TrafficMonitor-collector-regression/1", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
    Check(session.value != nullptr, "WinHttpOpen");
    ::WinHttpSetTimeouts(session.value, 15000, 15000, 15000, 15000);
    HttpHandle connection{ ::WinHttpConnect(session.value, L"speed.cloudflare.com", INTERNET_DEFAULT_HTTPS_PORT, 0) };
    Check(connection.value != nullptr, "WinHttpConnect");
    HttpHandle request{ ::WinHttpOpenRequest(connection.value, L"GET", L"/__down?bytes=1048576",
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) };
    Check(request.value != nullptr, "WinHttpOpenRequest");
    Check(::WinHttpSendRequest(request.value, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) != FALSE, "send live test request");
    Check(::WinHttpReceiveResponse(request.value, nullptr) != FALSE, "receive live test response");
    DWORD status = 0, length = sizeof(status);
    Check(::WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX) && status == 200,
        "live endpoint must return HTTP 200; environmental failure is not a passing test");
    std::array<char, 65536> buffer{};
    unsigned __int64 total = 0;
    for (;;)
    {
        DWORD received = 0;
        Check(::WinHttpReadData(request.value, buffer.data(), static_cast<DWORD>(buffer.size()), &received) != FALSE,
            "read live test body");
        if (received == 0) break;
        total += received;
    }
    Check(total == 1048576, "live fixture must transfer the full known-size body");
    return total;
}

static void LiveTests(const fs::path& root)
{
    CAppTrafficStore store((root / L"live.dat").wstring());
    CEtwAppTraffic collector(&store);
    if (!collector.Start())
    {
        std::wcerr << collector.GetLastError() << L'\n';
        Check(false, "real ETW session must start; administrator permissions are required");
    }
    wchar_t image[32768]{};
    Check(::GetModuleFileNameW(nullptr, image, 32768) != 0, "get test process image");
    const auto own_download = [&]
    {
        unsigned __int64 total = 0;
        for (const auto& item : store.Query(1))
            if (_wcsicmp(item.exe_path.c_str(), image) == 0) total += item.down_bytes;
        return total;
    };
    const auto verify_download = [&]
    {
        const auto before = own_download();
        const auto body = DownloadFixture();
        for (int i = 0; i < 100 && own_download() < before + body; ++i) ::Sleep(100);
        const auto counted = own_download() - before;
        std::cout << "Live download: body=" << body << ", process ETW download=" << counted << '\n';
        Check(counted >= body && counted <= body * 4, "live download must be attributed to its actual process");
    };
    verify_download();

    const auto& name = collector.GetSessionName();
    std::vector<BYTE> buffer(sizeof(EVENT_TRACE_PROPERTIES) + (name.size() + 1) * sizeof(wchar_t));
    auto properties = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buffer.data());
    properties->Wnode.BufferSize = static_cast<ULONG>(buffer.size());
    properties->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    Check(::ControlTraceW(0, name.c_str(), properties, EVENT_TRACE_CONTROL_STOP) == ERROR_SUCCESS,
        "stop only the test's own session");
    for (int i = 0; i < 100 && collector.IsRunning(); ++i) ::Sleep(50);
    Check(!collector.IsRunning(), "consumer must observe external session stop");
    Check(collector.EnsureRunning() && collector.GetDiagnostics().restarts == 1,
        "watchdog must recover even after consumer running became false");
    verify_download();
    collector.Stop();
    const auto health = collector.GetDiagnostics();
    Check(health.lost_events == 0 && health.lost_buffers == 0 && health.invalid_events == 0,
        "live fixture must not silently lose or reject ETW events");
    Check(store.Save(), "live capture must persist");
    std::cout << "PASS: actual ETW download attribution and recovery after external session stop\n";
}

int main(int argc, char** argv)
{
    wchar_t temporary[MAX_PATH]{};
    if (::GetTempPathW(MAX_PATH, temporary) == 0) return 1;
    const fs::path root = fs::path(temporary) / (L"TrafficMonitor-tests-" +
        std::to_wstring(::GetCurrentProcessId()) + L"-" + std::to_wstring(::GetTickCount64()));
    try
    {
        fs::create_directory(root);
        StoreTests(root);
        CollectorTests(root);
        if (argc > 1 && std::string(argv[1]) == "--live") LiveTests(root);
        fs::remove_all(root);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        fs::remove_all(root);
        return 1;
    }
}
