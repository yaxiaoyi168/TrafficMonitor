#pragma once
#include "afxcmn.h"
#include "BaseDialog.h"
#include "AppTrafficStore.h"

// Dialog listing per-application network traffic with a 24h / 7d / 30d filter.
class CAppTrafficDlg : public CBaseDialog
{
    DECLARE_DYNAMIC(CAppTrafficDlg)

public:
    CAppTrafficDlg(CAppTrafficStore& store, CWnd* pParent = NULL);
    virtual ~CAppTrafficDlg();

#ifdef AFX_DESIGN_TIME
    enum { IDD = IDD_APP_TRAFFIC_DIALOG };
#endif

protected:
    CAppTrafficStore& m_store;

    CListCtrl m_list;
    int m_range_days{ 1 };

    void InitListCtrl();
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
};
