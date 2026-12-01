/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/ScopeGuard.h>
#include <AK/kmalloc.h>
#include <AK/StringView.h>
#include <LibGfx/Bitmap.h>
#include <LibGfx/ImageFormats/ImageIOLoader.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

namespace Gfx {

struct ImageIOLoadingContext {
    AK_ALLOC_WITH_KMALLOC;

    CGImageSourceRef source { nullptr };
    IntSize size;

    ~ImageIOLoadingContext()
    {
        if (source)
            CFRelease(source);
    }
};

static bool starts_with(ReadonlyBytes bytes, size_t offset, StringView text)
{
    return bytes.size() >= offset + text.length() && StringView { bytes.slice(offset, text.length()) } == text;
}

static bool is_tiff(ReadonlyBytes bytes)
{
    // Little-endian "II*\0" or big-endian "MM\0*".
    return starts_with(bytes, 0, "II*\0"sv) || starts_with(bytes, 0, "MM\0*"sv);
}

static bool is_heif(ReadonlyBytes bytes)
{
    // An ISO base media file whose major brand is one of HEIF's. AVIF shares the container, and is claimed by the AVIF
    // decoder before this one is asked; ImageIO's own reading of the type is checked again below.
    if (!starts_with(bytes, 4, "ftyp"sv) || bytes.size() < 12)
        return false;
    auto brand = StringView { bytes.slice(8, 4) };
    for (auto heif_brand : { "heic"sv, "heix"sv, "heim"sv, "heis"sv, "hevc"sv, "hevx"sv, "hevm"sv, "hevs"sv, "mif1"sv, "msf1"sv })
        if (brand == heif_brand)
            return true;
    return false;
}

bool ImageIOImageDecoderPlugin::sniff(ReadonlyBytes bytes)
{
    return is_tiff(bytes) || is_heif(bytes);
}

static bool is_allowed_type(CFStringRef type)
{
    if (!type)
        return false;
    for (auto allowed : { CFSTR("public.heic"), CFSTR("public.heif"), CFSTR("public.heics"), CFSTR("public.tiff") }) {
        if (CFStringCompare(type, allowed, 0) == kCFCompareEqualTo)
            return true;
    }
    return false;
}

static Optional<int> integer_property(CFDictionaryRef properties, CFStringRef key)
{
    auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(properties, key));
    if (!value || CFGetTypeID(value) != CFNumberGetTypeID())
        return {};
    int result = 0;
    if (!CFNumberGetValue(value, kCFNumberIntType, &result))
        return {};
    return result;
}

ErrorOr<NonnullOwnPtr<ImageDecoderPlugin>> ImageIOImageDecoderPlugin::create(ReadonlyBytes bytes)
{
    auto context = TRY(try_make<ImageIOLoadingContext>());

    // The bytes outlive the plugin (the decoder holds them), so ImageIO reads them where they are.
    auto data = CFDataCreateWithBytesNoCopy(kCFAllocatorDefault, bytes.data(), static_cast<CFIndex>(bytes.size()), kCFAllocatorNull);
    if (!data)
        return Error::from_string_literal("ImageIO: Could not wrap the image data");
    ScopeGuard release_data = [&] { CFRelease(data); };

    context->source = CGImageSourceCreateWithData(data, nullptr);
    if (!context->source)
        return Error::from_string_literal("ImageIO: Could not read the image");
    if (!is_allowed_type(CGImageSourceGetType(context->source)))
        return Error::from_string_literal("ImageIO: Not a HEIF or TIFF image");
    if (CGImageSourceGetCount(context->source) < 1)
        return Error::from_string_literal("ImageIO: The image has no frames");

    auto properties = CGImageSourceCopyPropertiesAtIndex(context->source, 0, nullptr);
    if (!properties)
        return Error::from_string_literal("ImageIO: Could not read the image's properties");
    ScopeGuard release_properties = [&] { CFRelease(properties); };

    auto width = integer_property(properties, kCGImagePropertyPixelWidth);
    auto height = integer_property(properties, kCGImagePropertyPixelHeight);
    if (!width.has_value() || !height.has_value() || *width <= 0 || *height <= 0)
        return Error::from_string_literal("ImageIO: The image has no size");

    // Orientations 5 to 8 turn the image a quarter, which swaps its sides. The frame is drawn turned the same way.
    auto orientation = integer_property(properties, kCGImagePropertyOrientation).value_or(1);
    context->size = orientation >= 5 && orientation <= 8 ? IntSize { *height, *width } : IntSize { *width, *height };
    if (Bitmap::size_would_overflow(BitmapFormat::BGRA8888, context->size))
        return Error::from_string_literal("ImageIO: The image is too big");

    return adopt_nonnull_own_or_enomem(new (nothrow) ImageIOImageDecoderPlugin(move(context)));
}

ImageIOImageDecoderPlugin::ImageIOImageDecoderPlugin(NonnullOwnPtr<ImageIOLoadingContext> context)
    : m_context(move(context))
{
}

ImageIOImageDecoderPlugin::~ImageIOImageDecoderPlugin() = default;

IntSize ImageIOImageDecoderPlugin::size()
{
    return m_context->size;
}

ErrorOr<ImageFrameDescriptor> ImageIOImageDecoderPlugin::frame(size_t index, Optional<IntSize>)
{
    if (index != 0)
        return Error::from_string_literal("ImageIO: Only the first image is shown");

    // A "thumbnail" as big as the image itself is the full image with its orientation applied.
    auto max_side = max(m_context->size.width(), m_context->size.height());
    auto max_side_number = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &max_side);
    if (!max_side_number)
        return Error::from_string_literal("ImageIO: Out of memory");
    ScopeGuard release_number = [&] { CFRelease(max_side_number); };

    void const* keys[] = { kCGImageSourceCreateThumbnailFromImageAlways, kCGImageSourceCreateThumbnailWithTransform, kCGImageSourceThumbnailMaxPixelSize, kCGImageSourceShouldCacheImmediately };
    void const* values[] = { kCFBooleanTrue, kCFBooleanTrue, max_side_number, kCFBooleanTrue };
    auto options = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!options)
        return Error::from_string_literal("ImageIO: Out of memory");
    ScopeGuard release_options = [&] { CFRelease(options); };

    auto image = CGImageSourceCreateThumbnailAtIndex(m_context->source, 0, options);
    if (!image)
        return Error::from_string_literal("ImageIO: Could not decode the image");
    ScopeGuard release_image = [&] { CGImageRelease(image); };

    IntSize size { static_cast<int>(CGImageGetWidth(image)), static_cast<int>(CGImageGetHeight(image)) };
    auto bitmap = TRY(Bitmap::create(BitmapFormat::BGRA8888, AlphaType::Premultiplied, size));

    // Drawn into sRGB, so colors from a wider space (iPhone photos are Display P3) come out as other images do.
    auto color_space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!color_space)
        return Error::from_string_literal("ImageIO: Could not make a color space");
    ScopeGuard release_color_space = [&] { CGColorSpaceRelease(color_space); };

    // BGRA in memory is premultiplied ARGB read as little-endian 32-bit words.
    auto bitmap_info = static_cast<uint32_t>(kCGImageAlphaPremultipliedFirst) | static_cast<uint32_t>(kCGBitmapByteOrder32Little);
    auto drawing_context = CGBitmapContextCreate(bitmap->begin(), size.width(), size.height(), 8, bitmap->pitch(), color_space, bitmap_info);
    if (!drawing_context)
        return Error::from_string_literal("ImageIO: Could not draw the image");
    ScopeGuard release_drawing_context = [&] { CGContextRelease(drawing_context); };

    CGContextSetBlendMode(drawing_context, kCGBlendModeCopy);
    CGContextDrawImage(drawing_context, CGRectMake(0, 0, size.width(), size.height()), image);

    return ImageFrameDescriptor { bitmap, 0 };
}

}
