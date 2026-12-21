#include "executor/host_lifecycle_gate.hpp"
#include "executor/shim/gl_display.hpp"
#include "harness/executor/software_gl.hpp"
#include "harness/framework/test_registry.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cstdio>

namespace {

// The caller's own context, as QEMU's display has one current on its main thread when the device opens the host's GL.
class CallerContext {
public:
    CallerContext() : display_(EGL_NO_DISPLAY), context_(EGL_NO_CONTEXT)
    {
        auto *const platform =
            reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        if (platform == nullptr) return;
        display_ = platform(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        if (display_ == EGL_NO_DISPLAY || eglInitialize(display_, nullptr, nullptr) != EGL_TRUE) return;
        if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) return;
        const EGLint es3[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
        context_ = eglCreateContext(display_, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, es3);
        if (context_ == EGL_NO_CONTEXT) return;
        if (eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, context_) != EGL_TRUE) context_ = EGL_NO_CONTEXT;
    }
    ~CallerContext()
    {
        if (display_ == EGL_NO_DISPLAY) return;
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
        eglTerminate(display_);
    }
    CallerContext(const CallerContext &) = delete;
    CallerContext &operator=(const CallerContext &) = delete;

    bool       current() const { return context_ != EGL_NO_CONTEXT; }
    EGLDisplay display() const { return display_; }
    EGLContext context() const { return context_; }

private:
    EGLDisplay display_;
    EGLContext context_;
};

}

TEST(gl_display_software, opening_a_display_leaves_the_callers_context_and_api_current_on_its_thread)
{ const av::SoftwareGl software;
  if (!software.usable()) {
      std::fprintf(stderr, "no llvmpipe EGL device: nothing judged\n");
      return;
  }
  const CallerContext caller;
  if (!caller.current()) {
      std::fprintf(stderr, "no surfaceless OpenGL ES context: nothing judged\n");
      return;
  }
  av::HostLifecycleGate gate;
  av::GlDisplay         display;
  CHECK(display.open(software.uuid(), gate));
  CHECK(eglGetCurrentContext() == caller.context());
  CHECK(eglGetCurrentDisplay() == caller.display());
  CHECK(eglQueryAPI() == EGL_OPENGL_ES_API);
  display.close(); }

TEST(gl_display_software, opening_a_display_on_a_thread_with_no_context_leaves_it_with_none)
{ const av::SoftwareGl software;
  if (!software.usable()) {
      std::fprintf(stderr, "no llvmpipe EGL device: nothing judged\n");
      return;
  }
  CHECK(eglGetCurrentContext() == EGL_NO_CONTEXT);
  av::HostLifecycleGate gate;
  av::GlDisplay         display;
  CHECK(display.open(software.uuid(), gate));
  CHECK(eglGetCurrentContext() == EGL_NO_CONTEXT);
  display.close(); }
