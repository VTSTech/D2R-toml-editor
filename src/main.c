/* toml-editor.exe: a tabbed editor for the toml files under a D2R
 * d2rloader config folder. See docs/PLAN.md. */
#include "winui.h"

#include "util.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* The exe is expected to live in the game folder: <exe dir>/d2rloader/config.
 * Otherwise ./d2rloader/config relative to the working directory. When
 * neither exists the UI asks for the folder. */
#define RELATIVE_ROOT "d2rloader/config"

static int dir_exists(const char *utf8)
{
	wchar_t *w = utf8_to_wide(utf8);
	if (!w)
		return 0;
	DWORD attr = GetFileAttributesW(w);
	free(w);
	return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static char *default_root(void)
{
	wchar_t path[MAX_PATH];
	DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
	if (n > 0 && n < MAX_PATH) {
		wchar_t *slash = wcsrchr(path, L'\\');
		if (slash) {
			*slash = L'\0';
			char *dir = wide_to_utf8(path);
			if (dir) {
				char *root = xmalloc(strlen(dir) + strlen("/" RELATIVE_ROOT) + 1);
				sprintf(root, "%s/%s", dir, RELATIVE_ROOT);
				free(dir);
				if (dir_exists(root))
					return root;
				free(root);
			}
		}
	}

	/* Not next to the exe: try the working directory. The UI reports
	 * this path and asks for the folder when it does not exist either. */
	return xstrdup("./" RELATIVE_ROOT);
}

static void show_usage(void)
{
	MessageBoxW(NULL,
	            L"toml-editor [config-root]\n"
	            L"\n"
	            L"Shows every *.toml under config-root in a tab and lets you edit its "
	            L"settings in place (comments are kept).\n"
	            L"\n"
	            L"Default config-root: d2rloader\\config next to the exe, or "
	            L".\\d2rloader\\config. You are asked for the folder when it is not there.",
	            L"toml-editor", MB_ICONINFORMATION);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
	(void)inst;
	(void)prev;
	(void)cmdline;
	(void)show;

	char *root = default_root();

	/* Command line as UTF-16 so non-ASCII paths survive. */
	int argc = 0;
	LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	for (int i = 1; argv && i < argc; i++) {
		char *arg = wide_to_utf8(argv[i]);
		if (!arg)
			continue;
		if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0 ||
		    strcmp(arg, "/?") == 0) {
			show_usage();
			LocalFree(argv);
			free(arg);
			free(root);
			return 0;
		}
		free(root);
		root = arg; /* the last argument wins */
	}
	if (argv)
		LocalFree(argv);

	return winui_run(root);
}
