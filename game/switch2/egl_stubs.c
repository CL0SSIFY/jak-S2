/*
 * game/switch2/egl_stubs.c -- Switch 2 (AI-assisted)
 *
 * devkitPro's libSDL2.a is built with SDL_VIDEO_OPENGL_EGL, so its SDL_egl.o references EGL
 * even though the Switch 2 build never creates a GL context: drako3d is the only renderer and
 * the build links no Mesa/EGL (user decision). These stand-ins satisfy the static link and
 * fail every call, so if anything ever does reach SDL's EGL loader it gets a clean error
 * (EGL_NO_DISPLAY / EGL_FALSE / EGL_NOT_INITIALIZED) instead of a GL driver.
 */
#include <stddef.h>
#include <stdint.h>

typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef void* EGLDisplay;
typedef void* EGLConfig;
typedef void* EGLContext;
typedef void* EGLSurface;
typedef intptr_t EGLAttrib;
typedef void (*EGLProc)(void);

#define EGL_FALSE 0
#define EGL_NOT_INITIALIZED 0x3001

EGLint eglGetError(void) { return EGL_NOT_INITIALIZED; }
EGLDisplay eglGetDisplay(void* native) { (void)native; return NULL; }
EGLDisplay eglGetPlatformDisplay(EGLenum p, void* native, const EGLAttrib* a) {
  (void)p; (void)native; (void)a; return NULL;
}
EGLBoolean eglInitialize(EGLDisplay d, EGLint* ma, EGLint* mi) { (void)d; (void)ma; (void)mi; return EGL_FALSE; }
EGLBoolean eglTerminate(EGLDisplay d) { (void)d; return EGL_FALSE; }
EGLProc eglGetProcAddress(const char* n) { (void)n; return NULL; }
EGLBoolean eglChooseConfig(EGLDisplay d, const EGLint* a, EGLConfig* c, EGLint s, EGLint* n) {
  (void)d; (void)a; (void)c; (void)s; if (n) *n = 0; return EGL_FALSE;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint a, EGLint* v) {
  (void)d; (void)c; (void)a; (void)v; return EGL_FALSE;
}
EGLContext eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext s, const EGLint* a) {
  (void)d; (void)c; (void)s; (void)a; return NULL;
}
EGLBoolean eglDestroyContext(EGLDisplay d, EGLContext c) { (void)d; (void)c; return EGL_FALSE; }
EGLSurface eglCreatePbufferSurface(EGLDisplay d, EGLConfig c, const EGLint* a) {
  (void)d; (void)c; (void)a; return NULL;
}
EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig c, void* w, const EGLint* a) {
  (void)d; (void)c; (void)w; (void)a; return NULL;
}
EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface s) { (void)d; (void)s; return EGL_FALSE; }
EGLBoolean eglMakeCurrent(EGLDisplay d, EGLSurface w, EGLSurface r, EGLContext c) {
  (void)d; (void)w; (void)r; (void)c; return EGL_FALSE;
}
EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface s) { (void)d; (void)s; return EGL_FALSE; }
EGLBoolean eglSwapInterval(EGLDisplay d, EGLint i) { (void)d; (void)i; return EGL_FALSE; }
EGLBoolean eglWaitNative(EGLint e) { (void)e; return EGL_FALSE; }
EGLBoolean eglWaitGL(void) { return EGL_FALSE; }
EGLBoolean eglBindAPI(EGLenum a) { (void)a; return EGL_FALSE; }
EGLenum eglQueryAPI(void) { return 0; }
const char* eglQueryString(EGLDisplay d, EGLint n) { (void)d; (void)n; return NULL; }
