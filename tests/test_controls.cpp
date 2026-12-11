#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageWriter>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPdfWriter>
#include <QTemporaryDir>

#include "../src/stb_decode_memory.hpp"
#include "secretsimage/clipboard.hpp"
#include "secretsimage/document.hpp"
#include "secretsimage/files.hpp"
#include "test_framework.hpp"
#include <algorithm>
#include <functional>

namespace {
using namespace secretsimage;
const Color white{255, 255, 255, 255};
const Color black{0, 0, 0, 255};

class TestOcr final : public IOcrEngine {
  public:
    OcrResult result;
    std::function<Result<OcrResult>(const Image &)> read;
    Result<OcrResult> recognize(const Image &image, const OcrOptions &) override {
        return read ? read(image) : result;
    }
    std::string name() const override { return "fixture"; }
};

OcrWord word(std::string text, int line = 1) {
    return {std::move(text), {10, 10 + (line - 1) * 20, 140, 16}, 97, 1, 1, line};
}

bool has(const std::vector<Finding> &findings, SecretKind kind) {
    return std::ranges::any_of(findings, [kind](const Finding &hit) { return hit.kind == kind; });
}

class TestClipboard final : public IClipboard {
  public:
    std::uint64_t sequence = 1;
    int writes = 0;
    Color current = white;
    std::uint64_t change_sequence() override { return sequence; }
    Result<std::optional<Image>> read_image() override { return Image(180, 80, current); }
    Result<void> write_image(const Image &) override {
        ++writes;
        return {};
    }
};

void write_text(const Path &path, const QByteArray &text) {
    QFile file(qpath(path));
    CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    CHECK(file.write(text) == text.size());
}
} // namespace

TEST_CASE("the native decoder budget counts concurrent allocations and preserves failed resizes") {
    detail::DecodeMemory memory(256);
    auto *first = static_cast<unsigned char *>(memory.resize(nullptr, 96));
    auto *second = memory.resize(nullptr, 96);
    CHECK(first && second);
    *first = 17;
    CHECK(!memory.resize(nullptr, 96));
    CHECK(!memory.resize(first, 192));
    CHECK(*first == 17);
    memory.release(second);
    CHECK(memory.resize(first, 48) == first);
    memory.release(first);
    auto *reused = memory.resize(nullptr, 192);
    CHECK(reused);
    CHECK(!memory.resize(reused, 0));
    auto *small = static_cast<unsigned char *>(memory.resize(nullptr, 16));
    CHECK(small);
    *small = 9;
    auto *larger = static_cast<unsigned char *>(memory.resize(small, 96));
    CHECK(larger && *larger == 9);
    memory.release(larger);
}

TEST_CASE("partial overlap retains every sensitive pixel and contained duplicates collapse") {
    const std::vector<Finding> hits{{SecretKind::kEmail, {5, 4, 30, 12}, 8},
                                    {SecretKind::kEmail, {15, 4, 30, 12}, 8},
                                    {SecretKind::kEmail, {6, 5, 4, 3}, 2}};
    const auto merged = dedupe_findings(hits);
    CHECK(merged.size() == 2);
    Image image(70, 30, white);
    const auto painted = redact_image(image, merged, {});
    CHECK(!painted.empty());
    for (const auto &hit : hits)
        CHECK(image.is_solid(hit.box, black));
}

TEST_CASE("complete PEM includes every line and incomplete analysis withholds the image") {
    TestOcr ocr;
    ocr.result.image_width = 160;
    ocr.result.words = {word("-----BEGIN PRIVATE KEY-----"), word("fabricated-demo-line", 2),
                        word("-----END PRIVATE KEY-----", 3)};
    Image image(160, 80, white);
    auto complete = redact_with_ocr(image, ocr);
    CHECK(complete && has(complete->findings, SecretKind::kPrivateKey));
    for (auto &token : ocr.result.words)
        CHECK(image.is_solid(token.box, black));
    CHECK(image.is_solid({0, 27, 160, 2}, black));
    ocr.result.words.pop_back();
    Image other(160, 80, white);
    auto incomplete = redact_with_ocr(other, ocr);
    CHECK(!incomplete && incomplete.error().code == ErrorCode::kIndeterminate);
    CHECK(other.is_solid({0, 0, 160, 80}, white));
    ocr.result.words = {word("-----END PRIVATE KEY-----")};
    CHECK(!detect_with_ocr(other, ocr));
}

TEST_CASE("PEM review requires one matching and unambiguous delimiter pair") {
    TestOcr ocr;
    Image image(160, 100, white);
    const auto header = word("-----BEGIN RSA PRIVATE KEY-----");
    for (const auto &end :
         {"-----END EC PRIVATE KEY-----", "note about the end of a private key"}) {
        ocr.result.words = {header, word("demonstration", 2), word(end, 3)};
        const auto result = redact_with_ocr(image, ocr);
        CHECK(!result && result.error().code == ErrorCode::kIndeterminate);
        CHECK(image.is_solid({0, 0, 160, 100}, white));
    }
    ocr.result.words = {header, word("-----BEGIN PRIVATE KEY-----", 2),
                        word("-----END RSA PRIVATE KEY-----", 3)};
    CHECK(!redact_with_ocr(image, ocr));
}

TEST_CASE("original file inspection distinguishes published pixels and container metadata") {
    Image image(32, 32, white);
    OriginalImageInspection canonical{true}, normal;
    const auto png = image.encode(ImageFormat::kPng);
    CHECK(png && Image::decode(*png, &canonical) && canonical.complete);
    auto qt_image = to_qimage(image);
    QByteArray metadata_png;
    QBuffer buffer(&metadata_png);
    CHECK(buffer.open(QIODevice::WriteOnly));
    QImageWriter writer(&buffer, "png");
    writer.setText("Author", "fixture");
    CHECK(writer.write(qt_image));
    const auto bytes = std::span(reinterpret_cast<const std::uint8_t *>(metadata_png.constData()),
                                 static_cast<std::size_t>(metadata_png.size()));
    CHECK(Image::decode(bytes, &normal) && !normal.complete);
    CHECK(Image::decode(bytes, &canonical) && !canonical.complete);
    auto jpeg = image.encode(ImageFormat::kJpeg);
    CHECK(jpeg && Image::decode(*jpeg, &normal) && normal.complete);
    CHECK(Image::decode(*jpeg, &canonical) && !canonical.complete);
    // An MPF directory identifies a multi-picture file even before loading pixels.
    jpeg->insert(jpeg->begin() + 2, {0xff, 0xe2, 0, 6, 'M', 'P', 'F', 0});
    auto multi = Image::decode(*jpeg);
    CHECK(!multi && multi.error().code == ErrorCode::kIndeterminate);
    image.set_pixel(2, 3, {255, 0, 0, 0});
    CHECK(Image::decode(*image.encode(ImageFormat::kPng), &canonical) && !canonical.complete);
}

TEST_CASE("OCR and JPEG use the same opaque raster and strict scans fail closed") {
    Image input(32, 32, {80, 12, 40, 0});
    TestOcr ocr;
    ocr.read = [&](const Image &image) -> Result<OcrResult> {
        CHECK(image.is_solid({0, 0, 32, 32}, white));
        return OcrResult{};
    };
    PipelineOptions strict;
    strict.require_text = true;
    auto incomplete = redact_with_ocr(input, ocr, strict);
    CHECK(!incomplete && incomplete.error().code == ErrorCode::kIndeterminate);
    CHECK(input.pixel_at(0, 0).a == 0);
    CHECK(redact_with_ocr(input, ocr));
    auto jpeg = input.encode(ImageFormat::kJpeg);
    CHECK(jpeg);
    auto decoded = Image::decode(*jpeg);
    CHECK(decoded && decoded->pixel_at(8, 8).r > 250);
    ocr.read = {};
    ocr.result.words = {word(std::string(4097, 'd'))};
    CHECK(!detect_with_ocr(input, ocr));
    CHECK(!Image::valid_size(32769, 1));
    CHECK(!Image::valid_size(6000, 6000));
}

TEST_CASE("animated image containers are rejected before exporting any frame") {
    for (const auto *name : {"two-frames.gif", "two-frames.apng"}) {
        CHECK(!Image::load_file(Path(TEST_FIXTURES) / name));
    }
}

TEST_CASE("versioned team policy recognizes Mexican IDs and validates CLABE checksums") {
    QTemporaryDir dir;
    const auto policy = Path(dir.filePath("policy.json").toStdU16String());
    write_text(policy, R"({"version":1,"country":"MX","prefixes":["DEMO_"],"requireText":true})");
    auto options = read_profile(policy);
    CHECK(options && options->require_text);
    TestOcr ocr;
    ocr.result.words = {word("XAXX010101000"), word("ZEXX010101HDFXXXA0", 2),
                        word("032180000118359719", 3), word("DEMO_73abc", 4)};
    auto found = detect_secrets(ocr.result, options->detector);
    for (auto kind :
         {SecretKind::kRfc, SecretKind::kCurp, SecretKind::kClabe, SecretKind::kTeamIdentifier})
        CHECK_MSG(has(found, kind), to_string(kind));
    ocr.result.words = {word("032180000118359718")};
    CHECK(!has(detect_secrets(ocr.result, options->detector), SecretKind::kClabe));
    for (const auto *invalid :
         {R"({"version":2})", R"({"version":1,"unknown":true})",
          R"({"version":1,"prefixes":[".*"]})", R"({"version":1,"requireText":1})"}) {
        write_text(policy, invalid);
        CHECK(!read_profile(policy));
    }
}

TEST_CASE("profile identifiers retain all OCR fragments and required regions need local evidence") {
    QTemporaryDir dir;
    const Path profile(dir.filePath("profile.json").toStdU16String());
    write_text(
        profile,
        R"({"version":1,"country":"MX","prefixes":["TEAM_"],"textRegions":[[0,50,100,50]]})");
    auto options = read_profile(profile);
    CHECK(options && options->text_regions.size() == 1);
    TestOcr ocr;
    Image image(200, 100, white);
    for (const auto &[left, right, kind] :
         {std::tuple{"XAXX01", "0101000", SecretKind::kRfc},
          std::tuple{"ZEXX010101", "HDFXXXA0", SecretKind::kCurp},
          std::tuple{"TE", "AM_1234", SecretKind::kTeamIdentifier}}) {
        auto first = word(left), second = word(right);
        first.box = {10, 10, 44, 15};
        second.box = {56, 10, 60, 15};
        ocr.result.words = {first, second};
        auto seen = detect_secrets(ocr.result, options->detector);
        CHECK(std::ranges::any_of(seen, [&](const Finding &hit) {
            return hit.kind == kind && hit.box.x == 10 && hit.box.right() == 116;
        }));
    }
    CHECK(!detect_with_ocr(image, ocr, *options));
    ocr.result.words.push_back(word("footer", 4));
    CHECK(detect_with_ocr(image, ocr, *options));
}

TEST_CASE("repeated passes over a single word cannot certify a text screenshot") {
    TestOcr ocr;
    ocr.result.words = {word("caption")};
    Image image(160, 80, white);
    PipelineOptions options;
    options.require_text = true;
    auto missed = detect_with_ocr(image, ocr, options);
    CHECK(!missed && missed.error().code == ErrorCode::kIndeterminate);
    options.min_text_words = 1;
    CHECK(detect_with_ocr(image, ocr, options));
}

TEST_CASE("QR and Code 128 are fully masked and no longer decode on a second scan") {
    TestOcr ocr;
    for (const auto &[name, kind] : {std::pair{"qr-demo.png", SecretKind::kQrCode},
                                     std::pair{"code128-demo.png", SecretKind::kBarcode}}) {
        auto image = Image::load_file(Path(TEST_FIXTURES) / name);
        CHECK(image);
        PipelineOptions options;
        options.require_text = true;
        bool needs_text_review = false;
        auto result = redact_with_ocr(*image, ocr, options, &needs_text_review);
        CHECK(needs_text_review);
        CHECK(result && has(result->findings, kind));
        auto second = detect_with_ocr(*image, ocr);
        CHECK(second && second->empty());
    }
}

TEST_CASE("report and batch destinations cannot alias originals or each other") {
    QTemporaryDir dir;
    const auto root = Path(dir.path().toStdU16String());
    const auto source = root / "source.png";
    const auto alias = root / "alias.png";
    const auto out = root / "output.png";
    write_text(source, "original");
    std::error_code ec;
    std::filesystem::create_hard_link(source, alias, ec);
    CHECK_MSG(!ec, ec.message());
    CHECK(!validate_destinations({source}, {alias}));
    CHECK(!validate_destinations({source}, {out, out}));
    CHECK(!validate_destinations({source, out}, {out}));
    CHECK(!validate_destinations({source}, {dir.path().toStdU16String()}));
}

TEST_CASE("clipboard observation retries OCR errors and discards obsolete previews") {
    TestOcr ocr;
    auto clipboard = std::make_unique<TestClipboard>();
    auto *state = clipboard.get();
    int calls = 0, previews = 0;
    WatchOptions opts;
    opts.pipeline.ocr.upscale_factor = 1;
    opts.on_review_ready = [&](const Image &image, const PipelineResult &) {
        ++previews;
        CHECK(image.is_solid({12, 11, 24, 12}, black));
        return false;
    };
    ocr.read = [&](const Image &) -> Result<OcrResult> {
        if (++calls == 1)
            return failure(ErrorCode::kOcrUnavailable, "test");
        if (calls == 2)
            ++state->sequence;
        return OcrResult{{word("test@example.org")}, 180, 80};
    };
    ClipboardWatcher watcher(std::move(clipboard), ocr, opts);
    CHECK(!watcher.poll_once());
    auto stale = watcher.poll_once();
    CHECK(stale && !*stale && previews == 0);
    auto ready = watcher.poll_once();
    CHECK(ready && *ready && previews == 1);
    CHECK(state->writes == 0);
    CHECK(!*watcher.poll_once());
}

TEST_CASE("sequence-free clipboard sampling discards a stale preview") {
    auto clipboard = std::make_unique<TestClipboard>();
    auto *state = clipboard.get();
    state->sequence = 0;
    TestOcr ocr;
    ocr.read = [&](const Image &) -> Result<OcrResult> {
        state->current = black;
        return OcrResult{};
    };
    WatchOptions opts;
    opts.pipeline.ocr.upscale_factor = 1;
    int previews = 0;
    opts.on_review_ready = [&](const Image &, const PipelineResult &) {
        ++previews;
        return false;
    };
    ClipboardWatcher watcher(std::move(clipboard), ocr, opts);
    auto stale = watcher.poll_once();
    CHECK(stale && !*stale && previews == 0);
    CHECK(watcher.poll_once() && previews == 1);
}

TEST_CASE("audit sessions retain their open destination and published outputs stay private") {
    QTemporaryDir dir;
    const Path root(dir.path().toStdU16String());
    const auto path = root / "events.jsonl";
    AuditLog log;
    CHECK(log.open(path));
    CHECK(log.append(AuditRecord{}));
    std::error_code ec;
    std::filesystem::rename(path, root / "first.log", ec);
#ifdef _WIN32
    CHECK(ec);
#else
    CHECK(!ec);
    write_text(path, "different destination");
    CHECK(log.append(AuditRecord{}));
    CHECK(QFileInfo(qpath(path)).size() == 21);
    const auto output = root / "private.png";
    write_text(output, "old");
    using P = std::filesystem::perms;
    std::filesystem::permissions(output, P::owner_read);
    CHECK(Image(8, 8, white).save_file(output));
    CHECK((std::filesystem::status(output).permissions() & P::mask) == P::owner_read);
#endif
}

TEST_CASE("PDF rebuild preserves both page geometries and discards text and source metadata") {
    QTemporaryDir dir;
    const auto root = Path(dir.path().toStdU16String());
    const auto original = Path(TEST_FIXTURES) / "two-pages.pdf";
    const auto output = root / "protected.pdf";
    TestOcr ocr;
    ocr.result.words = {word("demo@example.org")};
    PipelineOptions options;
    options.ocr.upscale_factor = 1;
    auto pages = redact_pdf(original, output, ocr, options);
    CHECK_MSG(pages, pages.error().message);
    CHECK(*pages == 2);
    {
        QPdfDocument before(nullptr), after(nullptr);
        CHECK(before.load(qpath(original)) == QPdfDocument::Error::None);
        CHECK(after.load(qpath(output)) == QPdfDocument::Error::None);
        CHECK(after.pageCount() == 2);
        CHECK(after.metaData(QPdfDocument::MetaDataField::Title).toString() !=
              "private-demo-title");
        for (int page = 0; page < 2; ++page) {
            CHECK(before.pagePointSize(page) == after.pagePointSize(page));
            CHECK(!before.getAllText(page).text().isEmpty());
            CHECK(after.getAllText(page).text().isEmpty());
            const auto image = after.render(page, (after.pagePointSize(page) * 2).toSize());
            CHECK(!image.isNull() && image.pixelColor(14, 14).lightness() < 5);
        }
    }
    const auto previous = read_bytes(output, 1024 * 1024);
    CHECK(previous);
    auto expired = options;
    expired.ocr.deadline = std::chrono::steady_clock::now();
    auto timeout = redact_pdf(original, output, ocr, expired);
    CHECK(!timeout && timeout.error().code == ErrorCode::kIndeterminate);
    CHECK(*read_bytes(output, 1024 * 1024) == *previous);
    int page = 0;
    ocr.read = [&](const Image &) -> Result<OcrResult> {
        if (++page == 2)
            return failure(ErrorCode::kIndeterminate, "fixture");
        return OcrResult{};
    };
    CHECK(!redact_pdf(original, output, ocr, options));
    const auto preserved = read_bytes(output, 1024 * 1024);
    CHECK(preserved && *preserved == *previous);
}
