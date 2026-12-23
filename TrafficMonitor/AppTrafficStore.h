#pragma once
#include <string>
#include <map>
#include <vector>
#include <mutex>

// Per-application traffic aggregation.
// Data is keyed by (local date, full exe path). Date is stored as yyyymmdd int.
// Byte counts are raw bytes (not KB) to avoid precision loss for small apps.

struct AppTrafficItem
{
    std::wstring exe_path;
    unsigned __int64 up_bytes{};
    unsigned __int64 down_bytes{};

    unsigned __int64 Total() const { return up_bytes + down_bytes; }
    // Display name: file name only, keep extension for clarity
    std::wstring DisplayName() const;
};

class CAppTrafficStore
{
public:
    CAppTrafficStore(const std::wstring& file_path);
    ~CAppTrafficStore();

    // Load from disk, dropping records older than m_retain_days
    void Load();
    // Full rewrite of the data file
    void Save();
    // Save only if something changed since last save
    void FlushIfDirty();

    // Called from the ETW consumer thread. Thread-safe.
    void AddTraffic(const std::wstring& exe_path, unsigned __int64 up_bytes, unsigned __int64 down_bytes);

    // Aggregate over the last N days (including today), sorted by total desc.
    // days = 1 means "today only".
    std::vector<AppTrafficItem> Query(int days) const;

    // Sum over the last N days (all apps)
    void QueryTotal(int days, unsigned __int64& up, unsigned __int64& down) const;

    void SetRetainDays(int days) { m_retain_days = days; }
    int GetRetainDays() const { return m_retain_days; }

    const std::wstring& GetFilePath() const { return m_file_path; }
    // Number of distinct (date, app) records currently held
    size_t RecordCount() const;

private:
    static int TodayKey();
    static int DateKeyOffset(int days_ago);
    void PruneExpired();

    std::wstring m_file_path;
    // date(yyyymmdd) -> exe_path -> item
    std::map<int, std::map<std::wstring, AppTrafficItem>> m_data;
    int m_retain_days{ 30 };
    mutable bool m_dirty{ false };
    mutable bool m_loaded{ false };
    // Epoch seconds of the last successful Save(); used to throttle periodic flushes
    long long m_last_save_epoch{};
    mutable std::mutex m_mutex;
};
