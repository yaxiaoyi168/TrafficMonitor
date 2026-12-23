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

CAppTrafficDlg::CAppTrafficDlg(CAppTrafficStore& store, CWnd* pParent /*=NULL*/)
    : CBaseDialog(IDD_APP_TRAFFIC_DIALOG, pParent), m_store(store)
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
END_MESSAGE_MAP()

BOOL CAppTrafficDlg::OnInitDialog()
{
    CBaseDialog::OnInitDialog();

    SetIcon(theApp.GetMenuIcon(IDI_STATISTICS), FALSE);

    // Caption, radio labels and the summary label are translated by
    // CBaseDialog::OnInitDialog through their TXT_ resource text.

    InitListCtrl();
    SetRange(1);

    return TRUE;
}

void CAppTrafficDlg::InitListCtrl()
{
    m_list.SetExtendedStyle(m_list.GetExtendedStyle() | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    m_list.InsertColumn(0, CCommon::LoadText(IDS_APP_TRAFFIC_PROCESS).c_str(), LVCFMT_LEFT, 200);
    m_list.InsertColumn(1, CCommon::LoadText(IDS_UPLOAD).c_str(), LVCFMT_RIGHT, 90);
    m_list.InsertColumn(2, CCommon::LoadText(IDS_DOWNLOAD).c_str(), LVCFMT_RIGHT, 90);
    m_list.InsertColumn(3, CCommon::LoadText(IDS_APP_TRAFFIC_TOTAL).c_str(), LVCFMT_RIGHT, 90);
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
    m_list.SetRedraw(FALSE);
    m_list.DeleteAllItems();

    const std::vector<AppTrafficItem> items = m_store.Query(m_range_days);

    int row = 0;
    for (const auto& item : items)
    {
        m_list.InsertItem(row, item.DisplayName().c_str());
        m_list.SetItemText(row, 1, FormatBytes(item.up_bytes));
        m_list.SetItemText(row, 2, FormatBytes(item.down_bytes));
        m_list.SetItemText(row, 3, FormatBytes(item.Total()));
        ++row;
    }

    m_list.SetRedraw(TRUE);
    UpdateSummary(items);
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
        text = CCommon::LoadText(IDS_APP_TRAFFIC_EMPTY).c_str();
    }
    else
    {
        text.Format(_T("%s %s  |  %s %s  |  %s %s"),
            CCommon::LoadText(IDS_APP_TRAFFIC_UPLOAD_TOTAL).c_str(), FormatBytes(up).GetString(),
            CCommon::LoadText(IDS_APP_TRAFFIC_DOWNLOAD_TOTAL).c_str(), FormatBytes(down).GetString(),
            CCommon::LoadText(IDS_APP_TRAFFIC_TOTAL).c_str(), FormatBytes(up + down).GetString());
    }
    SetDlgItemText(IDC_APP_TRAFFIC_TOTAL, text);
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
