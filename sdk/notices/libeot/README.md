# Private Windows font decoder

deck-font.exe links the local LibreOffice 26.8.3.1 MSVC build of libeot 0.01. Upstream archive libeot-0.01.tar.bz2, SHA-256 cf5091fa8e7dcdbe667335eb90a2cfdd0a3fe8f8c7c8d1ece44d9d055736a06a. See LICENSE (MPL 2.0), PATENTS and source/ for the actual source and build recipes from this build, including LibreOffice patches in applied form. The SDK does not supply fonts from presentations.

This build additionally compiles the included modified src/lzcomp/lzcomp.c (bounded 24-bit MTX length recovery) and src/writeFontFile.c (untransformed OpenType CFF support) from source/ before linking libeot.lib. Both source files remain under MPL 2.0. See the SDK build.ps1 compile flags.
