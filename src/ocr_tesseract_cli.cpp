#include "secretsimage/ocr.hpp"

#include <QElapsedTimer>
#include <QProcess>
#include <QProcessEnvironment>
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <shlobj.h>
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace secretsimage {
namespace {

// Qt starts the absolute program directly. The screenshot and the recognized
// words travel exclusively through anonymous pipes.
Result<std::string> run_ocr(const std::filesystem::path &executable, const QStringList &arguments,
                            std::span<const std::uint8_t> input, int timeout_ms) {
    QProcess process;
    process.setProgram(QString::fromStdU16String(executable.u16string()));
    process.setArguments(arguments);
    process.setWorkingDirectory(QString::fromStdU16String(executable.parent_path().u16string()));
    process.setStandardErrorFile(QProcess::nullDevice());
    QProcessEnvironment env;
#ifdef _WIN32
    env.insert("SystemRoot", qEnvironmentVariable("SystemRoot"));
    env.insert("PATH", qEnvironmentVariable("SystemRoot") + "/System32");
#else
    env.insert("PATH", "/usr/bin:/bin");
#endif
    env.insert("LC_ALL", "C");
    env.insert("OMP_THREAD_LIMIT", "2");
    process.setProcessEnvironment(env);
    QElapsedTimer timer;
    timer.start();
    process.start();
    if (!process.waitForStarted(std::min(timeout_ms, 5000)))
        return failure(ErrorCode::kOcrUnavailable, "cannot start the configured OCR engine");
    const auto stop = [&process] {
        process.kill();
        process.waitForFinished(5000);
    };
    if (!input.empty() &&
        process.write(reinterpret_cast<const char *>(input.data()),
                      static_cast<qint64>(input.size())) != static_cast<qint64>(input.size())) {
        stop();
        return failure(ErrorCode::kOcrFailed, "failed to deliver image to OCR");
    }
    process.closeWriteChannel();
    std::string output;
    constexpr qsizetype max_output = 8 * 1024 * 1024;
    while (true) {
        const QByteArray chunk = process.readAllStandardOutput();
        if (output.size() + static_cast<std::size_t>(chunk.size()) >
            static_cast<std::size_t>(max_output)) {
            stop();
            return failure(ErrorCode::kIndeterminate, "OCR output exceeded the analysis budget");
        }
        output.append(chunk.constData(), static_cast<std::size_t>(chunk.size()));
        if (process.state() == QProcess::NotRunning)
            break;
        if (timer.elapsed() >= timeout_ms) {
            stop();
            return failure(ErrorCode::kIndeterminate, "OCR deadline exceeded");
        }
        process.waitForReadyRead(50);
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return failure(ErrorCode::kOcrFailed, "OCR process failed");
    return output;
}

[[nodiscard]] std::vector<std::string> split_tabs(const std::string& line) {
    std::vector<std::string> fields;
    std::size_t begin = 0;
    for (std::size_t i = 0; i <= line.size(); ++i) {
        if (i == line.size() || line[i] == '\t') {
            fields.push_back(line.substr(begin, i - begin));
            begin = i + 1;
        }
    }
    return fields;
}

[[nodiscard]] int parse_int(const std::string& text) noexcept {
    int value = -1;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() ? value : -1;
}

[[nodiscard]] float parse_float(const std::string& text) noexcept {
    return static_cast<float>(std::atof(text.c_str()));
}

// Nearest-neighbor upscale. Screenshots are synthetic, sharply rendered
// content: nearest neighbor keeps glyph edges crisp instead of blurring
// them, which is what the OCR binarizer wants.
[[nodiscard]] Image upscale_nearest(const Image& image, int factor) {
    Image scaled(image.width() * factor, image.height() * factor);
    const auto source = image.pixels();
    auto target = scaled.pixels();
    const std::size_t source_stride = static_cast<std::size_t>(image.width()) * 4U;
    const std::size_t target_stride = static_cast<std::size_t>(scaled.width()) * 4U;
    for (int y = 0; y < image.height(); ++y) {
        const std::uint8_t* source_row = source.data() + static_cast<std::size_t>(y) * source_stride;
        for (int band = 0; band < factor; ++band) {
            std::uint8_t* target_row =
                target.data() + static_cast<std::size_t>(y * factor + band) * target_stride;
            for (int x = 0; x < image.width(); ++x) {
                const std::uint8_t* pixel = source_row + static_cast<std::size_t>(x) * 4U;
                for (int dx = 0; dx < factor; ++dx) {
                    std::uint8_t* out =
                        target_row + static_cast<std::size_t>(x * factor + dx) * 4U;
                    out[0] = pixel[0];
                    out[1] = pixel[1];
                    out[2] = pixel[2];
                    out[3] = pixel[3];
                }
            }
        }
    }
    return scaled;
}

[[nodiscard]] std::filesystem::path standard_candidate(const std::filesystem::path& root) {
#if defined(_WIN32)
    return root / "Tesseract-OCR" / "tesseract.exe";
#else
    return root / "bin" / "tesseract";
#endif
}

// Standard installations only. An explicit absolute override is available for
// custom or per-user installs; a project directory is never searched.
[[nodiscard]] std::vector<std::filesystem::path> standard_tesseract_roots() {
#ifdef _WIN32
    std::vector<std::filesystem::path> roots;
    for (const auto *id : {&FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86}) {
        PWSTR path = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &path)))
            roots.emplace_back(path);
        CoTaskMemFree(path);
    }
    return roots;
#else
    return {"/usr/local", "/opt/homebrew", "/usr"};
#endif
}

bool responds_to_version(const std::filesystem::path &executable) {
    if (!executable.is_absolute())
        return false;
    auto version = run_ocr(executable, {"--version"}, {}, 5000);
    return version && version->starts_with("tesseract ");
}

[[nodiscard]] int clamp_upscale_factor(const Image& image, int requested) noexcept {
    int factor = std::clamp(requested, 1, 4);
    while (factor > 1) {
        const auto pixels = static_cast<std::int64_t>(image.width()) * factor *
                            static_cast<std::int64_t>(image.height()) * factor;
        if (pixels <= Image::max_pixels && image.width() <= 32768 / factor &&
            image.height() <= 32768 / factor)
            break; // keep temp images and OCR time bounded
        --factor;
    }
    return factor;
}

}  // namespace

TesseractCliOcrEngine::TesseractCliOcrEngine(std::filesystem::path executable)
    : executable_(std::move(executable)) {
    // The plain "tesseract" default resolves through the documented
    // environment override so every construction site behaves the same.
    if (executable_ == std::filesystem::path("tesseract")) {
        const auto override_path = qEnvironmentVariable("SECRETSIMAGE_TESSERACT");
        if (!override_path.isEmpty())
            executable_ = std::filesystem::path(override_path.toStdU16String());
    }
}

std::filesystem::path find_standard_tesseract(const std::vector<std::filesystem::path>& roots) {
    for (const std::filesystem::path& root : roots) {
        if (root.empty()) continue;
        const std::filesystem::path candidate = standard_candidate(root);
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

bool TesseractCliOcrEngine::is_available() {
    if (available_cached_ >= 0) return available_cached_ == 1;
    bool available = false;
    if (executable_ == "tesseract") {
        for (const auto &root : standard_tesseract_roots()) {
            const auto candidate = find_standard_tesseract({root});
            if (!candidate.empty() && responds_to_version(candidate)) {
                executable_ = candidate;
                available = true;
                break;
            }
        }
    } else {
        available = responds_to_version(executable_);
    }
    available_cached_ = available ? 1 : 0;
    return available;
}

Result<OcrResult> TesseractCliOcrEngine::recognize(const Image& image, const OcrOptions& options) {
    if (image.empty()) {
        return failure(ErrorCode::kInvalidArgument, "OCR requires a non-empty image");
    }
    if (!is_available()) {
        return failure(
            ErrorCode::kOcrUnavailable,
            "tesseract executable was not found or did not run: " + executable_.string() +
                " (install Tesseract OCR or set "
                "SECRETSIMAGE_TESSERACT to its full path)");
    }
    if (options.language.empty() || options.language.size() > 32 ||
        options.language.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_+") !=
            std::string::npos) {
        return failure(ErrorCode::kInvalidArgument, "invalid OCR language option");
    }

    const int factor = clamp_upscale_factor(image, options.upscale_factor);
    const auto encoded = factor > 1 ? upscale_nearest(image, factor).encode(ImageFormat::kPng)
                                    : image.encode(ImageFormat::kPng);
    if (!encoded)
        return std::unexpected(encoded.error());
    const QStringList args{
        "stdin", "stdout",
        "--psm", QString::number(std::clamp(options.page_segmentation_mode, 0, 13)),
        "-l",    QString::fromStdString(options.language),
        "-c",    "tessedit_create_tsv=1"};
    const auto now = std::chrono::steady_clock::now();
    if (now >= options.deadline)
        return failure(ErrorCode::kIndeterminate, "document OCR deadline exceeded");
    const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::min(options.deadline, now + std::chrono::seconds(30)) - now)
                               .count();
    auto tsv = run_ocr(executable_, args, *encoded, static_cast<int>(remaining));
    if (!tsv)
        return std::unexpected(tsv.error());
    auto result = parse_tesseract_tsv(*tsv, image.width() * factor, image.height() * factor);
    if (result && factor > 1) {
        result->image_width = image.width();
        result->image_height = image.height();
        for (OcrWord& word : result->words) {
            const int right = (word.box.right() + factor - 1) / factor;
            const int bottom = (word.box.bottom() + factor - 1) / factor;
            word.box.x /= factor;
            word.box.y /= factor;
            word.box.width = right - word.box.x;
            word.box.height = bottom - word.box.y;
        }
    }
    return result;
}

Result<OcrResult> parse_tesseract_tsv(const std::string& tsv, int image_width, int image_height) {
    OcrResult result;
    result.image_width = image_width;
    result.image_height = image_height;
    std::istringstream input(tsv);
    std::string line;
    if (!std::getline(input, line)) {
        return failure(ErrorCode::kOcrFailed, "empty TSV output from OCR engine");
    }
    const std::vector<std::string> header = split_tabs(line);
    auto column = [&header](const char* name) -> int {
        for (std::size_t i = 0; i < header.size(); ++i) {
            std::string field = header[i];
            if (!field.empty() && field.back() == '\r') field.pop_back();
            if (field == name) return static_cast<int>(i);
        }
        return -1;
    };
    const int c_level = column("level");
    const int c_block = column("block_num");
    const int c_par = column("par_num");
    const int c_line = column("line_num");
    const int c_left = column("left");
    const int c_top = column("top");
    const int c_width = column("width");
    const int c_height = column("height");
    const int c_conf = column("conf");
    const int c_text = column("text");
    if (c_level < 0 || c_left < 0 || c_top < 0 || c_width < 0 || c_height < 0 || c_text < 0) {
        return failure(ErrorCode::kOcrFailed, "unexpected TSV header from OCR engine");
    }
    auto field = [](const std::vector<std::string>& fields, int index) -> std::string {
        if (index < 0 || static_cast<std::size_t>(index) >= fields.size()) return {};
        std::string value = fields[static_cast<std::size_t>(index)];
        if (!value.empty() && value.back() == '\r') value.pop_back();
        return value;
    };
    while (std::getline(input, line)) {
        if (line.size() > 16384)
            return failure(ErrorCode::kIndeterminate, "oversized OCR row");
        if (line.empty() || line == "\r")
            continue;
        const std::vector<std::string> fields = split_tabs(line);
        const int level = parse_int(field(fields, c_level));
        if (level < 1 || level > 5 || fields.size() < header.size())
            return failure(ErrorCode::kIndeterminate, "incomplete OCR row");
        if (level != 5)
            continue; // 5 = word level
        std::string text = field(fields, c_text);
        if (text.empty()) continue;
        OcrWord word;
        word.text = std::move(text);
        word.box = Box{parse_int(field(fields, c_left)), parse_int(field(fields, c_top)),
                       parse_int(field(fields, c_width)), parse_int(field(fields, c_height))};
        word.confidence = c_conf >= 0 ? parse_float(field(fields, c_conf)) : -1.0F;
        word.block = parse_int(field(fields, c_block));
        word.paragraph = parse_int(field(fields, c_par));
        word.line = parse_int(field(fields, c_line));
        if (word.box.empty() || word.box.x < 0 || word.box.y < 0 ||
            static_cast<std::int64_t>(word.box.x) + word.box.width > image_width ||
            static_cast<std::int64_t>(word.box.y) + word.box.height > image_height ||
            word.text.size() > 4096 || result.words.size() >= 50000)
            return failure(ErrorCode::kIndeterminate, "invalid or oversized OCR result");
        result.words.push_back(std::move(word));
    }
    return result;
}

std::unique_ptr<IOcrEngine> make_default_ocr_engine() {
    return std::make_unique<TesseractCliOcrEngine>();
}

}  // namespace secretsimage
