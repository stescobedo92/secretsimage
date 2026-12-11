#include "secretsimage/image.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "secretsimage/files.hpp"
#include "secretsimage/sha256.hpp"
#include "stb_image.h"
#include "stb_image_write.h"

namespace secretsimage {
namespace {

constexpr std::size_t kChannels = 4;
using Bytes = std::span<const std::uint8_t>;

bool starts_with(Bytes bytes, std::string_view value) {
    return bytes.size() >= value.size() &&
           std::memcmp(bytes.data(), value.data(), value.size()) == 0;
}

// Indicate whether every part of the original is represented by the decoded pixels.
Result<bool> inspect_png(Bytes bytes) {
    bool visible_only = true;
    for (std::size_t pos = 8; bytes.size() - pos >= 12;) {
        std::size_t length = 0;
        for (unsigned i = 0; i < 4; ++i)
            length = (length << 8) | bytes[pos + i];
        if (length > bytes.size() - pos - 12)
            break;
        const std::string_view type(reinterpret_cast<const char *>(bytes.data() + pos + 4), 4);
        pos += length + 12;
        if (type == "acTL" || type == "fcTL" || type == "fdAT")
            return failure(ErrorCode::kIndeterminate, "animated PNG requires review");
        if (type == "IEND") {
            if (length == 0 && pos == bytes.size())
                return visible_only;
            break;
        }
        if (type != "IHDR" && type != "IDAT" && type != "PLTE" && type != "tRNS")
            visible_only = false;
    }
    return failure(ErrorCode::kDecodeError, "incomplete PNG or extra data after the image");
}

Result<bool> inspect_jpeg(Bytes bytes) {
    bool entropy = false, visible_only = true;
    std::size_t pos = 2;
    while (pos < bytes.size()) {
        if (entropy) {
            while (pos < bytes.size() && bytes[pos] != 0xff)
                ++pos;
        }
        if (pos == bytes.size() || bytes[pos] != 0xff)
            break;
        while (pos < bytes.size() && bytes[pos] == 0xff)
            ++pos;
        if (pos == bytes.size())
            break;
        const auto marker = bytes[pos++];
        if (entropy && (marker == 0 || (marker >= 0xd0 && marker <= 0xd7)))
            continue;
        entropy = false;
        if (marker == 0xd9) {
            if (pos == bytes.size())
                return visible_only;
            return failure(ErrorCode::kIndeterminate, "extra data after the JPEG image");
        }
        if (marker == 1)
            continue;
        if (marker == 0 || (marker >= 0xd0 && marker <= 0xd8) || bytes.size() - pos < 2)
            break;
        const auto length = static_cast<std::size_t>(bytes[pos] * 256 + bytes[pos + 1]);
        if (length < 2 || length > bytes.size() - pos)
            break;
        const auto segment = bytes.subspan(pos + 2, length - 2);
        if (marker == 0xe2 && starts_with(segment, std::string_view("MPF\0", 4)))
            return failure(ErrorCode::kIndeterminate, "multi-picture JPEG requires review");
        if (marker == 0xfe || (marker >= 0xe0 && marker <= 0xef)) {
            const bool simple_jfif = marker == 0xe0 && segment.size() == 14 &&
                                     starts_with(segment, std::string_view("JFIF\0", 5)) &&
                                     segment[12] == 0 && segment[13] == 0;
            visible_only &= simple_jfif;
        }
        pos += length;
        entropy = marker == 0xda;
    }
    return failure(ErrorCode::kDecodeError, "incomplete JPEG container");
}

Result<Image> image_from_stb(unsigned char* decoded, int width, int height) {
    if (decoded == nullptr || width <= 0 || height <= 0) {
        if (decoded != nullptr) stbi_image_free(decoded);
        return failure(ErrorCode::kDecodeError, "could not decode the image pixels");
    }
    const auto pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (!Image::valid_size(width, height)) {
        stbi_image_free(decoded);
        return failure(ErrorCode::kDecodeError, "image exceeds the maximum supported size");
    }
    Image image(width, height);
    std::memcpy(image.pixels().data(), decoded, pixel_count * kChannels);
    stbi_image_free(decoded);
    return image;
}

void write_to_vector(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<std::uint8_t>*>(context);
    const auto* first = static_cast<const std::uint8_t*>(data);
    out->insert(out->end(), first, first + static_cast<std::size_t>(size));
}

std::string lowercase_extension(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return ext;
}

}  // namespace

Image::Image(int width, int height, Color fill) : width_(width), height_(height) {
    if (width_ <= 0 || height_ <= 0) {
        width_ = 0;
        height_ = 0;
        return;
    }
    if (!valid_size(width_, height_))
        throw std::length_error("image exceeds the pixel budget");
    pixels_.resize(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) *
                   kChannels);
    for (std::size_t i = 0; i + 3 < pixels_.size(); i += kChannels) {
        pixels_[i] = fill.r;
        pixels_[i + 1] = fill.g;
        pixels_[i + 2] = fill.b;
        pixels_[i + 3] = fill.a;
    }
}

Result<Image> Image::load_file(const std::filesystem::path &path,
                               OriginalImageInspection *inspection) {
    auto bytes = read_bytes(path, max_encoded_bytes);
    if (!bytes)
        return std::unexpected(bytes.error());
    return decode(*bytes, inspection);
}

Result<Image> Image::decode(std::span<const std::uint8_t> encoded,
                            OriginalImageInspection *inspection) {
    if (encoded.empty() || encoded.size() > max_encoded_bytes) {
        return failure(ErrorCode::kDecodeError, "encoded image data is empty or too large");
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    const bool png = starts_with(encoded, "\x89PNG\r\n\x1a\n");
    const bool jpeg = starts_with(encoded, "\xff\xd8");
    auto inspected = png    ? inspect_png(encoded)
                     : jpeg ? inspect_jpeg(encoded)
                            : Result<bool>{false};
    if (!inspected)
        return std::unexpected(inspected.error());
    if (!stbi_info_from_memory(encoded.data(), static_cast<int>(encoded.size()), &width, &height,
                               &channels) ||
        !valid_size(width, height)) {
        return failure(ErrorCode::kDecodeError,
                       "expected a bounded, single-frame PNG, JPEG or BMP");
    }
    unsigned char* decoded =
        stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()), &width, &height,
                              &channels, static_cast<int>(kChannels));
    auto image = image_from_stb(decoded, width, height);
    if (!image || !inspection)
        return image;
    inspection->complete = *inspected;
    if (inspection->require_canonical || (!png && !jpeg)) {
        // Re-encoding an opaque lossless image proves the published bytes contain only
        // the approved raster. JPEG encoding is lossy and cannot establish that property.
        inspection->complete = false;
        if (!jpeg) {
            auto canonical = image->encode(png ? ImageFormat::kPng : ImageFormat::kBmp);
            inspection->complete = canonical && std::ranges::equal(*canonical, encoded);
        }
    }
    for (std::size_t i = 3; inspection->complete && i < image->pixels().size(); i += 4)
        inspection->complete = image->pixels()[i] == 255;
    return image;
}

Result<std::vector<std::uint8_t>> Image::encode(ImageFormat format, int jpeg_quality) const {
    if (empty()) {
        return failure(ErrorCode::kEncodeError, "cannot encode an empty image");
    }
    std::vector<std::uint8_t> out;
    out.reserve(pixels_.size() / 4U);
    const int stride = width_ * static_cast<int>(kChannels);
    int ok = 0;
    switch (format) {
        case ImageFormat::kPng:
            ok = stbi_write_png_to_func(&write_to_vector, &out, width_, height_,
                                        static_cast<int>(kChannels), pixels_.data(), stride);
            break;
        case ImageFormat::kJpeg:
            ok = stbi_write_jpg_to_func(&write_to_vector, &out, width_, height_,
                                        static_cast<int>(kChannels), pixels_.data(),
                                        std::clamp(jpeg_quality, 1, 100));
            break;
        case ImageFormat::kBmp:
            ok = stbi_write_bmp_to_func(&write_to_vector, &out, width_, height_,
                                        static_cast<int>(kChannels), pixels_.data());
            break;
    }
    if (ok == 0 || out.empty()) {
        return failure(ErrorCode::kEncodeError, "image encode failed");
    }
    return out;
}

Result<void> Image::save_file(const std::filesystem::path &path, int jpeg_quality,
                              std::string *written_sha256) const {
    auto encoded = encode(format_from_extension(path), jpeg_quality);
    if (!encoded) return std::unexpected(encoded.error());

    StagedOutput output(path);
    if (auto opened = output.open(); !opened)
        return opened;
    if (auto written = output.write(*encoded); !written)
        return written;
    auto published = output.commit();
    if (published && written_sha256)
        *written_sha256 = sha256_hex(*encoded);
    return published;
}

void Image::flatten_on_white() noexcept {
    for (std::size_t i = 0; i < pixels_.size(); i += 4) {
        const unsigned alpha = pixels_[i + 3];
        if (alpha == 255)
            continue;
        for (std::size_t channel = i; channel < i + 3; ++channel)
            pixels_[channel] = static_cast<std::uint8_t>(
                (pixels_[channel] * alpha + 255U * (255U - alpha) + 127U) / 255U);
        pixels_[i + 3] = 255;
    }
}

Color Image::pixel_at(int x, int y) const noexcept {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return Color{};
    const auto offset =
        (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)) *
        kChannels;
    return Color{pixels_[offset], pixels_[offset + 1], pixels_[offset + 2], pixels_[offset + 3]};
}

void Image::set_pixel(int x, int y, Color color) noexcept {
    if (x < 0 || y < 0 || x >= width_ || y >= height_) return;
    const auto offset =
        (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)) *
        kChannels;
    pixels_[offset] = color.r;
    pixels_[offset + 1] = color.g;
    pixels_[offset + 2] = color.b;
    pixels_[offset + 3] = color.a;
}

Box Image::fill_box(Box box, Color color) noexcept {
    const int x0 = std::clamp(box.x, 0, width_);
    const int y0 = std::clamp(box.y, 0, height_);
    const int x1 = std::clamp(box.right(), 0, width_);
    const int y1 = std::clamp(box.bottom(), 0, height_);
    if (x1 <= x0 || y1 <= y0) return Box{};
    for (int y = y0; y < y1; ++y) {
        auto offset =
            (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x0)) *
            kChannels;
        for (int x = x0; x < x1; ++x) {
            pixels_[offset] = color.r;
            pixels_[offset + 1] = color.g;
            pixels_[offset + 2] = color.b;
            pixels_[offset + 3] = color.a;
            offset += kChannels;
        }
    }
    return Box{x0, y0, x1 - x0, y1 - y0};
}

bool Image::is_solid(Box box, Color color) const noexcept {
    const int x0 = std::clamp(box.x, 0, width_);
    const int y0 = std::clamp(box.y, 0, height_);
    const int x1 = std::clamp(box.right(), 0, width_);
    const int y1 = std::clamp(box.bottom(), 0, height_);
    if (x1 <= x0 || y1 <= y0) return false;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (!(pixel_at(x, y) == color)) return false;
        }
    }
    return true;
}

ImageFormat format_from_extension(const std::filesystem::path& path) noexcept {
    const std::string ext = lowercase_extension(path);
    if (ext == ".jpg" || ext == ".jpeg") return ImageFormat::kJpeg;
    if (ext == ".bmp") return ImageFormat::kBmp;
    return ImageFormat::kPng;  // lossless default: redaction must survive re-encoding exactly
}

}  // namespace secretsimage
