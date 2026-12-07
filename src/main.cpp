#include <windows.h>
#include <commdlg.h>
#include <objidl.h>
#include <shellapi.h>
#include <gdiplus.h>

#include "patcher.h"
#include "resource.h"

#include <algorithm>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

using Gdiplus::GdiplusShutdown;
using Gdiplus::GdiplusStartup;
using Gdiplus::GdiplusStartupInput;
using Gdiplus::Graphics;
using Gdiplus::Image;
using Gdiplus::InterpolationModeHighQualityBicubic;
using Gdiplus::Ok;
using Gdiplus::PixelOffsetModeHighQuality;
using Gdiplus::RectF;
using Gdiplus::SmoothingModeHighQuality;

using std::exception;
using std::filesystem::exists;
using std::filesystem::is_directory;
using std::filesystem::path;
using std::make_unique;
using std::memcpy;
using std::min;
using std::size;
using std::string_view;
using std::to_wstring;
using std::unique_ptr;
using std::wstring;

using world::ModeStatus;
using world::WorldFlagsInfo;

namespace
{
	constexpr wchar_t kWindowClassName[] = L"BatmanAcArPatcherWindow";
	constexpr wchar_t kWindowTitle[] = L"Batman: Arkham City — AR Training Patcher";

	constexpr int kBaseWindowWidth = 640;
	constexpr int kBaseWindowHeight = 500;

	constexpr COLORREF kBgColor = RGB(240, 240, 240);
	constexpr COLORREF kPanelColor = RGB(255, 255, 255);
	constexpr COLORREF kTextColor = RGB(16, 16, 16);
	constexpr COLORREF kMutedColor = RGB(104, 104, 104);
	constexpr COLORREF kAccentRed = RGB(168, 0, 0);

	constexpr COLORREF kBtnBgColor = RGB(24, 24, 24);
	constexpr COLORREF kBtnPressedBg = RGB(52, 52, 52);
	constexpr COLORREF kBtnBorderColor = RGB(64, 64, 64);
	constexpr COLORREF kBtnTextColor = RGB(255, 255, 255);
	constexpr COLORREF kBtnDisabledBg = RGB(104, 104, 104);
	constexpr COLORREF kBtnDisabledBorder = RGB(136, 136, 136);
	constexpr COLORREF kBtnDisabledText = RGB(204, 204, 204);

	constexpr int kShadowLayers = 6;
	constexpr COLORREF kShadowLayerColors[kShadowLayers] =
	{
		RGB(230, 230, 230),
		RGB(214, 214, 214),
		RGB(194, 194, 194),
		RGB(170, 170, 170),
		RGB(142, 142, 142),
		RGB(112, 112, 112)
	};

	constexpr wchar_t kInitialLogText[] =
		L"Provide your save file (.sgd).\r\n"
		L"Usually located in:\r\n"
		L"  C:\\Program Files (x86)\\Steam\\userdata\\<SteamID>\\200260\\remote\\\r\n"
		L"Alternatively, it might be in:\r\n"
		L"  Documents\\WB Games\\Batman Arkham City GOTY\\SaveData\\<ProfileID>\\";

	enum ControlId : int
	{
		kIdPathEdit = 102,
		kIdBrowseBtn = 103,
		kIdDragHintLabel = 104,
		kIdReportEdit = 105,
		kIdPatchBtn = 106
	};

	struct UiHandles
	{
		HWND pathEdit = nullptr;
		HWND browseBtn = nullptr;
		HWND dragHintLabel = nullptr;
		HWND reportEdit = nullptr;
		HWND patchBtn = nullptr;

		HFONT uiFont = nullptr;
		HFONT hintFont = nullptr;
		HFONT monoFont = nullptr;

		HBRUSH bgBrush = nullptr;
		HBRUSH panelBrush = nullptr;
		HBRUSH shadowBrushes[kShadowLayers]{};

		unique_ptr<Image> logoImage;

		UINT dpi = 96;
		path currentFile;
	};

	UiHandles g_ui;

	int Scale(int value, UINT dpi)
	{
		return MulDiv(value, static_cast<int>(dpi), 96);
	}

	HMENU AsMenuId(int id)
	{
		return reinterpret_cast<HMENU>(static_cast<INT_PTR>(id));
	}

	HWND CreateChild(
		HWND parent,
		HINSTANCE inst,
		const wchar_t* className,
		const wchar_t* text,
		DWORD style,
		int id = 0)
	{
		return CreateWindowExW(
			0,
			className,
			text,
			WS_CHILD | WS_VISIBLE | style,
			0, 0, 0, 0,
			parent,
			id ? AsMenuId(id) : nullptr,
			inst,
			nullptr
		);
	}

	void SetCtrlFont(HWND ctrl, HFONT font)
	{
		SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
	}

	unique_ptr<Image> LoadPngFromResource(HINSTANCE inst, UINT resourceId)
	{
		const HRSRC resInfo = FindResourceW(inst, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
		if (!resInfo)
		{
			return nullptr;
		}

		const DWORD resSize = SizeofResource(inst, resInfo);
		const HGLOBAL resHandle = LoadResource(inst, resInfo);
		if (!resHandle || resSize == 0)
		{
			return nullptr;
		}

		const void* resData = LockResource(resHandle);
		if (!resData)
		{
			return nullptr;
		}

		HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, resSize);
		if (!mem)
		{
			return nullptr;
		}

		void* dst = GlobalLock(mem);
		if (!dst)
		{
			GlobalFree(mem);
			return nullptr;
		}
		memcpy(dst, resData, resSize);
		GlobalUnlock(mem);

		IStream* stream = nullptr;
		if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &stream)))
		{
			GlobalFree(mem);
			return nullptr;
		}

		auto image = make_unique<Image>(stream);
		stream->Release();

		if (image->GetLastStatus() != Ok)
		{
			return nullptr;
		}

		return image;
	}

	wstring Utf8ToWide(string_view utf8)
	{
		if (utf8.empty())
		{
			return {};
		}

		const int len = MultiByteToWideChar(
			CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0
		);
		if (len <= 0)
		{
			return {};
		}

		wstring wide(static_cast<size_t>(len), L'\0');
		MultiByteToWideChar(
			CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), len
		);
		return wide;
	}

	wstring DescribeModeStatus(const WorldFlagsInfo& info)
	{
		switch (info.status)
		{
		case ModeStatus::NotStarted:
			return L"Not started";

		case ModeStatus::NotReachedYet:
			return L"OK (not reached yet)";

		case ModeStatus::Healthy:
			return L"OK";

		case ModeStatus::Bugged:
			return L"Bugged";
		}

		return L"Unknown";
	}

	wstring FormatReport(const patcher::SaveReport& report)
	{
		return
			L"Normal game: " + DescribeModeStatus(report.normal) + L"\r\n" +
			L"New game+: " + DescribeModeStatus(report.ngPlus);
	}

	void ApplyDpiLayout(UINT dpi)
	{
		g_ui.dpi = dpi;

		if (g_ui.uiFont) DeleteObject(g_ui.uiFont);
		if (g_ui.hintFont) DeleteObject(g_ui.hintFont);
		if (g_ui.monoFont) DeleteObject(g_ui.monoFont);

		g_ui.uiFont = CreateFontW(
			Scale(-15, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
			DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
			CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
		);
		g_ui.hintFont = CreateFontW(
			Scale(-13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
			DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
			CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
		);
		g_ui.monoFont = CreateFontW(
			Scale(-14, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
			DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
			CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas"
		);

		auto place = [dpi](HWND ctrl, int x, int y, int w, int h, HFONT font)
		{
			MoveWindow(ctrl, Scale(x, dpi), Scale(y, dpi), Scale(w, dpi), Scale(h, dpi), TRUE);
			SetCtrlFont(ctrl, font);
		};

		place(g_ui.pathEdit, 20, 172, 472, 28, g_ui.uiFont);
		place(g_ui.browseBtn, 502, 171, 102, 30, g_ui.uiFont);
		place(g_ui.dragHintLabel, 20, 208, 472, 18, g_ui.hintFont);
		place(g_ui.reportEdit, 20, 232, 584, 160, g_ui.monoFont);
		place(g_ui.patchBtn, 232, 404, 160, 34, g_ui.uiFont);

		const LPARAM editMargins = MAKELPARAM(Scale(6, dpi), Scale(6, dpi));
		SendMessageW(g_ui.pathEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, editMargins);
		SendMessageW(g_ui.reportEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, editMargins);
	}

	void DrawLogo(HWND hwnd, HDC hdc)
	{
		if (!g_ui.logoImage)
		{
			return;
		}

		const UINT imgW = g_ui.logoImage->GetWidth();
		const UINT imgH = g_ui.logoImage->GetHeight();
		if (imgW == 0 || imgH == 0)
		{
			return;
		}

		RECT client{};
		GetClientRect(hwnd, &client);

		const float maxW = static_cast<float>(Scale(300, g_ui.dpi));
		const float maxH = static_cast<float>(Scale(150, g_ui.dpi));
		const float scale = min(maxW / static_cast<float>(imgW), maxH / static_cast<float>(imgH));

		const float drawW = static_cast<float>(imgW) * scale;
		const float drawH = static_cast<float>(imgH) * scale;
		const float drawX = (static_cast<float>(client.right - client.left) - drawW) * 0.5f;
		const float drawY = static_cast<float>(Scale(10, g_ui.dpi)) + (maxH - drawH) * 0.5f;

		Graphics graphics(hdc);
		graphics.SetSmoothingMode(SmoothingModeHighQuality);
		graphics.SetInterpolationMode(InterpolationModeHighQualityBicubic);
		graphics.SetPixelOffsetMode(PixelOffsetModeHighQuality);
		graphics.DrawImage(g_ui.logoImage.get(), RectF(drawX, drawY, drawW, drawH));
	}

	void DrawSoftShadow(
		HWND parent,
		HDC hdc,
		HWND ctrl,
		int shiftX,
		int shiftY,
		int baseRadius)
	{
		if (!ctrl)
		{
			return;
		}

		RECT base{};
		GetWindowRect(ctrl, &base);
		MapWindowPoints(HWND_DESKTOP, parent, reinterpret_cast<POINT*>(&base), 2);
		OffsetRect(&base, shiftX, shiftY);

		HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));

		for (int i = 0; i < kShadowLayers; ++i)
		{
			const int spread = Scale(kShadowLayers - 1 - i, g_ui.dpi);
			RECT r = base;
			InflateRect(&r, spread, spread);

			const int radius = baseRadius + spread * 2;
			HGDIOBJ oldBrush = SelectObject(hdc, g_ui.shadowBrushes[i]);
			RoundRect(hdc, r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
			SelectObject(hdc, oldBrush);
		}

		SelectObject(hdc, oldPen);
	}

	void PaintShadows(HWND hwnd, HDC hdc)
	{
		const int shiftX = Scale(-3, g_ui.dpi);
		const int shiftY = Scale(3, g_ui.dpi);
		const int btnRadius = Scale(6, g_ui.dpi);

		DrawSoftShadow(hwnd, hdc, g_ui.pathEdit, shiftX, shiftY, 0);
		DrawSoftShadow(hwnd, hdc, g_ui.browseBtn, shiftX, shiftY, btnRadius);
		DrawSoftShadow(hwnd, hdc, g_ui.reportEdit, shiftX, shiftY, 0);
		DrawSoftShadow(hwnd, hdc, g_ui.patchBtn, shiftX, shiftY, btnRadius);
	}

	void DrawDarkButton(const DRAWITEMSTRUCT* dis)
	{
		const HDC hdc = dis->hDC;
		const RECT rc = dis->rcItem;

		const bool isDisabled = (dis->itemState & ODS_DISABLED) != 0;
		const bool isPressed = (dis->itemState & ODS_SELECTED) != 0;
		const bool isFocused = (dis->itemState & ODS_FOCUS) != 0;
		const bool isPatchBtn = (dis->CtlID == kIdPatchBtn);

		FillRect(hdc, &rc, g_ui.bgBrush);

		COLORREF fillColor = kBtnBgColor;
		COLORREF borderColor = kBtnBorderColor;
		COLORREF textColor = kBtnTextColor;

		if (isDisabled)
		{
			fillColor = kBtnDisabledBg;
			borderColor = kBtnDisabledBorder;
			textColor = kBtnDisabledText;
		}
		else if (isPressed)
		{
			fillColor = kBtnPressedBg;
			borderColor = isPatchBtn ? kAccentRed : RGB(110, 110, 110);
		}
		else if (isPatchBtn || isFocused)
		{
			borderColor = kAccentRed;
		}

		HBRUSH fillBrush = CreateSolidBrush(fillColor);
		HPEN borderPen = CreatePen(PS_SOLID, Scale(1, g_ui.dpi), borderColor);

		HGDIOBJ oldBrush = SelectObject(hdc, fillBrush);
		HGDIOBJ oldPen = SelectObject(hdc, borderPen);

		const int radius = Scale(6, g_ui.dpi);
		RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);

		SelectObject(hdc, oldPen);
		SelectObject(hdc, oldBrush);
		DeleteObject(borderPen);
		DeleteObject(fillBrush);

		wchar_t label[64]{};
		GetWindowTextW(dis->hwndItem, label, static_cast<int>(size(label)));

		RECT textRc = rc;
		if (isPressed && !isDisabled)
		{
			OffsetRect(&textRc, Scale(1, g_ui.dpi), Scale(1, g_ui.dpi));
		}

		SetBkMode(hdc, TRANSPARENT);
		SetTextColor(hdc, textColor);
		HGDIOBJ oldFont = SelectObject(hdc, g_ui.uiFont);
		DrawTextW(hdc, label, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		SelectObject(hdc, oldFont);
	}

	void InspectSelectedFile(HWND hwnd, const path& savePath)
	{
		g_ui.currentFile = savePath;
		SetWindowTextW(g_ui.pathEdit, savePath.c_str());

		try
		{
			const patcher::SaveReport report = patcher::InspectSaveFile(savePath);
			SetWindowTextW(g_ui.reportEdit, FormatReport(report).c_str());
			EnableWindow(g_ui.patchBtn, report.needsPatch ? TRUE : FALSE);
		}
		catch (const exception& ex)
		{
			EnableWindow(g_ui.patchBtn, FALSE);
			const wstring msg = L"Failed to read save file:\r\n" + Utf8ToWide(ex.what());
			SetWindowTextW(g_ui.reportEdit, msg.c_str());
			MessageBoxW(hwnd, msg.c_str(), L"Error", MB_OK | MB_ICONERROR);
		}
	}

	void OnBrowse(HWND hwnd)
	{
		wchar_t fileBuf[1024]{};

		OPENFILENAMEW ofn{};
		ofn.lStructSize = sizeof(ofn);
		ofn.hwndOwner = hwnd;
		ofn.lpstrFilter = L"Arkham City Save (*.sgd)\0*.sgd\0All Files (*.*)\0*.*\0";
		ofn.lpstrFile = fileBuf;
		ofn.nMaxFile = static_cast<DWORD>(size(fileBuf));
		ofn.lpstrTitle = L"Select Save File (Save0.sgd)";
		ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

		constexpr wchar_t kSteamUserData[] = L"C:\\Program Files (x86)\\Steam\\userdata";
		if (exists(kSteamUserData))
		{
			ofn.lpstrInitialDir = kSteamUserData;
		}

		if (GetOpenFileNameW(&ofn))
		{
			InspectSelectedFile(hwnd, path(fileBuf));
		}
	}

	void OnPatch(HWND hwnd)
	{
		if (g_ui.currentFile.empty())
		{
			return;
		}

		try
		{
			const patcher::SaveReport report = patcher::PatchSaveFile(g_ui.currentFile);
			SetWindowTextW(g_ui.reportEdit, FormatReport(report).c_str());
			EnableWindow(g_ui.patchBtn, FALSE);

			if (report.patchedNormal || report.patchedNgPlus)
			{
				MessageBoxW(
					hwnd,
					L"Save file patched successfully!\nA backup (.bak) was created next to the file.",
					kWindowTitle,
					MB_OK | MB_ICONINFORMATION
				);
			}
			else
			{
				MessageBoxW(
					hwnd,
					L"No AR training issue was found.\nYour save file was not modified.",
					kWindowTitle,
					MB_OK | MB_ICONINFORMATION
				);
			}
		}
		catch (const exception& ex)
		{
			const wstring msg = L"Failed to patch save file:\r\n" + Utf8ToWide(ex.what());
			SetWindowTextW(g_ui.reportEdit, msg.c_str());
			MessageBoxW(hwnd, msg.c_str(), L"Error", MB_OK | MB_ICONERROR);
		}
	}

	void OnDropFiles(HWND hwnd, HDROP hDrop)
	{
		const UINT fileCount = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
		if (fileCount == 0)
		{
			DragFinish(hDrop);
			return;
		}

		const UINT charCount = DragQueryFileW(hDrop, 0, nullptr, 0);
		wstring droppedPath(static_cast<size_t>(charCount) + 1, L'\0');
		DragQueryFileW(hDrop, 0, droppedPath.data(), charCount + 1);
		droppedPath.resize(charCount);
		DragFinish(hDrop);

		const path filePath(droppedPath);
		if (is_directory(filePath))
		{
			MessageBoxW(hwnd, L"Please drop a save file (.sgd), not a folder.", kWindowTitle, MB_OK | MB_ICONWARNING);
			return;
		}

		InspectSelectedFile(hwnd, filePath);
	}

	void OnCreate(HWND hwnd, HINSTANCE inst)
	{
		g_ui.bgBrush = CreateSolidBrush(kBgColor);
		g_ui.panelBrush = CreateSolidBrush(kPanelColor);
		for (int i = 0; i < kShadowLayers; ++i)
		{
			g_ui.shadowBrushes[i] = CreateSolidBrush(kShadowLayerColors[i]);
		}

		g_ui.logoImage = LoadPngFromResource(inst, IDR_LOGO_PNG);

		g_ui.pathEdit = CreateChild(
			hwnd, inst, L"EDIT", L"Save file path...",
			WS_BORDER | ES_AUTOHSCROLL | ES_READONLY, kIdPathEdit
		);
		g_ui.browseBtn = CreateChild(
			hwnd, inst, L"BUTTON", L"Browse...",
			WS_TABSTOP | BS_OWNERDRAW, kIdBrowseBtn
		);
		g_ui.dragHintLabel = CreateChild(
			hwnd, inst, L"STATIC", L"Or drag and drop your save file here",
			0, kIdDragHintLabel
		);

		g_ui.reportEdit = CreateChild(
			hwnd, inst, L"EDIT", kInitialLogText,
			WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY, kIdReportEdit
		);

		g_ui.patchBtn = CreateChild(
			hwnd, inst, L"BUTTON", L"Patch",
			WS_TABSTOP | BS_OWNERDRAW | WS_DISABLED, kIdPatchBtn
		);

		UINT dpi = GetDpiForWindow(hwnd);
		if (dpi == 0)
		{
			dpi = 96;
		}
		ApplyDpiLayout(dpi);
		DragAcceptFiles(hwnd, TRUE);
	}

	LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		switch (msg)
		{
		case WM_CREATE:
		{
			const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
			OnCreate(hwnd, cs->hInstance);
			return 0;
		}

		case WM_DROPFILES:
			OnDropFiles(hwnd, reinterpret_cast<HDROP>(wParam));
			return 0;

		case WM_DPICHANGED:
		{
			const UINT newDpi = HIWORD(wParam);
			const auto* suggestedRect = reinterpret_cast<const RECT*>(lParam);
			SetWindowPos(
				hwnd,
				nullptr,
				suggestedRect->left,
				suggestedRect->top,
				suggestedRect->right - suggestedRect->left,
				suggestedRect->bottom - suggestedRect->top,
				SWP_NOZORDER | SWP_NOACTIVATE
			);
			ApplyDpiLayout(newDpi);
			InvalidateRect(hwnd, nullptr, TRUE);
			return 0;
		}

		case WM_PAINT:
		{
			PAINTSTRUCT ps{};
			const HDC hdc = BeginPaint(hwnd, &ps);
			DrawLogo(hwnd, hdc);
			PaintShadows(hwnd, hdc);
			EndPaint(hwnd, &ps);
			return 0;
		}

		case WM_COMMAND:
			switch (LOWORD(wParam))
			{
			case kIdBrowseBtn:
				OnBrowse(hwnd);
				return 0;
			case kIdPatchBtn:
				OnPatch(hwnd);
				return 0;
			default:
				break;
			}
			break;

		case WM_DRAWITEM:
		{
			const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
			if (dis && dis->CtlType == ODT_BUTTON)
			{
				DrawDarkButton(dis);
				return TRUE;
			}
			break;
		}

		case WM_CTLCOLORSTATIC:
		{
			const HDC hdc = reinterpret_cast<HDC>(wParam);
			const HWND ctrl = reinterpret_cast<HWND>(lParam);

			if (ctrl == g_ui.pathEdit)
			{
				SetTextColor(hdc, g_ui.currentFile.empty() ? kMutedColor : kTextColor);
				SetBkColor(hdc, kPanelColor);
				return reinterpret_cast<LRESULT>(g_ui.panelBrush);
			}

			if (ctrl == g_ui.reportEdit)
			{
				SetTextColor(hdc, kTextColor);
				SetBkColor(hdc, kPanelColor);
				return reinterpret_cast<LRESULT>(g_ui.panelBrush);
			}

			SetBkMode(hdc, TRANSPARENT);
			SetTextColor(hdc, (ctrl == g_ui.dragHintLabel) ? kMutedColor : kTextColor);
			return reinterpret_cast<LRESULT>(g_ui.bgBrush);
		}

		case WM_DESTROY:
			g_ui.logoImage.reset();
			DeleteObject(g_ui.uiFont);
			DeleteObject(g_ui.hintFont);
			DeleteObject(g_ui.monoFont);
			DeleteObject(g_ui.bgBrush);
			DeleteObject(g_ui.panelBrush);
			for (HBRUSH brush : g_ui.shadowBrushes)
			{
				DeleteObject(brush);
			}
			PostQuitMessage(0);
			return 0;

		default:
			break;
		}

		return DefWindowProcW(hwnd, msg, wParam, lParam);
	}
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow)
{
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

	ULONG_PTR gdiplusToken = 0;
	const GdiplusStartupInput gdiplusInput;
	if (GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr) != Ok)
	{
		MessageBoxW(nullptr, L"Failed to initialize GDI+.", L"Error", MB_ICONERROR);
		return 1;
	}

	HBRUSH bgBrush = CreateSolidBrush(kBgColor);

	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = WndProc;
	wc.hInstance = hInstance;
	wc.hIcon = static_cast<HICON>(LoadImageW(
		hInstance,
		MAKEINTRESOURCEW(IDI_APP_ICON),
		IMAGE_ICON,
		GetSystemMetrics(SM_CXICON),
		GetSystemMetrics(SM_CYICON),
		LR_DEFAULTCOLOR
	));
	wc.hIconSm = static_cast<HICON>(LoadImageW(
		hInstance,
		MAKEINTRESOURCEW(IDI_APP_ICON),
		IMAGE_ICON,
		GetSystemMetrics(SM_CXSMICON),
		GetSystemMetrics(SM_CYSMICON),
		LR_DEFAULTCOLOR
	));
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.hbrBackground = bgBrush;
	wc.lpszClassName = kWindowClassName;

	if (!RegisterClassExW(&wc))
	{
		DeleteObject(bgBrush);
		GdiplusShutdown(gdiplusToken);
		MessageBoxW(nullptr, L"Failed to register window class.", L"Error", MB_ICONERROR);
		return 1;
	}

	UINT initDpi = GetDpiForSystem();
	if (initDpi == 0)
	{
		initDpi = 96;
	}

	HWND hwnd = CreateWindowExW(
		0,
		kWindowClassName,
		kWindowTitle,
		WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
		CW_USEDEFAULT, CW_USEDEFAULT,
		Scale(kBaseWindowWidth, initDpi), Scale(kBaseWindowHeight, initDpi),
		nullptr,
		nullptr,
		hInstance,
		nullptr
	);

	if (!hwnd)
	{
		g_ui.logoImage.reset();
		DeleteObject(bgBrush);
		GdiplusShutdown(gdiplusToken);
		MessageBoxW(nullptr, L"Failed to create window.", L"Error", MB_ICONERROR);
		return 1;
	}

	ShowWindow(hwnd, nCmdShow);
	UpdateWindow(hwnd);

	MSG msg{};
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	g_ui.logoImage.reset();
	DeleteObject(bgBrush);
	GdiplusShutdown(gdiplusToken);
	return static_cast<int>(msg.wParam);
}
