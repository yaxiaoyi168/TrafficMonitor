#pragma once
#include "afxcmn.h"
#include <vector>
#include "BaseDialog.h"
#include "AppTrafficStore.h"
#include "AppTrafficListCtrl.h"
#include "EtwAppTraffic.h"

// Dialog listing per-application network traffic with a 24h / 7d / 30d filter.
class CAppTrafficDlg : public CBaseDialog
{
    DECLARE_DYNAMIC(CAppTrafficDlg)

public:
    CAppTrafficDlg(CAppTrafficStore& store, CEtwAppTraffic& collector, CWnd* pParent = NULL);
    virtual ~CAppTrafficDlg();

#ifdef AFX_DESIGN_TIME
    enum { IDD = IDD_APP_TRAFFIC_DIALOG };
#endif

protected:
    CAppTrafficStore& m_store;
    CEtwAppTraffic& m_collector;

    CAppTrafficListCtrl m_list;
    // Items currently displayed; the owner-drawn list keeps a pointer to this vector,
    // so it must stay alive (and keep its address) while the dialog is open.
    std::vector<AppTrafficItem> m_items;
    int m_range_days{ 1 };
    bool m_ready{ false };

    void InitListCtrl();
    void LayoutControls();
    void SetRange(int days);
    void RefreshList();
    void UpdateSummary(const std::vector<AppTrafficItem>& items);
    static CString FormatBytes(unsigned __int64 bytes);

    virtual void DoDataExchange(CDataExchange* pDX);
    virtual CString GetDialogName() const override;

    DECLARE_MESSAGE_MAP()
public:
    virtual BOOL OnInitDialog();
    afx_msg void OnBnClicked24h();
    afx_msg void OnBnClicked7d();
    afx_msg void OnBnClicked30d();
    afx_msg void OnSize(UINT nType, int cx, int cy);
    afx_msg void OnTimer(UINT_PTR nIDEvent);
    afx_msg void OnDestroy();
};
