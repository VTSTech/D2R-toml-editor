/* Startup splash: the D2R logo for three seconds.
 *
 * The image is an 800x450 JPEG on a dark textured background, stored as
 * RCDATA resource 101 and decoded with GDI+ (a system component, so the
 * exe stays self-contained). It is drawn once into an off-screen surface
 * and blitted, so there is no flicker, with a thin gold frame. */
#include "splash.h"

#include "util.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <string.h>

#define SPLASH_CLASS L"VTSTECH_TomlEditor_Splash"
#define IDR_SPLASH 101 /* RCDATA: src/splash.jpg */
#define SPLASH_MS 3000

/* Same palette as winui.c. */
#define C_BG RGB(0x12, 0x10, 0x0D)
#define C_FRAME RGB(0x6B, 0x59, 0x36)

static ULONG_PTR g_token;
static GpBitmap *g_image;
static HWND g_wnd;
static HDC g_dc; /* off-screen surface with the rendered splash */
static HBITMAP g_surface;
static HGDIOBJ g_old;
static int g_width, g_height;

/* ---------------------------------------------------------------- surface */

static void surface_free(void)
{
	if (g_dc) {
		SelectObject(g_dc, g_old);
		DeleteDC(g_dc);
		g_dc = NULL;
	}
	if (g_surface) {
		DeleteObject(g_surface);
		g_surface = NULL;
	}
}

/* Renders the image once into a 32-bit DIB section. Returns 0 or -1. */
static int surface_create(int width, int height)
{
	HDC screen = GetDC(NULL);
	g_dc = CreateCompatibleDC(screen);

	BITMAPINFO bi;
	memset(&bi, 0, sizeof bi);
	bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bi.bmiHeader.biWidth = width;
	bi.bmiHeader.biHeight = -height; /* top-down */
	bi.bmiHeader.biPlanes = 1;
	bi.bmiHeader.biBitCount = 32;
	bi.bmiHeader.biCompression = BI_RGB;
	void *bits = NULL;
	g_surface = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
	ReleaseDC(NULL, screen);
	if (!g_dc || !g_surface) {
		surface_free();
		return -1;
	}
	g_old = SelectObject(g_dc, g_surface);

	RECT rc = {0, 0, width, height};
	HBRUSH bg = CreateSolidBrush(C_BG);
	FillRect(g_dc, &rc, bg);
	DeleteObject(bg);

	GpGraphics *graphics = NULL;
	if (GdipCreateFromHDC(g_dc, &graphics) == Ok) {
		GdipDrawImageRectI(graphics, (GpImage *)g_image, 0, 0, width, height);
		GdipDeleteGraphics(graphics);
	}

	HBRUSH frame = CreateSolidBrush(C_FRAME);
	FrameRect(g_dc, &rc, frame);
	DeleteObject(frame);

	g_width = width;
	g_height = height;
	return 0;
}

/* ------------------------------------------------------------------ image */

/* Decodes the embedded JPEG. Returns 0 or -1. */
static int image_load(void)
{
	HMODULE mod = GetModuleHandleW(NULL);
	/* RT_RCDATA (10) spelled out: the macro is ANSI unless UNICODE is set */
	HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(IDR_SPLASH), MAKEINTRESOURCEW(10));
	HGLOBAL loaded = res ? LoadResource(mod, res) : NULL;
	const void *data = loaded ? LockResource(loaded) : NULL;
	DWORD size = loaded ? SizeofResource(mod, res) : 0;
	if (!data || !size)
		return -1;

	HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, size);
	if (!copy)
		return -1;
	void *dst = GlobalLock(copy);
	memcpy(dst, data, size);
	GlobalUnlock(copy);

	IStream *stream = NULL;
	if (FAILED(CreateStreamOnHGlobal(copy, TRUE, &stream))) {
		GlobalFree(copy);
		return -1;
	}
	/* GDI+ reads the whole image here; the stream may go afterwards. */
	GpStatus status = GdipCreateBitmapFromStream(stream, &g_image);
	stream->lpVtbl->Release(stream);
	if (status != Ok) {
		g_image = NULL;
		return -1;
	}
	return 0;
}

/* ----------------------------------------------------------------- window */

static LRESULT CALLBACK splash_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_ERASEBKGND:
		return 1; /* WM_PAINT draws every pixel */
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(wnd, &ps);
		if (g_dc)
			BitBlt(dc, 0, 0, g_width, g_height, g_dc, 0, 0, SRCCOPY);
		else {
			RECT rc;
			GetClientRect(wnd, &rc);
			HBRUSH bg = CreateSolidBrush(C_BG);
			FillRect(dc, &rc, bg);
			DeleteObject(bg);
		}
		EndPaint(wnd, &ps);
		return 0;
	}
	case WM_TIMER:
		if (wp == 1)
			splash_dismiss();
		return 0;
	case WM_LBUTTONDOWN:
	case WM_RBUTTONDOWN:
	case WM_MBUTTONDOWN:
		splash_dismiss();
		return 0;
	case WM_SETCURSOR:
		SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
		return TRUE;
	}
	return DefWindowProcW(wnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ public */

int splash_init(void)
{
	GdiplusStartupInput input;
	memset(&input, 0, sizeof input);
	input.GdiplusVersion = 1;
	if (GdiplusStartup(&g_token, &input, NULL) != Ok) {
		g_token = 0;
		return -1;
	}
	if (image_load() != 0) {
		GdiplusShutdown(g_token);
		g_token = 0;
		return -1;
	}

	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.lpfnWndProc = splash_proc;
	wc.hInstance = GetModuleHandleW(NULL);
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.lpszClassName = SPLASH_CLASS;
	RegisterClassExW(&wc);
	return 0;
}

void splash_show(void)
{
	if (!g_image || g_wnd)
		return;

	UINT w = 0, h = 0;
	GdipGetImageWidth((GpImage *)g_image, &w);
	GdipGetImageHeight((GpImage *)g_image, &h);
	if (!w || !h)
		return;
	if (surface_create((int)w, (int)h) != 0)
		return;

	/* centred on the primary monitor */
	int x = (GetSystemMetrics(SM_CXSCREEN) - (int)w) / 2;
	int y = (GetSystemMetrics(SM_CYSCREEN) - (int)h) / 2;
	if (x < 0)
		x = 0;
	if (y < 0)
		y = 0;

	g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, SPLASH_CLASS, L"", WS_POPUP,
	                        x, y, (int)w, (int)h, NULL, NULL, GetModuleHandleW(NULL),
	                        NULL);
	if (!g_wnd) {
		surface_free();
		return;
	}
	ShowWindow(g_wnd, SW_SHOWNOACTIVATE);
	UpdateWindow(g_wnd);
	SetTimer(g_wnd, 1, SPLASH_MS, NULL);
}

void splash_dismiss(void)
{
	if (g_wnd) {
		HWND wnd = g_wnd;
		g_wnd = NULL;
		KillTimer(wnd, 1);
		DestroyWindow(wnd);
	}
	surface_free();
}

void splash_shutdown(void)
{
	splash_dismiss();
	if (g_image) {
		GdipDisposeImage((GpImage *)g_image);
		g_image = NULL;
	}
	if (g_token) {
		GdiplusShutdown(g_token);
		g_token = 0;
	}
}
