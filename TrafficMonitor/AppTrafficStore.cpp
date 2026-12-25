#ifndef APP_TRAFFIC_STANDALONE
#include "stdafx.h"
#else
#include <windows.h>
#endif
#include "AppTrafficStore.h"
#include <fstream>
#include <sstream>
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <charconv>
#include <limits>

namespace
{
    const char* kHeader = "# TrafficMonitor app traffic v2 (UTC minute buckets; D = legacy local day)";

    std::string W2U8(const std::wstring& w)
    {
        if (w.empty()) return {};
        const int n = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(),
            static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return {};
        std::string s(static_cast<size_t>(n), '\0');
        ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.data(),
            static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
        return s;
    }

    std::wstring U82W(const std::string& s)
    {
        if (s.empty()) return {};
        const int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
            static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0) return {};
        std::wstring w(static_cast<size_t>(n), L'\0');
        ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
            static_cast<int>(s.size()), &w[0], n);
        return w;
    }

    std::vector<std::string> SplitTab(const std::string& line)
    {
        std::vector<std::string> out;
        size_t start = 0;
        for (;;)
        {
            const size_t pos = line.find('\t', start);
            out.push_back(line.substr(start, pos == std::string::npos ? pos : pos - start));
            if (pos == std::string::npos) return out;
            start = pos + 1;
        }
    }

    template<class T> bool ParseUnsigned(const std::string& text, T& value)
    {
        if (text.empty() || text.front() < '0' || text.front() > '9') return false;
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        return result.ec == std::errc() && result.ptr == text.data() + text.size();
    }

    bool Accumulate(AppTrafficItem& item, const std::wstring& path,
        unsigned __int64 up, unsigned __int64 down)
    {
        const auto maximum = (std::numeric_limits<unsigned __int64>::max)();
        if (up > maximum - down || item.up_bytes > maximum - up ||
            item.down_bytes > maximum - down || item.Total() > maximum - (up + down))
            return false;
        item.exe_path = path;
        item.up_bytes += up;
        item.down_bytes += down;
        return true;
    }
}

std::wstring AppTrafficItem::DisplayName() const
{
    const size_t pos = exe_path.find_last_of(L"\\/");
    return pos == std::wstring::npos || pos + 1 >= exe_path.size() ? exe_path : exe_path.substr(pos + 1);
}

CAppTrafficStore::CAppTrafficStore(const std::wstring& file_path, Clock clock)
    : m_file_path(file_path), m_clock(clock ? std::move(clock) : Clock([] { return static_cast<long long>(time(nullptr)); }))
{
}

CAppTrafficStore::~CAppTrafficStore()
{
    try { Save(); } catch (...) { }
}

long long CAppTrafficStore::Minute(long long epoch)
{
    return epoch / 60 * 60;
}

bool CAppTrafficStore::LegacyBounds(int key, long long& begin, long long& end)
{
    struct tm local {};
    local.tm_year = key / 10000 - 1900;
    local.tm_mon = key / 100 % 100 - 1;
    local.tm_mday = key % 100;
    local.tm_isdst = -1;
    const time_t start = mktime(&local);
    if (start < 0 || (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday != key)
        return false;
    begin = static_cast<long long>(start);
    ++local.tm_mday;
    local.tm_isdst = -1;
    end = static_cast<long long>(mktime(&local));
    return end > begin;
}

void CAppTrafficStore::Load()
{
    std::lock_guard<std::mutex> save_lock(m_save_mutex);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_write_blocked = true;
    }
    const DWORD attributes = ::GetFileAttributesW(m_file_path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES && ::GetLastError() == ERROR_FILE_NOT_FOUND)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_write_blocked = false;
        return;
    }
    std::ifstream in(std::filesystem::path(m_file_path), std::ios::binary);
    if (!in.is_open())
    {
        SetSaveError(L"Open history", ::GetLastError());
        return;
    }
    std::map<long long, Items> minutes;
    std::map<int, Items> legacy;
    size_t rejected = 0;
    bool needs_backup = false;
    long long compacted_day = 0;
    std::string line;
    while (std::getline(in, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("# compacted-day ", 0) == 0)
        {
            ParseUnsigned(line.substr(16), compacted_day);
            continue;
        }
        if (line.rfind("# TrafficMonitor app traffic v", 0) == 0 &&
            line != "# TrafficMonitor app traffic v1" && line != kHeader)
        {
            SetSaveError(L"Unsupported history version; original file preserved", ERROR_REVISION_MISMATCH);
            return;
        }
        if (line.empty() || line.front() == '#') continue;
        const auto fields = SplitTab(line);
        const bool tagged = fields.size() == 5 && (fields[0] == "M" || fields[0] == "D" || fields[0] == "S");
        if (tagged && fields[0] == "S" && in.eof()) { ++rejected; continue; }
        if (!tagged && fields.size() != 4) { ++rejected; continue; }
        const size_t offset = tagged ? 1 : 0;
        long long key = 0;
        unsigned __int64 up = 0, down = 0;
        const std::wstring path = U82W(fields[offset + 1]);
        if (!ParseUnsigned(fields[offset], key) || key <= 0 || path.empty() ||
            !ParseUnsigned(fields[offset + 2], up) || !ParseUnsigned(fields[offset + 3], down))
        { ++rejected; continue; }
        if (tagged && (fields[0] == "M" || fields[0] == "S"))
        {
            AppTrafficItem item = fields[0] == "S" ? AppTrafficItem{} : minutes[key][path];
            if (key % 60 != 0 || !Accumulate(item, path, up, down)) ++rejected;
            else minutes[key][path] = std::move(item);
        }
        else
        {
            long long begin = 0, end = 0;
            if (key > 99991231 || !LegacyBounds(static_cast<int>(key), begin, end) ||
                !Accumulate(legacy[static_cast<int>(key)][path], path, up, down)) ++rejected;
            if (!tagged) needs_backup = true;
        }
    }
    if (in.bad()) { SetSaveError(L"Read history", ERROR_READ_FAULT); return; }
    std::lock_guard<std::mutex> lock(m_mutex);
    m_data.swap(minutes);
    m_legacy_data.swap(legacy);
    m_needs_legacy_backup = needs_backup;
    m_rejected_records = rejected;
    m_needs_recovery_backup = rejected != 0;
    m_write_blocked = false;
    m_changed.clear();
    m_compacted_day = compacted_day;
    m_force_rewrite = needs_backup || rejected != 0 || compacted_day != m_clock() / 86400;
    PruneExpired(m_clock());
    ++m_generation;
    m_dirty = needs_backup || rejected != 0;
    m_last_error.clear();
}

bool CAppTrafficStore::SetSaveError(const wchar_t* operation, unsigned long code)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_last_error = std::wstring(operation) + L" failed (" + std::to_wstring(code) + L")";
    return false;
}

bool CAppTrafficStore::Save()
{
    std::lock_guard<std::mutex> save_lock(m_save_mutex);
    std::map<long long, Items> snapshot;
    std::map<int, Items> legacy;
    std::uint64_t generation = 0;
    bool needs_backup = false;
    bool needs_recovery_backup = false;
    bool rewrite = false;
    long long compacted_day = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_write_blocked) return false;
        if (!m_dirty) return m_last_error.empty();
        PruneExpired(m_clock());
        compacted_day = m_clock() / 86400;
        rewrite = m_force_rewrite || m_compacted_day != compacted_day;
        if (rewrite)
        {
            snapshot = m_data;
            legacy = m_legacy_data;
        }
        else
        {
            for (const auto& bucket : m_changed)
            {
                const auto items = m_data.find(bucket.first);
                if (items == m_data.end()) continue;
                for (const auto& path : bucket.second)
                {
                    const auto item = items->second.find(path);
                    if (item != items->second.end()) snapshot[bucket.first][path] = item->second;
                }
            }
        }
        generation = m_generation;
        needs_backup = m_needs_legacy_backup;
        needs_recovery_backup = m_needs_recovery_backup;
    }
    if (needs_backup && !::CopyFileW(m_file_path.c_str(), (m_file_path + L".v1.bak").c_str(), TRUE) &&
        ::GetLastError() != ERROR_FILE_EXISTS)
        return SetSaveError(L"Back up legacy history", ::GetLastError());
    if (needs_recovery_backup && !::CopyFileW(m_file_path.c_str(), (m_file_path + L".recovery.bak").c_str(), TRUE) &&
        ::GetLastError() != ERROR_FILE_EXISTS)
        return SetSaveError(L"Back up damaged history", ::GetLastError());

    const std::wstring temporary = m_file_path + L".tmp";
    const std::wstring target = rewrite ? temporary : m_file_path;
    // If an append is interrupted, retry from a complete in-memory snapshot.
    // Absolute S records are idempotent, including after a partial failed save.
    if (!rewrite)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_force_rewrite = true;
    }
    std::ofstream out(std::filesystem::path(target), std::ios::binary | (rewrite ? std::ios::trunc : std::ios::app));
    if (!out.is_open()) return SetSaveError(L"Create temporary history", ::GetLastError());
    if (rewrite) out << kHeader << '\n' << "# compacted-day " << compacted_day << '\n';
    const auto write = [&out](const auto& buckets, char kind)
    {
        for (const auto& bucket : buckets)
            for (const auto& entry : bucket.second)
                out << kind << '\t' << bucket.first << '\t' << W2U8(entry.first) << '\t'
                    << entry.second.up_bytes << '\t' << entry.second.down_bytes << '\n';
    };
    write(snapshot, rewrite ? 'M' : 'S');
    write(legacy, 'D');
    out.flush();
    const bool written = out.good();
    out.close();
    if (!written || out.fail()) return SetSaveError(L"Write history", ERROR_WRITE_FAULT);
    HANDLE file = ::CreateFileW(target.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return SetSaveError(L"Open history for flush", ::GetLastError());
    const BOOL flushed = ::FlushFileBuffers(file);
    const DWORD flush_error = ::GetLastError();
    ::CloseHandle(file);
    if (!flushed) return SetSaveError(L"Flush history", flush_error);
    if (rewrite && !::MoveFileExW(temporary.c_str(), m_file_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return SetSaveError(L"Replace history", ::GetLastError());
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_generation == generation)
    {
        m_dirty = false;
        m_changed.clear();
    }
    else
    {
        // Remove only the revisions actually written. A busy collector must not
        // keep old dirty buckets forever just because another bucket changed.
        for (const auto& bucket : snapshot)
        {
            auto changed = m_changed.find(bucket.first);
            const auto current = m_data.find(bucket.first);
            if (changed == m_changed.end()) continue;
            for (const auto& entry : bucket.second)
            {
                if (current == m_data.end()) { changed->second.erase(entry.first); continue; }
                const auto item = current->second.find(entry.first);
                if (item == current->second.end() ||
                    (item->second.up_bytes == entry.second.up_bytes && item->second.down_bytes == entry.second.down_bytes))
                    changed->second.erase(entry.first);
            }
            if (changed->second.empty()) m_changed.erase(changed);
        }
        m_dirty = !m_changed.empty();
    }
    m_force_rewrite = false;
    m_compacted_day = compacted_day;
    m_needs_legacy_backup = false;
    m_needs_recovery_backup = false;
    m_last_save_tick = ::GetTickCount64();
    m_last_error.clear();
    return true;
}

void CAppTrafficStore::FlushIfDirty()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_dirty || (m_last_save_tick != 0 && ::GetTickCount64() - m_last_save_tick < 20000)) return;
    }
    Save();
}

void CAppTrafficStore::AddTraffic(const std::wstring& path, unsigned __int64 up,
    unsigned __int64 down, long long event_epoch)
{
    if (path.empty() || path.find_first_of(L"\t\r\n") != std::wstring::npos || (up == 0 && down == 0)) return;
    const long long now = m_clock();
    const long long key = Minute(event_epoch == 0 ? now : event_epoch);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (key < Minute(now - static_cast<long long>(m_retain_days) * 86400) || key > Minute(now + 60)) return;
    if (m_last_prune_minute != Minute(now))
    {
        PruneExpired(now);
        m_last_prune_minute = Minute(now);
    }
    if (!Accumulate(m_data[key][path], path, up, down))
    {
        m_last_error = L"Traffic counter overflow";
        return;
    }
    ++m_generation;
    m_dirty = true;
    m_changed[key].insert(path);
}

std::vector<AppTrafficItem> CAppTrafficStore::Query(int days) const
{
    const long long now = m_clock();
    const long long cutoff = Minute(now - static_cast<long long>((std::max)(1, days)) * 86400);
    Items aggregate;
    const auto add = [&aggregate](const Items& items)
    {
        for (const auto& item : items)
            Accumulate(aggregate[item.first], item.first, item.second.up_bytes, item.second.down_bytes);
    };
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_data.lower_bound(cutoff); it != m_data.end() && it->first <= Minute(now); ++it)
            add(it->second);
        for (const auto& day : m_legacy_data)
        {
            long long begin = 0, end = 0;
            if (LegacyBounds(day.first, begin, end) && end > cutoff && begin <= now) add(day.second);
        }
    }
    std::vector<AppTrafficItem> result;
    for (const auto& item : aggregate)
        if (item.second.Total() != 0) result.push_back(item.second);
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b)
    { return a.Total() != b.Total() ? a.Total() > b.Total() : a.exe_path < b.exe_path; });
    return result;
}

void CAppTrafficStore::QueryTotal(int days, unsigned __int64& up, unsigned __int64& down) const
{
    up = down = 0;
    for (const auto& item : Query(days)) { up += item.up_bytes; down += item.down_bytes; }
}

bool CAppTrafficStore::HasLegacyData(int days) const
{
    const long long now = m_clock();
    const long long cutoff = Minute(now - static_cast<long long>((std::max)(1, days)) * 86400);
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& day : m_legacy_data)
    {
        long long begin = 0, end = 0;
        if (LegacyBounds(day.first, begin, end) && end > cutoff && begin <= now) return true;
    }
    return false;
}

std::wstring CAppTrafficStore::GetLastError() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_last_error;
}

size_t CAppTrafficStore::RejectedRecordCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_rejected_records;
}

size_t CAppTrafficStore::RecordCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = 0;
    for (const auto& bucket : m_data) count += bucket.second.size();
    for (const auto& bucket : m_legacy_data) count += bucket.second.size();
    return count;
}

void CAppTrafficStore::SetRetainDays(int days)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_retain_days = (std::max)(30, days);
}

int CAppTrafficStore::GetRetainDays() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_retain_days;
}

void CAppTrafficStore::PruneExpired(long long now)
{
    const long long cutoff = Minute(now - static_cast<long long>(m_retain_days) * 86400);
    m_data.erase(m_data.begin(), m_data.lower_bound(cutoff));
    m_changed.erase(m_changed.begin(), m_changed.lower_bound(cutoff));
    for (auto it = m_legacy_data.begin(); it != m_legacy_data.end();)
    {
        long long begin = 0, end = 0;
        if (!LegacyBounds(it->first, begin, end) || end <= cutoff) it = m_legacy_data.erase(it);
        else ++it;
    }
}
