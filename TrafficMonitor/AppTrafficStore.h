#pragma once
#include <string>
#include <map>
#include <vector>
#include <mutex>
#include <functional>
#include <cstdint>
#include <set>

// Per-application traffic aggregation.
// New data is keyed by (UTC minute, full exe path). Legacy daily records remain
// separate: their missing timestamps cannot be reconstructed honestly.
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
    using Clock = std::function<long long()>;
    CAppTrafficStore(const std::wstring& file_path, Clock clock = {});
    ~CAppTrafficStore();

    // Load from disk, dropping records older than m_retain_days
    void Load();
    // Append changed bucket snapshots; atomically compact once per UTC day.
    bool Save();
    // Save only if something changed since last save
    void FlushIfDirty();

    // Called from the ETW consumer thread. Thread-safe.
    void AddTraffic(const std::wstring& exe_path, unsigned __int64 up_bytes,
        unsigned __int64 down_bytes, long long event_epoch = 0);

    // Rolling N * 24 hours, at one-minute resolution, sorted by total desc.
    // If legacy daily data overlaps the range, include it and expose that fact.
    std::vector<AppTrafficItem> Query(int days) const;

    // Sum over the last N days (all apps)
    void QueryTotal(int days, unsigned __int64& up, unsigned __int64& down) const;

    void SetRetainDays(int days);
    int GetRetainDays() const;

    const std::wstring& GetFilePath() const { return m_file_path; }
    // Number of distinct (time bucket, app) records currently held
    size_t RecordCount() const;
    bool HasLegacyData(int days) const;
    std::wstring GetLastError() const;
    size_t RejectedRecordCount() const;

private:
    static long long Minute(long long epoch);
    static bool LegacyBounds(int key, long long& begin, long long& end);
    void PruneExpired(long long now);
    bool SetSaveError(const wchar_t* operation, unsigned long code);

    std::wstring m_file_path;
    using Items = std::map<std::wstring, AppTrafficItem>;
    std::map<long long, Items> m_data;
    std::map<int, Items> m_legacy_data;
    std::map<long long, std::set<std::wstring>> m_changed;
    Clock m_clock;
    int m_retain_days{ 30 };
    mutable bool m_dirty{ false };
    bool m_needs_legacy_backup{ false };
    bool m_needs_recovery_backup{ false };
    bool m_write_blocked{ false };
    bool m_force_rewrite{ true };
    long long m_compacted_day{};
    std::uint64_t m_generation{};
    unsigned long long m_last_save_tick{};
    long long m_last_prune_minute{};
    size_t m_rejected_records{};
    std::wstring m_last_error;
    mutable std::mutex m_mutex;
    std::mutex m_save_mutex;
};
