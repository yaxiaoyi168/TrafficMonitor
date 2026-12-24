// AppTrafficListCtrl.cpp : owner-drawn application traffic rows
//

#include "stdafx.h"
#include "TrafficMonitor.h"
#include "AppTrafficListCtrl.h"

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
END_MESSAGE_MAP()

void CAppTrafficListCtrl::SetItems(const std::vector<AppTrafficItem>* items)
{
    m_items = items;
    m_max_total = MaxTotal();
}

void CAppTrafficListCtrl::RefreshRows()
{
    SetRedraw(FALSE);
    DeleteAllItems();
    UpdateColumnWidth();          // a report list needs a column before InsertItem

    m_max_total = MaxTotal();

    const int count = (m_items != nullptr) ? static_cast<int>(m_items->size()) : 0;
    for (int i = 0; i < count; ++i)
        InsertItem(i, _T(""));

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
    // 46 logical px = top padding 6 + name 18 + gap 4 + bar 7 + bottom slack.
    return theApp.DPI(46);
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

void CAppTrafficListCtrl::MeasureItem(LPMEASUREITEMSTRUCT lpMeasureItemStruct)
{
    if (lpMeasureItemStruct != nullptr)
        lpMeasureItemStruct->itemHeight = static_cast<UINT>(RowHeight());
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

    CRect rc_client;
    GetClientRect(&rc_client);

    // rcItem spans one row; stretch it to the full client width so the bar and
    // the value column always align regardless of the stored column width.
    CRect rc = lpDrawItemStruct->rcItem;
    rc.right = rc_client.right;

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

    CFont* old_font = dc.SelectObject(&m_font_name);
    dc.SetTextColor(kTextName);
    CString name(item.DisplayName().c_str());
    dc.DrawText(name, rc_text, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    dc.SelectObject(&m_font_value);
    dc.SetTextColor(kTextValue);
    CString value = FormatBytes(item.Total());
    dc.DrawText(value, rc_text, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

    // ---- proportional bar ----
    const int bar_top = rc_text.bottom + theApp.DPI(4);
    CRect rc_bar(rc.left + pad, bar_top, rc.right - pad, bar_top + bar_height);

    // Clamp inside the row so a short row can never paint over the next one.
    if (rc_bar.bottom > rc.bottom - theApp.DPI(2))
    {
        rc_bar.bottom = rc.bottom - theApp.DPI(2);
        rc_bar.top = rc_bar.bottom - bar_height;
    }
    if (rc_bar.top < rc_text.bottom)
        rc_bar.top = rc_text.bottom;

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

    dc.SelectObject(old_font);
    dc.Detach();
}
