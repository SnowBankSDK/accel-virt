#include "harness/executor/gl_dma_buf_images_probe.hpp"

namespace av {

GlDmaBufImagesProbe::GlDmaBufImagesProbe(GlDmaBufImages &target) : images(target) {}

bool GlDmaBufImagesProbe::install(Create create, Destroy destroy, Target target, Modifiers modifiers)
{
    images.create_image_ = create;
    images.destroy_image_ = destroy;
    images.target_storage_ = target;
    images.query_modifiers_ = modifiers;
    images.display_ = &images;
    return images.learn_rows();
}

void GlDmaBufImagesProbe::uninstall()
{
    images.display_ = nullptr;
    images.images_.clear();
}

}
