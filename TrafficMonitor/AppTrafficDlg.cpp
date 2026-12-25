// AppTrafficDlg.cpp : per-application traffic viewer
//

#include "stdafx.h"
#include "TrafficMonitor.h"
#include "AppTrafficDlg.h"
#include "afxdialogex.h"
#include "Common.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

IMPLEMENT_DYNAMIC(CAppTrafficDlg, CBaseDialog)

CAppTrafficDlg::CAppTrafficDlg(CAppTrafficStore& store, CEtwAppTraffic& collector, CWnd* pParent /*=NULL*/)
    : CBaseDialog(IDD_APP_TRAFFIC_DIALOG, pParent), m_store(store), m_collector(collector)
{
}

CAppTrafficDlg::~CAppTrafficDlg()
{
}

CString CAppTrafficDlg::GetDialogName() const
{
    return _T("AppTrafficDlg");
}

void CAppTrafficDlg::DoDataExchange(CDataExchange* pDX)
{
    CBaseDialog::DoDataExchange(pDX);
    DDX_Control(pDX, IDC_APP_TRAFFIC_LIST, m_list);
}

BEGIN_MESSAGE_MAP(CAppTrafficDlg, CBaseDialog)
    ON_BN_CLICKED(IDC_APP_TRAFFIC_24H, &CAppTrafficDlg::OnBnClicked24h)
    ON_BN_CLICKED(IDC_APP_TRAFFIC_7D, &CAppTrafficDlg::OnBnClicked7d)
    ON_BN_CLICKED(IDC_APP_TRAFFIC_30D, &CAppTrafficDlg::OnBnClicked30d)
    ON_WM_SIZE()
    ON_WM_TIMER()
    ON_WM_DESTROY()
END_MESSAGE_MAP()

void CAppTrafficDlg::LayoutControls()
{
    if (!m_ready)
        return;
    CRect client;
    GetClientRect(&client);
    CRect list = GetControlRect(IDC_APP_TRAFFIC_LIST);
    const int margin = list.left;
    CWnd* summary = GetDlgItem(IDC_APP_TRAFFIC_TOTAL);
    CString text;
    summary->GetWindowText(text);
    CClientDC dc(summary);
    CFont* old_font = dc.SelectObject(summary->GetFont());
    CRect measured(0, 0, max(1, client.Width() - 2 * margin), 0);
    dc.DrawText(text, measured, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    if (old_font != nullptr) dc.SelectObject(old_font);
    const int summary_height = max(DPI(36), measured.Height() + DPI(4));
    const int summary_top = max(list.top + DPI(64), client.bottom - margin - summary_height);
    m_list.SetWindowPos(nullptr, margin, list.top, max(0, client.Width() - 2 * margin),
        max(0, summary_top - DPI(6) - list.top), SWP_NOZORDER | SWP_NOACTIVATE);
    GetDlgItem(IDC_APP_TRAFFIC_TOTAL)->SetWindowPos(nullptr, margin, summary_top,
        max(0, client.Width() - 2 * margin), summary_height, SWP_NOZORDER | SWP_NOACTIVATE);
}

void CAppTrafficDlg::OnSize(UINT nType, int cx, int cy)
{
    CBaseDialog::OnSize(nType, cx, cy);
    if (nType != SIZE_MINIMIZED)
        LayoutControls();
}

void CAppTrafficDlg::OnTimer(UINT_PTR nIDEvent)
{
    if (nIDEvent == 1)
        RefreshList();
    CBaseDialog::OnTimer(nIDEvent);
}

void CAppTrafficDlg::OnDestroy()
{
    m_ready = false;
    KillTimer(1);
    CBaseDialog::OnDestroy();
}

BOOL CAppTrafficDlg::OnInitDialog()
{
    CBaseDialog::OnInitDialog();

    SetIcon(theApp.GetMenuIcon(IDI_STATISTICS), FALSE);

    // Caption, radio labels and the summary label are translated by
    // CBaseDialog::OnInitDialog through their TXT_ resource text.

    InitListCtrl();
    m_ready = true;
    LayoutControls();
    SetRange(1);
    SetTimer(1, 2000, nullptr);

    return TRUE;
}

void CAppTrafficDlg::InitListCtrl()
{
    m_list.Initialize();
}

void CAppTrafficDlg::SetRange(int days)
{
    m_range_days = days;
    UINT id = IDC_APP_TRAFFIC_24H;
    if (days >= 30)
        id = IDC_APP_TRAFFIC_30D;
    else if (days >= 7)
        id = IDC_APP_TRAFFIC_7D;
    CheckRadioButton(IDC_APP_TRAFFIC_24H, IDC_APP_TRAFFIC_30D, id);
    RefreshList();
}

CString CAppTrafficDlg::FormatBytes(unsigned __int64 bytes)
{
    const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 4)
    {
        value /= 1024.0;
        ++unit;
    }

    CString str;
    if (unit == 0)
        str.Format(_T("%I64u %s"), bytes, units[unit]);
    else
        str.Format(_T("%.2f %s"), value, units[unit]);
    return str;
}

void CAppTrafficDlg::RefreshList()
{
    m_list.CaptureViewState();
    // Largest first, matching the ordering CAppTrafficStore::Query already applies.
    m_items = m_store.Query(m_range_days);
    m_list.SetItems(&m_items);
    m_list.RefreshRows();

    UpdateSummary(m_items);
}

void CAppTrafficDlg::UpdateSummary(const std::vector<AppTrafficItem>& items)
{
    unsigned __int64 up = 0;
    unsigned __int64 down = 0;
    for (const auto& item : items)
    {
        up += item.up_bytes;
        down += item.down_bytes;
    }

    CString text;
    if (items.empty())
    {
        text = CCommon::LoadText(IDS_APP_TRAFFIC_EMPTY);
    }
    else
    {
        CString up_label = CCommon::LoadText(IDS_APP_TRAFFIC_UPLOAD_TOTAL);
        CString down_label = CCommon::LoadText(IDS_APP_TRAFFIC_DOWNLOAD_TOTAL);
        CString total_label = CCommon::LoadText(IDS_APP_TRAFFIC_TOTAL);
        CString up_text = FormatBytes(up);
        CString down_text = FormatBytes(down);
        CString total_text = FormatBytes(up + down);
        text.Format(_T("%s %s  |  %s %s  |  %s %s"),
            (LPCTSTR)up_label, (LPCTSTR)up_text,
            (LPCTSTR)down_label, (LPCTSTR)down_text,
            (LPCTSTR)total_label, (LPCTSTR)total_text);
    }
    const auto diagnostics = m_collector.GetDiagnostics();
    text += _T("\r\n");
    text += CCommon::LoadText(diagnostics.running ? L"IDS_APP_TRAFFIC_COLLECTING" : L"IDS_APP_TRAFFIC_STOPPED");
    if (!diagnostics.running && !m_collector.GetLastError().empty())
    {
        text += _T(": ");
        text += m_collector.GetLastError().c_str();
    }
    CString health;
    health.Format(_T(" | %s %I64u / %I64u | %s %s"),
        CCommon::LoadText(L"IDS_APP_TRAFFIC_LOST").GetString(), diagnostics.lost_events, diagnostics.lost_buffers,
        CCommon::LoadText(L"IDS_APP_TRAFFIC_UNATTRIBUTED").GetString(),
        FormatBytes(diagnostics.unattributed_bytes).GetString());
    text += health;
    if (diagnostics.invalid_events != 0 || diagnostics.restarts != 0 || diagnostics.lost_events != 0 || diagnostics.lost_buffers != 0)
    {
        CString warning;
        warning.Format(_T("\r\n%s (%I64u / %I64u)"),
            CCommon::LoadText(L"IDS_APP_TRAFFIC_INCOMPLETE").GetString(), diagnostics.invalid_events, diagnostics.restarts);
        text += warning;
    }
    const auto error = m_store.GetLastError();
    if (!error.empty())
    {
        text += _T("\r\n");
        text += CCommon::LoadText(L"IDS_APP_TRAFFIC_SAVE_ERROR");
        text += _T(": ");
        text += error.c_str();
    }
    if (m_store.HasLegacyData(m_range_days))
    {
        text += _T("\r\n");
        text += CCommon::LoadText(L"IDS_APP_TRAFFIC_LEGACY");
    }
    if (m_store.RejectedRecordCount() != 0)
    {
        text += _T("\r\n");
        text += CCommon::LoadText(L"IDS_APP_TRAFFIC_DAMAGED");
    }
    SetDlgItemText(IDC_APP_TRAFFIC_TOTAL, text);
    LayoutControls();
}

void CAppTrafficDlg::OnBnClicked24h()
{
    SetRange(1);
}

void CAppTrafficDlg::OnBnClicked7d()
{
    SetRange(7);
}

void CAppTrafficDlg::OnBnClicked30d()
{
    SetRange(30);
}
