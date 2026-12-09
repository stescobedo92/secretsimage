#include "secretsimage/document.hpp"
#include "secretsimage/files.hpp"

#include <QBuffer>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfWriter>
#include <cmath>
#include <cstring>

namespace secretsimage {
Result<Image> from_qimage(const QImage &source) {
    if (!Image::valid_size(source.width(), source.height()))
        return failure(ErrorCode::kDecodeError, "invalid raster dimensions");
    const QImage rgba = source.convertToFormat(QImage::Format_RGBA8888);
    if (rgba.isNull())
        return failure(ErrorCode::kDecodeError, "raster conversion failed");
    Image image(rgba.width(), rgba.height());
    const auto stride = static_cast<std::size_t>(rgba.width()) * 4;
    for (int y = 0; y < rgba.height(); ++y)
        std::memcpy(image.pixels().data() + static_cast<std::size_t>(y) * stride,
                    rgba.constScanLine(y), stride);
    image.flatten_on_white();
    return image;
}
QImage to_qimage(const Image &image) {
    return QImage(image.pixels().data(), image.width(), image.height(), image.width() * 4,
                  QImage::Format_RGBA8888)
        .copy();
}

Result<int> redact_pdf(const Path &input, const Path &output, IOcrEngine &engine,
                       const PipelineOptions &options) {
    if (auto paths = validate_destinations({input}, {output}); !paths)
        return std::unexpected(paths.error());
    auto bytes = read_bytes(input, Image::max_encoded_bytes);
    if (!bytes)
        return std::unexpected(bytes.error());
    QBuffer buffer;
    buffer.setData(QByteArray::fromRawData(reinterpret_cast<const char *>(bytes->data()),
                                           static_cast<qsizetype>(bytes->size())));
    buffer.open(QIODevice::ReadOnly);
    QPdfDocument source(nullptr);
    source.load(&buffer);
    const int pages = source.pageCount();
    if (source.status() != QPdfDocument::Status::Ready || pages <= 0 || pages > 200)
        return failure(ErrorCode::kDecodeError,
                       "PDF must be readable, unlocked and contain 1 to 200 pages");
    StagedOutput stage(output);
    if (auto open = stage.open(); !open)
        return std::unexpected(open.error());
    {
        QPdfWriter writer(stage.device());
        writer.setResolution(144);
        writer.setCreator("secretsimage");
        QPainter painter;
        std::int64_t total_pixels = 0;
        for (int page = 0; page < pages; ++page) {
            const QSizeF points = source.pagePointSize(page);
            if (!points.isValid() || !std::isfinite(points.width()) ||
                !std::isfinite(points.height()) || points.width() > 16384 ||
                points.height() > 16384)
                return failure(ErrorCode::kDecodeError, "invalid PDF page geometry");
            const QSize pixels(static_cast<int>(std::ceil(points.width() * 2)),
                               static_cast<int>(std::ceil(points.height() * 2)));
            total_pixels += static_cast<std::int64_t>(pixels.width()) * pixels.height();
            if (!Image::valid_size(pixels.width(), pixels.height()) || total_pixels > 200'000'000)
                return failure(ErrorCode::kDecodeError, "PDF exceeds the raster budget");
            auto image = from_qimage(source.render(page, pixels));
            if (!image)
                return std::unexpected(image.error());
            if (auto result = redact_with_ocr(*image, engine, options); !result)
                return failure(result.error().code,
                               "page " + std::to_string(page + 1) + ": " + result.error().message);
            QPageLayout layout(QPageSize(points, QPageSize::Point, {}, QPageSize::ExactMatch),
                               QPageLayout::Portrait, {}, QPageLayout::Point);
            layout.setMode(QPageLayout::FullPageMode);
            if (!writer.setPageLayout(layout) ||
                (page == 0 ? !painter.begin(&writer) : !writer.newPage()))
                return failure(ErrorCode::kEncodeError, "cannot create PDF page");
            painter.setRenderHint(QPainter::LosslessImageRendering);
            painter.drawImage(QRect(0, 0, writer.width(), writer.height()), to_qimage(*image));
        }
        if (!painter.end())
            return failure(ErrorCode::kEncodeError, "failed to finalize PDF");
    }
    if (auto commit = stage.commit(); !commit)
        return std::unexpected(commit.error());
    return pages;
}
} // namespace secretsimage
