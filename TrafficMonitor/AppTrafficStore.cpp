#include "stdafx.h"
#include "AppTrafficStore.h"
#include <fstream>
#include <sstream>
#include <algorithm>
#include <ctime>

namespace
{
    const char* kHeader = "# TrafficMonitor app traffic v1";

    std::string W2U8(const std::wstring& w)
    {
        if (w.empty())
            return std::string();
        int n = ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (n <= 0)
            return std::string();
        std::string s(static_cast<size_t>(n), '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &s[0], n, nullptr, nullptr);
        return s;
    }

    std::wstring U82W(const std::string& s)
    {
        if (s.empty())
            return std::wstring();
        int n = ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0)
            return std::wstring();
        std::wstring w(static_cast<size_t>(n), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
        return w;
    }

    // Split by tab, keeping empty fields
    std::vector<std::string> SplitTab(const std::string& line)
    {
        std::vector<std::string> out;
        size_t start = 0;
        while (true)
        {
            size_t pos = line.find('\t', start);
            if (pos == std::string::npos)
            {
                out.push_back(line.substr(start));
                break;
            }
            out.push_back(line.substr(start, pos - start));
            start = pos + 1;
        }
        return out;
    }
}

std::wstring AppTrafficItem::DisplayName() const
{
    size_t pos = exe_path.find_last_of(L"\\/");
    if (pos == std::wstring::npos)
        return exe_path;
    if (pos + 1 >= exe_path.size())
        return exe_path;
    return exe_path.substr(pos + 1);
}

CAppTrafficStore::CAppTrafficStore(const std::wstring& file_path)
    : m_file_path(file_path)
{
}

CAppTrafficStore::~CAppTrafficStore()
{
    try
    {
        Save();
    }
    catch (...)
    {
    }
}

int CAppTrafficStore::TodayKey()
{
    time_t t = time(nullptr);
    struct tm local {};
    localtime_s(&local, &t);
    return (local.tm_year + 1900) * 10000 + (local.tm_mon + 1) * 100 + local.tm_mday;
}

int CAppTrafficStore::DateKeyOffset(int days_ago)
{
    time_t t = time(nullptr);
    struct tm local {};
    localtime_s(&local, &t);
    local.tm_mday -= days_ago;
    local.tm_hour = 12;      // noon avoids DST edge cases
    local.tm_min = 0;
    local.tm_sec = 0;
    time_t shifted = mktime(&local);
    struct tm out {};
    localtime_s(&out, &shifted);
    return (out.tm_year + 1900) * 10000 + (out.tm_mon + 1) * 100 + out.tm_mday;
}

void CAppTrafficStore::Load()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_data.clear();
    m_loaded = true;

    std::ifstream in(W2U8(m_file_path).c_str(), std::ios::binary);
    if (!in.is_open())
        return;

    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty() || line[0] == '#')
            continue;
        // strip CR
        if (!line.empty() && line.back() == '\r')
            line.pop_back();

        std::vector<std::string> f = SplitTab(line);
        if (f.size() < 4)
            continue;

        int date_key = 0;
        try
        {
            date_key = std::stoi(f[0]);
        }
        catch (...)
        {
            continue;
        }
        if (date_key <= 0)
            continue;

        std::wstring path = U82W(f[1]);
        if (path.empty())
            continue;

        unsigned __int64 up = 0, down = 0;
        try
        {
            up = std::stoull(f[2]);
            down = std::stoull(f[3]);
        }
        catch (...)
        {
            continue;
        }

        AppTrafficItem& item = m_data[date_key][path];
        item.exe_path = path;
        item.up_bytes += up;
        item.down_bytes += down;
    }

    PruneExpired();
    m_dirty = false;
}

void CAppTrafficStore::Save()
{
    std::map<int, std::map<std::wstring, AppTrafficItem>> snapshot;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        snapshot = m_data;
        m_dirty = false;
        m_last_save_epoch = static_cast<long long>(time(nullptr));
    }

    // Write to temp then replace, so a crash mid-write does not destroy history
    std::wstring tmp_path_w = m_file_path + L".tmp";
    std::string tmp_path = W2U8(tmp_path_w);
    {
        std::ofstream out(tmp_path.c_str(), std::ios::binary | std::ios::trunc);
        if (!out.is_open())
            return;
        out << kHeader << "\n";
        for (const auto& day : snapshot)
        {
            for (const auto& kv : day.second)
            {
                const AppTrafficItem& item = kv.second;
                out << day.first << '\t'
                    << W2U8(item.exe_path) << '\t'
                    << item.up_bytes << '\t'
                    << item.down_bytes << '\n';
            }
        }
    }

    ::MoveFileExW(tmp_path_w.c_str(), m_file_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

void CAppTrafficStore::FlushIfDirty()
{
    bool dirty;
    long long last_save;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        dirty = m_dirty;
        last_save = m_last_save_epoch;
    }
    if (!dirty)
        return;

    // ETW traffic keeps the store dirty continuously, so writing on every call
    // would hammer the disk. Persist at most once every 20 seconds.
    long long now = static_cast<long long>(time(nullptr));
    if (last_save != 0 && now - last_save < 20)
        return;

    Save();
}

void CAppTrafficStore::AddTraffic(const std::wstring& exe_path, unsigned __int64 up_bytes, unsigned __int64 down_bytes)
{
    if (exe_path.empty())
        return;
    if (up_bytes == 0 && down_bytes == 0)
        return;

    std::lock_guard<std::mutex> lock(m_mutex);
    int key = TodayKey();
    AppTrafficItem& item = m_data[key][exe_path];
    item.exe_path = exe_path;
    item.up_bytes += up_bytes;
    item.down_bytes += down_bytes;
    m_dirty = true;
}

std::vector<AppTrafficItem> CAppTrafficStore::Query(int days) const
{
    if (days < 1)
        days = 1;

    int cutoff = DateKeyOffset(days - 1);

    std::map<std::wstring, AppTrafficItem> agg;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto it = m_data.lower_bound(cutoff); it != m_data.end(); ++it)
        {
            for (const auto& kv : it->second)
            {
                AppTrafficItem& a = agg[kv.first];
                a.exe_path = kv.second.exe_path;
                a.up_bytes += kv.second.up_bytes;
                a.down_bytes += kv.second.down_bytes;
            }
        }
    }

    std::vector<AppTrafficItem> result;
    result.reserve(agg.size());
    for (const auto& kv : agg)
        result.push_back(kv.second);

    std::sort(result.begin(), result.end(), [](const AppTrafficItem& a, const AppTrafficItem& b)
    {
        return a.Total() > b.Total();
    });
    return result;
}

void CAppTrafficStore::QueryTotal(int days, unsigned __int64& up, unsigned __int64& down) const
{
    up = 0;
    down = 0;
    std::vector<AppTrafficItem> items = Query(days);
    for (const auto& item : items)
    {
        up += item.up_bytes;
        down += item.down_bytes;
    }
}

size_t CAppTrafficStore::RecordCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t count = 0;
    for (const auto& day : m_data)
        count += day.second.size();
    return count;
}

void CAppTrafficStore::PruneExpired()
{
    int cutoff = DateKeyOffset(m_retain_days - 1);
    auto it = m_data.begin();
    while (it != m_data.end())
    {
        if (it->first < cutoff)
            it = m_data.erase(it);
        else
            ++it;
    }
}
