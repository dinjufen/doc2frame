#include <doc2frame.hpp>
#include <cstdio>
#include <filesystem>
#include <type_traits>
static_assert(!std::is_copy_constructible_v<doc2frame::document>);

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    try {
        doc2frame::document doc(std::filesystem::path(argv[1]).u8string());
        auto pages = doc.info().pages;
        for (uint32_t i=1;i<=pages;++i) {
            if (i>1) doc.next();
            auto image=doc.render(1280,720);
            auto thumb=doc.render(320,180,i,DS_RGBA8);
            std::printf("%u/%u aspect=%.4f bytes=%zu thumbnail=%zu\n",
                        doc.info().current,pages,doc.aspect(),image.size(),thumb.size());
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr,"%s\n",e.what());
        return 1;
    }
}
