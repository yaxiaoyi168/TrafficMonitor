// AppTrafficListCtrl.cpp : owner-drawn application traffic rows
//

#include "stdafx.h"
#include "TrafficMonitor.h"
#include "AppTrafficListCtrl.h"
#include "Common.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

IMPLEMENT_DYNAMIC(CAppTrafficListCtrl, CListCtrl)

namespace
{
    // Palette (light theme, matching the Windows app usage page)
    const COLORREF kBackground = RGB(255, 255, 255);
    const COLORREF kSelected = RGB(229, 241, 251);
    const COLORREF kSeparator = RGB(240, 240, 240);
    const COLORREF kTextName = RGB(32, 32, 32);
    const COLORREF kTextValue = RGB(96, 96, 96);
    const COLORREF kBarTrack = RGB(230, 230, 230);
    const COLORREF kBarFill = RGB(15, 108, 189);
}

CAppTrafficListCtrl::CAppTrafficListCtrl()
{
}

CAppTrafficListCtrl::~CAppTrafficListCtrl()
{
}

BEGIN_MESSAGE_MAP(CAppTrafficListCtrl, CListCtrl)
    ON_WM_SIZE()
    ON_WM_DESTROY()
    ON_NOTIFY_REFLECT(LVN_GETINFOTIP, &CAppTrafficListCtrl::OnGetInfoTip)
END_MESSAGE_MAP()

void CAppTrafficListCtrl::Initialize()
{
    SetExtendedStyle(GetExtendedStyle() | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_INFOTIP);
    SetBkColor(kBackground);
    SetTextBkColor(kBackground);

    // A report ListView supports only fixed owner-draw. A small image list
    // reserves row height after DDX subclassing, without WM_MEASUREITEM timing.
    m_row_images.Create(1, RowHeight(), ILC_COLOR32 | ILC_MASK, 1, 1);
    SetImageList(&m_row_images, LVSIL_SMALL);
    m_upload_label = CCommon::LoadText(IDS_UPLOAD);
    m_download_label = CCommon::LoadText(IDS_DOWNLOAD);
    UpdateColumnWidth();
}

void CAppTrafficListCtrl::OnDestroy()
{
    SetImageList(nullptr, LVSIL_SMALL);
    CListCtrl::OnDestroy();
}

void CAppTrafficListCtrl::OnGetInfoTip(NMHDR* pNMHDR, LRESULT* pResult)
{
    auto* info = reinterpret_cast<NMLVGETINFOTIP*>(pNMHDR);
    if (m_items != nullptr && info->iItem >= 0 && info->iItem < static_cast<int>(m_items->size()))
        lstrcpyn(info->pszText, (*m_items)[info->iItem].exe_path.c_str(), info->cchTextMax);
    *pResult = 0;
}

void CAppTrafficListCtrl::SetItems(const std::vector<AppTrafficItem>* items)
{
    m_items = items;
    m_max_total = MaxTotal();
}

void CAppTrafficListCtrl::CaptureViewState()
{
    m_selected_path.clear();
    m_top_path.clear();
    if (m_items == nullptr)
        return;
    const int selected = GetNextItem(-1, LVNI_SELECTED);
    const int top = GetTopIndex();
    if (selected >= 0 && selected < static_cast<int>(m_items->size()))
        m_selected_path = (*m_items)[selected].exe_path;
    if (top >= 0 && top < static_cast<int>(m_items->size()))
        m_top_path = (*m_items)[top].exe_path;
}

void CAppTrafficListCtrl::RefreshRows()
{
    const int old_top = GetTopIndex();
    SetRedraw(FALSE);
    DeleteAllItems();
    UpdateColumnWidth();          // a report list needs a column before InsertItem

    m_max_total = MaxTotal();

    const int count = (m_items != nullptr) ? static_cast<int>(m_items->size()) : 0;
    int top = -1;
    for (int i = 0; i < count; ++i)
    {
        const auto& item = (*m_items)[i];
        const CString name = item.exe_path == L"[Unattributed traffic]" ?
            CCommon::LoadText(L"IDS_APP_TRAFFIC_UNATTRIBUTED") : CString(item.DisplayName().c_str());
        InsertItem(i, name);
        if (item.exe_path == m_selected_path)
            SetItemState(i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        if (item.exe_path == m_top_path)
            top = i;
    }

    if (count > 0)
    {
        if (top < 0)
            top = min(old_top, count - 1);
        CRect row;
        if (top > 0 && GetItemRect(0, &row, LVIR_BOUNDS))
            Scroll(CSize(0, top * row.Height()));
    }

    UpdateColumnWidth();
    SetRedraw(TRUE);
    Invalidate();
}

void CAppTrafficListCtrl::OnSize(UINT nType, int cx, int cy)
{
    CListCtrl::OnSize(nType, cx, cy);
    UpdateColumnWidth();
}

void CAppTrafficListCtrl::UpdateColumnWidth()
{
    CRect rc;
    GetClientRect(&rc);
    if (rc.Width() <= 0)
        return;

    // A report list needs at least one column; with LVS_NOCOLUMNHEADER the header
    // control still exists but stays hidden, so GetHeaderCtrl() may also be NULL
    // before the first InsertColumn.
    CHeaderCtrl* header = GetHeaderCtrl();
    if (header == nullptr || header->GetItemCount() == 0)
        InsertColumn(0, _T(""), LVCFMT_LEFT, rc.Width());
    else
        SetColumnWidth(0, rc.Width());
}

int CAppTrafficListCtrl::RowHeight()
{
    return theApp.DPI(64);
}

unsigned __int64 CAppTrafficListCtrl::MaxTotal() const
{
    unsigned __int64 max_total = 0;
    if (m_items != nullptr)
    {
        for (const auto& item : *m_items)
        {
            const unsigned __int64 total = item.Total();
            if (total > max_total)
                max_total = total;
        }
    }
    return max_total;
}

void CAppTrafficListCtrl::EnsureFonts()
{
    if (m_font_name.GetSafeHandle() != nullptr)
        return;

    const int dpi = theApp.GetDpi();

    LOGFONT lf{};
    lf.lfHeight = -MulDiv(11, dpi, 72);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpyn(lf.lfFaceName, _T("Microsoft YaHei UI"), LF_FACESIZE);
    m_font_name.CreateFontIndirect(&lf);

    lf.lfHeight = -MulDiv(9, dpi, 72);
    m_font_value.CreateFontIndirect(&lf);
}

CString CAppTrafficListCtrl::FormatBytes(unsigned __int64 bytes)
{
    static const wchar_t* const units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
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
        str.Format(_T("%.1f %s"), value, units[unit]);
    return str;
}

void CAppTrafficListCtrl::DrawItem(LPDRAWITEMSTRUCT lpDrawItemStruct)
{
    if (lpDrawItemStruct == nullptr || m_items == nullptr)
        return;
    if (lpDrawItemStruct->itemID == static_cast<UINT>(-1))
        return;

    const int index = static_cast<int>(lpDrawItemStruct->itemID);
    if (index < 0 || index >= static_cast<int>(m_items->size()))
        return;

    const AppTrafficItem& item = (*m_items)[index];

    CDC dc;
    dc.Attach(lpDrawItemStruct->hDC);
    const int saved_dc = dc.SaveDC();

    CRect rc_client;
    GetClientRect(&rc_client);

    // rcItem spans one row; stretch it to the full client width so the bar and
    // the value column always align regardless of the stored column width.
    CRect rc = lpDrawItemStruct->rcItem;
    rc.right = rc_client.right;
    dc.IntersectClipRect(rc);

    const bool selected = (lpDrawItemStruct->itemState & ODS_SELECTED) != 0;
    dc.FillSolidRect(rc, selected ? kSelected : kBackground);

    EnsureFonts();

    const int pad = theApp.DPI(12);
    const int bar_height = theApp.DPI(7);
    const int name_top = rc.top + theApp.DPI(6);
    const int name_height = theApp.DPI(18);

    dc.SetBkMode(TRANSPARENT);

    // ---- name (left) and total (right) share one text line ----
    CRect rc_text(rc.left + pad, name_top, rc.right - pad, name_top + name_height);

    dc.SelectObject(&m_font_value);
    dc.SetTextColor(kTextValue);
    CString value = FormatBytes(item.Total());
    CRect rc_value = rc_text;
    rc_value.left = max(rc_text.left, rc_text.right - dc.GetTextExtent(value).cx);
    dc.DrawText(value, rc_value, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    CRect rc_name = rc_text;
    rc_name.right = max(rc_name.left, rc_value.left - theApp.DPI(12));
    dc.SelectObject(&m_font_name);
    dc.SetTextColor(kTextName);
    CString name(item.DisplayName().c_str());
    if (item.exe_path == L"[Unattributed traffic]") name = CCommon::LoadText(L"IDS_APP_TRAFFIC_UNATTRIBUTED");
    dc.DrawText(name, rc_name, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    dc.SelectObject(&m_font_value);
    dc.SetTextColor(kTextValue);
    CRect rc_detail(rc_text.left, rc_text.bottom + theApp.DPI(2), rc_text.right, rc_text.bottom + theApp.DPI(18));
    CString detail;
    CString up = FormatBytes(item.up_bytes);
    CString down = FormatBytes(item.down_bytes);
    detail.Format(_T("%s %s    %s %s"), (LPCTSTR)m_upload_label, (LPCTSTR)up,
        (LPCTSTR)m_download_label, (LPCTSTR)down);
    dc.DrawText(detail, rc_detail, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    // ---- proportional bar ----
    const int bar_top = rc_detail.bottom + theApp.DPI(4);
    CRect rc_bar(rc.left + pad, bar_top, rc.right - pad, bar_top + bar_height);

    // Clamp inside the row so a short row can never paint over the next one.
    if (rc_bar.bottom > rc.bottom - theApp.DPI(2))
    {
        rc_bar.bottom = rc.bottom - theApp.DPI(2);
        rc_bar.top = rc_bar.bottom - bar_height;
    }
    if (rc_bar.top < rc_detail.bottom)
        rc_bar.top = rc_detail.bottom;

    if (rc_bar.Width() > 0 && rc_bar.Height() > 0)
    {
        const int radius = rc_bar.Height();

        CPen track_pen(PS_SOLID, 1, kBarTrack);
        CBrush track_brush(kBarTrack);
        CPen* old_pen = dc.SelectObject(&track_pen);
        CBrush* old_brush = dc.SelectObject(&track_brush);
        dc.RoundRect(&rc_bar, CPoint(radius, radius));

        if (m_max_total > 0 && item.Total() > 0)
        {
            double ratio = static_cast<double>(item.Total()) / static_cast<double>(m_max_total);
            if (ratio > 1.0)
                ratio = 1.0;
            int fill_width = static_cast<int>(ratio * rc_bar.Width());
            if (fill_width < radius)
                fill_width = radius;            // keep the rounded cap visible
            if (fill_width > rc_bar.Width())
                fill_width = rc_bar.Width();

            CRect rc_fill = rc_bar;
            rc_fill.right = rc_fill.left + fill_width;

            CPen fill_pen(PS_SOLID, 1, kBarFill);
            CBrush fill_brush(kBarFill);
            CPen* prev_pen = dc.SelectObject(&fill_pen);
            CBrush* prev_brush = dc.SelectObject(&fill_brush);
            dc.RoundRect(&rc_fill, CPoint(radius, radius));
            // Put the track objects back before fill_pen/fill_brush are destroyed.
            dc.SelectObject(prev_pen);
            dc.SelectObject(prev_brush);
        }

        dc.SelectObject(old_pen);
        dc.SelectObject(old_brush);
    }

    // ---- thin separator between rows ----
    dc.FillSolidRect(rc.left + pad, rc.bottom - 1, rc.Width() - pad * 2, 1, kSeparator);

    if ((lpDrawItemStruct->itemState & ODS_FOCUS) != 0)
        dc.DrawFocusRect(rc);
    dc.RestoreDC(saved_dc);
    dc.Detach();
}
