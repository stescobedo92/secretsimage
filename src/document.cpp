#include "secretsimage/document.hpp"
#include "secretsimage/files.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QProcess>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <sys/resource.h>
#ifdef __APPLE__
#include <libproc.h>
#elif defined(__linux__)
#include <unistd.h>
#endif
#endif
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

namespace {
constexpr int max_pages = 200;
constexpr std::int64_t max_document_pixels = 200'000'000;
constexpr std::uint64_t renderer_memory = 1024ULL * 1024 * 1024;
constexpr std::uint32_t stream_version = 0x53495031;
using Clock = std::chrono::steady_clock;

QSize raster_size(const QSizeF &points) {
    if (!std::isfinite(points.width()) || !std::isfinite(points.height()) || points.width() <= 0 ||
        points.height() <= 0 || points.width() > 16384 || points.height() > 16384)
        return {};
    return {static_cast<int>(std::ceil(points.width() * 2)),
            static_cast<int>(std::ceil(points.height() * 2))};
}

class PdfRenderer {
  public:
    explicit PdfRenderer(Clock::time_point caller_deadline)
        : deadline(std::min(caller_deadline, Clock::now() + std::chrono::minutes(5))) {}
    const Clock::time_point deadline;
    QProcess child;

    ~PdfRenderer() {
        if (child.state() != QProcess::NotRunning) {
            child.kill();
            child.waitForFinished(5000);
        }
    }

    bool within_budget() {
        const auto now = Clock::now();
        if (now >= deadline)
            return false;
#if defined(__linux__) || defined(__APPLE__)
        if (child.state() != QProcess::Running || now < next_memory_check)
            return true;
        next_memory_check = now + std::chrono::milliseconds(25);
#ifdef __linux__
        const auto path = "/proc/" + std::to_string(child.processId()) + "/statm";
        auto *statm = std::fopen(path.c_str(), "r");
        if (!statm)
            return errno == ENOENT || errno == ESRCH;
        unsigned long long pages = 0, resident = 0;
        const bool parsed = std::fscanf(statm, "%llu%llu", &pages, &resident) == 2;
        std::fclose(statm);
        static const long page_size = sysconf(_SC_PAGESIZE);
        return parsed && page_size > 0 &&
               resident <= renderer_memory / static_cast<unsigned long>(page_size);
#else
        rusage_info_v2 usage{};
        if (proc_pid_rusage(static_cast<int>(child.processId()), RUSAGE_INFO_V2,
                            reinterpret_cast<rusage_info_t *>(&usage)) != 0)
            return errno == ESRCH;
        return usage.ri_phys_footprint <= renderer_memory;
#endif
#else
        return true;
#endif
    }

    bool receive(void *destination, std::size_t length) {
        auto *out = static_cast<char *>(destination);
        const auto limit = std::min(deadline, Clock::now() + std::chrono::seconds(45));
        while (length > 0 && Clock::now() < limit && within_budget()) {
            const auto count = child.read(out, static_cast<qint64>(length));
            if (count < 0)
                return false;
            if (count > 0) {
                out += count;
                length -= static_cast<std::size_t>(count);
            } else {
                if (child.state() == QProcess::NotRunning)
                    return false;
                child.waitForReadyRead(50);
            }
        }
        return length == 0;
    }

#if defined(__linux__) || defined(__APPLE__)
  private:
    Clock::time_point next_memory_check{};
#endif
};
} // namespace

// Called only by the renderer subprocess, before opening the untrusted document.
bool limit_pdf_renderer() {
#ifdef _WIN32
    // The job handle is intentionally held until this worker exits.
    static HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_PROCESS_TIME;
    limits.BasicLimitInformation.PerProcessUserTimeLimit.QuadPart = 180LL * 10000000;
    limits.ProcessMemoryLimit = static_cast<SIZE_T>(renderer_memory);
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 || _setmode(_fileno(stdout), _O_BINARY) < 0)
        return false;
    return job &&
           SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits,
                                   sizeof(limits)) &&
           AssignProcessToJobObject(job, GetCurrentProcess());
#else
    const auto cap = [](int resource, rlim_t maximum) {
        struct rlimit limit{};
        if (getrlimit(resource, &limit) != 0)
            return false;
        limit.rlim_cur = std::min(limit.rlim_cur, maximum);
        limit.rlim_max = limit.rlim_cur;
        return setrlimit(resource, &limit) == 0;
    };
#ifdef __linux__
    // PDFium reserves a large inaccessible address range at startup. Limit writable
    // allocations in the kernel and supervise resident pages from the parent.
    if (!cap(RLIMIT_DATA, renderer_memory))
        return false;
#elif !defined(__APPLE__)
    if (!cap(RLIMIT_AS, renderer_memory))
        return false;
#endif
    return cap(RLIMIT_CPU, 180);
#endif
}

int stream_pdf_pages(const Path &input) {
    auto bytes = read_bytes(input, Image::max_encoded_bytes);
    if (!bytes)
        return 1;
    QBuffer buffer;
    buffer.setData(QByteArray::fromRawData(reinterpret_cast<const char *>(bytes->data()),
                                           static_cast<qsizetype>(bytes->size())));
    buffer.open(QIODevice::ReadOnly);
    QPdfDocument source(nullptr);
    source.load(&buffer);
    const int pages = source.pageCount();
    if (source.status() != QPdfDocument::Status::Ready || pages < 1 || pages > max_pages)
        return 1;
    const std::array<std::uint32_t, 2> header{stream_version, static_cast<std::uint32_t>(pages)};
    if (std::fwrite(header.data(), 1, sizeof(header), stdout) != sizeof(header) ||
        std::fflush(stdout))
        return 1;
    std::int64_t total = 0;
    for (int page = 0; page < pages; ++page) {
        if (std::fgetc(stdin) != 'R')
            return 1;
        const auto points = source.pagePointSize(page);
        const auto pixels = raster_size(points);
        if (!Image::valid_size(pixels.width(), pixels.height()))
            return 1;
        total += static_cast<std::int64_t>(pixels.width()) * pixels.height();
        if (total > max_document_pixels)
            return 1;
        const auto raster = source.render(page, pixels).convertToFormat(QImage::Format_RGBA8888);
        if (raster.isNull() || raster.size() != pixels ||
            raster.bytesPerLine() != pixels.width() * 4)
            return 1;
        const std::array<double, 2> geometry{points.width(), points.height()};
        const auto size = static_cast<std::size_t>(raster.sizeInBytes());
        if (std::fwrite(geometry.data(), 1, sizeof(geometry), stdout) != sizeof(geometry) ||
            std::fwrite(raster.constBits(), 1, size, stdout) != size || std::fflush(stdout))
            return 1;
    }
    return 0;
}

Result<int> redact_pdf(const Path &input, const Path &output, IOcrEngine &engine,
                       const PipelineOptions &options) {
    if (auto paths = validate_destinations({input}, {output}); !paths)
        return std::unexpected(paths.error());
    PdfRenderer renderer(options.ocr.deadline);
    if (!renderer.within_budget())
        return failure(ErrorCode::kIndeterminate, "PDF document deadline exceeded");
    const auto binary = QDir(QCoreApplication::applicationDirPath())
                            .filePath(
#ifdef _WIN32
                                "secretsimage.exe"
#else
                                "secretsimage"
#endif
                            );
    renderer.child.setStandardErrorFile(QProcess::nullDevice());
    renderer.child.start(binary, {"_render-pdf", qpath(std::filesystem::absolute(input))});
    std::array<std::uint32_t, 2> header{};
    if (!renderer.child.waitForStarted(5000) || !renderer.receive(header.data(), sizeof(header)) ||
        header[0] != stream_version || header[1] == 0 || header[1] > max_pages)
        return failure(ErrorCode::kIndeterminate,
                       "PDF renderer could not safely open this document");
    const int pages = static_cast<int>(header[1]);
    auto page_options = options;
    page_options.ocr.deadline = std::min(page_options.ocr.deadline, renderer.deadline);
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
            std::array<double, 2> geometry{};
            if (renderer.child.write("R", 1) != 1 ||
                !renderer.receive(geometry.data(), sizeof(geometry)))
                return failure(ErrorCode::kIndeterminate, "PDF page exceeded the renderer budget");
            const QSizeF points(geometry[0], geometry[1]);
            const QSize pixels = raster_size(points);
            if (!Image::valid_size(pixels.width(), pixels.height()))
                return failure(ErrorCode::kIndeterminate, "invalid rendered PDF geometry");
            total_pixels += static_cast<std::int64_t>(pixels.width()) * pixels.height();
            if (total_pixels > max_document_pixels)
                return failure(ErrorCode::kIndeterminate, "PDF exceeds the raster budget");
            Image image(pixels.width(), pixels.height());
            if (!renderer.receive(image.pixels().data(), image.pixels().size()))
                return failure(ErrorCode::kIndeterminate, "PDF page rendering did not complete");
            if (auto result = redact_with_ocr(image, engine, page_options); !result)
                return failure(result.error().code,
                               "page " + std::to_string(page + 1) + ": " + result.error().message);
            if (!renderer.within_budget())
                return failure(ErrorCode::kIndeterminate, "PDF document deadline exceeded");
            QPageLayout layout(QPageSize(points, QPageSize::Point, {}, QPageSize::ExactMatch),
                               QPageLayout::Portrait, {}, QPageLayout::Point);
            layout.setMode(QPageLayout::FullPageMode);
            if (!writer.setPageLayout(layout) ||
                (page == 0 ? !painter.begin(&writer) : !writer.newPage()))
                return failure(ErrorCode::kEncodeError, "cannot create PDF page");
            painter.setRenderHint(QPainter::LosslessImageRendering);
            painter.drawImage(QRect(0, 0, writer.width(), writer.height()), to_qimage(image));
        }
        if (!painter.end())
            return failure(ErrorCode::kEncodeError, "failed to finalize PDF");
    }
    renderer.child.closeWriteChannel();
    if ((renderer.child.state() != QProcess::NotRunning && !renderer.child.waitForFinished(5000)) ||
        renderer.child.exitStatus() != QProcess::NormalExit || renderer.child.exitCode() != 0 ||
        !renderer.within_budget())
        return failure(ErrorCode::kIndeterminate, "PDF renderer did not finish within its budget");
    if (auto commit = stage.commit(); !commit)
        return std::unexpected(commit.error());
    return pages;
}
} // namespace secretsimage
