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

#pragma once

/**
 * @class CDpiHelper
 * @brief Helpers for Per-Monitor V2 DPI awareness.
 *
 * The Windows 10 DPI functions are resolved at run time, so the application keeps
 * working (at the system DPI) on Windows versions that do not export them.
 */
class CDpiHelper
{
public:
	// DPI of a 100% scaled display
	static constexpr UINT DEFAULT_DPI = 96;

	// Point size of the terminal font used by the data window and the send dialog
	static constexpr int TERMINAL_FONT_POINTS = 10;

	static UINT GetSystemDpi();
	static UINT GetWindowDpi(HWND hWnd);
	static double GetImageScale(UINT nDpi);

	static BOOL CreateTerminalFont(CFont& fontTerminal, UINT nDpi, BYTE nQuality);
	static BOOL ReplaceTerminalFont(CFont& fontTerminal, CWnd* pWnd, UINT nDpi, BYTE nQuality);

	static void UpdateMfcGlobals(UINT nDpi);
};

/**
 * @class CDpiRibbonBar
 * @brief Ribbon bar that can be built again for another DPI.
 *
 * MFC resizes the images of the ribbon when it loads them. Loading the ribbon again, after
 * CDpiHelper::UpdateMfcGlobals has been called, resizes them for the DPI of the monitor
 * that displays the main window.
 */
class CDpiRibbonBar : public CMFCRibbonBar
{
public:
	BOOL Reload(UINT nResID);
};

/**
 * @class CDpiCaptionBar
 * @brief Caption bar whose image can be resized for a DPI.
 */
class CDpiCaptionBar : public CMFCCaptionBar
{
public:
	void SetBitmapForDpi(UINT nResID, COLORREF clrTransparent, BarElementAlignment align, UINT nDpi);
};
