/* Win32 UI: one tab per discovered toml file, a list view with the file's
 * assignments, in-place editing, Save and Refresh.
 *
 * All text is UTF-8 in the core; it is converted to UTF-16 at the Win32
 * boundary (wtext / set_control_text) and back (edit_text_utf8).
 *
 * Editing by value type: booleans have a checkbox in the Value column
 * (click, Space or Enter toggles); integers, floats and strings edit in
 * place (double-click, Enter or F2 puts an edit box on the value, no
 * prompt); everything else (arrays, ...) opens the multi-line popup.
 *
 * The colour scheme is Diablo-esque: warm near-black surfaces, parchment
 * values, gold keys and active tab. Common Controls are drawn by this file
 * (owner-drawn tabs and buttons, custom-drawn rows, a dark header and a
 * repainted scrollbar) so no system-light surface shows through. */
#include "winui.h"

#include "edit.h"
#include "model.h"
#include "scan.h"
#include "sourcemap.h"
#include "splash.h"
#include "util.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef _WIN32_IE
#define _WIN32_IE 0x0800
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <uxtheme.h>
#include <dwmapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef OBJID_VSCROLL
#define OBJID_VSCROLL ((LONG)-4)
#endif

#define IDC_TABS 1001
#define IDC_LIST 1002
#define IDC_SAVE 1003
#define IDC_REFRESH 1004
#define IDC_STATUS 1005
#define IDC_EDIT_LABEL 1006
#define IDC_EDIT_BOX 1007
#define IDC_INLINE_EDIT 1008
#define IDC_FOOTER_NAME 1009
#define IDC_FOOTER_URL 1010
#define IDC_FOOTER_GITHUB 1011

/* Posted by the in-place edit box (posted, not sent: the box is destroyed
 * while the message is handled). wParam = 1 returns the focus to the list. */
#define WM_APP_INLINE_COMMIT (WM_APP + 1)
#define WM_APP_INLINE_CANCEL (WM_APP + 2)

#define WINDOW_CLASS L"VTSTECH_TomlEditor"
#define POPUP_CLASS L"VTSTECH_TomlEditor_Popup"
#define TOOLTIP_CLASS L"VTSTECH_TomlEditor_Tooltip"
#define WINDOW_TITLE L"VTSTech's toml-editor - d2rloader config"

/* Footer links: shown text and where a click goes. */
#define SITE_TEXT L"www.vts-tech.org"
#define SITE_URL L"https://www.vts-tech.org/"
#define REPO_TEXT L"github.com/VTSTech/D2R-toml-editor"
#define REPO_URL L"https://github.com/VTSTech/D2R-toml-editor"

/* Tooltip for the comment that documents a key (list subclass timer). */
#define TIP_TIMER_ID 2
#define TIP_DELAY_MS 500
#define TIP_MAX_WIDTH 480
#define TIP_PAD_X 10
#define TIP_PAD_Y 5

/* Control ids are ints; cast through INT_PTR so 64-bit builds stay clean. */
#define HMENU_ID(id) ((HMENU)(INT_PTR)(id))

/* Diablo-esque palette (COLORREF is 0x00BBGGRR). */
#define C_BG RGB(0x12, 0x10, 0x0D)       /* window background: warm black */
#define C_PANEL RGB(0x1C, 0x18, 0x12)    /* list rows, edit boxes */
#define C_ALT RGB(0x21, 0x1C, 0x15)      /* alternate list rows */
#define C_HEAD RGB(0x2E, 0x26, 0x19)     /* header cells, button faces */
#define C_PRESSED RGB(0x3A, 0x30, 0x1F)  /* button while pressed */
#define C_BORDER RGB(0x6B, 0x59, 0x36)
#define C_TEXT RGB(0xE0, 0xD5, 0xB8)     /* parchment */
#define C_KEY RGB(0xD4, 0xB4, 0x5A)      /* gold */
#define C_DIM RGB(0x9A, 0x8A, 0x6A)      /* types, status, inactive tabs */
#define C_SEL_BG RGB(0x4A, 0x3B, 0x1E)   /* selected row / thumb */
#define C_SEL_TEXT RGB(0xFF, 0xE8, 0xB0) /* bright gold */

/* Checkbox drawn into boolean Value cells. */
#define CHECK_SIZE 13
#define CHECK_PAD 6

#define VALUE_COLUMN 2

/* One toml file: its text, the source map into it and the parsed model. */
typedef struct Doc {
	char *rel;          /* relative path, the tab label */
	char *full;         /* path used for IO */
	wchar_t *tab_label; /* tab text, " *" appended while modified */
	char *text;
	size_t len;
	SourceMap map;
	TomlTable *model; /* NULL when the file does not parse */
	char *error;      /* parse error message when model is NULL */
	int dirty;
} Doc;

typedef struct App {
	HINSTANCE inst;
	HFONT font;
	HBRUSH br_bg, br_panel;
	HWND wnd, tabs, list, save_btn, refresh_btn, status, footer_name, footer_url,
	    footer_github;
	HWND tip;          /* tooltip window, hidden until a key is hovered */
	wchar_t *tip_text; /* its text (UTF-16) */
	int tip_row;       /* key row the cursor is on, -1 when none */
	int tip_visible;
	int tip_tracking; /* WM_MOUSELEAVE is being tracked on the list */
	char *root;
	Doc *docs;
	size_t doc_count;
	int current; /* selected tab, -1 when there are none */
	/* in-place edit box over a Value cell, NULL when none */
	HWND inline_edit;
	int inline_row;
	size_t inline_doc;
} App;

typedef struct Popup {
	HWND edit;
	int result;  /* 1 = OK */
	char *value; /* UTF-8 text when result is 1 */
	HFONT font;
	HBRUSH bg, edit_bg;
} Popup;

static void app_fill_list(App *app);
static void app_activate(App *app, int row);
static void app_cancel_inline(App *app);
static void app_commit_inline(App *app, int refocus);

/* ------------------------------------------------------------------ helpers */

/* UTF-8 -> UTF-16 for a control text; never returns NULL. */
static wchar_t *wtext(const char *utf8)
{
	wchar_t *w = utf8_to_wide(utf8 ? utf8 : "");
	if (w)
		return w;
	w = xmalloc(sizeof(wchar_t));
	w[0] = L'\0';
	return w;
}

static void set_control_text(HWND ctl, const char *utf8)
{
	wchar_t *w = wtext(utf8);
	SetWindowTextW(ctl, w);
	free(w);
}

/* Collapses line breaks and truncates a value for the list view. */
static char *make_preview(const char *raw)
{
	size_t total = strlen(raw);
	size_t n = total > 160 ? 160 : total;
	/* do not cut inside a UTF-8 sequence */
	while (n > 0 && n < total && ((unsigned char)raw[n] & 0xC0) == 0x80)
		n--;

	char *out = xmalloc(n + 4);
	size_t o = 0;
	int last_space = 0;
	for (size_t i = 0; i < n; i++) {
		char c = raw[i];
		if (c == '\r')
			continue;
		if (c == '\n' || c == '\t')
			c = ' ';
		if (c == ' ') {
			if (last_space)
				continue;
			last_space = 1;
		} else {
			last_space = 0;
		}
		out[o++] = c;
	}
	if (n < total) {
		out[o++] = '.';
		out[o++] = '.';
		out[o++] = '.';
	}
	out[o] = '\0';
	return out;
}

static char *edit_text_utf8(HWND edit)
{
	int n = GetWindowTextLengthW(edit);
	wchar_t *w = xmalloc(((size_t)n + 1) * sizeof(wchar_t));
	GetWindowTextW(edit, w, n + 1);
	char *s = wide_to_utf8(w);
	free(w);
	return s ? s : xstrdup("");
}

static void app_set_status(App *app, const char *utf8)
{
	set_control_text(app->status, utf8);
}

static void message_box(App *app, const char *utf8, UINT type)
{
	wchar_t *w = wtext(utf8);
	MessageBoxW(app ? app->wnd : NULL, w, L"toml-editor", type | MB_OK);
	free(w);
}

static Doc *current_doc(App *app)
{
	if (app->current < 0 || (size_t)app->current >= app->doc_count)
		return NULL;
	return &app->docs[app->current];
}

/* Value type of a row (SETTING_*), or -1 when unknown. */
static int doc_row_type(const Doc *doc, int row)
{
	if (!doc || !doc->model || row < 0 || (size_t)row >= doc->map.count)
		return -1;
	const TomlValue *v = model_lookup(doc->model, doc->map.entries[row].path);
	return v ? (int)model_value_type(v) : -1;
}

static int row_type(App *app, int row)
{
	return doc_row_type(current_doc(app), row);
}

/* ------------------------------------------------------------- GDI helpers */

static void fill_rect(HDC dc, const RECT *rc, COLORREF color)
{
	HBRUSH brush = CreateSolidBrush(color);
	FillRect(dc, rc, brush);
	DeleteObject(brush);
}

static void frame_rect(HDC dc, const RECT *rc, COLORREF color)
{
	HBRUSH brush = CreateSolidBrush(color);
	FrameRect(dc, rc, brush);
	DeleteObject(brush);
}

static void draw_arrow(HDC dc, const RECT *rc, int up, COLORREF color)
{
	int cx = (rc->left + rc->right) / 2;
	int cy = (rc->top + rc->bottom) / 2;
	POINT pts[3];
	if (up) {
		pts[0] = (POINT){cx, cy - 3};
		pts[1] = (POINT){cx - 4, cy + 2};
		pts[2] = (POINT){cx + 4, cy + 2};
	} else {
		pts[0] = (POINT){cx, cy + 3};
		pts[1] = (POINT){cx - 4, cy - 2};
		pts[2] = (POINT){cx + 4, cy - 2};
	}
	HPEN pen = CreatePen(PS_SOLID, 1, color);
	HBRUSH brush = CreateSolidBrush(color);
	HGDIOBJ old_pen = SelectObject(dc, pen);
	HGDIOBJ old_brush = SelectObject(dc, brush);
	Polygon(dc, pts, 3);
	SelectObject(dc, old_pen);
	SelectObject(dc, old_brush);
	DeleteObject(pen);
	DeleteObject(brush);
}

static void draw_checkbox(HDC dc, int x, int y, int checked)
{
	RECT box = {x, y, x + CHECK_SIZE, y + CHECK_SIZE};
	fill_rect(dc, &box, C_HEAD);
	frame_rect(dc, &box, checked ? C_KEY : C_BORDER);
	if (checked) {
		POINT mark[3] = {
			{x + 3, y + 7},
			{x + 6, y + 10},
			{x + 10, y + 3},
		};
		HPEN pen = CreatePen(PS_SOLID, 2, C_KEY);
		HGDIOBJ old = SelectObject(dc, pen);
		Polyline(dc, mark, 3);
		SelectObject(dc, old);
		DeleteObject(pen);
	}
}

/* Dark title bar (documented on Windows 11; the attribute number was 19 on
 * Windows 10 before 20H1). Fails harmlessly where it is not supported. */
static void dark_title_bar(HWND wnd)
{
	BOOL on = TRUE;
	if (DwmSetWindowAttribute(wnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof on) != S_OK)
		DwmSetWindowAttribute(wnd, 19, &on, sizeof on);
}

/* The system message font (Segoe UI 9): smoother than DEFAULT_GUI_FONT. */
static HFONT ui_font(void)
{
	NONCLIENTMETRICSW ncm;
	memset(&ncm, 0, sizeof ncm);
	ncm.cbSize = sizeof ncm;
	if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0))
		return CreateFontIndirectW(&ncm.lfMessageFont);
	return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
}

/* -------------------------------------------------------- owner-draw: buttons */

static void draw_button(const DRAWITEMSTRUCT *dis, HFONT font)
{
	RECT rc = dis->rcItem;
	int pressed = (dis->itemState & ODS_SELECTED) != 0;
	fill_rect(dis->hDC, &rc, pressed ? C_PRESSED : C_HEAD);

	wchar_t text[64] = L"";
	GetWindowTextW(dis->hwndItem, text, 64);
	/* The primary action gets a gold border. BS_DEFPUSHBUTTON cannot be
	 * combined with BS_OWNERDRAW, so the caption decides. */
	int primary = wcscmp(text, L"OK") == 0 || wcscmp(text, L"Save") == 0;
	frame_rect(dis->hDC, &rc, primary ? C_KEY : C_BORDER);

	SetBkMode(dis->hDC, TRANSPARENT);
	SetTextColor(dis->hDC, (dis->itemState & ODS_DISABLED) ? C_DIM : C_TEXT);
	HGDIOBJ old = SelectObject(dis->hDC, font);
	DrawTextW(dis->hDC, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	SelectObject(dis->hDC, old);

	if (dis->itemState & ODS_FOCUS) {
		RECT focus = rc;
		InflateRect(&focus, -4, -4);
		DrawFocusRect(dis->hDC, &focus);
	}
}

/* --------------------------------------------------------- owner-draw: tabs */

static void draw_tab(App *app, const DRAWITEMSTRUCT *dis)
{
	int selected = (dis->itemState & ODS_SELECTED) != 0;
	RECT rc = dis->rcItem;
	fill_rect(dis->hDC, &rc, selected ? C_PANEL : C_BG);
	if (selected) {
		RECT line = rc;
		line.top = line.bottom - 2;
		fill_rect(dis->hDC, &line, C_KEY);
	}
	if ((size_t)dis->itemID >= app->doc_count)
		return;

	SetBkMode(dis->hDC, TRANSPARENT);
	SetTextColor(dis->hDC, selected ? C_KEY : C_DIM);
	HGDIOBJ old = SelectObject(dis->hDC, app->font);
	DrawTextW(dis->hDC, app->docs[dis->itemID].tab_label, -1, &rc,
	          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
	SelectObject(dis->hDC, old);
}

/* ------------------------------------------------------ owner-draw: header */

static void draw_header(const DRAWITEMSTRUCT *dis, HFONT font)
{
	RECT rc = dis->rcItem;
	fill_rect(dis->hDC, &rc, C_HEAD);
	RECT sep = rc;
	sep.left = sep.right - 1;
	fill_rect(dis->hDC, &sep, C_BORDER);

	wchar_t text[64] = L"";
	HDITEMW item;
	memset(&item, 0, sizeof item);
	item.mask = HDI_TEXT;
	item.pszText = text;
	item.cchTextMax = 64;
	if (SendMessageW(dis->hwndItem, HDM_GETITEMW, dis->itemID, (LPARAM)&item)) {
		RECT tr = rc;
		tr.left += 8;
		tr.right -= 8;
		SetBkMode(dis->hDC, TRANSPARENT);
		SetTextColor(dis->hDC, C_TEXT);
		HGDIOBJ old = SelectObject(dis->hDC, font);
		DrawTextW(dis->hDC, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE |
		                                    DT_NOPREFIX | DT_END_ELLIPSIS);
		SelectObject(dis->hDC, old);
	}
}

/* The list view is drawn without the Explorer theme, so its scrollbar is
 * the classic light one: repaint it in the palette (after the system drew
 * it, in the same frame, so nothing flashes on the composited desktop). */
static void paint_scrollbar(HWND list)
{
	if (!(GetWindowLongW(list, GWL_STYLE) & WS_VSCROLL))
		return;

	SCROLLBARINFO sbi;
	sbi.cbSize = sizeof sbi;
	if (!GetScrollBarInfo(list, OBJID_VSCROLL, &sbi))
		return;
	SCROLLINFO si;
	si.cbSize = sizeof si;
	si.fMask = SIF_ALL;
	if (!GetScrollInfo(list, SB_VERT, &si))
		return;

	RECT win;
	GetWindowRect(list, &win);
	RECT rc = {sbi.rcScrollBar.left - win.left, sbi.rcScrollBar.top - win.top,
	           sbi.rcScrollBar.right - win.left, sbi.rcScrollBar.bottom - win.top};

	HDC dc = GetWindowDC(list);
	if (!dc)
		return;

	fill_rect(dc, &rc, C_PANEL);

	int arrow = GetSystemMetrics(SM_CYVSCROLL);
	int track = rc.bottom - rc.top - 2 * arrow;
	int range = si.nMax - si.nMin + 1;
	int page = (int)si.nPage;
	int thumb = (range > 0 && page > 0) ? track * page / range : track;
	if (thumb < 8)
		thumb = 8;
	if (thumb > track)
		thumb = track;
	int movable = range - page;
	int offset = (movable > 0) ? si.nPos - si.nMin : 0;
	if (offset > movable)
		offset = movable;
	if (offset < 0)
		offset = 0;
	int thumb_top = rc.top + arrow + ((movable > 0) ? (track - thumb) * offset / movable : 0);

	RECT thumb_rc = {rc.left + 2, thumb_top, rc.right - 2, thumb_top + thumb};
	fill_rect(dc, &thumb_rc, C_SEL_BG);
	frame_rect(dc, &thumb_rc, C_BORDER);

	RECT up = {rc.left, rc.top, rc.right, rc.top + arrow};
	RECT down = {rc.left, rc.bottom - arrow, rc.right, rc.bottom};
	draw_arrow(dc, &up, 1, C_DIM);
	draw_arrow(dc, &down, 0, C_DIM);

	ReleaseDC(list, dc);
}

/* ---------------------------------------------------------------------- docs */

/* Installs new document text and rebuilds everything derived from it. */
static void doc_set_text(Doc *doc, char *text, size_t len)
{
	free(doc->text);
	if (doc->model)
		toml_table_free(doc->model);
	free(doc->error);
	sourcemap_free(&doc->map);

	doc->text = text;
	doc->len = len;
	doc->model = model_parse_text(text, len, &doc->error);
	sourcemap_build(text, len, &doc->map);
}

static void doc_update_label(Doc *doc)
{
	free(doc->tab_label);
	wchar_t *rel = wtext(doc->rel);
	size_t n = wcslen(rel);
	doc->tab_label = xmalloc((n + 3) * sizeof(wchar_t));
	wcscpy(doc->tab_label, rel);
	if (doc->dirty)
		wcscat(doc->tab_label, L" *");
	free(rel);
}

static void doc_load(Doc *doc, const char *root, const char *rel)
{
	memset(doc, 0, sizeof *doc);
	doc->rel = xstrdup(rel);
	doc->full = xmalloc(strlen(root) + 1 + strlen(rel) + 1);
	sprintf(doc->full, "%s/%s", root, rel);

	char *text = NULL;
	size_t len = 0;
	if (util_read_file(doc->full, &text, &len) != 0) {
		doc->text = xstrdup("");
		doc->error = xstrdup("cannot read the file");
		sourcemap_build(doc->text, 0, &doc->map);
	} else {
		doc_set_text(doc, text, len);
	}
	doc_update_label(doc);
}

static void doc_free(Doc *doc)
{
	free(doc->rel);
	free(doc->full);
	free(doc->tab_label);
	free(doc->text);
	free(doc->error);
	sourcemap_free(&doc->map);
	if (doc->model)
		toml_table_free(doc->model);
}

static void app_update_tab(App *app, size_t index)
{
	TCITEMW item;
	memset(&item, 0, sizeof item);
	item.mask = TCIF_TEXT;
	item.pszText = app->docs[index].tab_label;
	SendMessageW(app->tabs, TCM_SETITEMW, (WPARAM)index, (LPARAM)&item);
	/* owner-drawn tabs do not repaint themselves on a text change */
	InvalidateRect(app->tabs, NULL, FALSE);
}

/* ----------------------------------------------------------------- tooltips */

/* The comment that documents a key (SourceEntry.comment) shows in a tooltip
 * of its own when the Key cell is hovered. A custom window instead of the
 * list view's infotips, so it is dark like the rest and shows for every key
 * with a comment, truncated or not. */

static LRESULT CALLBACK tooltip_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
	App *app = (App *)GetWindowLongPtrW(wnd, GWLP_USERDATA);
	switch (msg) {
	case WM_CREATE:
		app = (App *)((CREATESTRUCTW *)lp)->lpCreateParams;
		SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)app);
		return 0;
	case WM_MOUSEACTIVATE:
		return MA_NOACTIVATE; /* never takes the focus */
	case WM_SETCURSOR:
		SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_ARROW));
		return TRUE;
	case WM_ERASEBKGND:
		return 1; /* WM_PAINT draws every pixel */
	case WM_PAINT: {
		PAINTSTRUCT ps;
		HDC dc = BeginPaint(wnd, &ps);
		RECT rc;
		GetClientRect(wnd, &rc);
		fill_rect(dc, &rc, C_HEAD);
		RECT edge = {0, 0, 2, rc.bottom};
		fill_rect(dc, &edge, C_KEY); /* a gold edge marks it as a tip */
		frame_rect(dc, &rc, C_BORDER);
		SetBkMode(dc, TRANSPARENT);
		SetTextColor(dc, C_TEXT);
		HGDIOBJ old = SelectObject(dc, app->font);
		RECT tr = {TIP_PAD_X, TIP_PAD_Y, rc.right - TIP_PAD_X, rc.bottom - TIP_PAD_Y};
		DrawTextW(dc, app->tip_text ? app->tip_text : L"", -1, &tr,
		          DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
		SelectObject(dc, old);
		EndPaint(wnd, &ps);
		return 0;
	}
	}
	return DefWindowProcW(wnd, msg, wp, lp);
}

static void tooltip_hide(App *app)
{
	if (app->list)
		KillTimer(app->list, TIP_TIMER_ID);
	if (app->tip_visible) {
		ShowWindow(app->tip, SW_HIDE);
		app->tip_visible = 0;
	}
}

static int row_has_comment(App *app, int row)
{
	const Doc *doc = current_doc(app);
	return doc && row >= 0 && (size_t)row < doc->map.count &&
	       doc->map.entries[row].comment != NULL;
}

/* Places the tooltip next to the cursor with the comment of app->tip_row
 * (when that row still has one). */
static void tooltip_show(App *app)
{
	KillTimer(app->list, TIP_TIMER_ID);
	if (!app->tip || !row_has_comment(app, app->tip_row))
		return;
	const Doc *doc = current_doc(app);

	free(app->tip_text);
	app->tip_text = wtext(doc->map.entries[app->tip_row].comment);

	/* size to the text, wrapped at TIP_MAX_WIDTH */
	HDC dc = GetDC(app->tip);
	HGDIOBJ old = SelectObject(dc, app->font);
	RECT tr = {0, 0, TIP_MAX_WIDTH, 0};
	DrawTextW(dc, app->tip_text, -1, &tr,
	          DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL);
	SelectObject(dc, old);
	ReleaseDC(app->tip, dc);
	int w = tr.right + 2 * TIP_PAD_X + 2;
	int h = tr.bottom + 2 * TIP_PAD_Y + 2;

	/* below-right of the cursor, kept inside the work area */
	POINT cur;
	GetCursorPos(&cur);
	RECT work;
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
	int x = cur.x + 18;
	int y = cur.y + 22;
	if (x + w > work.right)
		x = work.right - w;
	if (y + h > work.bottom)
		y = cur.y - h - 6;
	if (x < work.left)
		x = work.left;
	if (y < work.top)
		y = work.top;

	SetWindowPos(app->tip, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
	InvalidateRect(app->tip, NULL, FALSE);
	app->tip_visible = 1;
}

/* ----------------------------------------------------------------- subclasses */

/* Erases the tab control with the dark background (the classic control
 * would use the system button colour). */
static LRESULT CALLBACK tab_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                          UINT_PTR id, DWORD_PTR ref)
{
	(void)id;
	if (msg == WM_ERASEBKGND) {
		RECT rc;
		GetClientRect(hwnd, &rc);
		FillRect((HDC)wp, &rc, (HBRUSH)ref);
		return 1;
	}
	return DefSubclassProc(hwnd, msg, wp, lp);
}

static void app_set_boolean(App *app, int row, int value);

/* Value cell of a row, in list client coordinates. */
static RECT value_cell_rect(HWND list, int row)
{
	RECT rc = {0, 0, 0, 0};
	ListView_GetSubItemRect(list, row, VALUE_COLUMN, LVIR_BOUNDS, &rc);
	return rc;
}

/* The row whose checkbox sits under a list client point, or -1. */
static int checkbox_hit(App *app, int x, int y)
{
	LVHITTESTINFO ht;
	memset(&ht, 0, sizeof ht);
	ht.pt.x = x;
	ht.pt.y = y;
	int row = (int)SendMessageW(app->list, LVM_SUBITEMHITTEST, 0, (LPARAM)&ht);
	if (row < 0 || ht.iSubItem != VALUE_COLUMN || !(ht.flags & LVHT_ONITEM))
		return -1;
	if (row_type(app, row) != SETTING_BOOLEAN)
		return -1;
	RECT cell = value_cell_rect(app->list, row);
	if (x < cell.left + CHECK_PAD || x >= cell.left + CHECK_PAD + CHECK_SIZE)
		return -1;
	return row;
}

static int selected_row(App *app)
{
	return (int)SendMessageW(app->list, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
}

/* The list view: owner-drawn header cells arrive here (the header's parent
 * is the list), the scrollbar is repainted after the non-client area, the
 * comment tooltip follows the mouse, and checkbox clicks and Space/F2 are
 * handled before the control sees them. */
static LRESULT CALLBACK list_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                           UINT_PTR id, DWORD_PTR ref)
{
	App *app = (App *)ref;
	(void)id;
	switch (msg) {
	case WM_NCPAINT: {
		LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
		paint_scrollbar(hwnd);
		return r;
	}
	case WM_DRAWITEM:
		if (((const DRAWITEMSTRUCT *)lp)->CtlType == ODT_HEADER) {
			draw_header((const DRAWITEMSTRUCT *)lp, app->font);
			return TRUE;
		}
		break;
	case WM_MOUSEMOVE: {
		/* the tooltip is armed for a Key cell whose key has a comment */
		LVHITTESTINFO ht;
		memset(&ht, 0, sizeof ht);
		ht.pt.x = (short)LOWORD(lp);
		ht.pt.y = (short)HIWORD(lp);
		int row = (int)SendMessageW(hwnd, LVM_SUBITEMHITTEST, 0, (LPARAM)&ht);
		int tip_row = (row >= 0 && ht.iSubItem == 0 && row_has_comment(app, row)) ? row : -1;
		if (tip_row != app->tip_row) {
			tooltip_hide(app);
			app->tip_row = tip_row;
			if (tip_row >= 0)
				SetTimer(hwnd, TIP_TIMER_ID, TIP_DELAY_MS, NULL);
		}
		if (!app->tip_tracking) {
			TRACKMOUSEEVENT tme;
			tme.cbSize = sizeof tme;
			tme.dwFlags = TME_LEAVE;
			tme.hwndTrack = hwnd;
			tme.dwHoverTime = 0;
			if (_TrackMouseEvent(&tme))
				app->tip_tracking = 1;
		}
		break;
	}
	case WM_MOUSELEAVE:
		app->tip_tracking = 0;
		app->tip_row = -1;
		tooltip_hide(app);
		break;
	case WM_TIMER:
		if (wp == TIP_TIMER_ID) {
			tooltip_show(app);
			return 0;
		}
		break;
	/* anything that moves the rows or starts an action ends the tooltip;
	 * the next mouse move arms it again */
	case WM_MOUSEWHEEL: {
		LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
		app->tip_row = -1;
		tooltip_hide(app);
		return r;
	}
	case WM_VSCROLL:
	case WM_HSCROLL:
	case WM_SIZE:
		app->tip_row = -1;
		tooltip_hide(app);
		break;
	case WM_LBUTTONDOWN: {
		app->tip_row = -1;
		tooltip_hide(app);
		int row = checkbox_hit(app, (short)LOWORD(lp), (short)HIWORD(lp));
		if (row >= 0) {
			SetFocus(hwnd);
			/* an open edit box is committed first: the toggle reloads
			 * the list underneath it */
			if (app->inline_edit)
				app_commit_inline(app, 0);
			app_set_boolean(app, row, -1);
			return 0;
		}
		break;
	}
	case WM_KEYDOWN:
		app->tip_row = -1;
		tooltip_hide(app);
		if (wp == VK_SPACE) {
			int row = selected_row(app);
			if (row_type(app, row) == SETTING_BOOLEAN) {
				app_set_boolean(app, row, -1);
				return 0;
			}
		} else if (wp == VK_F2) {
			app_activate(app, selected_row(app));
			return 0;
		}
		break;
	}
	return DefSubclassProc(hwnd, msg, wp, lp);
}

/* In-place edit box: Enter commits, Esc cancels, losing the focus commits
 * (the usual in-place behaviour), and the border is painted gold. */
static LRESULT CALLBACK inline_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                             UINT_PTR id, DWORD_PTR ref)
{
	App *app = (App *)ref;
	(void)id;
	switch (msg) {
	case WM_KEYDOWN:
		if (wp == VK_RETURN) {
			PostMessageW(app->wnd, WM_APP_INLINE_COMMIT, 1, (LPARAM)hwnd);
			return 0;
		}
		if (wp == VK_ESCAPE) {
			PostMessageW(app->wnd, WM_APP_INLINE_CANCEL, 1, (LPARAM)hwnd);
			return 0;
		}
		break;
	case WM_CHAR:
		if (wp == '\r' || wp == 27)
			return 0; /* handled above; no beep */
		break;
	case WM_KILLFOCUS:
		PostMessageW(app->wnd, WM_APP_INLINE_COMMIT, 0, (LPARAM)hwnd);
		break;
	case WM_NCPAINT: {
		LRESULT r = DefSubclassProc(hwnd, msg, wp, lp);
		HDC dc = GetWindowDC(hwnd);
		if (dc) {
			RECT rc;
			GetWindowRect(hwnd, &rc);
			OffsetRect(&rc, -rc.left, -rc.top);
			frame_rect(dc, &rc, C_KEY);
			ReleaseDC(hwnd, dc);
		}
		return r;
	}
	}
	return DefSubclassProc(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK edit_subclass_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                           UINT_PTR id, DWORD_PTR ref)
{
	(void)id;
	(void)ref;
	switch (msg) {
	case WM_KEYDOWN:
		if (wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) {
			/* Posted, not sent: the popup is destroyed while this key
			 * message is still being processed otherwise. */
			PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
			return 0;
		}
		if (wp == VK_ESCAPE) {
			PostMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
			return 0;
		}
		break;
	case WM_CHAR:
		/* Enter is OK (Shift+Enter inserts a newline); no beep. */
		if (wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000))
			return 0;
		break;
	}
	return DefSubclassProc(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------- editing */

static LRESULT CALLBACK popup_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
	Popup *p = (Popup *)GetWindowLongPtrW(wnd, GWLP_USERDATA);
	switch (msg) {
	case WM_CREATE:
		p = (Popup *)((CREATESTRUCTW *)lp)->lpCreateParams;
		SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)p);
		dark_title_bar(wnd);
		return 0;
	case WM_CTLCOLORSTATIC:
		if (p) {
			SetBkMode((HDC)wp, TRANSPARENT);
			SetTextColor((HDC)wp, C_DIM);
			return (LRESULT)p->bg;
		}
		break;
	case WM_CTLCOLOREDIT:
		if (p) {
			SetBkColor((HDC)wp, C_PANEL);
			SetTextColor((HDC)wp, C_TEXT);
			return (LRESULT)p->edit_bg;
		}
		break;
	case WM_DRAWITEM:
		if (p && ((const DRAWITEMSTRUCT *)lp)->CtlType == ODT_BUTTON) {
			draw_button((const DRAWITEMSTRUCT *)lp, p->font);
			return TRUE;
		}
		break;
	case WM_COMMAND:
		if (p && HIWORD(wp) == BN_CLICKED) {
			if (LOWORD(wp) == IDOK) {
				p->value = edit_text_utf8(p->edit);
				p->result = 1;
				DestroyWindow(wnd);
				return 0;
			}
			if (LOWORD(wp) == IDCANCEL) {
				DestroyWindow(wnd);
				return 0;
			}
		}
		break;
	case WM_CLOSE:
		DestroyWindow(wnd);
		return 0;
	}
	return DefWindowProcW(wnd, msg, wp, lp);
}

/* Modal popup for one value (arrays and other multi-line text). Returns 1
 * with *out = the typed text (malloc'd UTF-8), 0 when cancelled or when
 * the window could not be created. */
static int edit_popup(App *app, const char *path, const char *type, const char *initial,
                      char **out)
{
	*out = NULL;
	Popup p;
	memset(&p, 0, sizeof p);
	p.font = app->font;
	p.bg = app->br_bg;
	p.edit_bg = app->br_panel;

	StrBuf label;
	strbuf_init(&label);
	strbuf_appendf(&label,
	               "%s  (%s)\r\n"
	               "New value as TOML text, e.g. [\"a\", \"b\"]. "
	               "Shift+Enter inserts a newline.",
	               path, type);
	wchar_t *wlabel = wtext(label.data);
	strbuf_free(&label);
	wchar_t *winit = wtext(initial);

	RECT rc = {0, 0, 640, 196};
	AdjustWindowRectEx(&rc, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, 0);

	HWND wnd = CreateWindowExW(0, POPUP_CLASS, L"Edit value",
	                           WS_POPUP | WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT,
	                           CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top,
	                           app->wnd, NULL, app->inst, &p);
	if (!wnd) {
		free(wlabel);
		free(winit);
		return 0;
	}

	HWND label_ctl = CreateWindowExW(0, L"STATIC", wlabel, WS_CHILD | WS_VISIBLE, 12, 10,
	                                 616, 36, wnd, HMENU_ID(IDC_EDIT_LABEL), app->inst, NULL);
	p.edit = CreateWindowExW(WS_EX_STATICEDGE, L"EDIT", winit,
	                         WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_MULTILINE |
	                             ES_AUTOVSCROLL | ES_WANTRETURN,
	                         12, 50, 616, 90, wnd, HMENU_ID(IDC_EDIT_BOX), app->inst,
	                         NULL);
	HWND ok = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
	                                                     BS_OWNERDRAW,
	                          436, 150, 92, 26, wnd, HMENU_ID(IDOK), app->inst, NULL);
	HWND cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
	                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
	                              536, 150, 92, 26, wnd, HMENU_ID(IDCANCEL), app->inst,
	                              NULL);

	HWND controls[4] = {label_ctl, p.edit, ok, cancel};
	for (size_t i = 0; i < 4; i++) {
		if (controls[i])
			SendMessageW(controls[i], WM_SETFONT, (WPARAM)app->font, TRUE);
	}
	if (p.edit)
		SetWindowSubclass(p.edit, edit_subclass_proc, 1, 0);
	free(wlabel);
	free(winit);

	EnableWindow(app->wnd, FALSE);
	ShowWindow(wnd, SW_SHOW);
	UpdateWindow(wnd);
	SetFocus(p.edit);
	SendMessageW(p.edit, EM_SETSEL, 0, (LPARAM)-1);

	MSG msg;
	while (IsWindow(wnd) && GetMessageW(&msg, NULL, 0, 0) > 0) {
		if (!IsDialogMessageW(wnd, &msg)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	EnableWindow(app->wnd, TRUE);
	SetForegroundWindow(app->wnd);
	*out = p.value;
	return p.result;
}

/* ------------------------------------------------------- applying an edit */

/* Splices literal into the value of a row, checks that the value keeps its
 * type (expected_type, or -1 for any), marks the file modified and reloads
 * the list when the file is the one shown. Returns 1 on success. */
static int app_apply_literal(App *app, size_t doc_index, int row, const char *literal,
                             int expected_type)
{
	if (doc_index >= app->doc_count)
		return 0;
	Doc *doc = &app->docs[doc_index];
	if (row < 0 || (size_t)row >= doc->map.count)
		return 0;

	const SourceEntry *e = &doc->map.entries[row];
	char *out = NULL, *err = NULL;
	size_t out_len = 0;
	int rc = edit_apply(doc->text, doc->len, &doc->map, e->path, literal, &out, &out_len,
	                    &err);

	if (rc == EDIT_OK && expected_type >= 0) {
		TomlTable *table = model_parse_text(out, out_len, NULL);
		const TomlValue *v = table ? model_lookup(table, e->path) : NULL;
		int type = v ? (int)model_value_type(v) : -1;
		/* a float may be written as an integer (1 for 1.0) */
		int ok = type == expected_type ||
		         (expected_type == SETTING_FLOAT && type == SETTING_INTEGER);
		if (table)
			toml_table_free(table);
		if (!ok) {
			rc = EDIT_INVALID;
			free(err);
			const char *what = "the same type";
			if (expected_type == SETTING_INTEGER)
				what = "an integer";
			else if (expected_type == SETTING_FLOAT)
				what = "a number";
			else if (expected_type == SETTING_STRING)
				what = "a string";
			else if (expected_type == SETTING_BOOLEAN)
				what = "a boolean";
			err = xmalloc(32 + strlen(what));
			sprintf(err, "The value must stay %s.", what);
		}
	}

	if (rc != EDIT_OK) {
		StrBuf msg;
		strbuf_init(&msg);
		strbuf_appendf(&msg, "The edit was not applied.\r\n\r\n%s",
		               rc == EDIT_NOT_FOUND ? "The key was not found in the file."
		                                    : (err ? err : "The result is not valid TOML."));
		message_box(app, msg.data, MB_ICONERROR);
		strbuf_free(&msg);
		free(err);
		free(out);
		return 0;
	}

	doc_set_text(doc, out, out_len);
	doc->dirty = 1;
	doc_update_label(doc);
	app_update_tab(app, doc_index);
	if ((size_t)app->current == doc_index)
		app_fill_list(app);
	return 1;
}

/* -------------------------------------------------------------------- the app */

static void app_fill_list(App *app)
{
	int keep = selected_row(app);
	app->tip_row = -1;
	tooltip_hide(app); /* the rows it described are going away */
	SendMessageW(app->list, LVM_DELETEALLITEMS, 0, 0);
	if (!current_doc(app))
		return;

	Doc *doc = current_doc(app);
	SendMessageW(app->list, WM_SETREDRAW, FALSE, 0);
	for (size_t i = 0; i < doc->map.count; i++) {
		const SourceEntry *e = &doc->map.entries[i];
		const char *type = "?";
		if (doc->model) {
			const TomlValue *v = model_lookup(doc->model, e->path);
			if (v)
				type = setting_type_name(model_value_type(v));
		}

		char *preview = make_preview(e->raw_value);
		wchar_t *wkey = wtext(e->path);
		wchar_t *wtype = wtext(type);
		wchar_t *wval = wtext(preview);

		LVITEMW item;
		memset(&item, 0, sizeof item);
		item.mask = LVIF_TEXT;
		item.iItem = (int)i;
		item.pszText = wkey;
		SendMessageW(app->list, LVM_INSERTITEMW, 0, (LPARAM)&item);
		item.iSubItem = 1;
		item.pszText = wtype;
		SendMessageW(app->list, LVM_SETITEMW, 0, (LPARAM)&item);
		item.iSubItem = 2;
		item.pszText = wval;
		SendMessageW(app->list, LVM_SETITEMW, 0, (LPARAM)&item);

		free(wval);
		free(wtype);
		free(wkey);
		free(preview);
	}
	SendMessageW(app->list, WM_SETREDRAW, TRUE, 0);

	if (keep >= 0 && (size_t)keep < doc->map.count) {
		LVITEMW sel;
		memset(&sel, 0, sizeof sel);
		sel.stateMask = LVIS_SELECTED;
		sel.state = LVIS_SELECTED;
		SendMessageW(app->list, LVM_SETITEMSTATE, (WPARAM)keep, (LPARAM)&sel);
		SendMessageW(app->list, LVM_ENSUREVISIBLE, (WPARAM)keep, FALSE);
	}
	InvalidateRect(app->list, NULL, TRUE);
}

static void list_apply_theme(App *app)
{
	/* Drop the Explorer theme so the control honours the custom colours;
	 * header, rows and scrollbar are then painted by this file. */
	SetWindowTheme(app->list, L"", L"");

	SendMessageW(app->list, LVM_SETBKCOLOR, 0, (LPARAM)C_PANEL);
	SendMessageW(app->list, LVM_SETTEXTBKCOLOR, 0, (LPARAM)C_PANEL);
	SendMessageW(app->list, LVM_SETTEXTCOLOR, 0, (LPARAM)C_TEXT);

	/* Dark header cells: owner-draw them (WM_DRAWITEM goes to the list). */
	HWND header = (HWND)SendMessageW(app->list, LVM_GETHEADER, 0, 0);
	if (header) {
		SetWindowTheme(header, L"", L"");
		for (int i = 0; i <= VALUE_COLUMN; i++) {
			HDITEMW item;
			memset(&item, 0, sizeof item);
			item.mask = HDI_FORMAT;
			if (SendMessageW(header, HDM_GETITEMW, (WPARAM)i, (LPARAM)&item)) {
				item.fmt |= HDF_OWNERDRAW | HDF_STRING;
				SendMessageW(header, HDM_SETITEMW, (WPARAM)i, (LPARAM)&item);
			}
		}
	}
}

static void app_layout(App *app)
{
	RECT rc;
	GetClientRect(app->wnd, &rc);
	int width = rc.right;
	int height = rc.bottom;
	int bottom = height - 6;

	/* bottom band: a row with the status line and the buttons, then the
	 * three footer lines, each centred on its own line */
	int footer_top = bottom - 51;
	int row_top = footer_top - 6 - 26;
	MoveWindow(app->tabs, 8, 8, width - 16, row_top - 16, TRUE);
	MoveWindow(app->save_btn, width - 8 - 96, row_top, 96, 26, TRUE);
	MoveWindow(app->refresh_btn, width - 8 - 96 - 6 - 96, row_top, 96, 26, TRUE);
	MoveWindow(app->status, 8, row_top + 4, width - 16 - 2 * 96 - 6 - 8, 20, TRUE);
	MoveWindow(app->footer_name, 0, footer_top, width, 16, TRUE);
	MoveWindow(app->footer_url, 0, footer_top + 17, width, 16, TRUE);
	MoveWindow(app->footer_github, 0, footer_top + 34, width, 16, TRUE);

	/* The list view is a sibling of the tab control (so its notifications
	 * reach the main window): place it over the tab's display rectangle. */
	RECT tab;
	GetClientRect(app->tabs, &tab);
	SendMessageW(app->tabs, TCM_ADJUSTRECT, FALSE, (LPARAM)&tab);
	MapWindowPoints(app->tabs, app->wnd, (POINT *)&tab, 2);
	MoveWindow(app->list, tab.left, tab.top, tab.right - tab.left, tab.bottom - tab.top,
	           TRUE);
	SendMessageW(app->list, LVM_SETCOLUMNWIDTH, VALUE_COLUMN, LVSCW_AUTOSIZE_USEHEADER);
}

/* -------------------------------------------------------------- list colours */

/* Boolean Value cells: a checkbox plus the text, drawn here and skipped by
 * the control (CDRF_SKIPDEFAULT). */
static void draw_bool_cell(App *app, HDC dc, int row, int selected)
{
	RECT rc = value_cell_rect(app->list, row);
	const Doc *doc = current_doc(app);
	int checked = doc && strcmp(doc->map.entries[row].raw_value, "true") == 0;

	fill_rect(dc, &rc, selected ? C_SEL_BG : ((row & 1) ? C_ALT : C_PANEL));
	draw_checkbox(dc, rc.left + CHECK_PAD, rc.top + (rc.bottom - rc.top - CHECK_SIZE) / 2,
	              checked);

	wchar_t *label = wtext(checked ? "true" : "false");
	RECT tr = rc;
	tr.left += CHECK_PAD + CHECK_SIZE + 8;
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, selected ? C_SEL_TEXT : C_TEXT);
	HGDIOBJ old = SelectObject(dc, app->font);
	DrawTextW(dc, label, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX |
	                                DT_END_ELLIPSIS);
	SelectObject(dc, old);
	free(label);
}

static LRESULT list_custom_draw(App *app, NMLVCUSTOMDRAW *lv)
{
	switch (lv->nmcd.dwDrawStage) {
	case CDDS_PREPAINT:
		return CDRF_NOTIFYITEMDRAW;
	case CDDS_ITEMPREPAINT:
		return CDRF_NOTIFYSUBITEMDRAW;
	case CDDS_SUBITEM | CDDS_ITEMPREPAINT: {
		int row = (int)lv->nmcd.dwItemSpec;
		int selected = (lv->nmcd.uItemState & CDIS_SELECTED) != 0;
		if (lv->iSubItem == VALUE_COLUMN && row_type(app, row) == SETTING_BOOLEAN) {
			draw_bool_cell(app, lv->nmcd.hdc, row, selected);
			return CDRF_SKIPDEFAULT;
		}
		lv->clrTextBk = selected ? C_SEL_BG : ((row & 1) ? C_ALT : C_PANEL);
		if (selected) {
			lv->clrText = C_SEL_TEXT;
		} else {
			switch (lv->iSubItem) {
			case 0:
				lv->clrText = C_KEY; /* keys in gold */
				break;
			case 1:
				lv->clrText = C_DIM; /* types muted */
				break;
			default:
				lv->clrText = C_TEXT; /* values in parchment */
				break;
			}
		}
		return CDRF_NEWFONT;
	}
	}
	return CDRF_DODEFAULT;
}

/* ------------------------------------------------------------ edit actions */

/* value: 1 = true, 0 = false, -1 = toggle. */
static void app_set_boolean(App *app, int row, int value)
{
	Doc *doc = current_doc(app);
	if (!doc || row < 0 || (size_t)row >= doc->map.count)
		return;
	if (value < 0)
		value = strcmp(doc->map.entries[row].raw_value, "true") != 0;
	app_apply_literal(app, (size_t)app->current, row, value ? "true" : "false",
	                  SETTING_BOOLEAN);
}

/* Arrays and anything that needs more than one line: the popup. */
static void app_edit_popup(App *app, int row)
{
	Doc *doc = current_doc(app);
	if (!doc || row < 0 || (size_t)row >= doc->map.count)
		return;

	if (!doc->model) {
		/* unreadable, or not valid TOML: an edit could not be checked */
		StrBuf msg;
		strbuf_init(&msg);
		strbuf_appendf(&msg,
		               "This file cannot be edited here:\r\n%s\r\n\r\n"
		               "Fix it in a text editor, then press Refresh.",
		               doc->error ? doc->error : "not valid TOML");
		message_box(app, msg.data, MB_ICONWARNING);
		strbuf_free(&msg);
		return;
	}

	const SourceEntry *e = &doc->map.entries[row];
	const TomlValue *v = model_lookup(doc->model, e->path);
	const char *type = v ? setting_type_name(model_value_type(v)) : "?";

	char *new_value = NULL;
	if (!edit_popup(app, e->path, type, e->raw_value, &new_value))
		return;
	app_apply_literal(app, (size_t)app->current, row, new_value, -1);
	free(new_value);
}

/* Puts an edit box on the Value cell of an integer, float or string row.
 * Strings are shown without their quotes and re-quoted on commit. */
static void app_begin_inline(App *app, int row)
{
	int type = row_type(app, row);
	if (type != SETTING_INTEGER && type != SETTING_FLOAT && type != SETTING_STRING)
		return;
	/* another box still open (e.g. a double-click elsewhere): commit it
	 * rather than dropping what was typed */
	if (app->inline_edit)
		app_commit_inline(app, 0);

	Doc *doc = current_doc(app);
	const SourceEntry *e = &doc->map.entries[row];

	/* the edit box sits on the cell, in main-window coordinates */
	RECT cell = value_cell_rect(app->list, row);
	if (cell.right <= cell.left || cell.bottom <= cell.top)
		return;
	MapWindowPoints(app->list, app->wnd, (POINT *)&cell, 2);
	int height = cell.bottom - cell.top + 4;
	RECT box = {cell.left - 1, cell.top - 2, cell.right - 1, cell.top - 2 + height};

	char *initial = NULL;
	if (type == SETTING_STRING)
		initial = edit_decode_basic_string(e->raw_value); /* NULL: not a basic string */
	if (!initial)
		initial = xstrdup(e->raw_value);
	wchar_t *winit = wtext(initial);
	free(initial);

	HWND edit = CreateWindowExW(0, L"EDIT", winit, WS_CHILD | WS_VISIBLE | WS_BORDER |
	                                                   ES_AUTOHSCROLL,
	                            box.left, box.top, box.right - box.left, box.bottom - box.top,
	                            app->wnd, HMENU_ID(IDC_INLINE_EDIT), app->inst, NULL);
	free(winit);
	if (!edit)
		return;
	SendMessageW(edit, WM_SETFONT, (WPARAM)app->font, FALSE);
	SetWindowSubclass(edit, inline_subclass_proc, 1, (DWORD_PTR)app);
	app->inline_edit = edit;
	app->inline_row = row;
	app->inline_doc = (size_t)app->current;
	SetFocus(edit);
	SendMessageW(edit, EM_SETSEL, 0, (LPARAM)-1);
}

/* Ends the in-place edit. Returns the typed text (malloc'd) when the edit
 * box was open, NULL otherwise. */
static char *app_end_inline(App *app)
{
	if (!app->inline_edit)
		return NULL;
	HWND edit = app->inline_edit;
	app->inline_edit = NULL; /* before DestroyWindow: its WM_KILLFOCUS posts a commit */
	char *text = edit_text_utf8(edit);
	DestroyWindow(edit);
	return text;
}

static void app_cancel_inline(App *app)
{
	if (app->inline_edit)
		free(app_end_inline(app));
}

static void app_commit_inline(App *app, int refocus)
{
	char *text = app_end_inline(app);
	if (!text)
		return;
	int row = app->inline_row;
	size_t doc_index = app->inline_doc;
	if (refocus)
		SetFocus(app->list);

	if (doc_index >= app->doc_count)
		goto out;
	{
		Doc *doc = &app->docs[doc_index];
		int type = doc_row_type(doc, row);
		char *literal = text;
		char *owned = NULL;
		if (type == SETTING_STRING) {
			/* a basic string edits as plain text and is re-quoted; a
			 * literal or multi-line string edits as raw TOML */
			char *probe = edit_decode_basic_string(doc->map.entries[row].raw_value);
			if (probe) {
				free(probe);
				literal = owned = edit_encode_basic_string(text);
			}
		}
		app_apply_literal(app, doc_index, row, literal, type);
		free(owned);
	}
out:
	free(text);
}

/* Double-click / Enter / F2 on a row: by value type. */
static void app_activate(App *app, int row)
{
	/* a box left open by an earlier edit commits before the row changes */
	if (app->inline_edit)
		app_commit_inline(app, 0);

	switch (row_type(app, row)) {
	case SETTING_BOOLEAN:
		app_set_boolean(app, row, -1);
		break;
	case SETTING_INTEGER:
	case SETTING_FLOAT:
	case SETTING_STRING:
		app_begin_inline(app, row);
		break;
	default:
		app_edit_popup(app, row);
		break;
	}
}

/* ----------------------------------------------------------------- the rest */

/* Asks for the d2rloader\config folder. Returns 1 when app->root was replaced. */
static int app_pick_root(App *app)
{
	BROWSEINFOW bi;
	memset(&bi, 0, sizeof bi);
	bi.hwndOwner = app->wnd;
	bi.lpszTitle = L"Select the d2rloader\\config folder";
	bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;

	LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
	if (!pidl)
		return 0;
	wchar_t path[MAX_PATH];
	int ok = SHGetPathFromIDListW(pidl, path);
	CoTaskMemFree(pidl);
	if (!ok)
		return 0;

	/* Keep the old root when the conversion fails (never a NULL root). */
	char *root = wide_to_utf8(path);
	if (!root)
		return 0;
	free(app->root);
	app->root = root;
	return 1;
}

static void app_scan(App *app)
{
	app_cancel_inline(app);
	for (size_t i = 0; i < app->doc_count; i++)
		doc_free(&app->docs[i]);
	free(app->docs);
	app->docs = NULL;
	app->doc_count = 0;
	app->current = -1;
	SendMessageW(app->tabs, TCM_DELETEALLITEMS, 0, 0);

	StrList files;
	if (scan_toml_files(app->root, &files) != 0) {
		splash_dismiss(); /* it is topmost and would cover the prompt */
		StrBuf msg;
		strbuf_init(&msg);
		strbuf_appendf(&msg,
		               "This folder was not found:\r\n%s\r\n\r\nSelect the "
		               "d2rloader\\config folder to continue?",
		               app->root);
		wchar_t *wmsg = wtext(msg.data);
		strbuf_free(&msg);
		int pick = MessageBoxW(app->wnd, wmsg, L"toml-editor", MB_YESNO | MB_ICONQUESTION);
		free(wmsg);
		if (pick != IDYES || !app_pick_root(app)) {
			app_set_status(app, "no config folder");
			app_fill_list(app);
			return;
		}
		if (scan_toml_files(app->root, &files) != 0) {
			app_set_status(app, "no config folder");
			app_fill_list(app);
			return;
		}
	}

	app->docs = files.count ? xmalloc(files.count * sizeof *app->docs) : NULL;
	for (size_t i = 0; i < files.count; i++) {
		Doc *doc = &app->docs[i];
		doc_load(doc, app->root, files.items[i]);
		TCITEMW item;
		memset(&item, 0, sizeof item);
		item.mask = TCIF_TEXT;
		item.pszText = doc->tab_label;
		SendMessageW(app->tabs, TCM_INSERTITEMW, (WPARAM)i, (LPARAM)&item);
	}
	app->doc_count = files.count;
	strlist_free(&files);

	if (app->doc_count) {
		SendMessageW(app->tabs, TCM_SETCURSEL, 0, 0);
		app->current = 0;
	}
	app_fill_list(app);

	StrBuf status;
	strbuf_init(&status);
	strbuf_appendf(&status, "%zu file(s) in %s", app->doc_count, app->root);
	app_set_status(app, status.data);
	strbuf_free(&status);
}

static int app_save_doc(App *app, size_t index)
{
	Doc *doc = &app->docs[index];
	if (!doc->dirty)
		return 1;

	if (util_write_file_atomic(doc->full, doc->text, doc->len) != 0) {
		StrBuf msg;
		strbuf_init(&msg);
		strbuf_appendf(&msg, "Cannot write the file:\r\n%s", doc->full);
		message_box(app, msg.data, MB_ICONERROR);
		strbuf_free(&msg);
		return 0;
	}

	doc->dirty = 0;
	doc_update_label(doc);
	app_update_tab(app, index);
	return 1;
}

static void app_refresh(App *app)
{
	if (app->inline_edit)
		app_commit_inline(app, 0);
	int dirty = 0;
	for (size_t i = 0; i < app->doc_count; i++)
		dirty |= app->docs[i].dirty;
	if (dirty) {
		int r = MessageBoxW(app->wnd, L"Discard unsaved edits and rescan the folder?",
		                    L"toml-editor", MB_YESNO | MB_ICONQUESTION);
		if (r != IDYES)
			return;
	}
	app_scan(app);
}

static int app_any_dirty(App *app)
{
	for (size_t i = 0; i < app->doc_count; i++) {
		if (app->docs[i].dirty)
			return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ main window */

static void app_on_create(App *app)
{
	HINSTANCE inst = app->inst;
	HWND wnd = app->wnd;

	app->tabs = CreateWindowExW(0, WC_TABCONTROLW, L"",
	                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_OWNERDRAWFIXED,
	                            0, 0, 0, 0, wnd, HMENU_ID(IDC_TABS), inst, NULL);
	/* The list view is a child of the main window, not of the tab control:
	 * a tab control does not forward WM_NOTIFY, so the list's double-click
	 * and custom-draw notifications would never arrive. */
	app->list = CreateWindowExW(0, WC_LISTVIEWW, L"",
	                            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
	                                LVS_SHOWSELALWAYS,
	                            0, 0, 0, 0, wnd, HMENU_ID(IDC_LIST), inst, NULL);
	app->save_btn = CreateWindowExW(0, L"BUTTON", L"Save",
	                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0,
	                                0, 0, 0, wnd, HMENU_ID(IDC_SAVE), inst, NULL);
	app->refresh_btn = CreateWindowExW(0, L"BUTTON", L"Refresh",
	                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
	                                   0, 0, 0, 0, wnd, HMENU_ID(IDC_REFRESH), inst, NULL);
	app->status = CreateWindowExW(0, L"STATIC", L"",
	                              WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0,
	                              wnd, HMENU_ID(IDC_STATUS), inst, NULL);
	/* footer: "Written by VTSTech", then the site and the repository
	 * (both open in the browser when clicked) */
	app->footer_name = CreateWindowExW(0, L"STATIC", L"Written by VTSTech",
	                                   WS_CHILD | WS_VISIBLE | SS_CENTER | SS_NOPREFIX, 0, 0,
	                                   0, 0, wnd, HMENU_ID(IDC_FOOTER_NAME), inst, NULL);
	app->footer_url = CreateWindowExW(0, L"STATIC", SITE_TEXT,
	                                  WS_CHILD | WS_VISIBLE | SS_CENTER | SS_NOPREFIX |
	                                      SS_NOTIFY,
	                                  0, 0, 0, 0, wnd, HMENU_ID(IDC_FOOTER_URL), inst, NULL);
	app->footer_github = CreateWindowExW(0, L"STATIC", REPO_TEXT,
	                                     WS_CHILD | WS_VISIBLE | SS_CENTER | SS_NOPREFIX |
	                                         SS_NOTIFY,
	                                     0, 0, 0, 0, wnd, HMENU_ID(IDC_FOOTER_GITHUB), inst,
	                                     NULL);

	HWND controls[8] = {app->tabs,        app->list,       app->save_btn,
	                    app->refresh_btn, app->status,     app->footer_name,
	                    app->footer_url,  app->footer_github};
	for (size_t i = 0; i < 8; i++)
		SendMessageW(controls[i], WM_SETFONT, (WPARAM)app->font, TRUE);

	app->tip_row = -1;
	app->tip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
	                           TOOLTIP_CLASS, L"", WS_POPUP, 0, 0, 0, 0, wnd, NULL, inst,
	                           app);

	/* Dark tab control: no theme, dark erase, tabs painted in WM_DRAWITEM. */
	SetWindowTheme(app->tabs, L"", L"");
	SetClassLongPtrW(app->tabs, GCLP_HBRBACKGROUND, (LONG_PTR)app->br_bg);
	SetWindowSubclass(app->tabs, tab_subclass_proc, 1, (DWORD_PTR)app->br_bg);

	SendMessageW(app->list, LVM_SETEXTENDEDLISTVIEWSTYLE, 0,
	             LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_GRIDLINES);
	SetWindowSubclass(app->list, list_subclass_proc, 1, (DWORD_PTR)app);

	static const struct {
		const wchar_t *title;
		int width;
		int subitem;
	} columns[] = {
		{L"Key", 420, 0},
		{L"Type", 110, 1},
		{L"Value", 440, 2},
	};
	for (size_t i = 0; i < 3; i++) {
		LVCOLUMNW col;
		memset(&col, 0, sizeof col);
		col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
		col.pszText = (LPWSTR)columns[i].title;
		col.cx = columns[i].width;
		col.iSubItem = columns[i].subitem;
		SendMessageW(app->list, LVM_INSERTCOLUMNW, (WPARAM)i, (LPARAM)&col);
	}
	list_apply_theme(app);
	SetWindowPos(app->list, HWND_TOP, 0, 0, 0, 0,
	             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

	app_scan(app);
	app_layout(app);
}

static LRESULT CALLBACK wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
	App *app = (App *)GetWindowLongPtrW(wnd, GWLP_USERDATA);

	switch (msg) {
	case WM_CREATE:
		app = (App *)((CREATESTRUCTW *)lp)->lpCreateParams;
		SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)app);
		app->wnd = wnd;
		app_on_create(app);
		dark_title_bar(wnd);
		return 0;

	case WM_SIZE:
		if (app && wp != SIZE_MINIMIZED) {
			app_cancel_inline(app);
			app_layout(app);
		}
		return 0;

	case WM_GETMINMAXINFO:
		((MINMAXINFO *)lp)->ptMinTrackSize = (POINT){560, 360};
		return 0;

	case WM_DRAWITEM:
		if (!app)
			break;
		if (((const DRAWITEMSTRUCT *)lp)->CtlType == ODT_BUTTON) {
			draw_button((const DRAWITEMSTRUCT *)lp, app->font);
			return TRUE;
		}
		if (((const DRAWITEMSTRUCT *)lp)->CtlType == ODT_TAB) {
			draw_tab(app, (const DRAWITEMSTRUCT *)lp);
			return TRUE;
		}
		break;

	case WM_CTLCOLORSTATIC:
		/* status line and footer: transparent text on the window
		 * background; the two links in gold */
		if (app) {
			HWND ctl = (HWND)lp;
			SetBkMode((HDC)wp, TRANSPARENT);
			SetTextColor((HDC)wp,
			             (ctl == app->footer_url || ctl == app->footer_github) ? C_KEY
			                                                                  : C_DIM);
			return (LRESULT)app->br_bg;
		}
		break;

	case WM_CTLCOLOREDIT:
		/* the in-place edit box */
		if (app) {
			SetBkColor((HDC)wp, C_PANEL);
			SetTextColor((HDC)wp, C_TEXT);
			return (LRESULT)app->br_panel;
		}
		break;

	/* lParam is the edit box the message was posted for: a stale message
	 * (its box already gone, or a new one open) is ignored. */
	case WM_APP_INLINE_COMMIT:
		if (app && (HWND)lp == app->inline_edit)
			app_commit_inline(app, (int)wp);
		return 0;

	case WM_APP_INLINE_CANCEL:
		if (app && (HWND)lp == app->inline_edit) {
			app_cancel_inline(app);
			if (wp)
				SetFocus(app->list);
		}
		return 0;

	case WM_NOTIFY: {
		if (!app)
			break;
		NMHDR *nm = (NMHDR *)lp;
		if (nm->idFrom == IDC_TABS && nm->code == TCN_SELCHANGE) {
			app->current = (int)SendMessageW(app->tabs, TCM_GETCURSEL, 0, 0);
			app_fill_list(app);
			return 0;
		}
		if (nm->idFrom == IDC_LIST && nm->code == NM_CUSTOMDRAW)
			return list_custom_draw(app, (NMLVCUSTOMDRAW *)lp);
		if (nm->idFrom == IDC_LIST && nm->code == NM_DBLCLK) {
			app_activate(app, ((LPNMITEMACTIVATE)lp)->iItem);
			return 0;
		}
		if (nm->idFrom == IDC_LIST && nm->code == NM_RETURN) {
			/* Enter on the selected row: same as a double-click */
			app_activate(app, selected_row(app));
			return 0;
		}
		break;
	}

	case WM_COMMAND:
		if (app && (HIWORD(wp) == BN_CLICKED || HIWORD(wp) == 1)) {
			switch (LOWORD(wp)) {
			case IDC_FOOTER_URL:
			case IDC_FOOTER_GITHUB:
				/* SS_NOTIFY statics: STN_CLICKED is 0, like BN_CLICKED */
				ShellExecuteW(app->wnd, L"open",
				              LOWORD(wp) == IDC_FOOTER_URL ? SITE_URL : REPO_URL, NULL,
				              NULL, SW_SHOWNORMAL);
				return 0;
			case IDC_SAVE:
				if (app->current >= 0)
					app_save_doc(app, (size_t)app->current);
				return 0;
			case IDC_REFRESH:
				app_refresh(app);
				return 0;
			}
		}
		break;

	case WM_CLOSE:
		if (app) {
			app_cancel_inline(app);
			if (app_any_dirty(app)) {
				int r = MessageBoxW(wnd, L"Save the edited files before closing?",
				                    L"toml-editor", MB_YESNOCANCEL | MB_ICONQUESTION);
				if (r == IDCANCEL)
					return 0;
				if (r == IDYES) {
					for (size_t i = 0; i < app->doc_count; i++) {
						if (!app_save_doc(app, i))
							return 0;
					}
				}
			}
		}
		DestroyWindow(wnd);
		return 0;

	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}

	return DefWindowProcW(wnd, msg, wp, lp);
}

static void register_classes(HINSTANCE inst, HBRUSH background)
{
	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_HREDRAW | CS_VREDRAW;
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
	wc.hIconSm = wc.hIcon;
	wc.hbrBackground = background;
	wc.lpszClassName = WINDOW_CLASS;
	RegisterClassExW(&wc);

	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.lpfnWndProc = popup_proc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
	wc.hbrBackground = background;
	wc.lpszClassName = POPUP_CLASS;
	RegisterClassExW(&wc);

	/* the tooltip paints every pixel itself; CS_DROPSHADOW lifts it off
	 * the list */
	memset(&wc, 0, sizeof wc);
	wc.cbSize = sizeof wc;
	wc.style = CS_DROPSHADOW;
	wc.lpfnWndProc = tooltip_proc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
	wc.lpszClassName = TOOLTIP_CLASS;
	RegisterClassExW(&wc);
}

int winui_run(const char *config_root)
{
	INITCOMMONCONTROLSEX icc;
	icc.dwSize = sizeof icc;
	icc.dwICC = ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
	InitCommonControlsEx(&icc);
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

	App app;
	memset(&app, 0, sizeof app);
	app.inst = GetModuleHandleW(NULL);
	app.root = xstrdup(config_root);
	app.current = -1;
	app.font = ui_font();
	app.br_bg = CreateSolidBrush(C_BG);
	app.br_panel = CreateSolidBrush(C_PANEL);

	register_classes(app.inst, app.br_bg);

	/* Ctrl+S saves, F5 rescans. */
	ACCEL keys[2] = {
		{FVIRTKEY | FCONTROL, 'S', IDC_SAVE},
		{FVIRTKEY, VK_F5, IDC_REFRESH},
	};
	HACCEL accelerators = CreateAcceleratorTableW(keys, 2);

	/* The splash shows for three seconds while the window comes up. */
	splash_init();
	splash_show();

	app.wnd = CreateWindowExW(0, WINDOW_CLASS, WINDOW_TITLE,
	                          WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1000, 680,
	                          NULL, NULL, app.inst, &app);
	if (!app.wnd) {
		MessageBoxW(NULL, L"Cannot create the main window.", L"toml-editor", MB_ICONERROR);
		splash_shutdown();
		return 1;
	}
	ShowWindow(app.wnd, SW_SHOWDEFAULT);
	UpdateWindow(app.wnd);

	MSG msg;
	while (GetMessageW(&msg, NULL, 0, 0) > 0) {
		if (!TranslateAcceleratorW(app.wnd, accelerators, &msg)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	for (size_t i = 0; i < app.doc_count; i++)
		doc_free(&app.docs[i]);
	free(app.docs);
	free(app.root);
	free(app.tip_text);
	if (accelerators)
		DestroyAcceleratorTable(accelerators);
	DeleteObject(app.br_bg);
	DeleteObject(app.br_panel);
	DeleteObject(app.font);
	splash_shutdown();
	CoUninitialize();
	return 0;
}
