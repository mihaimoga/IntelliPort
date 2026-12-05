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

// DpiHelper.cpp : implementation file
//

#include "stdafx.h"
#include "DpiHelper.h"

namespace
{
	typedef UINT(WINAPI* LPGETDPIFORSYSTEM)(void);
	typedef UINT(WINAPI* LPGETDPIFORWINDOW)(HWND);

	// Gives access to the protected, DPI dependent members of the MFC global data.
	// The structure is only used to name those members, it is never instantiated.
	struct CGlobalDataAccess : public AFX_GLOBAL_DATA
	{
		static void SetRibbonImageScale(AFX_GLOBAL_DATA* pGlobalData, double dblScale)
		{
			pGlobalData->*(&CGlobalDataAccess::m_dblRibbonImageScale) = dblScale;
		}

		static void RefreshTextMetrics(AFX_GLOBAL_DATA* pGlobalData)
		{
			(pGlobalData->*(&CGlobalDataAccess::UpdateTextMetrics))();
		}
	};

	// Recreates a font with its size converted from one DPI to another
	void ScaleFont(CFont& font, UINT nFromDpi, UINT nToDpi)
	{
		LOGFONT lf = {};
		if (font.GetSafeHandle() == nullptr || font.GetLogFont(&lf) == 0)
		{
			return;
		}

		lf.lfHeight = MulDiv(lf.lfHeight, static_cast<int>(nToDpi), static_cast<int>(nFromDpi));
		lf.lfWidth = MulDiv(lf.lfWidth, static_cast<int>(nToDpi), static_cast<int>(nFromDpi));

		CFont fontScaled;
		if (fontScaled.CreateFontIndirect(&lf))
		{
			font.DeleteObject();
			font.Attach(fontScaled.Detach());
		}
	}
}

/**
 * @brief Gets the system DPI, which is the DPI of the primary monitor when the user signed in.
 *
 * The non-client metrics, the system fonts and the dialog units reported by Windows to a
 * Per-Monitor aware process always refer to this DPI.
 *
 * @return The system DPI, or 96 if it can not be determined.
 */
UINT CDpiHelper::GetSystemDpi()
{
	static const LPGETDPIFORSYSTEM pfnGetDpiForSystem = reinterpret_cast<LPGETDPIFORSYSTEM>(
		::GetProcAddress(::GetModuleHandle(_T("user32.dll")), "GetDpiForSystem"));

	if (pfnGetDpiForSystem != nullptr)
	{
		const UINT nDpi = pfnGetDpiForSystem();
		if (nDpi != 0)
		{
			return nDpi;
		}
	}

	// Windows 8.1 and earlier have a single DPI for all the monitors
	CWindowDC dc(nullptr);
	const int nDpi = dc.GetDeviceCaps(LOGPIXELSY);
	return (nDpi > 0) ? static_cast<UINT>(nDpi) : DEFAULT_DPI;
}

/**
 * @brief Gets the DPI of the monitor that currently displays a window.
 *
 * @param hWnd Handle of the window.
 * @return The DPI of the window, or the system DPI if the window is not valid or
 *         the operating system does not support Per-Monitor DPI awareness.
 */
UINT CDpiHelper::GetWindowDpi(HWND hWnd)
{
	static const LPGETDPIFORWINDOW pfnGetDpiForWindow = reinterpret_cast<LPGETDPIFORWINDOW>(
		::GetProcAddress(::GetModuleHandle(_T("user32.dll")), "GetDpiForWindow"));

	if (pfnGetDpiForWindow != nullptr && hWnd != nullptr)
	{
		const UINT nDpi = pfnGetDpiForWindow(hWnd);
		if (nDpi != 0)
		{
			return nDpi;
		}
	}

	return GetSystemDpi();
}

/**
 * @brief Gets the factor by which the images designed for a 100% scaled display are resized.
 *
 * @param nDpi DPI of the monitor.
 * @return The factor, which is 1.0 at 96 DPI. Like MFC does, it ignores factors between 1.0 and 1.1.
 */
double CDpiHelper::GetImageScale(UINT nDpi)
{
	if (nDpi == 0)
	{
		return 1.0;
	}

	const double dblScale = static_cast<double>(nDpi) / DEFAULT_DPI;
	return (dblScale > 1.0 && dblScale < 1.1) ? 1.0 : dblScale;
}

/**
 * @brief Creates the Consolas terminal font for a given DPI.
 *
 * @param fontTerminal Font object that receives the new font. It must not hold a font yet.
 * @param nDpi DPI used to convert the point size into pixels.
 * @param nQuality Quality of the font, for example DEFAULT_QUALITY or ANTIALIASED_QUALITY.
 * @return TRUE if the font has been created.
 */
BOOL CDpiHelper::CreateTerminalFont(CFont& fontTerminal, UINT nDpi, BYTE nQuality)
{
	return fontTerminal.CreateFont(
		-MulDiv(TERMINAL_FONT_POINTS, static_cast<int>(nDpi), 72), // nHeight - point size converted to pixels
		0,                         // nWidth - default width
		0,                         // nEscapement - no rotation
		0,                         // nOrientation - no text angle
		FW_NORMAL,                 // nWeight - normal weight
		FALSE,                     // bItalic - not italic
		FALSE,                     // bUnderline - not underlined
		0,                         // cStrikeOut - no strikethrough
		ANSI_CHARSET,              // nCharSet - ANSI character set
		OUT_DEFAULT_PRECIS,        // nOutPrecision - default precision
		CLIP_DEFAULT_PRECIS,       // nClipPrecision - default clipping
		nQuality,                  // nQuality - rendering quality
		DEFAULT_PITCH | FF_MODERN, // nPitchAndFamily - monospace modern font
		_T("Consolas"));           // lpszFacename - Consolas font
}

/**
 * @brief Replaces the terminal font with one sized for another DPI.
 *
 * The new font is created and applied to the window before the old one is deleted,
 * so the window never refers to a destroyed font.
 *
 * @param fontTerminal Font object that owns the terminal font. It keeps its old font if the new one can not be created.
 * @param pWnd Window that uses the font, or NULL if there is none yet.
 * @param nDpi DPI used to convert the point size into pixels.
 * @param nQuality Quality of the font, for example DEFAULT_QUALITY or ANTIALIASED_QUALITY.
 * @return TRUE if the font has been replaced.
 */
BOOL CDpiHelper::ReplaceTerminalFont(CFont& fontTerminal, CWnd* pWnd, UINT nDpi, BYTE nQuality)
{
	CFont fontNew;
	if (!CreateTerminalFont(fontNew, nDpi, nQuality))
	{
		return FALSE;
	}

	if (pWnd != nullptr && pWnd->GetSafeHwnd() != nullptr)
	{
		pWnd->SetFont(&fontNew);
	}

	fontTerminal.DeleteObject();
	fontTerminal.Attach(fontNew.Detach());
	return TRUE;
}

/**
 * @brief Adapts the DPI dependent data of the MFC library to a DPI.
 *
 * MFC computes its fonts, text metrics and ribbon image scale from the system DPI only.
 * This function rebuilds them for the DPI of the monitor that displays the main window.
 * Call it again after MFC resets its data, for example after a WM_SETTINGCHANGE message.
 *
 * @param nDpi DPI of the monitor that displays the main window.
 */
void CDpiHelper::UpdateMfcGlobals(UINT nDpi)
{
	AFX_GLOBAL_DATA* pGlobalData = GetGlobalData();
	ASSERT(pGlobalData != nullptr);
	if (pGlobalData == nullptr || nDpi == 0)
	{
		return;
	}

	// Start from the fonts that MFC builds for the system DPI, so repeated calls never accumulate rounding errors
	pGlobalData->UpdateFonts();

	// The ribbon images are resized by this factor when the ribbon is loaded
	CGlobalDataAccess::SetRibbonImageScale(pGlobalData, GetImageScale(nDpi));

	const UINT nSystemDpi = GetSystemDpi();
	if (nDpi == nSystemDpi)
	{
		return;
	}

	ScaleFont(pGlobalData->fontRegular, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontTooltip, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontBold, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontDefaultGUIBold, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontUnderline, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontDefaultGUIUnderline, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontVert, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontVertCaption, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontSmall, nSystemDpi, nDpi);
	ScaleFont(pGlobalData->fontMarlett, nSystemDpi, nDpi);

	CGlobalDataAccess::RefreshTextMetrics(pGlobalData);
}

/**
 * @brief Builds the ribbon again from its resource, so its images are resized for the current ribbon image scale.
 *
 * The state that the user can change is kept: the quick access toolbar and its location, the selected tab and
 * the minimized state. The groups that the user has added with the Customize dialog are lost.
 *
 * @param nResID Identifier of the ribbon resource.
 * @return TRUE if the ribbon has been loaded. The ribbon is left untouched while a print preview is shown.
 */
BOOL CDpiRibbonBar::Reload(UINT nResID)
{
	if (GetSafeHwnd() == nullptr || m_bPrintPreviewMode)
	{
		return FALSE;
	}

	CList<UINT, UINT> lstQuickAccess;
	GetQuickAccessCommands(lstQuickAccess);
	const BOOL bQuickAccessOnTop = m_bQuickAccessToolbarOnTop;
	const DWORD dwHideFlags = m_dwHideFlags;
	CString strActiveCategory;
	if (m_pActiveCategory != nullptr)
	{
		strActiveCategory = m_pActiveCategory->GetName();
	}

	// The buttons of the quick access toolbar point to elements of the categories that are about to be deleted
	SetQuickAccessCommands(CList<UINT, UINT>(), FALSE);

	m_dwHideFlags &= ~AFX_RIBBONBAR_HIDE_ELEMENTS;
	RemoveAllCategories();
	m_pActiveCategorySaved = nullptr;
	if (!m_bSingleLevelAccessibilityMode)
	{
		m_Tabs.UpdateTabs(m_arCategories);
	}
	RemoveAllFromTabs();

	const BOOL bLoaded = LoadFromResource(nResID);
	if (bLoaded)
	{
		SetQuickAccessCommands(lstQuickAccess, FALSE);
		SetQuickAccessToolbarOnTop(bQuickAccessOnTop);

		for (int i = 0; i < GetCategoryCount(); ++i)
		{
			CMFCRibbonCategory* pCategory = GetCategory(i);
			if (pCategory != nullptr && pCategory != m_pActiveCategory && pCategory->IsVisible() &&
				!strActiveCategory.IsEmpty() && strActiveCategory == pCategory->GetName())
			{
				SetActiveCategory(pCategory);
				break;
			}
		}

		if ((dwHideFlags & AFX_RIBBONBAR_HIDE_ELEMENTS) != 0 && m_pActiveCategory != nullptr)
		{
			ToggleMimimizeState();
			// Minimizing replaces the flags, but the ribbon sets this one when it is too narrow to show its elements
			m_dwHideFlags |= dwHideFlags & AFX_RIBBONBAR_HIDE_ALL;
		}
	}
	else
	{
		m_dwHideFlags = dwHideFlags;
	}

	m_bRecalcCategoryHeight = TRUE;
	m_bRecalcCategoryWidth = TRUE;
	m_bForceRedraw = TRUE;
	RecalcLayout();

	// The height of the ribbon can change, so the frame arranges its bars again
	CFrameWnd* pParentFrame = GetParentFrame();
	if (pParentFrame != nullptr && pParentFrame->GetSafeHwnd() != nullptr)
	{
		pParentFrame->RecalcLayout();
		pParentFrame->RedrawWindow(nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
	}

	return bLoaded;
}

/**
 * @brief Sets the bitmap of the caption bar, resized for a DPI.
 *
 * @param nResID Identifier of the bitmap resource, designed for a 100% scaled display.
 * @param clrTransparent Color of the bitmap that is drawn as transparent.
 * @param align Alignment of the bitmap in the caption bar.
 * @param nDpi DPI of the monitor that displays the caption bar.
 */
void CDpiCaptionBar::SetBitmapForDpi(UINT nResID, COLORREF clrTransparent, BarElementAlignment align, UINT nDpi)
{
	SetBitmap(nResID, clrTransparent, FALSE, align);

	const double dblScale = CDpiHelper::GetImageScale(nDpi);
	if (dblScale != 1.0 && m_Bitmap.SmoothResize(dblScale))
	{
		AdjustLayout();
	}
}
