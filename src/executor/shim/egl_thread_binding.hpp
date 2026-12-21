#ifndef AV_EGL_THREAD_BINDING_HPP
#define AV_EGL_THREAD_BINDING_HPP

namespace av {

class EglThreadBinding {
public:
    EglThreadBinding();
    ~EglThreadBinding();
    EglThreadBinding(const EglThreadBinding &) = delete;
    EglThreadBinding &operator=(const EglThreadBinding &) = delete;

private:
    unsigned api_;
    void    *display_;
    void    *draw_;
    void    *read_;
    void    *context_;
};

}

#endif
