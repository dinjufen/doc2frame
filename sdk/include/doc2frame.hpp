#pragma once
#include "doc2frame.h"
#include "deck.hpp"
#include <memory>

namespace doc2frame {
inline void release_pdfium() { deck::require(d2f_release_pdfium()); }
struct document_info { uint32_t kind, pages, current; };

// Move-only. The path is UTF-8. Exceptions use the existing deck::error type.
class document final {
    struct closer { void operator()(d2f_document* d) const noexcept { d2f_close(d); } };
    std::unique_ptr<d2f_document,closer> handle_;
public:
    explicit document(const std::string& path) {
        d2f_document* d = nullptr;
        deck::require(d2f_open(path.c_str(), &d));
        handle_.reset(d);
    }
    document_info info() const {
        document_info i{};
        deck::require(d2f_info(handle_.get(), &i.kind, &i.pages, &i.current));
        return i;
    }
    double aspect(uint32_t page=0) const {
        double ratio{};
        deck::require(d2f_aspect(handle_.get(), page, &ratio));
        return ratio;
    }
    void go(uint32_t page) { deck::require(d2f_goto(handle_.get(), page)); }
    void pdf_sampling(uint32_t factor) { deck::require(d2f_set_pdf_sampling(handle_.get(), factor)); }
    void next() { deck::require(d2f_next(handle_.get())); }
    void prev() { deck::require(d2f_prev(handle_.get())); }
    std::vector<uint8_t> render(uint32_t width, uint32_t height,
                                uint32_t page=0, uint32_t format=DS_BGRA8) const {
        if (!width || !height || width>4096 || height>4096) throw deck::error(DS_INVALID);
        std::vector<uint8_t> data(size_t(width)*height*4);
        deck::require(d2f_render_page(handle_.get(),page,width,height,format,data.data(),data.size()));
        return data;
    }
};
}
