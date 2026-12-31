# Third-party components

The root MIT license applies to original doc2frame code only. See sdk/dependencies.json for the locked Windows build inventory, including build tools.

- dc/ contains the DeckCraft components used by this build, based on 85c8079c0fb9f55f1ffabcf75ac81277f27653c0. libs/ contains the required craft-libs components from c7f3ca30aba60683533097983e3a3a18eace6348. The MIT option is used for dual-licensed portions. Upstream license, NOTICE and supplemental files are preserved. The workspace includes the relevant crates and local renderer modifications. The unused application members and upstream workspace overrides have been omitted. Upstream test fixtures are not included.
- sdk/vendor/vello_cpu contains the locally modified filter implementation and scoped parallel rasterization of disjoint rows on Windows with upstream license texts. See sdk/notices/deckcraft/RC2B.md. Rust package license files are in sdk/notices/cargo.
- sdk/notices/libeot contains the modified libeot C sources, MPL 2.0 and PATENTS. The README there describes the original binary build. This source distribution compiles the helper directly. See [MPL 2.0](https://www.mozilla.org/en-US/MPL/2.0/).
- sdk/bin/fonts contains unmodified Source Han fonts with their own [OFL 1.1](https://openfontlicense.org/open-font-license-official-text/) texts. Font rights for user documents are outside this distribution.
- No FFmpeg binary or Windows runtime is supplied in this source archive. sdk/notices/media-runtime.json describes the reference FFmpeg build. Link dynamically and allow compatible replacement. Preserve rights to modify and debug the library. Review the actual build, licenses and corresponding sources before distributing binaries. See [FFmpeg](https://ffmpeg.org/legal.html) and [LGPL v3](https://spdx.org/licenses/LGPL-3.0-or-later.html). No codec patent clearance is implied.

In the integration ZIP, paths under sdk/ are relative to the package root. The matching upstream license texts are in notices/deckcraft and notices/craft-libs. See notices/ffmpeg for the reference runtime licensing terms. The source of the prior rc2b release is available at https://github.com/dinjufen/doc2frame/tree/v1.0.0-rc2b.

## Static PDF support (development tree)

The Windows integration ZIP includes doc2frame-pdfium.dll, the unmodified
pdfium.dll from [pypdfium2 5.16.1](https://pypi.org/project/pypdfium2/5.16.1/),
renamed to isolate SDK initialization from other PDFium deployments.
[PDFium 161.0.8216.0](https://pdfium.googlesource.com/pdfium/+/5f9b5daac01fad24c0d6604d120922ce10a7b910/)
is BSD-style licensed with additional third-party terms. Keep bin/pdfium-notices
with the DLL, including BUILD_LICENSES and the referenced shared texts.
The archive includes notices covering other build variants as well.
See tools/pdfium_runtime.py in the source tree for exact wheel and DLL hashes.
Python bindings are not loaded or shipped. The SDK's MIT license covers only
its original code. Do not redistribute local test documents or system fonts.
