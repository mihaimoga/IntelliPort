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

// MainFrame.cpp : implementation of the CMainFrame class
//

#include "stdafx.h"
#include "IntelliPort.h"
#include "MainFrame.h"
#include "IntelliPortDoc.h"
#include "ConfigureDlg.h"
#include "InputDlg.h"
#include "WebBrowserDlg.h"
#include "CheckForUpdatesDlg.h"
#include "Messages.h"
#include <mswsock.h>
#include <mstcpip.h>
#include <winioctl.h>

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

namespace
{
	// Pause between two attempts to restore a lost connection
	constexpr DWORD RECONNECT_INTERVAL = 1000;
	// The pause is split in slices, so that closing the connection is never delayed for long
	constexpr DWORD RECONNECT_POLL_INTERVAL = 100;
	// Longest time a single attempt to connect to a TCP server is allowed to take
	constexpr DWORD RECONNECT_CONNECT_TIMEOUT = 1000;
	// A TCP peer that stays silent for this long is probed, once per interval, until it answers
	constexpr ULONG KEEPALIVE_IDLE_TIME = 10000;
	constexpr ULONG KEEPALIVE_INTERVAL = 1000;
	// The communication events a serial port reports to the thread that reads it: data has arrived, a line error, a break
	constexpr DWORD SERIAL_EVENT_MASK = EV_RXCHAR | EV_ERR | EV_BREAK;
	// A sleeping serial port thread still looks at the port this often, in case the driver does not
	// complete its pending request when the USB serial adapter is unplugged
	constexpr DWORD SERIAL_LIVENESS_INTERVAL = 1000;
	// The timer that reads the control lines of the serial port (the timer that checks the ring buffer is 1) and how often it fires
	constexpr UINT_PTR SERIAL_LINES_TIMER = 2;
	constexpr UINT SERIAL_LINES_INTERVAL = 250;
	// The driver request that reports the DTR and RTS lines (IOCTL_SERIAL_GET_DTRRTS) and the bits of its answer
	// (SERIAL_DTR_STATE, SERIAL_RTS_STATE). They are declared in ntddser.h, which redefines macros of winioctl.h
	constexpr DWORD SERIAL_GET_DTRRTS = CTL_CODE(FILE_DEVICE_SERIAL_PORT, 30, METHOD_BUFFERED, FILE_ANY_ACCESS);
	constexpr ULONG SERIAL_DTR_ASSERTED = 0x00000001;
	constexpr ULONG SERIAL_RTS_ASSERTED = 0x00000002;

	// Sleeps for the requested time and returns false as soon as the connection has to be closed
	bool WaitWhileRunning(const CMainFrame* pMainFrame, DWORD nMilliseconds)
	{
		for (DWORD nElapsed = 0; (nElapsed < nMilliseconds) && pMainFrame->m_nThreadRunning; nElapsed += RECONNECT_POLL_INTERVAL)
		{
			::Sleep(RECONNECT_POLL_INTERVAL);
		}
		return pMainFrame->m_nThreadRunning;
	}

	// The connection threads never touch the user interface (the UI thread may be waiting for them to finish),
	// they only post a notification to the main frame
	void NotifyFrame(HWND hFrame, UINT nMessage)
	{
		if (hFrame != nullptr)
		{
			::PostMessage(hFrame, nMessage, 0, 0);
		}
	}

	// Creates a manual-reset event, throws CSerialException if the system cannot provide one
	void CreateSerialEvent(ATL::CEvent& pEvent)
	{
		pEvent.Close();
		if (!pEvent.Create(nullptr, TRUE, FALSE, nullptr))
		{
			CSerialPort::ThrowSerialException(::GetLastError());
		}
	}

	// Whether the configured flow control leaves the DTR line to the driver, which then refuses to change it
	bool IsDtrHandshake()
	{
		const CSerialPort2::FlowControl nFlowControl = static_cast<CSerialPort2::FlowControl>(theApp.m_nFlowControl);
		return (nFlowControl == CSerialPort2::FlowControl::CtsDtrFlowControl) || (nFlowControl == CSerialPort2::FlowControl::DsrDtrFlowControl);
	}

	// Whether the configured flow control leaves the RTS line to the driver, which then refuses to change it
	bool IsRtsHandshake()
	{
		const CSerialPort2::FlowControl nFlowControl = static_cast<CSerialPort2::FlowControl>(theApp.m_nFlowControl);
		return (nFlowControl == CSerialPort2::FlowControl::CtsRtsFlowControl) || (nFlowControl == CSerialPort2::FlowControl::DsrRtsFlowControl);
	}

	// Makes the DTR and RTS lines that the flow control does not drive plain outputs, high until the user changes them.
	// Open() only sets the handshake that the flow control needs and keeps the other settings of the driver, which are
	// those of the last connection (even of another program): a line left in handshake mode could not be toggled
	bool SetupControlLines(CSerialPort2& pSerialPort)
	{
		DCB pState = { 0, };
		pState.DCBlength = sizeof(DCB);
		if (!pSerialPort.GetState(pState))
		{
			return false;
		}
		if (!IsDtrHandshake())
		{
			pState.fDtrControl = DTR_CONTROL_ENABLE;
		}
		if (!IsRtsHandshake())
		{
			pState.fRtsControl = RTS_CONTROL_ENABLE;
		}
		return (pSerialPort.SetState(pState) != FALSE);
	}

	// Opens the serial port with the configured parameters, returns ERROR_SUCCESS or the Windows error code
	DWORD OpenConfiguredSerialPort(CSerialPort2& pSerialPort)
	{
		// Windows requires \\.\COMx format for COM ports >= 10
		CString strFullPortName;
		strFullPortName.Format(_T("\\\\.\\%s"), static_cast<LPCWSTR>(theApp.m_strSerialName));

		// TRUE = overlapped (asynchronous) mode, so that waiting for incoming data does not block sending data
		if (!pSerialPort.Open(
			strFullPortName,
			theApp.m_nBaudRate,                                                // Baud rate (e.g., 9600, 115200)
			static_cast<CSerialPort2::Parity>(theApp.m_nParity),               // Parity (None, Odd, Even)
			static_cast<BYTE>(theApp.m_nDataBits),                             // Data bits (7 or 8)
			static_cast<CSerialPort2::StopBits>(theApp.m_nStopBits),           // Stop bits (1, 1.5, or 2)
			static_cast<CSerialPort2::FlowControl>(theApp.m_nFlowControl),     // Flow control
			TRUE))
		{
			const DWORD nError = ::GetLastError();
			return (nError != ERROR_SUCCESS) ? nError : ERROR_GEN_FAILURE;
		}

		// The lines that the flow control does not drive have to follow the user, whatever the driver kept from the last connection
		if (!SetupControlLines(pSerialPort))
		{
			const DWORD nError = ::GetLastError();
			pSerialPort.Close();
			return (nError != ERROR_SUCCESS) ? nError : ERROR_GEN_FAILURE;
		}

		// The port has to report the data that arrives, so that nobody needs to poll it
		if (!pSerialPort.SetMask(SERIAL_EVENT_MASK))
		{
			const DWORD nError = ::GetLastError();
			pSerialPort.Close();
			return (nError != ERROR_SUCCESS) ? nError : ERROR_GEN_FAILURE;
		}
		return ERROR_SUCCESS;
	}

	// Reads data that is already waiting in the input queue of the overlapped serial port, returns the number of bytes read
	DWORD ReadSerialPort(CSerialPort2& pSerialPort, void* pBuffer, DWORD nLength, OVERLAPPED& pRequest)
	{
		// The non-throwing interface is used, because a request that is still pending is not an error
		if (!pSerialPort.Read(pBuffer, nLength, pRequest))
		{
			const DWORD nError = ::GetLastError();
			if (nError != ERROR_IO_PENDING)
			{
				CSerialPort::ThrowSerialException(nError);
			}
		}

		DWORD nBytesRead = 0;
		if (!pSerialPort.GetOverlappedResult(pRequest, nBytesRead, TRUE))
		{
			CSerialPort::ThrowSerialException(::GetLastError());
		}
		return nBytesRead;
	}

	// Writes the data to the overlapped serial port and returns once it has been sent, throws CSerialException if that fails
	void WriteSerialPort(CSerialPort2& pSerialPort, const void* pBuffer, DWORD nLength)
	{
		ATL::CEvent pSent;
		CreateSerialEvent(pSent);
		OVERLAPPED pRequest = { 0, };
		pRequest.hEvent = pSent;

		if (!pSerialPort.Write(pBuffer, nLength, pRequest))
		{
			const DWORD nError = ::GetLastError();
			if (nError != ERROR_IO_PENDING)
			{
				CSerialPort::ThrowSerialException(nError);
			}
		}

		// Sending takes as long as the baud rate (and the flow control) requires
		DWORD nBytesWritten = 0;
		if (!pSerialPort.GetOverlappedResult(pRequest, nBytesWritten, TRUE))
		{
			CSerialPort::ThrowSerialException(::GetLastError());
		}
	}

	// Reads the state of the DTR and RTS lines, which are outputs, from the driver. Returns false if the driver cannot report them
	bool ReadDtrRtsLines(CSerialPort2& pSerialPort, bool& bDtr, bool& bRts)
	{
		ATL::CEvent pDone;
		if (!pDone.Create(nullptr, TRUE, FALSE, nullptr))
		{
			return false;
		}

		// The port is opened in overlapped mode, so the request has to be overlapped too
		OVERLAPPED pRequest = { 0, };
		pRequest.hEvent = pDone;
		ULONG nLines = 0;
		DWORD nBytesReturned = 0;
		if (!::DeviceIoControl(pSerialPort, SERIAL_GET_DTRRTS, nullptr, 0, &nLines, static_cast<DWORD>(sizeof(nLines)), &nBytesReturned, &pRequest))
		{
			if ((::GetLastError() != ERROR_IO_PENDING) || !pSerialPort.GetOverlappedResult(pRequest, nBytesReturned, TRUE))
			{
				return false;
			}
		}
		if (nBytesReturned < sizeof(nLines))
		{
			return false;
		}

		bDtr = ((nLines & SERIAL_DTR_ASSERTED) != 0);
		bRts = ((nLines & SERIAL_RTS_ASSERTED) != 0);
		return true;
	}

	// Creates the socket that listens for the incoming TCP connections
	void CreateTcpListener(CWSocket& pSocket)
	{
		// Bind to specified local IP address and port
		pSocket.SetBindAddress(theApp.m_strClientIP);
		// Create socket with SOCK_STREAM (TCP) type
		pSocket.CreateAndBind(theApp.m_nClientPort, SOCK_STREAM, AF_INET);
		// Listen for incoming connections
		pSocket.Listen();
	}

	// Creates the UDP socket for bidirectional communication, bound to the local address/port
	void CreateUdpSocket(CWSocket& pSocket)
	{
		pSocket.SetBindAddress(theApp.m_strClientIP);
		// Create socket with SOCK_DGRAM (UDP) type
		pSocket.CreateAndBind(theApp.m_nClientPort, SOCK_DGRAM, AF_INET);

		// ICMP "port unreachable" replies are not a lost connection, do not report them as receive errors
		BOOL bNewBehavior = FALSE;
		DWORD nBytesReturned = 0;
		::WSAIoctl(pSocket, SIO_UDP_CONNRESET, &bNewBehavior, static_cast<DWORD>(sizeof(bNewBehavior)), nullptr, 0, &nBytesReturned, nullptr, nullptr);
	}

	// Lets the TCP stack notice a dead peer (cable pulled, power loss) that never sends a FIN or RST
	void EnableKeepAlive(CWSocket& pSocket)
	{
		tcp_keepalive pKeepAlive = { 1, KEEPALIVE_IDLE_TIME, KEEPALIVE_INTERVAL };
		DWORD nBytesReturned = 0;
		// Best effort, the connection works without it
		::WSAIoctl(pSocket, SIO_KEEPALIVE_VALS, &pKeepAlive, static_cast<DWORD>(sizeof(pKeepAlive)), nullptr, 0, &nBytesReturned, nullptr, nullptr);
	}
}

/**
 * @class CMainFrame
 * @brief Main application frame window for IntelliPort.
 * 
 * This class manages the main window of the IntelliPort application, including:
 * - Ribbon bar and status bar UI elements
 * - Serial port and network socket connections
 * - Background threads for data reception
 * - Automatic recovery of the connection (USB serial adapter plugged back in, network back up)
 * - Ring buffer for asynchronous data handling
 * - Caption bar for displaying notifications
 * - Control lines of the serial port: toggling DTR and RTS, showing the state of CTS and DSR
 * 
 * The frame supports three connection types:
 * - Serial port communication (RS-232)
 * - TCP socket (client/server mode)
 * - UDP socket (datagram mode)
 */

// Enable dynamic creation of this frame class
IMPLEMENT_DYNCREATE(CMainFrame, CFrameWndEx)

// Message map - connects Windows messages and commands to handler functions
BEGIN_MESSAGE_MAP(CMainFrame, CFrameWndEx)
	ON_WM_CREATE()
	ON_WM_ENABLE()
	ON_WM_SETTINGCHANGE()
	ON_MESSAGE(WM_DPICHANGED, &CMainFrame::OnDpiChanged)
	ON_MESSAGE(MSG_UPDATE_RIBBON_DPI, &CMainFrame::OnUpdateRibbonDpi)
	// Global help commands
	ON_COMMAND(ID_HELP_FINDER, &CFrameWndEx::OnHelpFinder)
	ON_COMMAND(ID_HELP, &CFrameWndEx::OnHelp)
	ON_COMMAND(ID_CONTEXT_HELP, &CFrameWndEx::OnContextHelp)
	ON_COMMAND(ID_DEFAULT_HELP, &CFrameWndEx::OnHelpFinder)
	ON_COMMAND(ID_VIEW_CAPTION_BAR, &CMainFrame::OnViewCaptionBar)
	ON_UPDATE_COMMAND_UI(ID_VIEW_CAPTION_BAR, &CMainFrame::OnUpdateViewCaptionBar)
	ON_COMMAND(ID_TOOLS_OPTIONS, &CMainFrame::OnOptions)
	ON_COMMAND(ID_FILE_PRINT, &CMainFrame::OnFilePrint)
	ON_COMMAND(ID_FILE_PRINT_DIRECT, &CMainFrame::OnFilePrint)
	ON_COMMAND(ID_FILE_PRINT_PREVIEW, &CMainFrame::OnFilePrintPreview)
	ON_UPDATE_COMMAND_UI(ID_FILE_PRINT_PREVIEW, &CMainFrame::OnUpdateFilePrintPreview)
	// Custom implementation
	ON_COMMAND(ID_CONFIG_SERIAL_PORT, &CMainFrame::OnConfigureSerialPort)
	ON_COMMAND(ID_OPEN_SERIAL_PORT, &CMainFrame::OnOpenSerialPort)
	ON_COMMAND(ID_CLOSE_SERIAL_PORT, &CMainFrame::OnCloseSerialPort)
	ON_COMMAND(ID_SEND_RECEIVE, &CMainFrame::OnSendReceive)
	ON_COMMAND(ID_SERIAL_DTR, &CMainFrame::OnSerialDtr)
	ON_COMMAND(ID_SERIAL_RTS, &CMainFrame::OnSerialRts)
	ON_MESSAGE(MSG_CONNECTION_LOST, &CMainFrame::OnConnectionLost)
	ON_MESSAGE(MSG_CONNECTION_RESTORED, &CMainFrame::OnConnectionRestored)
	ON_UPDATE_COMMAND_UI(ID_CONFIG_SERIAL_PORT, &CMainFrame::OnUpdateConfigureSerialPort)
	ON_UPDATE_COMMAND_UI(ID_OPEN_SERIAL_PORT, &CMainFrame::OnUpdateOpenSerialPort)
	ON_UPDATE_COMMAND_UI(ID_CLOSE_SERIAL_PORT, &CMainFrame::OnUpdateCloseSerialPort)
	ON_UPDATE_COMMAND_UI(ID_SEND_RECEIVE, &CMainFrame::OnUpdateSendReceive)
	ON_UPDATE_COMMAND_UI(ID_SERIAL_DTR, &CMainFrame::OnUpdateSerialDtr)
	ON_UPDATE_COMMAND_UI(ID_SERIAL_RTS, &CMainFrame::OnUpdateSerialRts)
	ON_UPDATE_COMMAND_UI(ID_SERIAL_CTS, &CMainFrame::OnUpdateSerialCts)
	ON_UPDATE_COMMAND_UI(ID_SERIAL_DSR, &CMainFrame::OnUpdateSerialDsr)
	ON_WM_TIMER()
	ON_WM_DESTROY()
	ON_COMMAND(IDC_TWITTER, &CMainFrame::OnTwitter)
	ON_COMMAND(IDC_LINKEDIN, &CMainFrame::OnLinkedin)
	ON_COMMAND(IDC_FACEBOOK, &CMainFrame::OnFacebook)
	ON_COMMAND(IDC_INSTAGRAM, &CMainFrame::OnInstagram)
	ON_COMMAND(IDC_ISSUES, &CMainFrame::OnIssues)
	ON_COMMAND(IDC_DISCUSSIONS, &CMainFrame::OnDiscussions)
	ON_COMMAND(IDC_WIKI, &CMainFrame::OnWiki)
	ON_COMMAND(IDC_USER_MANUAL, &CMainFrame::OnUserManual)
	ON_COMMAND(IDC_CHECK_FOR_UPDATES, &CMainFrame::OnCheckForUpdates)
END_MESSAGE_MAP()

/**
 * @brief Constructor for CMainFrame.
 * 
 * Initializes the main frame window and all member variables:
 * - Loads application visual style from settings
 * - Creates ring buffer for data communication (64KB)
 * - Initializes threading variables to null/false
 * - Initializes the serial control lines (all low, DTR and RTS not changed by the user)
 * - Sets default connection parameters (invalid state until configured)
 * - Initializes default network settings (localhost:8080)
 * - Assumes the system DPI until the window is created and the DPI of its monitor is known
 */
CMainFrame::CMainFrame()
{
	// Load application visual style from settings
	theApp.m_nAppLook = theApp.GetInt(_T("ApplicationLook"), ID_VIEW_APPLOOK_OFF_2007_AQUA);
	
	// Initialize time tracking for caption bar auto-hide
	m_pCurrentDateTime = CTime::GetCurrentTime();

	// The ribbon is built for the DPI of the monitor that displays the window, which OnCreate gets
	m_nDpi = CDpiHelper::GetSystemDpi();
	m_nRibbonDpi = m_nDpi;
	
	// Create ring buffer for data communication (64KB)
	m_pRingBuffer.Create(0x10000);
	
	// Initialize threading variables
	m_nThreadRunning = false;
	m_bReconnecting = false;
	m_hSerialPortThread = nullptr;
	m_hSocketThread = nullptr;
	m_nSerialPortThreadID = 0;
	m_nSocketTreadID = 0;
	m_nTimerID = 0;
	m_nControlLinesTimerID = 0;

	// Initialize the serial control lines: all low, and the driver decides on DTR and RTS until the user changes them
	m_bDtrLine = false;
	m_bRtsLine = false;
	m_bCtsLine = false;
	m_bDsrLine = false;
	m_nDtrChoice = -1;
	m_nRtsChoice = -1;

	// Initialize serial port configuration to invalid state
	theApp.m_nBaudRate = -1;
	theApp.m_nDataBits = -1;
	theApp.m_nParity = -1;
	theApp.m_nStopBits = -1;
	theApp.m_nFlowControl = -1;
	
	// Initialize socket configuration
	theApp.m_nSocketType = -1;
	theApp.m_strServerIP = _T("127.0.0.1");
	theApp.m_nServerPort = 8080;
	theApp.m_strClientIP = _T("127.0.0.1");
	theApp.m_nClientPort = 8080;
}

/**
 * @brief Destructor for CMainFrame.
 * 
 * Performs cleanup before the frame is destroyed:
 * - Closes any open serial port or socket connection
 * - Stops background reading threads
 * - Destroys the ring buffer and releases memory
 */
CMainFrame::~CMainFrame()
{
	// Close any open serial port or socket connection
	OnCloseSerialPort();
	// Destroy the ring buffer
	m_pRingBuffer.Destroy();
}

/**
 * @brief Handles the WM_CREATE message during window creation.
 * 
 * Initializes all user interface elements and starts the timer:
 * - Adapts the fonts and image sizes of MFC to the DPI of the monitor that displays the window
 * - Sets up Visual Studio 2005 style docking behavior
 * - Creates and loads the ribbon bar from resources
 * - Creates the status bar with a single pane
 * - Creates the caption bar for notifications
 * - Creates the incoming connection dialog (for TCP server mode)
 * - Starts a 10ms timer for ring buffer checking
 * - Starts a timer that reads the control lines of the serial port a few times per second
 * 
 * @param lpCreateStruct Pointer to CREATESTRUCT containing window creation parameters.
 * @return 0 on success, -1 if creation fails.
 */
int CMainFrame::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	// Call base class OnCreate first
	if (CFrameWndEx::OnCreate(lpCreateStruct) == -1)
		return -1;

	// MFC computes its fonts and image sizes for the system DPI. Adapt them to the monitor that displays
	// the window before the bars are created, so they have the right size from the start
	m_nDpi = CDpiHelper::GetWindowDpi(m_hWnd);
	CDpiHelper::UpdateMfcGlobals(m_nDpi);
	m_nRibbonDpi = m_nDpi;

	// Set up modern docking window behavior (VS 2005 style)
	CDockingManager::SetDockingMode(DT_SMART);
	// Allow panes to auto-hide when docked to any edge
	EnableAutoHidePanes(CBRS_ALIGN_ANY);

	// Use Windows-style visual theme for all UI elements
	CMFCVisualManager::SetDefaultManager(RUNTIME_CLASS(CMFCVisualManagerWindows));

	// Create the ribbon bar (Office-style toolbar)
	m_wndRibbonBar.Create(this);
	// Load ribbon configuration from resources
	m_wndRibbonBar.LoadFromResource(IDR_RIBBON);

	// Create the status bar at the bottom of the window
	if (!m_wndStatusBar.Create(this))
	{
		TRACE0("Failed to create status bar\n");
		return -1;
	}

	// Load the status pane title from string resources
	bool bNameValid;
	CString strTitlePane;
	bNameValid = strTitlePane.LoadString(IDS_STATUS_PANE1);
	ASSERT(bNameValid);
	// Add a single status bar pane with fixed width (60 characters)
	m_wndStatusBar.AddElement(new CMFCRibbonStatusBarPane(
		ID_STATUSBAR_PANE1, strTitlePane, TRUE, NULL,
		_T("012345678901234567890123456789012345678901234567890123456789")), strTitlePane);

	// Load and display initial status message
	VERIFY(strTitlePane.LoadString(IDS_LOG_HISTORY_CLEARED));
	SetStatusBarText(strTitlePane);

	// Create the caption bar (message notification area)
	if (!CreateCaptionBar())
	{
		TRACE0("Failed to create caption bar\n");
		return -1;
	}

	// Create the "waiting for connection" dialog (hidden initially)
	VERIFY(m_dlgIncoming.Create(CIncomingDlg::IDD, this));

	// Start a timer that fires every 10 milliseconds
	// Timer is used to check ring buffer for incoming data
	m_nTimerID = SetTimer(1, 10, NULL);

	// Start a timer that reads the state of the serial control lines (DTR, RTS, CTS and DSR)
	m_nControlLinesTimerID = SetTimer(SERIAL_LINES_TIMER, SERIAL_LINES_INTERVAL, NULL);

	return 0;
}

/**
 * @brief Called before the window is created.
 * 
 * Allows modification of window creation parameters before the window is actually created.
 * Can be overridden to change window class, styles, or other creation parameters.
 * 
 * @param cs Reference to the CREATESTRUCT structure containing window creation parameters.
 * @return TRUE if the window should be created, FALSE to prevent creation.
 */
BOOL CMainFrame::PreCreateWindow(CREATESTRUCT& cs)
{
	if( !CFrameWndEx::PreCreateWindow(cs) )
		return FALSE;
	// TODO: Modify the Window class or styles here by modifying
	//  the CREATESTRUCT cs

	return TRUE;
}

/**
 * @brief Creates and configures the caption bar for displaying notifications.
 * 
 * The caption bar is used to display temporary status messages and notifications:
 * - Positioned at the top of the frame window
 * - Displays an info icon on the left side
 * - Includes tooltip support
 * - Initially hidden (shown when messages are displayed)
 * - Auto-hides after 10 seconds
 * 
 * @return true if caption bar was created successfully, false on failure.
 */
bool CMainFrame::CreateCaptionBar()
{
	// Create the caption bar window
	if (!m_wndCaptionBar.Create(WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, this, ID_VIEW_CAPTION_BAR, -1, TRUE))
	{
		TRACE0("Failed to create caption bar\n");
		return false;
	}

	bool bNameValid;
	CString strTemp, strTemp2;
	
	// Set the info icon on the caption bar, sized for the DPI of the window
	m_wndCaptionBar.SetBitmapForDpi(IDB_INFO, RGB(255, 255, 255), CMFCCaptionBar::ALIGN_LEFT, m_nDpi);
	
	// Load and set the tooltip text
	bNameValid = strTemp.LoadString(IDS_CAPTION_IMAGE_TIP);
	ASSERT(bNameValid);
	bNameValid = strTemp2.LoadString(IDS_CAPTION_IMAGE_TEXT);
	ASSERT(bNameValid);
	m_wndCaptionBar.SetImageToolTip(strTemp, strTemp2);

	// Initially hide the message bar
	HideMessageBar();
	return true;
}

/**
 * @brief Handles the WM_DPICHANGED message.
 *
 * Windows sends it when the window moves to a monitor with another DPI, or when the scale of its
 * monitor is changed. The window takes the size that Windows suggests, so it keeps the same
 * physical size, then the whole user interface is adapted to the new DPI.
 *
 * @param wParam The DPI of the window is in the high-order word.
 * @param lParam Pointer to the RECT with the suggested position and size of the window, or 0.
 * @return 0 if the message has been processed.
 */
LRESULT CMainFrame::OnDpiChanged(WPARAM wParam, LPARAM lParam)
{
	const RECT* pSuggestedRect = reinterpret_cast<const RECT*>(lParam);
	if (pSuggestedRect != nullptr && IsWindowVisible() && !IsIconic())
	{
		SetWindowPos(nullptr, pSuggestedRect->left, pSuggestedRect->top,
			pSuggestedRect->right - pSuggestedRect->left, pSuggestedRect->bottom - pSuggestedRect->top,
			SWP_NOZORDER | SWP_NOACTIVATE);
	}

	ApplyDpi(HIWORD(wParam));
	return 0;
}

/**
 * @brief Adapts the user interface to the DPI of the monitor that displays the window.
 *
 * Updates the fonts and image sizes of MFC, the ribbon, the terminal font, the image of the caption
 * bar and the layout of the bars. The ribbon is not replaced while a modal dialog or a print preview
 * is displayed, it is updated when they are closed.
 *
 * @param nDpi DPI of the monitor that displays the window.
 */
void CMainFrame::ApplyDpi(UINT nDpi)
{
	if (nDpi == 0)
	{
		return;
	}

	m_nDpi = nDpi;
	CDpiHelper::UpdateMfcGlobals(m_nDpi);
	// A new visual manager loads the images of the menus again, at the new scale
	CMFCVisualManager::SetDefaultManager(RUNTIME_CLASS(CMFCVisualManagerWindows));

	UpdateRibbonDpi();

	CIntelliPortDoc* pDoc = DYNAMIC_DOWNCAST(CIntelliPortDoc, GetActiveDocument());
	if (pDoc != nullptr)
	{
		pDoc->UpdateTerminalFont(m_nDpi);
	}

	if (m_wndCaptionBar.GetSafeHwnd() != nullptr)
	{
		m_wndCaptionBar.SetBitmapForDpi(IDB_INFO, RGB(255, 255, 255), CMFCCaptionBar::ALIGN_LEFT, m_nDpi);
	}

	if (m_wndStatusBar.GetSafeHwnd() != nullptr)
	{
		m_wndStatusBar.RecalcLayout();
	}

	RecalcLayout();
	RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

/**
 * @brief Builds the ribbon again if its images do not match the DPI of the window.
 *
 * MFC resizes the images of the ribbon when it loads them. The ribbon keeps pointers to its elements while a
 * command or the Customize dialog runs, and it can not be replaced during a print preview, so in these cases the
 * update is postponed until OnEnable or OnSetPreviewMode request it again.
 */
void CMainFrame::UpdateRibbonDpi()
{
	if (m_nRibbonDpi == m_nDpi || m_wndRibbonBar.GetSafeHwnd() == nullptr || IsPrintPreview() || !IsWindowEnabled())
	{
		return;
	}

	if (m_wndRibbonBar.Reload(IDR_RIBBON))
	{
		m_nRibbonDpi = m_nDpi;
	}
}

/**
 * @brief Posts a request to update the ribbon, if it does not match the DPI of the window.
 *
 * The request is posted, so the ribbon is never replaced while one of its commands is still running.
 */
void CMainFrame::RequestRibbonDpiUpdate()
{
	if (m_nRibbonDpi != m_nDpi && GetSafeHwnd() != nullptr)
	{
		PostMessage(MSG_UPDATE_RIBBON_DPI);
	}
}

/**
 * @brief Handles the MSG_UPDATE_RIBBON_DPI message posted by RequestRibbonDpiUpdate.
 *
 * @return 0 if the message has been processed.
 */
LRESULT CMainFrame::OnUpdateRibbonDpi(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
	UpdateRibbonDpi();
	return 0;
}

/**
 * @brief Handles the WM_ENABLE message.
 *
 * When a modal dialog is closed, the ribbon is updated if the DPI has changed while the dialog was displayed.
 *
 * @param bEnable TRUE if the window has been enabled, FALSE if it has been disabled.
 */
void CMainFrame::OnEnable(BOOL bEnable)
{
	CFrameWndEx::OnEnable(bEnable);

	if (bEnable)
	{
		RequestRibbonDpiUpdate();
	}
}

/**
 * @brief Handles the WM_SETTINGCHANGE message.
 *
 * When the metrics of the system change, MFC rebuilds its fonts and image scale for the system DPI.
 * If the window is displayed on a monitor with another DPI, they are adapted to it again.
 *
 * @param uFlags The system parameter that has changed.
 * @param lpszSection Name of the changed section, or NULL.
 */
void CMainFrame::OnSettingChange(UINT uFlags, LPCTSTR lpszSection)
{
	CFrameWndEx::OnSettingChange(uFlags, lpszSection);

	// The same changes that make the ribbon rebuild the fonts of MFC
	if ((uFlags == SPI_SETNONCLIENTMETRICS || uFlags == SPI_SETWORKAREA || uFlags == SPI_SETICONTITLELOGFONT) &&
		m_nDpi != CDpiHelper::GetSystemDpi())
	{
		m_nRibbonDpi = 0;
		ApplyDpi(m_nDpi);
	}
}

/**
 * @brief Called when the print preview is started or closed.
 *
 * The ribbon can not be replaced during a print preview. When the preview is closed, the ribbon is
 * updated if the DPI has changed in the meantime.
 *
 * @param bPreview TRUE if the print preview is started, FALSE if it is closed.
 * @param pState Pointer to the state of the print preview.
 */
void CMainFrame::OnSetPreviewMode(BOOL bPreview, CPrintPreviewState* pState)
{
	CFrameWndEx::OnSetPreviewMode(bPreview, pState);

	if (!bPreview)
	{
		RequestRibbonDpiUpdate();
	}
}

/**
 * @brief Handles the WM_DESTROY message during window destruction.
 * 
 * Performs cleanup before the window is destroyed:
 * - Kills the timer used for ring buffer checking
 * - Kills the timer used for reading the serial control lines
 * - Calls base class OnDestroy for standard cleanup
 */
void CMainFrame::OnDestroy()
{
	// Kill the timers
	VERIFY(KillTimer(m_nTimerID));
	VERIFY(KillTimer(m_nControlLinesTimerID));

	CFrameWndEx::OnDestroy();
}

/**
 * @brief Handles the WM_TIMER message for periodic processing.
 * 
 * Called every 10 milliseconds to:
 * - Check the ring buffer for incoming data from serial port or socket
 * - Convert UTF-8 data to Unicode and display in the edit view
 * - Auto-hide the caption bar after 10 seconds of display (not while a lost connection is
 *   being restored)
 * 
 * The ring buffer is accessed with mutex locking to ensure thread safety
 * between the UI thread and background reading threads.
 * 
 * The second timer (m_nControlLinesTimerID) reads the control lines of the serial port
 * a few times per second.
 * 
 * @param nIDEvent Timer identifier (must match m_nTimerID or m_nControlLinesTimerID).
 */
void CMainFrame::OnTimer(UINT_PTR nIDEvent)
{
	if (nIDEvent == m_nTimerID)
	{
		// Calculate how long the caption bar has been visible
		CTime pDateTime = CTime::GetCurrentTime();
		CTimeSpan pTimeSpan = pDateTime - m_pCurrentDateTime;
		// Auto-hide caption bar after 10 seconds (but not while a lost connection is being restored)
		if ((pTimeSpan.GetTotalSeconds() >= 10) && (m_wndCaptionBar.IsPaneVisible()) && !m_bReconnecting)
		{
			HideMessageBar();
		}

		// Read incoming data from ring buffer (up to 4KB)
		char pBuffer[0x1000] = { 0, };
		// Lock mutex to prevent conflicts with reading threads
		m_pMutualAccess.lock();
		// Check how much data is available in the ring buffer
		const int nLength = m_pRingBuffer.GetMaxReadSize();
		if (nLength > 0)
		{
			// Read binary data from ring buffer into local buffer
			m_pRingBuffer.ReadBinary(pBuffer, nLength);
			// Null-terminate the buffer for string safety
			pBuffer[nLength] = '\0';

			// Convert UTF-8 encoded data to Unicode (wide string)
			const std::string strRawText(pBuffer);
			CString strBuffer(utf8_to_wstring(strRawText).c_str());
			// Display the text in the edit view
			AddText(strBuffer);
		}
		// Release mutex lock
		m_pMutualAccess.unlock();
	}
	else if (nIDEvent == m_nControlLinesTimerID)
	{
		// The ribbon shows the lines when the user interface is next updated
		RefreshControlLines();
	}

	CFrameWndEx::OnTimer(nIDEvent);
}

/**
 * @brief Sets the text displayed in the status bar.
 * 
 * Updates the text in the first (and only) pane of the status bar.
 * Forces an immediate repaint to ensure the text is displayed.
 * 
 * @param strMessage The message to display in the status bar.
 * @return true if the status bar exists and text was set, false otherwise.
 */
bool CMainFrame::SetStatusBarText(const CString& strMessage)
{
	if (m_wndStatusBar.GetSafeHwnd() != nullptr)
	{
		m_wndStatusBar.GetElement(0)->SetText(strMessage);
		m_wndStatusBar.Invalidate();
		m_wndStatusBar.UpdateWindow();
		return true;
	}
	return false;
}

/**
 * @brief Sets the text displayed in the caption bar and shows it.
 * 
 * Updates the caption bar message and makes it visible:
 * - Resets the timestamp for the 10-second auto-hide timer
 * - Shows the caption bar if it was hidden
 * - Aligns text to the left
 * - Forces a repaint and layout recalculation
 * 
 * @param strMessage The message to display in the caption bar.
 * @return true if the caption bar exists (note: currently always returns false).
 */
bool CMainFrame::SetCaptionBarText(const CString& strMessage)
{
	if (m_wndCaptionBar.GetSafeHwnd() != nullptr)
	{
		// Update timestamp for auto-hide timer
		m_pCurrentDateTime = CTime::GetCurrentTime();
		
		// Show and update the caption bar
		m_wndCaptionBar.ShowWindow(SW_SHOW);
		m_wndCaptionBar.SetText(strMessage, CMFCCaptionBar::ALIGN_LEFT);
		m_wndCaptionBar.Invalidate();
		m_wndCaptionBar.UpdateWindow();
		RecalcLayout();
	}
	return false;
}

/**
 * @brief Hides the caption bar.
 * 
 * Makes the caption bar invisible and recalculates the frame layout
 * to adjust the space occupied by other elements.
 * 
 * @return true if successful (always returns true).
 */
bool CMainFrame::HideMessageBar()
{
	if (m_wndCaptionBar.GetSafeHwnd() != nullptr)
	{
		m_wndCaptionBar.ShowWindow(SW_HIDE);
		m_wndCaptionBar.Invalidate();
		m_wndCaptionBar.UpdateWindow();
		RecalcLayout();
	}
	return true;
}

/**
 * @brief Displays the "waiting for connection" dialog.
 * 
 * Shown while a TCP server waits for its first client. The dialog is modeless, so the main
 * window keeps responding, and its Cancel button closes the connection (see CIncomingDlg).
 * OnConnectionRestored() and OnCloseSerialPort() hide it.
 */
void CMainFrame::ShowIncomingDialog()
{
	m_dlgIncoming.ShowWindow(SW_SHOW);
	m_dlgIncoming.CenterWindow(this);
	m_dlgIncoming.Invalidate();
	m_dlgIncoming.UpdateWindow();
}

/**
 * @brief Hides the "waiting for connection" dialog.
 * 
 * Does nothing if the dialog is not displayed, or does not exist any more: the destructor
 * closes the connection after the window, and the dialog it owns, have been destroyed.
 */
void CMainFrame::HideIncomingDialog()
{
	if (m_dlgIncoming.GetSafeHwnd() != nullptr)
	{
		m_dlgIncoming.ShowWindow(SW_HIDE);
	}
}

/**
 * @brief Adds text to the active view's edit control.
 * 
 * Appends text to the end of the edit control with proper line ending normalization:
 * - Converts all line endings to CRLF (Windows standard)
 * - Handles CRLF, CR, and LF input formats
 * - Appends to the end of existing text
 * - Maintains cursor position at the end
 * 
 * @param strText The text to add to the view.
 * @return true if successful (always returns true).
 */
bool CMainFrame::AddText(CString strText)
{
	// Normalize line endings to Windows standard (CRLF)
	// Step 1: Convert CRLF (\r\n) to LF (\n) to avoid double conversion
	strText.Replace(CRLF, LF);
	// Step 2: Convert any remaining CR (\r) to LF (\n)
	strText.Replace(CR, LF);
	// Step 3: Convert all LF (\n) to CRLF (\r\n) for Windows
	strText.Replace(LF, CRLF);

	// Get reference to the edit control in the active view
	CEdit& pEdit = reinterpret_cast<CEditView*>(GetActiveView())->GetEditCtrl();
	// Get current text length to find end position
	int outLength = pEdit.GetWindowTextLength();
	// Move cursor to the end of existing text
	pEdit.SetSel(outLength, outLength);
	// Insert new text at cursor position (with undo support)
	pEdit.ReplaceSel(strText, TRUE);
	// Reset selection (deselect text)
	pEdit.SetSel(-1, 0);

	return true;
}

/**
 * @brief Builds the caption bar message that describes the configured connection.
 * 
 * Serial port: the format string receives the port name.
 * TCP/UDP socket: the format string receives the type, the IP address and the port number
 * (the server address for TCP, the local address for UDP).
 * 
 * @param nSerialPortFormatID Resource ID of the format string used for a serial port.
 * @param nSocketFormatID Resource ID of the format string used for a TCP/UDP socket.
 * @return The formatted message, empty if no connection type is configured.
 */
CString CMainFrame::GetConnectionMessage(UINT nSerialPortFormatID, UINT nSocketFormatID) const
{
	CString strFormat, strMessage;
	switch (theApp.m_nConnection)
	{
		case 0: // Serial Port
		{
			VERIFY(strFormat.LoadString(nSerialPortFormatID));
			strMessage.Format(strFormat, static_cast<LPCWSTR>(theApp.m_strSerialName));
			break;
		}
		case 1: // TCP Socket
		{
			VERIFY(strFormat.LoadString(nSocketFormatID));
			strMessage.Format(strFormat, _T("TCP"), static_cast<LPCWSTR>(theApp.m_strServerIP), theApp.m_nServerPort);
			break;
		}
		case 2: // UDP Socket
		{
			VERIFY(strFormat.LoadString(nSocketFormatID));
			strMessage.Format(strFormat, _T("UDP"), static_cast<LPCWSTR>(theApp.m_strClientIP), theApp.m_nClientPort);
			break;
		}
	}
	return strMessage;
}

// CMainFrame diagnostics

#ifdef _DEBUG
/**
 * @brief Validates the main frame object in debug builds.
 * 
 * Performs diagnostic validation to ensure the object is in a valid state.
 * Used by MFC's debugging facilities to detect object corruption.
 */
void CMainFrame::AssertValid() const
{
	CFrameWndEx::AssertValid();
}

/**
 * @brief Dumps diagnostic information about the main frame.
 * 
 * Outputs diagnostic information to the specified dump context for debugging.
 * Called by MFC's diagnostic facilities.
 * 
 * @param dc Reference to the CDumpContext for outputting diagnostic information.
 */
void CMainFrame::Dump(CDumpContext& dc) const
{
	CFrameWndEx::Dump(dc);
}
#endif //_DEBUG

// CMainFrame message handlers

/**
 * @brief Toggles the visibility of the caption bar.
 * 
 * Shows the caption bar if it's hidden, hides it if it's visible.
 * Recalculates the frame layout after changing visibility.
 */
void CMainFrame::OnViewCaptionBar()
{
	m_wndCaptionBar.ShowWindow(m_wndCaptionBar.IsVisible() ? SW_HIDE : SW_SHOW);
	RecalcLayout(FALSE);
}

/**
 * @brief Updates the UI state for the caption bar view menu item.
 * 
 * Sets the check mark on the menu item based on caption bar visibility.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the menu item.
 */
void CMainFrame::OnUpdateViewCaptionBar(CCmdUI* pCmdUI)
{
	pCmdUI->SetCheck(m_wndCaptionBar.IsVisible());
}

/**
 * @brief Displays the ribbon customization dialog.
 * 
 * Shows a modal dialog that allows users to customize the ribbon bar:
 * - Add/remove buttons
 * - Customize quick access toolbar
 * - Modify keyboard shortcuts
 */
void CMainFrame::OnOptions()
{
	CMFCRibbonCustomizeDialog *pOptionsDlg = new CMFCRibbonCustomizeDialog(this, &m_wndRibbonBar);
	ASSERT(pOptionsDlg != NULL);

	pOptionsDlg->DoModal();
	delete pOptionsDlg;
}

/**
 * @brief Handles the File Print command.
 * 
 * If currently in print preview mode, forwards the print command to the preview.
 * Otherwise, the base class handles normal printing.
 */
void CMainFrame::OnFilePrint()
{
	if (IsPrintPreview())
	{
		PostMessage(WM_COMMAND, AFX_ID_PREVIEW_PRINT);
	}
}

/**
 * @brief Handles the File Print Preview command.
 * 
 * Toggles print preview mode. If already in preview mode,
 * closes the preview and returns to normal view.
 */
void CMainFrame::OnFilePrintPreview()
{
	if (IsPrintPreview())
	{
		PostMessage(WM_COMMAND, AFX_ID_PREVIEW_CLOSE);  // force Print Preview mode closed
	}
}

/**
 * @brief Updates the UI state for the print preview menu item.
 * 
 * Sets the check mark on the menu item when in print preview mode.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the menu item.
 */
void CMainFrame::OnUpdateFilePrintPreview(CCmdUI* pCmdUI)
{
	pCmdUI->SetCheck(IsPrintPreview());
}

/**
 * @brief Displays the connection configuration dialog.
 * 
 * Shows a modal dialog allowing the user to configure:
 * - Connection type (Serial/TCP/UDP)
 * - Serial port settings (port, baud rate, data bits, parity, stop bits, flow control)
 * - Socket settings (server/client mode, IP addresses, ports)
 * 
 * Configuration is saved to the application object when OK is clicked.
 */
void CMainFrame::OnConfigureSerialPort()
{
	CConfigureDlg dlgConfigure(this);
	if (dlgConfigure.DoModal() == IDOK)
	{
		// Configuration is saved within the dialog
	}
}

/**
 * @brief Opens a connection based on the configured settings.
 * 
 * Creates and opens the appropriate connection type:
 * 
 * Serial Port (Connection Type 0):
 * - Opens the COM port with configured parameters, in overlapped mode: the background thread sleeps
 *   until the port reports that data has arrived, and data can still be sent in the meantime
 * - Starts SerialPortThreadFunc in a background thread
 * - Shows the control lines of the port (DTR, RTS, CTS and DSR) in the ribbon
 * 
 * TCP Socket (Connection Type 1):
 * - Client mode: Connects to the configured server
 * - Server mode: Binds and listens, then returns: the wait for the client takes place in the background
 *   thread, so the window stays responsive. The "waiting for connection" dialog is displayed until the
 *   client connects, its Cancel button (like Disconnect) gives up waiting
 * - Starts SocketThreadFunc in a background thread
 * 
 * UDP Socket (Connection Type 2):
 * - Creates and binds UDP socket for bidirectional communication
 * - Starts SocketThreadFunc in a background thread
 * 
 * Displays success/error messages in the caption bar (a TCP server reports the connection as soon as the
 * client has connected).
 * Handles CSerialException and CWSocketException errors gracefully.
 * 
 * Once the connection is up, its background thread keeps it up: if the USB serial adapter is
 * unplugged or the network connection drops, the thread restores the connection as soon as the
 * adapter is plugged back in or the peer is reachable again. OnCloseSerialPort() ends it.
 * A failure to open the connection in the first place is reported and not retried.
 */
void CMainFrame::OnOpenSerialPort()
{
	try
	{
		bool bOpened = false;
		// Set when a TCP server is listening and no client has connected yet
		bool bWaitForClient = false;
		switch (theApp.m_nConnection)
		{
			case 0: // Serial Port Connection
			{
				// Wakes up the serial port thread, which sleeps until data arrives, when the port is closed
				CreateSerialEvent(m_pSerialPortStop);
				// Open the serial port with all configured parameters
				const DWORD nError = OpenConfiguredSerialPort(m_pSerialPort);
				if (nError != ERROR_SUCCESS)
				{
					// Port not available, access denied, etc.
					CSerialPort::ThrowSerialException(nError);
				}
				bOpened = m_pSerialPort.IsOpen();
				break;
			}
			case 1: // TCP Socket Connection
			case 2: // UDP Socket Connection
			{
				if (theApp.m_nConnection == 1) // TCP Socket
				{
					if (theApp.m_nSocketType == 1) // TCP Client
					{
						// Connect to remote TCP server
						m_pSocket.CreateAndConnect(theApp.m_strServerIP, theApp.m_nServerPort);
						EnableKeepAlive(m_pSocket);
					}
					else // TCP Server
					{
						// Set up TCP server to accept incoming connections:
						// bind to specified local IP address and port, then listen.
						// A failure is reported right away. The client is accepted by the background thread,
						// so that the user interface stays responsive and the wait can be cancelled
						CreateTcpListener(m_pSocket);
						bWaitForClient = true;
					}
				}
				else // UDP Socket
				{
					// Create UDP socket for bidirectional communication, bound to local address/port
					CreateUdpSocket(m_pSocket);
				}
				bOpened = m_pSocket.IsCreated();
				break;
			}
		}

		if (bOpened)
		{
			// Set flag to keep thread running. A TCP server without a client is in the same state as one that
			// has lost its client: the thread accepts it. The flag has to be set before the thread starts
			m_bReconnecting = bWaitForClient;
			m_nThreadRunning = true;
			// Create background thread to read incoming data, it restores the connection if it gets lost
			if (theApp.m_nConnection == 0)
			{
				m_hSerialPortThread = CreateThread(nullptr, 0, SerialPortThreadFunc, this, 0, &m_nSerialPortThreadID);
				// The driver has set the control lines when it opened the port, the user has not changed them yet
				m_nDtrChoice = -1;
				m_nRtsChoice = -1;
				RefreshControlLines();
			}
			else
			{
				m_hSocketThread = CreateThread(nullptr, 0, SocketThreadFunc, this, 0, &m_nSocketTreadID);
			}

			if (bWaitForClient)
			{
				// Nobody is connected yet: clear an old message, which would stay on display while waiting.
				// The connection is reported by OnConnectionRestored() when the client arrives
				HideMessageBar();
				ShowIncomingDialog();
			}
			else
			{
				// Show success message in caption bar
				SetCaptionBarText(GetConnectionMessage(IDS_SERIAL_PORT_OPENED, IDS_SOCKET_CREATED));
			}
		}
	}
	catch (CSerialException& pException)
	{
		// Handle serial port errors (port not available, access denied, etc.)
		const int nErrorLength = 0x100;
		TCHAR lpszErrorMessage[nErrorLength] = { 0, };
		pException.GetErrorMessage2(lpszErrorMessage, nErrorLength);
		TRACE(_T("%s\n"), lpszErrorMessage);
		SetCaptionBarText(lpszErrorMessage);
		m_nThreadRunning = false;
	}
	catch (CWSocketException* pException)
	{
		// Handle socket errors (connection refused, network unreachable, etc.)
		const int nErrorLength = 0x100;
		TCHAR lpszErrorMessage[nErrorLength] = { 0, };
		pException->GetErrorMessage(lpszErrorMessage, nErrorLength);
		TRACE(_T("%s\n"), lpszErrorMessage);
		pException->Delete();
		// Release what has been created so far
		m_pIncomming.Close();
		m_pSocket.Close();
		SetCaptionBarText(lpszErrorMessage);
		m_nThreadRunning = false;
	}
}

/**
 * @brief Closes the active connection (serial port or socket).
 * 
 * Performs graceful shutdown of the connection:
 * - Sets m_nThreadRunning to false to signal thread termination, which also gives up
 *   restoring a connection that has been lost and waiting for the first client of a TCP server
 * - Wakes up the serial port thread, which sleeps until the port reports data
 * - Waits for all background threads to complete (INFINITE timeout)
 * - Closes serial port or socket resources
 * - Hides the "waiting for connection" dialog
 * - Displays confirmation message in caption bar
 * 
 * Handles both serial port and socket connections (TCP/UDP).
 * Thread synchronization ensures all I/O operations complete before closing.
 */
void CMainFrame::OnCloseSerialPort()
{
	// Signal threads to stop running - threads will check this and exit
	m_nThreadRunning = false;
	DWORD nThreadCount = 0;
	HANDLE hThreadArray[2] = { nullptr, nullptr };

	// Build array of active thread handles
	if (m_hSerialPortThread != nullptr)
	{
		// The thread sleeps until the port reports data, wake it up so that it sees the request to stop
		m_pSerialPortStop.Set();
		hThreadArray[nThreadCount++] = m_hSerialPortThread;
	}
	if (m_hSocketThread != nullptr)
	{
		hThreadArray[nThreadCount++] = m_hSocketThread;
	}

	// Wait for all threads to finish (blocking call)
	// TRUE = wait for ALL threads, INFINITE = no timeout
	if (nThreadCount > 0)
	{
		WaitForMultipleObjects(nThreadCount, hThreadArray, TRUE, INFINITE);
		for (DWORD nThread = 0; nThread < nThreadCount; ++nThread)
		{
			CloseHandle(hThreadArray[nThread]);
		}
	}
	m_hSerialPortThread = nullptr;
	m_hSocketThread = nullptr;
	m_bReconnecting = false;

	// No thread uses the connection any more, release it
	m_pSerialPort.Close();
	m_pIncomming.Close();
	m_pSocket.Close();
	// Nobody waits for a client any more
	HideIncomingDialog();

	// Show confirmation message in caption bar
	const CString strMessage = GetConnectionMessage(IDS_SERIAL_PORT_CLOSED, IDS_SOCKET_CLOSED);
	if (!strMessage.IsEmpty())
	{
		SetCaptionBarText(strMessage);
	}
}

/**
 * @brief Displays the input dialog and sends data through the active connection.
 * 
 * Shows a modal input dialog for the user to enter data to send:
 * - Converts Unicode input to UTF-8 for transmission
 * - Sends data through the appropriate connection type:
 *   * Serial Port: Writes through an overlapped request and returns once the data has been sent
 *   * TCP Client: Uses CWSocket::Send()
 *   * TCP Server: Uses incoming socket Send()
 *   * UDP: Uses CWSocket::SendTo() with configured server address
 * 
 * Uses mutex locking to prevent conflicts with reading thread.
 * Plays a beep sound on success or error.
 * Displays error messages in caption bar if transmission fails.
 * Nothing is sent while a lost connection is being restored (error beep).
 */
void CMainFrame::OnSendReceive()
{
	int nLength = 0;
	// Show input dialog for user to enter data
	CInputDlg dlgInput(this);
	if (dlgInput.DoModal() == IDOK)
	{
		// Convert Unicode (UTF-16) to UTF-8 for transmission
		// Most serial/network protocols use UTF-8 encoding
		const std::wstring strRawText(dlgInput.m_strSendData);
		CStringA pBuffer(wstring_to_utf8(strRawText).c_str());
		nLength = pBuffer.GetLength();

		if (nLength > 0)
		{
			switch (theApp.m_nConnection)
			{
				case 0: // Serial Port
				{
					bool bConnected = false;
					{
						// Lock mutex to prevent conflicts with reading thread
						std::lock_guard<std::mutex> pLock(m_pMutualAccess);
						// The port is not usable while a lost connection is being restored
						bConnected = (m_nThreadRunning && !m_bReconnecting);
						if (bConnected)
						{
							try
							{
								// Write data to serial port, returns once it has been sent
								WriteSerialPort(m_pSerialPort, pBuffer.GetBuffer(nLength), static_cast<DWORD>(nLength));
								pBuffer.ReleaseBuffer();
							}
							catch (CSerialException& pException)
							{
								const int nErrorLength = 0x100;
								TCHAR lpszErrorMessage[nErrorLength] = { 0, };
								pException.GetErrorMessage2(lpszErrorMessage, nErrorLength);
								TRACE(_T("%s\n"), lpszErrorMessage);
								SetCaptionBarText(lpszErrorMessage);
								MessageBeep(MB_ICONERROR);
							}
						}
					}
					// Play success sound (error sound if there is no connection to send through)
					MessageBeep(bConnected ? MB_OK : MB_ICONERROR);
					break;
				}
				case 1: // TCP Socket
				case 2: // UDP Socket
				{
					CString strServerIP = theApp.m_strServerIP;
					const UINT nServerPort = theApp.m_nServerPort;
					// The TCP server talks to the accepted client, everything else uses the main socket
					CWSocket& pSocket = ((theApp.m_nConnection == 1) && (theApp.m_nSocketType != 1)) ? m_pIncomming : m_pSocket;

					bool bConnected = false;
					bool bWritable = false;
					{
						// Lock mutex to prevent conflicts with reading thread
						std::lock_guard<std::mutex> pLock(m_pMutualAccess);
						// The socket is not usable while a lost connection is being restored
						bConnected = (m_nThreadRunning && !m_bReconnecting);
						if (bConnected)
						{
							try
							{
								bWritable = pSocket.IsWritable(1000);
								if (bWritable)
								{
									if (theApp.m_nConnection == 1) // TCP Socket
									{
										pSocket.Send(pBuffer.GetBuffer(nLength), nLength, 0);
									}
									else // UDP Socket
									{
										pSocket.SendTo(pBuffer.GetBuffer(nLength), nLength, nServerPort, strServerIP, 0);
									}
									pBuffer.ReleaseBuffer();
								}
							}
							catch (CWSocketException* pException)
							{
								const int nErrorLength = 0x100;
								TCHAR lpszErrorMessage[nErrorLength] = { 0, };
								pException->GetErrorMessage(lpszErrorMessage, nErrorLength);
								TRACE(_T("%s\n"), lpszErrorMessage);
								pException->Delete();
								SetCaptionBarText(lpszErrorMessage);
								MessageBeep(MB_ICONERROR);
							}
						}
					}
					if (!bConnected)
					{
						// There is no connection to send through
						MessageBeep(MB_ICONERROR);
					}
					else if (bWritable)
					{
						MessageBeep(MB_OK);
					}
					break;
				}
			}
		}
	}
}

/**
 * @brief Handles the notification that the connection has been lost.
 * 
 * Posted (MSG_CONNECTION_LOST) by the connection thread when the USB serial adapter
 * is unplugged or the network connection drops. The thread keeps trying to restore the
 * connection, so the message stays visible until the connection is back or closed.
 * 
 * @return Always 0.
 */
LRESULT CMainFrame::OnConnectionLost(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
	// Ignore a late notification if the connection is no longer being restored
	if (m_nThreadRunning && m_bReconnecting)
	{
		SetCaptionBarText(GetConnectionMessage(IDS_SERIAL_PORT_LOST, IDS_SOCKET_LOST));
		MessageBeep(MB_ICONERROR);
	}
	return 0;
}

/**
 * @brief Handles the notification that the connection has been restored.
 * 
 * Posted (MSG_CONNECTION_RESTORED) by the connection thread once the serial port has been
 * opened again or the socket has been connected again. A TCP server also posts it when the
 * client it has been waiting for connects for the first time: the "waiting for connection"
 * dialog is hidden and the connection is reported.
 * 
 * The driver sets the DTR and RTS lines to its own defaults when it opens a serial port again, so
 * the lines that the user has changed are set again (RestoreControlLines).
 * 
 * @return Always 0.
 */
LRESULT CMainFrame::OnConnectionRestored(WPARAM /*wParam*/, LPARAM /*lParam*/)
{
	// The wait for the first client is over, whatever happened to the connection since
	HideIncomingDialog();
	// Ignore a late notification if the connection has been lost again or closed in the meantime
	if (m_nThreadRunning && !m_bReconnecting)
	{
		RestoreControlLines();
		SetCaptionBarText(GetConnectionMessage(IDS_SERIAL_PORT_OPENED, IDS_SOCKET_CREATED));
	}
	return 0;
}

/**
 * @brief Updates the UI state for the configure command.
 * 
 * Enables the configure menu item only when no connection is active.
 * Prevents configuration changes while connected.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the menu item.
 */
void CMainFrame::OnUpdateConfigureSerialPort(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(!m_nThreadRunning && !m_pSerialPort.IsOpen() && !m_pSocket.IsCreated());
}

/**
 * @brief Updates the UI state for the open connection command.
 * 
 * Enables the open menu item only when no connection is currently active.
 * Prevents multiple simultaneous connections.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the menu item.
 */
void CMainFrame::OnUpdateOpenSerialPort(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(!m_nThreadRunning && !m_pSerialPort.IsOpen() && !m_pSocket.IsCreated());
}

/**
 * @brief Updates the UI state for the close connection command.
 * 
 * Enables the close menu item only when a connection is active.
 * Disabled when no connection exists. Stays enabled while a lost connection is
 * being restored, so that the user can give up on it.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the menu item.
 */
void CMainFrame::OnUpdateCloseSerialPort(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(m_nThreadRunning || m_pSerialPort.IsOpen() || m_pSocket.IsCreated());
}

/**
 * @brief Updates the UI state for the send/receive command.
 * 
 * Enables the send/receive menu item only when the connection is up.
 * Data can only be sent when connected, not while a lost connection is being restored.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the menu item.
 */
void CMainFrame::OnUpdateSendReceive(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(m_nThreadRunning && !m_bReconnecting);
}

/**
 * @brief Updates the UI state for the DTR command.
 * 
 * The check box shows the state of the DTR line and can be clicked while a serial connection is up.
 * It stays disabled (and still shows the line) while the flow control drives the DTR line (CTS/DTR
 * or DSR/DTR): the driver refuses to change it.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the ribbon check box.
 */
void CMainFrame::OnUpdateSerialDtr(CCmdUI* pCmdUI)
{
	const bool bConnected = IsSerialConnected();
	pCmdUI->Enable(bConnected && !IsDtrHandshake());
	pCmdUI->SetCheck(bConnected && m_bDtrLine);
}

/**
 * @brief Updates the UI state for the RTS command.
 * 
 * The check box shows the state of the RTS line and can be clicked while a serial connection is up.
 * It stays disabled (and still shows the line) while the flow control drives the RTS line (CTS/RTS
 * or DSR/RTS): the driver refuses to change it.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the ribbon check box.
 */
void CMainFrame::OnUpdateSerialRts(CCmdUI* pCmdUI)
{
	const bool bConnected = IsSerialConnected();
	pCmdUI->Enable(bConnected && !IsRtsHandshake());
	pCmdUI->SetCheck(bConnected && m_bRtsLine);
}

/**
 * @brief Updates the UI state for the CTS indicator.
 * 
 * CTS is an input, driven by the remote device: the check box only shows the state of the line
 * while a serial connection is up and is always disabled.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the ribbon check box.
 */
void CMainFrame::OnUpdateSerialCts(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(FALSE);
	pCmdUI->SetCheck(IsSerialConnected() && m_bCtsLine);
}

/**
 * @brief Updates the UI state for the DSR indicator.
 * 
 * DSR is an input, driven by the remote device: the check box only shows the state of the line
 * while a serial connection is up and is always disabled.
 * 
 * @param pCmdUI Pointer to the CCmdUI object representing the ribbon check box.
 */
void CMainFrame::OnUpdateSerialDsr(CCmdUI* pCmdUI)
{
	pCmdUI->Enable(FALSE);
	pCmdUI->SetCheck(IsSerialConnected() && m_bDsrLine);
}

/**
 * @brief Toggles the DTR line of the serial port.
 */
void CMainFrame::OnSerialDtr()
{
	ToggleControlLine(true);
}

/**
 * @brief Toggles the RTS line of the serial port.
 */
void CMainFrame::OnSerialRts()
{
	ToggleControlLine(false);
}

/**
 * @brief Tells whether a serial port connection is up.
 * 
 * The control lines of the serial port can be used while its connection is up, not for a
 * TCP/UDP socket and not while a lost connection is being restored: the connection thread
 * has released the port until it can open it again.
 * 
 * @return true if the serial port is in use, false otherwise.
 */
bool CMainFrame::IsSerialConnected() const
{
	return (theApp.m_nConnection == 0) && m_nThreadRunning && !m_bReconnecting;
}

/**
 * @brief Reads the state of the control lines of the serial port.
 * 
 * Called by the timer a few times per second, and right after the port has been opened or a line has
 * been changed:
 * - CTS and DSR are inputs, driven by the remote device: GetCommModemStatus() reports them
 * - DTR and RTS are outputs: the driver reports them (IOCTL_SERIAL_GET_DTRRTS), so a line that
 *   the flow control drives is shown as it really is. If the driver cannot report them, the choice
 *   of the user is shown, or high if there is none (the driver sets both lines when it opens the port)
 * 
 * The port is used with the mutex locked, because the connection thread releases it when the connection
 * is lost. All the lines read low while there is no serial connection. The ribbon shows them when the
 * user interface is next updated.
 */
void CMainFrame::RefreshControlLines()
{
	bool bDtr = false;
	bool bRts = false;
	bool bCts = false;
	bool bDsr = false;
	{
		// Lock mutex to prevent conflicts with the connection thread, which releases the port when it is lost
		std::lock_guard<std::mutex> pLock(m_pMutualAccess);
		if (IsSerialConnected() && m_pSerialPort.IsOpen())
		{
			// The non-throwing interface is used, a line that cannot be read just reads low
			CSerialPort2& pSerialPort = m_pSerialPort;
			DWORD nModemStatus = 0;
			if (pSerialPort.GetModemStatus(nModemStatus))
			{
				bCts = ((nModemStatus & MS_CTS_ON) != 0);
				bDsr = ((nModemStatus & MS_DSR_ON) != 0);
			}
			if (!ReadDtrRtsLines(pSerialPort, bDtr, bRts))
			{
				bDtr = (m_nDtrChoice != 0);
				bRts = (m_nRtsChoice != 0);
			}
		}
	}
	m_bDtrLine = bDtr;
	m_bRtsLine = bRts;
	m_bCtsLine = bCts;
	m_bDsrLine = bDsr;
}

/**
 * @brief Sets the DTR and RTS lines again after a lost serial connection has been restored.
 * 
 * The driver sets the lines to its own defaults when it opens the port again. A line that the user has
 * changed is set the way the user left it, a line that the user has not touched stays as the driver
 * left it. A line that the flow control drives is not set, the driver refuses it. The lines are read
 * afterwards, so the ribbon shows what they really are.
 */
void CMainFrame::RestoreControlLines()
{
	{
		// Lock mutex to prevent conflicts with the connection thread, which releases the port when it is lost
		std::lock_guard<std::mutex> pLock(m_pMutualAccess);
		if (IsSerialConnected() && m_pSerialPort.IsOpen())
		{
			// The non-throwing interface is used, the lines are read back anyway, so a refusal shows
			CSerialPort2& pSerialPort = m_pSerialPort;
			if ((m_nDtrChoice >= 0) && !IsDtrHandshake())
			{
				pSerialPort.Escape((m_nDtrChoice != 0) ? SETDTR : CLRDTR);
			}
			if ((m_nRtsChoice >= 0) && !IsRtsHandshake())
			{
				pSerialPort.Escape((m_nRtsChoice != 0) ? SETRTS : CLRRTS);
			}
		}
	}
	RefreshControlLines();
}

/**
 * @brief Toggles the DTR or RTS line of the serial port.
 * 
 * The line is driven to the opposite of the state on display. The choice is remembered, so that the
 * line is set again if the connection is lost and restored. The lines are read back right away, so
 * the ribbon shows what the driver has done. A failure is reported in the caption bar (error beep).
 * 
 * @param bDtr true for the DTR line, false for the RTS line.
 */
void CMainFrame::ToggleControlLine(bool bDtr)
{
	const bool bAssert = !(bDtr ? m_bDtrLine : m_bRtsLine);
	bool bDone = false;
	try
	{
		// Lock mutex to prevent conflicts with the connection thread, which releases the port when it is lost
		std::lock_guard<std::mutex> pLock(m_pMutualAccess);
		// The port is not usable while a lost connection is being restored
		if (IsSerialConnected() && m_pSerialPort.IsOpen())
		{
			DWORD nFunction = 0;
			if (bDtr)
			{
				nFunction = bAssert ? SETDTR : CLRDTR;
			}
			else
			{
				nFunction = bAssert ? SETRTS : CLRRTS;
			}
			// The driver refuses to change a line that the flow control drives, the throwing interface reports it
			m_pSerialPort.Escape(nFunction);
			bDone = true;
		}
	}
	catch (CSerialException& pException)
	{
		const int nErrorLength = 0x100;
		TCHAR lpszErrorMessage[nErrorLength] = { 0, };
		pException.GetErrorMessage2(lpszErrorMessage, nErrorLength);
		TRACE(_T("%s\n"), lpszErrorMessage);
		SetCaptionBarText(lpszErrorMessage);
	}

	if (bDone)
	{
		int& nChoice = bDtr ? m_nDtrChoice : m_nRtsChoice;
		nChoice = bAssert ? 1 : 0;
	}
	else
	{
		MessageBeep(MB_ICONERROR);
	}
	// Show what the driver has done, whether it has changed the line or not
	RefreshControlLines();
}

/**
 * @brief Background thread function for reading data from the serial port.
 * 
 * Runs while m_nThreadRunning is true, but sleeps instead of polling the port:
 * - The port reports the communication events that matter here: data has arrived, a line error
 *   or a break (SERIAL_EVENT_MASK)
 * - A WaitCommEvent request is issued before the thread looks at the port, so that data that
 *   arrives afterwards wakes the thread up instead of being missed
 * - Checks serial port status to see if data is available (cbInQue)
 * - Reads available data into a local buffer (up to 4KB)
 * - If there is nothing to read, sleeps until the request completes, the connection is closed
 *   (m_pSerialPortStop) or a second has passed. The port is then checked again, in case the
 *   driver does not complete the request when the USB adapter is unplugged
 * - Writes data to the ring buffer with mutex protection
 * - Handles CSerialException errors (e.g. the USB adapter has been unplugged): cancels the pending
 *   request, closes the port, sets m_bReconnecting and notifies the main frame (MSG_CONNECTION_LOST)
 * 
 * While m_bReconnecting is set, the thread tries to open the port again once a second and
 * notifies the main frame (MSG_CONNECTION_RESTORED) as soon as it succeeds.
 * The thread never touches the user interface, because the UI thread may be waiting for it.
 * 
 * Thread exit:
 * - The thread ends when OnCloseSerialPort() clears m_nThreadRunning and wakes it up
 * - The pending request is cancelled before the thread returns
 * - The port, the thread handle and the flags are released by OnCloseSerialPort()
 * 
 * @param pParam Pointer to the CMainFrame instance (cast from LPVOID).
 * @return Thread exit code (always 0).
 */
DWORD WINAPI SerialPortThreadFunc(LPVOID pParam)
{
	int nLength = 0;
	char pBuffer[0x1000] = { 0, }; // 4KB buffer for reading
	// Cast parameter to CMainFrame pointer
	CMainFrame* pMainFrame = static_cast<CMainFrame*>(pParam);
	// Get references to shared resources
	CRingBuffer& pRingBuffer = pMainFrame->m_pRingBuffer;
	// The non-throwing interface is used, because a request that is still pending is not an error
	CSerialPort2& pSerialPort = pMainFrame->m_pSerialPort;
	std::mutex& pMutualAccess = pMainFrame->m_pMutualAccess;
	const HWND hFrame = pMainFrame->GetSafeHwnd();
	// Set by OnCloseSerialPort() to wake the thread up
	const HANDLE hStop = pMainFrame->m_pSerialPortStop;

	// The request that waits for a communication event stays pending while the thread sleeps,
	// the system keeps using these variables until it has completed
	ATL::CEvent pWaitDone;
	ATL::CEvent pReadDone;
	OVERLAPPED pWaitRequest = { 0, };
	OVERLAPPED pReadRequest = { 0, };
	DWORD nEvents = 0;
	bool bWaiting = false;

	// Cancels the pending request and waits until the system is done with it
	const auto cancelWait = [&]()
	{
		if (bWaiting)
		{
			DWORD nTransferred = 0;
			pSerialPort.CancelIoEx(&pWaitRequest);
			pSerialPort.GetOverlappedResult(pWaitRequest, nTransferred, TRUE);
			bWaiting = false;
		}
	};

	// Main loop - continues until the connection is closed by the user
	while (pMainFrame->m_nThreadRunning)
	{
		if (pMainFrame->m_bReconnecting)
		{
			// The port is gone (e.g. USB adapter unplugged), open it again as soon as it is back
			if (WaitWhileRunning(pMainFrame, RECONNECT_INTERVAL))
			{
				CSerialPort2 pNewPort;
				if (OpenConfiguredSerialPort(pNewPort) == ERROR_SUCCESS)
				{
					std::lock_guard<std::mutex> pLock(pMutualAccess);
					pSerialPort.Attach(pNewPort.Detach());
					pMainFrame->m_bReconnecting = false;
					NotifyFrame(hFrame, MSG_CONNECTION_RESTORED);
				}
			}
			continue;
		}

		try
		{
			// Created here and not before the loop, so that a failure is handled like any other failure of the port
			if (pWaitRequest.hEvent == nullptr)
			{
				CreateSerialEvent(pWaitDone);
				CreateSerialEvent(pReadDone);
				pWaitRequest.hEvent = pWaitDone;
				pReadRequest.hEvent = pReadDone;
			}

			// Ask the port to report the next event before looking at it, so that data that arrives later is not missed
			if (!bWaiting)
			{
				nEvents = 0;
				// FALSE = the request is pending, unless it failed. Otherwise an event has already occurred
				if (!pSerialPort.WaitEvent(nEvents, pWaitRequest))
				{
					const DWORD nError = ::GetLastError();
					if (nError != ERROR_IO_PENDING)
					{
						CSerialPort::ThrowSerialException(nError);
					}
					bWaiting = true;
				}
			}

			// Query serial port status to check for incoming data
			COMSTAT status = { 0, };
			if (!pSerialPort.GetStatus(status))
			{
				CSerialPort::ThrowSerialException(::GetLastError());
			}
			// cbInQue = number of bytes in input buffer
			if (status.cbInQue > 0)
			{
				// Read the available data from serial port (up to the size of the buffer), it is there already so the read does not wait
				const DWORD nAvailable = (status.cbInQue < sizeof(pBuffer)) ? status.cbInQue : static_cast<DWORD>(sizeof(pBuffer));
				nLength = static_cast<int>(ReadSerialPort(pSerialPort, pBuffer, nAvailable, pReadRequest));
			}
			else if (bWaiting)
			{
				// Nothing to read, sleep until the port reports an event, the connection is closed or it is time to look at the port again
				const HANDLE hSleepEvents[] = { pWaitDone, hStop };
				const DWORD nWakeUp = ::WaitForMultipleObjects(static_cast<DWORD>(_countof(hSleepEvents)), hSleepEvents, FALSE, SERIAL_LIVENESS_INTERVAL);
				if (nWakeUp == WAIT_OBJECT_0)
				{
					// The request has completed, the next pass issues a new one
					DWORD nTransferred = 0;
					bWaiting = false;
					if (!pSerialPort.GetOverlappedResult(pWaitRequest, nTransferred, FALSE))
					{
						CSerialPort::ThrowSerialException(::GetLastError());
					}
				}
				else if (nWakeUp == (WAIT_OBJECT_0 + 1))
				{
					// The connection is being closed
					break;
				}
				else if (nWakeUp != WAIT_TIMEOUT)
				{
					CSerialPort::ThrowSerialException(::GetLastError());
				}
			}
		}
		catch (CSerialException& pException)
		{
			// The adapter has been unplugged or the port is no longer usable
			const int nErrorLength = 0x100;
			TCHAR lpszErrorMessage[nErrorLength] = { 0, };
			pException.GetErrorMessage2(lpszErrorMessage, nErrorLength);
			TRACE(_T("%s\n"), lpszErrorMessage);

			// The request must be finished before the port is released
			cancelWait();
			// Release the broken port, the loop above tries to open it again
			std::lock_guard<std::mutex> pLock(pMutualAccess);
			pSerialPort.Close();
			pMainFrame->m_bReconnecting = true;
			NotifyFrame(hFrame, MSG_CONNECTION_LOST);
			continue;
		}

		// If data was read, write it to the ring buffer
		if (nLength > 0)
		{
			// Lock mutex to prevent conflicts with UI thread
			pMutualAccess.lock();
			pRingBuffer.WriteBinary(pBuffer, nLength);
			pMutualAccess.unlock();
			// Reset length for next iteration
			nLength = 0;
		}
	}

	// The request must be finished before its variables go out of scope
	cancelWait();
	// The port is released by OnCloseSerialPort() after this thread has returned
	return 0;
}

/**
 * @brief Background thread function for reading data from the socket.
 * 
 * Runs continuously while m_nThreadRunning is true:
 * 
 * TCP Client Mode:
 * - Checks if socket is readable with 1 second timeout
 * - Receives data from the connected server
 * 
 * TCP Server Mode:
 * - Starts by waiting for the first client, the same way as it waits for a client that has been lost:
 *   the listening socket (created by OnOpenSerialPort) is polled every 100 ms, so the wait ends
 *   as soon as a client connects or the connection is closed
 * - Checks if incoming connection socket is readable
 * - Receives data from the connected client
 * 
 * UDP Mode:
 * - Checks if socket is readable
 * - Receives datagram and source address
 * 
 * All received data is written to the ring buffer with mutex protection.
 * 
 * A connection is lost when CWSocketException is thrown (reset, timeout, network down) or
 * when the TCP peer closes it. The thread then closes the socket, sets m_bReconnecting and
 * notifies the main frame (MSG_CONNECTION_LOST). Until the connection is back
 * (MSG_CONNECTION_RESTORED) it keeps retrying once a second:
 * - TCP Client: connects to the server again
 * - TCP Server: listens and accepts the client again (the first client is accepted the same way,
 *   OnOpenSerialPort() sets m_bReconnecting before it starts the thread)
 * - UDP: binds the socket again
 * The thread never touches the user interface, because the UI thread may be waiting for it.
 * 
 * Thread exit:
 * - The thread ends when OnCloseSerialPort() clears m_nThreadRunning
 * - The sockets, the thread handle and the flags are released by OnCloseSerialPort()
 * 
 * @param pParam Pointer to the CMainFrame instance (cast from LPVOID).
 * @return Thread exit code (always 0).
 */
DWORD WINAPI SocketThreadFunc(LPVOID pParam)
{
	int nLength = 0;
	char pBuffer[0x1000] = { 0, }; // 4KB buffer for reading
	// Cast parameter to CMainFrame pointer
	CMainFrame* pMainFrame = static_cast<CMainFrame*>(pParam);
	// Get references to shared resources
	CRingBuffer& pRingBuffer = pMainFrame->m_pRingBuffer;
	CWSocket& pSocket = pMainFrame->m_pSocket;
	CWSocket& pIncomming = pMainFrame->m_pIncomming;
	std::mutex& pMutualAccess = pMainFrame->m_pMutualAccess;
	const HWND hFrame = pMainFrame->GetSafeHwnd();
	// Cache connection type to avoid repeated global access
	const bool bIsTCP = (theApp.m_nConnection == 1);
	const bool bIsClient = (theApp.m_nSocketType == 1);
	// The socket that carries the data: the accepted client in TCP server mode (pSocket only listens), pSocket otherwise
	CWSocket& pLink = (bIsTCP && !bIsClient) ? pIncomming : pSocket;

	// Variables for UDP source address
	CString strServerIP = theApp.m_strServerIP;
	UINT nServerPort = theApp.m_nServerPort;

	// Takes over the socket of the restored connection and notifies the main frame
	const auto restoreConnection = [&](CWSocket& pNewSocket)
	{
		std::lock_guard<std::mutex> pLock(pMutualAccess);
		pLink.Attach(pNewSocket.Detach());
		pMainFrame->m_bReconnecting = false;
		NotifyFrame(hFrame, MSG_CONNECTION_RESTORED);
	};

	// Main loop - continues until the connection is closed by the user
	while (pMainFrame->m_nThreadRunning)
	{
		if (pMainFrame->m_bReconnecting)
		{
			// The connection is lost, keep trying to restore it
			try
			{
				if (bIsTCP && !bIsClient)
				{
					// TCP Server: the listening socket waits for the client to come back
					if (!pSocket.IsCreated())
					{
						if (WaitWhileRunning(pMainFrame, RECONNECT_INTERVAL))
						{
							CreateTcpListener(pSocket);
						}
					}
					else if (pSocket.IsReadible(RECONNECT_POLL_INTERVAL))
					{
						CWSocket pAccepted;
						pSocket.Accept(pAccepted);
						EnableKeepAlive(pAccepted);
						restoreConnection(pAccepted);
					}
				}
				else if (WaitWhileRunning(pMainFrame, RECONNECT_INTERVAL))
				{
					CWSocket pNewSocket;
					if (bIsTCP)
					{
						// TCP Client: connect to the server again
						pNewSocket.CreateAndConnect(theApp.m_strServerIP, theApp.m_nServerPort, RECONNECT_CONNECT_TIMEOUT, true);
						EnableKeepAlive(pNewSocket);
					}
					else
					{
						// UDP: bind the socket again
						CreateUdpSocket(pNewSocket);
					}
					restoreConnection(pNewSocket);
				}
			}
			catch (CWSocketException* pException)
			{
				// The peer or the network is still unreachable, the next attempt follows
				const int nErrorLength = 0x100;
				TCHAR lpszErrorMessage[nErrorLength] = { 0, };
				pException->GetErrorMessage(lpszErrorMessage, nErrorLength);
				TRACE(_T("%s\n"), lpszErrorMessage);
				pException->Delete();
				if (bIsTCP && !bIsClient)
				{
					// Start over with a new listening socket
					pSocket.Close();
				}
			}
			continue;
		}

		// Read incoming data, a failure means that the connection is lost
		bool bLost = false;
		try
		{
			if (bIsTCP)
			{
				// TCP: Read from server connection (client) or from accepted client connection (server)
				// IsReadible checks if data is available (1 second timeout)
				if (pLink.IsReadible(1000))
				{
					memset(pBuffer, 0, sizeof(pBuffer));
					nLength = pLink.Receive(pBuffer, sizeof(pBuffer), 0);
					// Nothing to read from a readable TCP socket: the peer has closed the connection
					bLost = (nLength == 0);
				}
			}
			else
			{
				// UDP: Read datagram (also returns sender's address)
				if (pSocket.IsReadible(1000))
				{
					memset(pBuffer, 0, sizeof(pBuffer));
					nLength = pSocket.ReceiveFrom(pBuffer, sizeof(pBuffer), strServerIP, nServerPort, 0);
				}
			}
		}
		catch (CWSocketException* pException)
		{
			// The connection has been reset or has timed out, or the network is down
			const int nErrorLength = 0x100;
			TCHAR lpszErrorMessage[nErrorLength] = { 0, };
			pException->GetErrorMessage(lpszErrorMessage, nErrorLength);
			TRACE(_T("%s\n"), lpszErrorMessage);
			pException->Delete();
			bLost = true;
		}

		if (bLost)
		{
			// Release the broken connection, the loop above tries to restore it
			std::lock_guard<std::mutex> pLock(pMutualAccess);
			pLink.Close();
			pMainFrame->m_bReconnecting = true;
			NotifyFrame(hFrame, MSG_CONNECTION_LOST);
			continue;
		}

		// If data was received, write it to the ring buffer
		if (nLength > 0)
		{
			// Lock mutex to prevent conflicts with UI thread
			pMutualAccess.lock();
			pRingBuffer.WriteBinary(pBuffer, nLength);
			pMutualAccess.unlock();
			// Reset length for next iteration
			nLength = 0;
		}
	}

	// The sockets are released by OnCloseSerialPort() after this thread has returned
	return 0;
}

/**
 * @brief Opens the developer's Twitter/X profile in the default browser.
 * 
 * Launches the default web browser to display the developer's social media profile.
 */
void CMainFrame::OnTwitter()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://x.com/stefanmihaimoga"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Opens the developer's LinkedIn profile in the default browser.
 * 
 * Launches the default web browser to display the developer's professional profile.
 */
void CMainFrame::OnLinkedin()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://www.linkedin.com/in/stefanmihaimoga/"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Opens the developer's Facebook profile in the default browser.
 * 
 * Launches the default web browser to display the developer's social media profile.
 */
void CMainFrame::OnFacebook()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://www.facebook.com/stefanmihaimoga"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Opens the developer's Instagram profile in the default browser.
 * 
 * Launches the default web browser to display the developer's social media profile.
 */
void CMainFrame::OnInstagram()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://www.instagram.com/stefanmihaimoga/"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Opens the GitHub Issues page in the default browser.
 * 
 * Launches the default web browser to display the project's issue tracker
 * where users can report bugs or request features.
 */
void CMainFrame::OnIssues()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://github.com/mihaimoga/IntelliPort/issues"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Opens the GitHub Discussions page in the default browser.
 * 
 * Launches the default web browser to display the project's discussion forum
 * where users can ask questions and share ideas.
 */
void CMainFrame::OnDiscussions()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://github.com/mihaimoga/IntelliPort/discussions"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Opens the GitHub Wiki page in the default browser.
 * 
 * Launches the default web browser to display the project's wiki documentation.
 */
void CMainFrame::OnWiki()
{
	::ShellExecute(GetSafeHwnd(), _T("open"), _T("https://github.com/mihaimoga/IntelliPort/wiki"), nullptr, nullptr, SW_SHOW);
}

/**
 * @brief Displays the user manual in a web browser dialog.
 * 
 * Shows a modal dialog with an embedded web browser control
 * displaying the application's user manual/help documentation.
 */
void CMainFrame::OnUserManual()
{
	CWebBrowserDlg dlgWebBrowser(this);
	dlgWebBrowser.DoModal();
}

/**
 * @brief Displays the Check for Updates dialog.
 * 
 * Shows a modal dialog that checks for application updates
 * and allows the user to download newer versions if available.
 */
void CMainFrame::OnCheckForUpdates()
{
	CCheckForUpdatesDlg dlgCheckForUpdates(this);
	dlgCheckForUpdates.DoModal();
}
