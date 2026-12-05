/* Copyright (C) 2014-2026 Stefan-Mihai MOGA
This file is part of IntelliPort application developed by Stefan-Mihai MOGA.
IntelliPort is an alternative Windows version to the famous HyperTerminal!

IntelliPort is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the Open
Source Initiative, either version 3 of the License, or any later version.

IntelliPort is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with
IntelliPort. If not, see <http://www.opensource.org/licenses/gpl-3.0.html>*/

// MainFrame.h : interface of the CMainFrame class
//

#pragma once

#include "SerialPort.h"
#include "SocMFC.h"
#include "RingBuffer.h"
#include "IncomingDlg.h"
#include "DpiHelper.h"
#include <atomic>
#include <mutex>

class CMainFrame : public CFrameWndEx
{
	
protected: // create from serialization only
	CMainFrame();
	DECLARE_DYNCREATE(CMainFrame)

// Attributes
public:

// Operations
public:

// Overrides
public:
	virtual BOOL PreCreateWindow(CREATESTRUCT& cs);
	virtual void OnSetPreviewMode(BOOL bPreview, CPrintPreviewState* pState);

// Implementation
public:
	bool CreateCaptionBar();
	virtual ~CMainFrame();
	bool SetStatusBarText(const CString& strMessage);
	bool SetCaptionBarText(const CString& strMessage);
	bool HideMessageBar();
	void ShowIncomingDialog();
	void HideIncomingDialog();
	bool AddText(CString strText);
	CString GetConnectionMessage(UINT nSerialPortFormatID, UINT nSocketFormatID) const;

#ifdef _DEBUG
	virtual void AssertValid() const;
	virtual void Dump(CDumpContext& dc) const;
#endif

protected:  // control bar embedded members
	CDpiRibbonBar m_wndRibbonBar;
	CMFCRibbonApplicationButton m_MainButton;
	CMFCToolBarImages m_PanelImages;
	CMFCRibbonStatusBar m_wndStatusBar;
	CDpiCaptionBar m_wndCaptionBar;
	CIncomingDlg m_dlgIncoming;
	// DPI of the monitor that displays the window. The ribbon is built for m_nRibbonDpi, which is 0 when it has to be built again
	UINT m_nDpi;
	UINT m_nRibbonDpi;
public:
	std::mutex m_pMutualAccess;
	CRingBuffer m_pRingBuffer;
	CSerialPort m_pSerialPort;
	CWSocket m_pSocket;
	CWSocket m_pIncomming;
	CTime m_pCurrentDateTime;
	UINT_PTR m_nTimerID;
	std::atomic<bool> m_nThreadRunning;
	// Set while the connection is lost and the thread keeps trying to restore it. A TCP server sets it
	// from the start: its thread accepts the first client in the background, the same way as a returning one
	std::atomic<bool> m_bReconnecting;
	// Signaled to wake up the serial port thread, which sleeps until the port reports an event
	ATL::CEvent m_pSerialPortStop;
	HANDLE m_hSerialPortThread;
	HANDLE m_hSocketThread;
	DWORD m_nSerialPortThreadID;
	DWORD m_nSocketTreadID;
	// The control lines of the serial port as they were last read from the port.
	// Only the user interface thread uses them, the lines are read by a timer
	bool m_bDtrLine;
	bool m_bRtsLine;
	bool m_bCtsLine;
	bool m_bDsrLine;
	// What the user has set the DTR and RTS lines to: 1 = high, 0 = low, -1 = not changed (the driver decides)
	int m_nDtrChoice;
	int m_nRtsChoice;
	UINT_PTR m_nControlLinesTimerID;

// Generated message map functions
protected:
	afx_msg int OnCreate(LPCREATESTRUCT lpCreateStruct);
	afx_msg void OnDestroy();
	afx_msg void OnTimer(UINT_PTR nIDEvent);
	afx_msg void OnEnable(BOOL bEnable);
	afx_msg void OnSettingChange(UINT uFlags, LPCTSTR lpszSection);
	afx_msg LRESULT OnDpiChanged(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnUpdateRibbonDpi(WPARAM wParam, LPARAM lParam);
	afx_msg void OnViewCaptionBar();
	afx_msg void OnUpdateViewCaptionBar(CCmdUI* pCmdUI);
	afx_msg void OnOptions();
	afx_msg void OnFilePrint();
	afx_msg void OnFilePrintPreview();
	afx_msg void OnUpdateFilePrintPreview(CCmdUI* pCmdUI);
	// Custom implementation
	afx_msg void OnConfigureSerialPort();
	afx_msg void OnOpenSerialPort();
	afx_msg void OnCloseSerialPort();
	afx_msg void OnSendReceive();
	afx_msg void OnSerialDtr();
	afx_msg void OnSerialRts();
	afx_msg LRESULT OnConnectionLost(WPARAM wParam, LPARAM lParam);
	afx_msg LRESULT OnConnectionRestored(WPARAM wParam, LPARAM lParam);
	afx_msg void OnUpdateConfigureSerialPort(CCmdUI* pCmdUI);
	afx_msg void OnUpdateOpenSerialPort(CCmdUI* pCmdUI);
	afx_msg void OnUpdateCloseSerialPort(CCmdUI* pCmdUI);
	afx_msg void OnUpdateSendReceive(CCmdUI* pCmdUI);
	afx_msg void OnUpdateSerialDtr(CCmdUI* pCmdUI);
	afx_msg void OnUpdateSerialRts(CCmdUI* pCmdUI);
	afx_msg void OnUpdateSerialCts(CCmdUI* pCmdUI);
	afx_msg void OnUpdateSerialDsr(CCmdUI* pCmdUI);
	afx_msg void OnTwitter();
	afx_msg void OnLinkedin();
	afx_msg void OnFacebook();
	afx_msg void OnInstagram();
	afx_msg void OnIssues();
	afx_msg void OnDiscussions();
	afx_msg void OnWiki();
	afx_msg void OnUserManual();
	afx_msg void OnCheckForUpdates();

	// Serial control lines
	bool IsSerialConnected() const;
	void RefreshControlLines();
	void RestoreControlLines();
	void ToggleControlLine(bool bDtr);

	// Per-Monitor DPI
	void ApplyDpi(UINT nDpi);
	void UpdateRibbonDpi();
	void RequestRibbonDpiUpdate();

	DECLARE_MESSAGE_MAP()
};

static DWORD WINAPI SerialPortThreadFunc(LPVOID pParam);

static DWORD WINAPI SocketThreadFunc(LPVOID pParam);
