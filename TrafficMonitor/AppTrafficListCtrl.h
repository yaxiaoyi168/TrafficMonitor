#pragma once
#include <vector>
#include "afxcmn.h"
#include "AppTrafficStore.h"

// Owner-drawn list control that renders one application per row in the style of
// the Windows "app usage" page: file name on the left, byte total on the right,
// and a proportional bar underneath. Rows are expected to be pre-sorted by the
// caller (largest first).
class CAppTrafficListCtrl : public CListCtrl
{
    DECLARE_DYNAMIC(CAppTrafficListCtrl)

public:
    CAppTrafficListCtrl();
    virtual ~CAppTrafficListCtrl();

    void Initialize();
    void CaptureViewState();

    // The vector must stay alive while the control displays it (owned by the dialog).
    void SetItems(const std::vector<AppTrafficItem>* items);

    // Replaces the content with the given items: clears the control and re-inserts
    // one accessible named row per item. Data lives in the caller's vector.
    void RefreshRows();

    static CString FormatBytes(unsigned __int64 bytes);

protected:
    virtual void DrawItem(LPDRAWITEMSTRUCT lpDrawItemStruct);
    afx_msg void OnSize(UINT nType, int cx, int cy);
    afx_msg void OnDestroy();
    afx_msg void OnGetInfoTip(NMHDR* pNMHDR, LRESULT* pResult);
    DECLARE_MESSAGE_MAP()

private:
    void EnsureFonts();
    void UpdateColumnWidth();
    int RowHeight();
    unsigned __int64 MaxTotal() const;

    const std::vector<AppTrafficItem>* m_items{ nullptr };
    CFont m_font_name;
    CFont m_font_value;
    CImageList m_row_images;
    CString m_upload_label;
    CString m_download_label;
    std::wstring m_selected_path;
    std::wstring m_top_path;
    unsigned __int64 m_max_total{};
};
