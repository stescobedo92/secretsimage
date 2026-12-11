#pragma once

#include "secretsimage/pipeline.hpp"
#include <QImage>

namespace secretsimage {
Result<Image> from_qimage(const QImage &source);
QImage to_qimage(const Image &image);
bool limit_pdf_renderer();
int stream_pdf_pages(const std::filesystem::path &input);
Result<int> redact_pdf(const std::filesystem::path &input, const std::filesystem::path &output,
                       IOcrEngine &engine, const PipelineOptions &options = {});
} // namespace secretsimage
