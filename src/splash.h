/* Startup splash: the D2R logo for three seconds, drawn with GDI+ from a
 * resource embedded in the exe. Implemented in splash.c. */
#ifndef TOML_EDITOR_SPLASH_H
#define TOML_EDITOR_SPLASH_H

#ifdef __cplusplus
extern "C" {
#endif

/* Starts GDI+ and decodes the embedded image. Returns 0, or -1 when the
 * splash is unavailable (the app then simply runs without it). */
int splash_init(void);

/* Shows the splash centred on the primary monitor for three seconds.
 * A click dismisses it earlier; it never takes the focus. */
void splash_show(void);

/* Destroys the splash at once when it is still up (before a prompt that
 * it would otherwise cover, or at exit). */
void splash_dismiss(void);

/* Frees the image and shuts GDI+ down. */
void splash_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
