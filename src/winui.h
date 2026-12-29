/* Win32 UI. Implemented in winui.c; only the entry point is public. */
#ifndef TOML_EDITOR_WINUI_H
#define TOML_EDITOR_WINUI_H

#ifdef __cplusplus
extern "C" {
#endif

/* Runs the editor on config_root (UTF-8). Returns the process exit code. */
int winui_run(const char *config_root);

#ifdef __cplusplus
}
#endif

#endif
