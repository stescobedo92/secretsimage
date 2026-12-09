#include "secretsimage/pipeline.hpp"

#include "secretsimage/files.hpp"
#include <ReadBarcode.h>
#include <chrono>
#include <regex>
#include <vector>

#include "secretsimage/audit.hpp"
#include "secretsimage/sha256.hpp"
#include "secretsimage/version.hpp"

namespace secretsimage {
namespace {

[[nodiscard]] long long elapsed_ms_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - start)
        .count();
}

Result<std::vector<Finding>> machine_codes(const Image &image) {
    std::vector<Finding> findings;
    ZXing::ImageView view(image.pixels().data(), image.width(), image.height(),
                          ZXing::ImageFormat::RGBA);
    auto codes = ZXing::ReadBarcodes(view, ZXing::ReaderOptions().setMaxNumberOfSymbols(255));
    if (codes.size() >= 255)
        return failure(ErrorCode::kIndeterminate, "barcode budget exhausted");
    for (const auto &code : codes) {
        if (!code.isValid())
            continue;
        int left = image.width(), top = image.height(), right = 0, bottom = 0;
        for (const auto &point : code.position()) {
            left = std::min(left, point.x);
            top = std::min(top, point.y);
            right = std::max(right, point.x);
            bottom = std::max(bottom, point.y);
        }
        const auto kind = code.symbology() == ZXing::BarcodeFormat::QRCode ? SecretKind::kQrCode
                                                                           : SecretKind::kBarcode;
        findings.push_back({kind, {left, top, right - left + 1, bottom - top + 1}, 0});
    }
    return findings;
}

}  // namespace

PipelineResult redact_with_words(Image& image, const OcrResult& ocr, const PipelineOptions& options) {
    // Embedders that supply their own words use the same policy and barcode
    // checks as file, PDF and clipboard callers.
    class SuppliedWords final : public IOcrEngine {
      public:
        explicit SuppliedWords(const OcrResult &words) : words_(words) {}
        Result<OcrResult> recognize(const Image &, const OcrOptions &) override { return words_; }
        std::string name() const override { return "supplied"; }

      private:
        const OcrResult &words_;
    } engine(ocr);
    auto single = options;
    single.ocr.upscale_factor = 1;
    auto result = redact_with_ocr(image, engine, single);
    if (!result)
        throw std::runtime_error(result.error().message);
    return std::move(*result);
}

Result<std::vector<Finding>> detect_with_ocr(const Image &image, IOcrEngine &ocr_engine,
                                             const PipelineOptions &options,
                                             bool *needs_text_review) {
    for (std::size_t i = 3; i < image.pixels().size(); i += 4) {
        if (image.pixels()[i] == 255)
            continue;
        Image opaque = image;
        opaque.flatten_on_white();
        return detect_with_ocr(opaque, ocr_engine, options, needs_text_review);
    }
    std::vector<int> scales{1};
    if (options.ocr.upscale_factor > 1) scales.push_back(options.ocr.upscale_factor);
    auto codes = machine_codes(image);
    if (!codes)
        return std::unexpected(codes.error());
    std::vector<Finding> merged = std::move(*codes);
    bool saw_words = false;
    for (int scale : scales) {
        OcrOptions ocr_options = options.ocr;
        ocr_options.upscale_factor = scale;
        auto ocr = ocr_engine.recognize(image, ocr_options);
        if (!ocr) return std::unexpected(ocr.error());
        ocr->image_width = image.width();
        ocr->image_height = image.height();
        saw_words = saw_words || !ocr->words.empty();
        try {
            auto pass = detect_secrets(*ocr, options.detector);
            merged.insert(merged.end(), pass.begin(), pass.end());
        } catch (const std::regex_error &) {
            return failure(ErrorCode::kIndeterminate, "a detection rule could not complete");
        } catch (const std::length_error &) {
            return failure(ErrorCode::kIndeterminate, "analysis budget exceeded");
        }
    }
    if (needs_text_review)
        *needs_text_review = options.require_text && !saw_words;
    if (!needs_text_review && options.require_text && !saw_words)
        return failure(ErrorCode::kIndeterminate, "expected text but OCR recognized no words");
    if (std::any_of(merged.begin(), merged.end(), [](const Finding &hit) {
            return hit.kind == SecretKind::kIncompletePrivateKey;
        }))
        return failure(ErrorCode::kIndeterminate, "incomplete private-key block requires review");
    if (merged.size() > 4096)
        return failure(ErrorCode::kIndeterminate, "too many regions to analyze");
    return dedupe_findings(std::move(merged));
}

Result<PipelineResult> redact_with_ocr(Image &image, IOcrEngine &ocr_engine,
                                       const PipelineOptions &options, bool *needs_text_review) {
    const auto start = std::chrono::steady_clock::now();
    auto findings = detect_with_ocr(image, ocr_engine, options, needs_text_review);
    if (!findings) return std::unexpected(findings.error());
    PipelineResult result;
    image.flatten_on_white();
    result.findings = std::move(*findings);
    result.painted_boxes = redact_image(image, result.findings, options.redaction);
    result.elapsed_ms = elapsed_ms_since(start);
    return result;
}

Result<PipelineResult> redact_file(const std::filesystem::path& input_path,
                                   const std::filesystem::path& output_path,
                                   const std::filesystem::path& report_path,
                                   IOcrEngine& ocr_engine, const PipelineOptions& options) {
    std::vector<Path> outputs{output_path};
    if (!report_path.empty())
        outputs.push_back(report_path);
    if (auto check = validate_destinations({input_path}, outputs); !check)
        return std::unexpected(check.error());
    auto input_bytes = read_bytes(input_path, Image::max_encoded_bytes);
    if (!input_bytes) return std::unexpected(input_bytes.error());
    auto image = Image::decode(*input_bytes);
    if (!image) return std::unexpected(image.error());

    const std::string input_hash = sha256_hex(*input_bytes);
    const int width = image->width();
    const int height = image->height();

    auto result = redact_with_ocr(*image, ocr_engine, options);
    if (!result) return std::unexpected(result.error());

    auto encoded = image->encode(format_from_extension(output_path));
    if (!encoded) return std::unexpected(encoded.error());
    StagedOutput output(output_path);
    if (auto open = output.open(); !open)
        return std::unexpected(open.error());
    if (auto written = output.write(*encoded); !written)
        return std::unexpected(written.error());

    StagedOutput report(report_path);
    if (!report_path.empty()) {
        AuditRecord record;
        record.tool_version = kVersion;
        record.timestamp_utc = utc_now_iso8601();
        record.source = "file";
        record.input_label = input_path.filename().string();
        record.output_label = output_path.filename().string();
        record.image_width = width;
        record.image_height = height;
        record.input_sha256 = input_hash;
        record.output_sha256 = sha256_hex(*encoded);
        record.elapsed_ms = result->elapsed_ms;
        record.findings = result->findings;
        record.painted_boxes = result->painted_boxes;
        const auto json = audit_to_json(record);
        if (auto opened = report.open(); !opened)
            return std::unexpected(opened.error());
        if (auto written =
                report.write({reinterpret_cast<const std::uint8_t *>(json.data()), json.size()});
            !written)
            return std::unexpected(written.error());
    }
    if (auto commit = output.commit(); !commit)
        return std::unexpected(commit.error());
    if (!report_path.empty()) {
        if (auto commit = report.commit(); !commit)
            return failure(ErrorCode::kIoError,
                           "protected image saved but the audit could not be published");
    }
    return result;
}

}  // namespace secretsimage
