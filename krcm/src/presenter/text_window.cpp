#include "krcm/presenter/text_window.h"

#include <cstdint>

#include "krcm/display/text_display.h"
#include "krcm/presenter/content.h"
#include "krcm/presenter/presenter.h"

namespace krcm::presenter {

TextWindowPolicy::TextWindowPolicy(Presenter& presenter,
                                   krcm::display::TextDisplay& display) noexcept
    : presenter_(presenter), display_(display) {}

void TextWindowPolicy::set_text(bool text) noexcept { text_ = text; }

void TextWindowPolicy::on_resize(const Event& event) {
    if (!text_ || event.width == 0 || event.height == 0) {
        return;  // a frame window resizes freely and letterboxes
    }
    if (display_.grid_locked()) {
        snap_to_natural_size();
        return;
    }
    std::uint16_t rows = 0;
    std::uint16_t columns = 0;
    if (!text_grid_for_client_size(static_cast<int>(event.width),
                                   static_cast<int>(event.height),
                                   presenter_.text_cell_width(),
                                   presenter_.text_cell_height(), rows, columns)) {
        snap_to_natural_size();
        return;
    }
    if (rows != display_.rows() || columns != display_.cols()) {
        (void)display_.resize(rows, columns);
    }
    snap_to_natural_size();
}

void TextWindowPolicy::apply() {
    const bool locked = text_ && display_.grid_locked();
    if (!applied_ || text_ != last_text_ || locked != locked_) {
        applied_ = true;
        last_text_ = text_;
        locked_ = locked;
        if (text_) {
            presenter_.set_resize_unit(presenter_.text_cell_width(),
                                       presenter_.text_cell_height());
        } else {
            presenter_.set_resize_unit(0, 0);
        }
        presenter_.set_resizable(!locked);
    }
    if (text_) {
        snap_to_natural_size();
    }
}

void TextWindowPolicy::snap_to_natural_size() {
    const int natural_width =
        static_cast<int>(display_.cols()) * presenter_.text_cell_width();
    const int natural_height =
        static_cast<int>(display_.rows()) * presenter_.text_cell_height();
    if (presenter_.window_width() != natural_width ||
        presenter_.window_height() != natural_height) {
        presenter_.resize_client(natural_width, natural_height);
    }
}

}  // namespace krcm::presenter
