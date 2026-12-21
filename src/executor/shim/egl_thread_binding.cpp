#include "executor/shim/egl_thread_binding.hpp"

#include "core/trace/function_scope.hpp"

#include <EGL/egl.h>

namespace av {

EglThreadBinding::EglThreadBinding()
    : api_(eglQueryAPI()), display_(eglGetCurrentDisplay()), draw_(eglGetCurrentSurface(EGL_DRAW)),
      read_(eglGetCurrentSurface(EGL_READ)), context_(eglGetCurrentContext())
{
    AV_SCOPE("EglThreadBinding::EglThreadBinding");
}

// A restore that fails leaves the thread as the probe left it; a destructor has no one to give the failure to.
EglThreadBinding::~EglThreadBinding()
{
    AV_SCOPE("EglThreadBinding::~EglThreadBinding");
    (void)eglBindAPI(api_);
    if (context_ != EGL_NO_CONTEXT)
        (void)eglMakeCurrent(display_, draw_, read_, context_);
    else if (eglGetCurrentContext() != EGL_NO_CONTEXT)
        (void)eglMakeCurrent(eglGetCurrentDisplay(), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

}
