#include "desktop.hpp"

#include "secretsimage/document.hpp"
#include "secretsimage/files.hpp"
#include "secretsimage/sha256.hpp"
#include "secretsimage/version.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QFileDialog>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QHotkey>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRubberBand>
#include <QScreen>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <iostream>

namespace secretsimage {
namespace {
class RegionPicker final : public QDialog {
  public:
    RegionPicker(QScreen &screen, QPixmap snapshot)
        : frame_(std::move(snapshot)), band_(QRubberBand::Rectangle, this) {
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        setScreen(&screen);
        setGeometry(screen.geometry());
        setCursor(Qt::CrossCursor);
        setWindowTitle("Select a region â€” Esc to cancel");
    }
    QImage selection() const {
        const QRectF area = selection_;
        const double sx = double(frame_.width()) / width();
        const double sy = double(frame_.height()) / height();
        const QRect pixels =
            QRectF(area.x() * sx, area.y() * sy, area.width() * sx, area.height() * sy)
                .toAlignedRect();
        return frame_.copy(pixels.intersected(frame_.rect())).toImage();
    }

  protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.drawPixmap(rect(), frame_);
        painter.fillRect(QRect(12, 12, 270, 32), QColor(18, 25, 34, 220));
        painter.setPen(Qt::white);
        painter.drawText(QRect(20, 12, 254, 32), Qt::AlignVCenter,
                         "Drag to capture a region  Â·  Esc to cancel");
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton)
            return;
        start_ = e->position().toPoint();
        band_.setGeometry(QRect(start_, QSize()));
        band_.show();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (band_.isVisible())
            band_.setGeometry(QRect(start_, e->position().toPoint()).normalized());
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || !band_.isVisible())
            return;
        selection_ = QRect(start_, e->position().toPoint()).normalized().intersected(rect());
        band_.hide();
        if (selection_.width() >= 2 && selection_.height() >= 2)
            accept();
    }

  private:
    QPixmap frame_;
    QRubberBand band_;
    QPoint start_;
    QRect selection_;
};

class MaskView final : public QGraphicsView {
  public:
    explicit MaskView(Image &image) : image_(image), band_(QRubberBand::Rectangle, viewport()) {
        setScene(&scene_);
        pixmap_ = scene_.addPixmap(QPixmap::fromImage(to_qimage(image_)));
        setCursor(Qt::CrossCursor);
        setBackgroundBrush(QColor(35, 40, 47));
        setTransformationAnchor(AnchorUnderMouse);
        setAccessibleName("Protected image. Drag to cover a region.");
    }
    const std::vector<secretsimage::Box> &masks() const { return masks_; }

  protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton)
            return;
        start_ = e->position().toPoint();
        band_.setGeometry(QRect(start_, QSize()));
        band_.show();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (band_.isVisible())
            band_.setGeometry(QRect(start_, e->position().toPoint()).normalized());
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || !band_.isVisible())
            return;
        band_.hide();
        const auto rect = mapToScene(QRect(start_, e->position().toPoint()).normalized())
                              .boundingRect()
                              .toAlignedRect()
                              .intersected(QRect(0, 0, image_.width(), image_.height()));
        if (rect.isEmpty())
            return;
        masks_.push_back(
            image_.fill_box({rect.x(), rect.y(), rect.width(), rect.height()}, {0, 0, 0, 255}));
        pixmap_->setPixmap(QPixmap::fromImage(to_qimage(image_)));
    }

  private:
    Image &image_;
    QGraphicsScene scene_;
    QGraphicsPixmapItem *pixmap_;
    QRubberBand band_;
    QPoint start_;
    std::vector<secretsimage::Box> masks_;
};

Result<void> publish(const Image &image) {
#ifdef __linux__
    // The Qt event loop services X11 selection requests after copying.
    const QImage approved = to_qimage(image);
    auto *clipboard = QApplication::clipboard();
    clipboard->setImage(approved);
    if (!clipboard->ownsClipboard() ||
        clipboard->image().convertToFormat(approved.format()) != approved)
        return failure(ErrorCode::kClipboardError,
                       "could not confirm clipboard ownership and content");
    return {};
#else
    auto clipboard = make_platform_clipboard();
    if (!clipboard)
        return std::unexpected(clipboard.error());
    return (*clipboard)->write_image(image);
#endif
}

bool review(Image &image, const PipelineResult &result, bool manual, const Path &source,
            const Path &output, const WatchOptions &options, AuditLog &log,
            const std::string &input_hash) {
    QDialog dialog;
    dialog.setWindowTitle("Review protected image");
    dialog.resize(920, 650);
    QVBoxLayout layout(&dialog);
    QLabel status(
        manual
            ? "Incomplete analysis. Inspect the image and mark the sensitive areas before sharing."
            : QString("%1 detection(s) covered. Drag to add a permanent mask.")
                  .arg(result.findings.size()));
    status.setWordWrap(true);
    layout.addWidget(&status);
    MaskView view(image);
    layout.addWidget(&view, 1);
    QHBoxLayout bar;
    layout.addLayout(&bar);
    QPushButton smaller("Zoom out"), larger("Zoom in"), save("Save imageâ€¦"),
        copy("Copy approved image"), done("Close");
    for (auto *button : {&smaller, &larger, &save, &copy, &done}) {
        button->setAutoDefault(false);
        bar.addWidget(button);
    }
    QObject::connect(&smaller, &QPushButton::clicked, [&] {
        if (view.transform().m11() > 0.05)
            view.scale(0.8, 0.8);
    });
    QObject::connect(&larger, &QPushButton::clicked, [&] {
        if (view.transform().m11() < 16)
            view.scale(1.25, 1.25);
    });
    QObject::connect(&done, &QPushButton::clicked, &dialog, &QDialog::accept);
    bool copied = false;
    auto confirm = [&] {
        if (!manual || !view.masks().empty())
            return true;
        status.setText("Add a manual mask before approving an incompletely analyzed image.");
        return false;
    };
    auto audit = [&](const std::string &destination, const std::string &hash,
                     const char *hash_kind) {
        if (!log.is_open())
            return;
        AuditRecord record;
        record.timestamp_utc = utc_now_iso8601();
        record.tool_version = kVersion;
        record.source = "review";
        record.input_label = source.empty() ? "capture" : source.filename().string();
        record.output_label = destination;
        record.approval = manual                 ? "manual_incomplete"
                          : view.masks().empty() ? "reviewed"
                                                 : "manual_masks";
        record.profile_sha256 = options.pipeline.profile_sha256;
        record.input_hash_kind = source.empty() ? "rgba8" : "file_bytes";
        record.input_sha256 = input_hash;
        record.output_hash_kind = hash_kind;
        record.output_sha256 = hash;
        record.elapsed_ms = result.elapsed_ms;
        record.image_width = image.width();
        record.image_height = image.height();
        record.findings = result.findings;
        record.painted_boxes = result.painted_boxes;
        record.painted_boxes.insert(record.painted_boxes.end(), view.masks().begin(),
                                    view.masks().end());
        if (auto logged = log.append(record); !logged)
            QMessageBox::warning(&dialog, "Audit write failed",
                                 QString::fromStdString(logged.error().message));
    };
    QObject::connect(&copy, &QPushButton::clicked, [&] {
        if (!confirm())
            return;
        if (auto sent = publish(image); !sent) {
            status.setText(QString::fromStdString(sent.error().message));
            return;
        }
        copied = true;
        audit("clipboard", sha256_hex(image.pixels()), "rgba8");
        status.setText(
            "Protected image copied. On X11 keep this application open until you paste.");
    });
    QObject::connect(&save, &QPushButton::clicked, [&] {
        if (!confirm())
            return;
        Path path = output;
        if (path.empty()) {
            const auto selected = QFileDialog::getSaveFileName(&dialog, "Save protected image",
                                                               "protected.png", "PNG (*.png)");
            if (selected.isEmpty())
                return;
            path = Path(selected.toStdU16String());
        }
        std::vector<Path> inputs;
        if (!source.empty())
            inputs.push_back(source);
        if (!options.audit_log_path.empty())
            inputs.push_back(options.audit_log_path);
        if (!options.profile_path.empty())
            inputs.push_back(options.profile_path);
        std::string output_hash;
        auto written = validate_destinations(inputs, {path});
        if (written)
            written = image.save_file(path, 90, log.is_open() ? &output_hash : nullptr);
        if (!written) {
            status.setText(QString::fromStdString(written.error().message));
            return;
        }
        audit(qpath(path.filename()).toStdString(), output_hash, "file_bytes");
        status.setText("Protected image saved.");
    });
    QTimer::singleShot(0, &dialog, [&] { view.fitInView(view.sceneRect(), Qt::KeepAspectRatio); });
    dialog.exec();
    return copied;
}
} // namespace

QImage select_capture_region(QScreen &screen, const QPixmap &frame) {
    RegionPicker picker(screen, frame);
    picker.showFullScreen();
    if (picker.exec() != QDialog::Accepted)
        return {};
    return picker.selection();
}

int run_desktop(bool resident, bool observe, const Path &input, const Path &output,
                const WatchOptions &options) {
    auto engine = make_default_ocr_engine();
    if (!engine->is_available()) {
        std::cerr << "Install Tesseract OCR or set SECRETSIMAGE_TESSERACT to its absolute path.\n";
        return 1;
    }
    AuditLog log;
    if (!options.audit_log_path.empty()) {
        if (auto status = log.open(options.audit_log_path); !status) {
            std::cerr << status.error().message << '\n';
            return 1;
        }
    }
    auto prepare = [&](Image image, const std::string &input_hash) {
        bool needs_text_review = false;
        auto result = redact_with_ocr(image, *engine, options.pipeline, &needs_text_review);
        if (!result) {
            QMessageBox::warning(nullptr, "Image could not be analyzed",
                                 QString::fromStdString(result.error().message));
            return 1;
        }
        review(image, *result, needs_text_review, input, output, options, log, input_hash);
        return 0;
    };
    if (!input.empty()) {
        auto bytes = read_bytes(input, Image::max_encoded_bytes);
        if (!bytes) {
            std::cerr << bytes.error().message << '\n';
            return 1;
        }
        auto image = Image::decode(*bytes);
        if (!image) {
            std::cerr << image.error().message << '\n';
            return 1;
        }
        return prepare(std::move(*image), log.is_open() ? sha256_hex(*bytes) : std::string{});
    }
    auto capture = [&] {
        auto *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (!screen)
            return 1;
        QImage selected;
        {
            const QPixmap frame = screen->grabWindow(0);
            if (frame.isNull()) {
                std::cerr << "Screen capture unavailable. Check the OS screen-recording permission "
                             "or use file review.\n";
                return 1;
            }
            selected = select_capture_region(*screen, frame);
            if (selected.isNull())
                return 0;
        }
        auto image = from_qimage(selected);
        if (!image) {
            std::cerr << image.error().message << '\n';
            return 1;
        }
        const auto hash = log.is_open() ? sha256_hex(image->pixels()) : std::string{};
        return prepare(std::move(*image), hash);
    };
    if (!resident)
        return capture();
    QApplication::setQuitOnLastWindowClosed(false);
    if (options.timeout_seconds > 0)
        QTimer::singleShot(std::chrono::seconds(options.timeout_seconds), qApp,
                           &QCoreApplication::quit);
    if (observe) {
        auto clipboard = make_platform_clipboard();
        if (!clipboard) {
            std::cerr << clipboard.error().message << '\n';
            return 1;
        }
        auto observer_options = options;
        observer_options.on_review_ready = [&](const Image &sanitized,
                                               const PipelineResult &result) {
            Image editable = sanitized;
            return review(editable, result, false, {}, {}, options, log,
                          result.input_raster_sha256);
        };
        observer_options.audit_log_path.clear(); // review records each actual publication
        ClipboardWatcher watcher(std::move(*clipboard), *engine, std::move(observer_options));
        QTimer timer;
        timer.setInterval(std::clamp(options.poll_interval_ms, 100, 60000));
        QObject::connect(&timer, &QTimer::timeout, [&] {
            timer.stop();
            auto polled = watcher.poll_once();
            if (!polled)
                std::cerr << polled.error().message << '\n';
            timer.start(polled ? std::clamp(options.poll_interval_ms, 100, 60000) : 2000);
        });
        std::cout << "Observation only. Images copied by other applications are already on the "
                     "clipboard.\n";
        timer.start();
        return QApplication::exec();
    }
#ifdef __linux__
    if (QGuiApplication::platformName() != "xcb") {
        std::cerr << "Global capture shortcut requires X11. Bind the capture command using your "
                     "desktop or use review.\n";
        return 1;
    }
#endif
    QHotkey shortcut(QKeySequence("Ctrl+Alt+Shift+S"), true);
    if (!shortcut.isRegistered()) {
        std::cerr << "Cannot register Ctrl+Alt+Shift+S. Run capture directly.\n";
        return 1;
    }
    bool active = false;
    QObject::connect(&shortcut, &QHotkey::activated, [&] {
        if (active)
            return;
        active = true;
        capture();
        active = false;
    });
    std::cout << "Press Ctrl+Alt+Shift+S to capture privately. Only an approved image is copied.\n"
              << std::flush;
    return QApplication::exec();
}
} // namespace secretsimage
