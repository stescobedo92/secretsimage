// secretsimage command line interface.
//
// Exit codes: 0 success, 1 error, 2 sensitive content, 3 incomplete analysis.
#include "desktop.hpp"
#include "secretsimage/document.hpp"
#include "secretsimage/files.hpp"
#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <array>
#include <filesystem>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "secretsimage/clipboard.hpp"
#include "secretsimage/ocr.hpp"
#include "secretsimage/pipeline.hpp"
#include "secretsimage/version.hpp"

namespace {

namespace fs = std::filesystem;
using namespace secretsimage;  // NOLINT(google-build-using-namespace) -- single-file app

void print_usage(std::ostream& out) {
    out << "secretsimage " << kVersion
        << " -- automatic redaction of secrets in screenshots\n"
           "\n"
           "Usage:\n"
           "  secretsimage redact <input...> -o <output> [--report <path>] [--fail-on-secret]\n"
           "  secretsimage redact <input...> --output-dir <dir> [--fail-on-secret]\n"
           "  secretsimage scan [--json] [--canonical] [--require-text | --allow-no-text] "
           "<input...>\n"
           "  secretsimage watch [--observe-clipboard] [--audit-log <path>] [--timeout <seconds>]\n"
           "  secretsimage capture [--audit-log <path>]\n"
           "  secretsimage review <image> [-o <output>]\n"
           "  secretsimage pdf <input.pdf> -o <output.pdf>\n"
           "  secretsimage version\n"
           "\n"
           "Shared options:\n"
           "  --profile <file.json>         apply versioned team and country rules\n"
           "  --ip-mode <private|all|off>  which IPv4 addresses count as sensitive (default "
           "private)\n"
           "  --padding <px>               solid-fill margin around findings (default 4)\n"
           "  --no-high-entropy            disable the generic high-entropy token rule\n"
           "\n"
           "Requires Tesseract OCR in a standard install location\n"
           "(or set SECRETSIMAGE_TESSERACT to its path).\n"
           "Audit reports never contain secret values, only kind, box and length.\n";
}

struct ParsedArgs {
    std::vector<fs::path> inputs;
    fs::path output;
    fs::path output_dir;
    fs::path report;
    fs::path audit_log;
    bool fail_on_secret = false;
    bool json = false;
    bool stdin_image = false;
    bool allow_no_text = false;
    bool canonical = false;
    bool observe = false;
    fs::path profile;
    int poll_ms = 200;
    int timeout_seconds = 0;
    PipelineOptions pipeline;
};

[[nodiscard]] int parse_int_arg(const std::string& value, const char* name, int& out) {
    try {
        std::size_t used = 0;
        const int parsed = std::stoi(value, &used);
        if (used != value.size()) throw std::invalid_argument("trailing input");
        out = parsed;
        return 0;
    } catch (...) {
        std::cerr << "error: invalid value for " << name << ": " << value << '\n';
        return 1;
    }
}

[[nodiscard]] int parse_args(int argc, char** argv, int first, ParsedArgs& args) {
    for (int i = first; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](std::string& value) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "error: missing value for " << arg << '\n';
                return false;
            }
            value = argv[++i];
            return true;
        };
        std::string value;
        if (arg == "--") {
            while (++i < argc)
                args.inputs.emplace_back(argv[i]);
            break;
        } else if (arg == "--stdin") {
            args.stdin_image = true;
        } else if (arg == "--json") {
            args.json = true;
        } else if (arg == "--observe-clipboard") {
            args.observe = true;
        } else if (arg == "--allow-no-text") {
            args.allow_no_text = true;
        } else if (arg == "--canonical") {
            args.canonical = true;
        } else if (arg == "--require-text") {
            args.pipeline.require_text = true;
        } else if (arg == "--profile") {
            if (!next(value))
                return 1;
            args.profile = value;
            auto profile = read_profile(args.profile);
            if (!profile) {
                std::cerr << profile.error().message << '\n';
                return 1;
            }
            args.pipeline.detector.mexico = profile->detector.mexico;
            args.pipeline.detector.identifier_prefixes =
                std::move(profile->detector.identifier_prefixes);
            args.pipeline.require_text |= profile->require_text;
            args.pipeline.profile_sha256 = profile->profile_sha256;
            args.pipeline.min_text_words = profile->min_text_words;
            args.pipeline.text_regions = std::move(profile->text_regions);
        } else if (arg == "-o" || arg == "--output") {
            if (!next(value)) return 1;
            args.output = value;
        } else if (arg == "--output-dir") {
            if (!next(value)) return 1;
            args.output_dir = value;
        } else if (arg == "--report") {
            if (!next(value)) return 1;
            args.report = value;
        } else if (arg == "--audit-log") {
            if (!next(value)) return 1;
            args.audit_log = value;
        } else if (arg == "--fail-on-secret") {
            args.fail_on_secret = true;
        } else if (arg == "--no-high-entropy") {
            args.pipeline.detector.detect_high_entropy = false;
        } else if (arg == "--ip-mode") {
            if (!next(value)) return 1;
            if (value == "private") {
                args.pipeline.detector.ip_mode = IpMode::kPrivateOnly;
            } else if (value == "all") {
                args.pipeline.detector.ip_mode = IpMode::kAll;
            } else if (value == "off") {
                args.pipeline.detector.ip_mode = IpMode::kOff;
            } else {
                std::cerr << "error: --ip-mode must be private, all or off\n";
                return 1;
            }
        } else if (arg == "--padding") {
            if (!next(value)) return 1;
            if (parse_int_arg(value, "--padding", args.pipeline.redaction.padding_px) != 0) return 1;
            args.pipeline.redaction.padding_px =
                std::clamp(args.pipeline.redaction.padding_px, 0, 32768);
        } else if (arg == "--poll-ms") {
            if (!next(value)) return 1;
            if (parse_int_arg(value, "--poll-ms", args.poll_ms) != 0) return 1;
        } else if (arg == "--timeout") {
            if (!next(value)) return 1;
            if (parse_int_arg(value, "--timeout", args.timeout_seconds) != 0) return 1;
        } else if (arg == "--ocr-upscale") {
            if (!next(value)) return 1;
            if (parse_int_arg(value, "--ocr-upscale", args.pipeline.ocr.upscale_factor) != 0) return 1;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option: " << arg << '\n';
            return 1;
        } else {
            args.inputs.push_back(arg);
        }
    }
    return 0;
}

void print_findings(std::ostream& out, const fs::path& file, const PipelineResult& result) {
    out << file.filename().string() << ": " << result.findings.size() << " finding(s) in "
        << result.elapsed_ms << " ms";
    for (const Finding& finding : result.findings) {
        out << "\n  " << to_string(finding.kind) << " at [" << finding.box.x << ',' << finding.box.y
            << ' ' << finding.box.width << 'x' << finding.box.height << "] len "
            << finding.matched_length;
    }
    out << '\n';
}

int run_redact(ParsedArgs& args) {
    if (args.inputs.empty()) {
        std::cerr << "error: redact needs at least one input image\n";
        return 1;
    }
    if (args.output.empty() && args.output_dir.empty()) {
        std::cerr << "error: redact needs -o <output> or --output-dir <dir>\n";
        return 1;
    }
    if (!args.output.empty() && args.inputs.size() > 1) {
        std::cerr << "error: use --output-dir for multiple inputs\n";
        return 1;
    }
    std::vector<fs::path> outputs;
    for (const auto &input : args.inputs) {
        fs::path file = args.output;
        if (!args.output_dir.empty()) {
            file = args.output_dir / input.stem();
            file += ".redacted";
            file += input.has_extension() ? input.extension() : fs::path(".png");
        }
        outputs.push_back(file);
        outputs.push_back(args.report.empty() ? fs::path(file).concat(".audit.json") : args.report);
    }
    auto sources = args.inputs;
    if (!args.profile.empty())
        sources.push_back(args.profile);
    if (auto checked = validate_destinations(sources, outputs); !checked) {
        std::cerr << checked.error().message << '\n';
        return 1;
    }
    auto ocr = make_default_ocr_engine();
    bool any_secrets = false;
    for (std::size_t i = 0; i < args.inputs.size(); ++i) {
        const auto &input = args.inputs[i];
        const auto &output = outputs[2 * i];
        const auto &report = outputs[2 * i + 1];
        auto result = redact_file(input, output, report, *ocr, args.pipeline);
        if (!result) {
            std::cerr << "error: " << input.string() << ": " << result.error().message << '\n';
            return result.error().code == ErrorCode::kIndeterminate ? 3 : 1;
        }
        any_secrets = any_secrets || result->has_secrets();
        print_findings(std::cout, input, *result);
        std::cout << "  redacted -> " << output.string() << "\n  report   -> " << report.string()
                  << '\n';
    }
    return args.fail_on_secret && any_secrets ? 2 : 0;
}

Result<Image> read_stdin_image(OriginalImageInspection &inspection) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    std::vector<std::uint8_t> data;
    std::array<char, 32768> chunk{};
    while (std::cin) {
        std::cin.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const auto count = static_cast<std::size_t>(std::cin.gcount());
        if (count > Image::max_encoded_bytes - data.size())
            return failure(ErrorCode::kDecodeError, "input exceeds byte budget");
        data.insert(data.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(count));
    }
    if (std::cin.bad())
        return failure(ErrorCode::kIoError, "cannot read standard input");
    return Image::decode(data, &inspection);
}

int run_scan(ParsedArgs& args) {
    if (args.stdin_image) {
        if (!args.inputs.empty())
            return 1;
        args.inputs.emplace_back("stdin");
    }
    if (args.inputs.empty()) {
        std::cerr << "error: scan needs at least one input image\n";
        return 1;
    }
    auto ocr = make_default_ocr_engine();
    args.pipeline.require_text |= !args.allow_no_text;
    QJsonArray files;
    bool error = false, incomplete = false, secrets = false;
    for (const auto &input : args.inputs) {
        OriginalImageInspection inspection{args.canonical};
        auto image =
            args.stdin_image ? read_stdin_image(inspection) : Image::load_file(input, &inspection);
        bool review = false;
        auto hits = image ? detect_with_ocr(*image, *ocr, args.pipeline, &review)
                          : Result<std::vector<Finding>>(std::unexpected(image.error()));
        if (hits && hits->empty() && (!inspection.complete || review))
            hits = failure(ErrorCode::kIndeterminate, "incomplete coverage of the original image");
        QJsonObject file{{"file", qpath(input.filename())}};
        QJsonArray regions;
        if (!hits) {
            const bool uncertain = hits.error().code == ErrorCode::kIndeterminate;
            file["status"] = uncertain ? "indeterminate" : "error";
            incomplete |= uncertain;
            error |= !uncertain;
            if (!args.json)
                std::cerr << input << ": " << hits.error().message << '\n';
        } else {
            secrets |= !hits->empty();
            const bool ambiguous = std::ranges::any_of(*hits, [](const Finding &hit) {
                return hit.kind == SecretKind::kUncertainBarcode;
            });
            incomplete |= ambiguous;
            file["status"] = ambiguous ? "indeterminate" : hits->empty() ? "clean" : "findings";
            for (const auto &hit : *hits) {
                regions.append(QJsonObject{{"kind", to_string(hit.kind)},
                                           {"x", hit.box.x},
                                           {"y", hit.box.y},
                                           {"width", hit.box.width},
                                           {"height", hit.box.height}});
            }
            if (!args.json) {
                PipelineResult result;
                result.findings = std::move(*hits);
                print_findings(std::cout, input, result);
            }
        }
        file["findings"] = regions;
        files.append(file);
    }
    if (args.json)
        std::cout << QJsonDocument(files).toJson(QJsonDocument::Compact).toStdString() << '\n';
    return error ? 1 : incomplete ? 3 : secrets ? 2 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(std::cerr);
        return 1;
    }
    const std::string command = argv[1];
    if (command == "help" || command == "--help" || command == "-h") {
        print_usage(std::cout);
        return 0;
    }
    if (command == "version" || command == "--version") {
        std::cout << "secretsimage " << secretsimage::kVersion << '\n';
        return 0;
    }
    if (command == "_render-pdf" && argc == 3) {
        if (!limit_pdf_renderer())
            return 1;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QGuiApplication app(argc, argv);
        return stream_pdf_pages(Path(app.arguments().at(2).toStdU16String()));
    }
    ParsedArgs args;
    try {
        if (parse_args(argc, argv, 2, args) != 0)
            return 1;
        int qt_argc = 1;
        char *qt_argv[]{argv[0], nullptr};
        const bool desktop = command == "capture" || command == "review" || command == "watch";
        if (desktop) {
            if (args.inputs.size() != (command == "review" ? 1U : 0U)) {
                print_usage(std::cerr);
                return 1;
            }
            auto sources = args.inputs;
            if (!args.profile.empty())
                sources.push_back(args.profile);
            std::vector<fs::path> targets;
            if (!args.audit_log.empty())
                targets.push_back(args.audit_log);
            if (!args.output.empty())
                targets.push_back(args.output);
            if (auto check = validate_destinations(sources, targets); !check) {
                std::cerr << check.error().message << '\n';
                return 1;
            }
            QApplication app(qt_argc, qt_argv);
            WatchOptions opts;
            opts.pipeline = args.pipeline;
            opts.audit_log_path = args.audit_log;
            opts.profile_path = args.profile;
            opts.poll_interval_ms = args.poll_ms;
            opts.timeout_seconds = args.timeout_seconds;
            return run_desktop(command == "watch", args.observe,
                               args.inputs.empty() ? fs::path{} : args.inputs[0], args.output,
                               opts);
        }
        if (command == "pdf") {
            if (args.inputs.size() != 1 || args.output.empty()) {
                print_usage(std::cerr);
                return 1;
            }
            if (!args.profile.empty()) {
                if (auto check = validate_destinations({args.profile}, {args.output}); !check) {
                    std::cerr << check.error().message << '\n';
                    return 1;
                }
            }
            qputenv("QT_QPA_PLATFORM", "offscreen");
            QGuiApplication app(qt_argc, qt_argv);
            auto engine = make_default_ocr_engine();
            auto result = redact_pdf(args.inputs[0], args.output, *engine, args.pipeline);
            if (!result) {
                std::cerr << result.error().message << '\n';
                return result.error().code == ErrorCode::kIndeterminate ? 3 : 1;
            }
            std::cout << *result << " protected page(s)\n";
            return 0;
        }
        QCoreApplication app(qt_argc, qt_argv);
        if (command == "redact") return run_redact(args);
        if (command == "scan") return run_scan(args);
    } catch (const std::exception& error) {
        std::cerr << "error: unexpected failure: " << error.what() << '\n';
        return 1;
    }
    std::cerr << "error: unknown command: " << command << "\n\n";
    print_usage(std::cerr);
    return 1;
}
