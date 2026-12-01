/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibGfx/ImageFormats/ImageDecoder.h>

namespace Gfx {

struct ImageIOLoadingContext;

// Decodes HEIC/HEIF and TIFF images with macOS's ImageIO, which other browsers on the Mac also rely on for these
// formats. ImageIO is asked for nothing else: an image of any other type is left to Ladybird's own decoders.
class ImageIOImageDecoderPlugin final : public ImageDecoderPlugin {
public:
    static bool sniff(ReadonlyBytes);
    static ErrorOr<NonnullOwnPtr<ImageDecoderPlugin>> create(ReadonlyBytes);

    virtual ~ImageIOImageDecoderPlugin() override;

    virtual IntSize size() override;
    virtual ErrorOr<ImageFrameDescriptor> frame(size_t index, Optional<IntSize> ideal_size = {}) override;

private:
    explicit ImageIOImageDecoderPlugin(NonnullOwnPtr<ImageIOLoadingContext>);

    NonnullOwnPtr<ImageIOLoadingContext> m_context;
};

}
