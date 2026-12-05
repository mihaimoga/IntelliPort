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

static constexpr UINT MSG_NAVIGATE = WM_APP + 123;
static constexpr UINT MSG_RUN_ASYNC_CALLBACK = WM_APP + 124;
// Posted by the connection threads to the main frame when the link to the device is lost / back again.
// A TCP server also posts MSG_CONNECTION_RESTORED when the first client connects.
static constexpr UINT MSG_CONNECTION_LOST = WM_APP + 125;
static constexpr UINT MSG_CONNECTION_RESTORED = WM_APP + 126;
// Posted to the main frame when the ribbon has to be built again for the DPI of the monitor that displays the window,
// at a time when the ribbon can be safely replaced (no modal dialog and no print preview)
static constexpr UINT MSG_UPDATE_RIBBON_DPI = WM_APP + 127;