#include "desktop.hpp"
#include "secretsimage/files.hpp"
#include "secretsimage/sha256.hpp"
#include "test_framework.hpp"
#include <QApplication>
#include <QDialog>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QScreen>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <iostream>

using namespace secretsimage;

namespace {
void drag(QWidget *widget, QPoint start, QPoint end) {
    QTest::mousePress(widget, Qt::LeftButton, {}, start);
    QTest::mouseMove(widget, end);
    QTest::mouseRelease(widget, Qt::LeftButton, {}, end);
}

// OCR may start subprocesses before the review dialog becomes visible.
void when_visible(QString title, std::function<void(QDialog *)> action) {
    auto *timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, [timer, title, action] {
        for (auto *widget : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QDialog *>(widget);
            if (dialog && dialog->isVisible() && dialog->windowTitle().startsWith(title)) {
                timer->stop();
                timer->deleteLater();
                action(dialog);
                return;
            }
        }
    });
    timer->start(60);
}
void test_region() {
    auto *screen = QGuiApplication::primaryScreen();
    CHECK(screen);
    QPixmap frame(screen->size());
    frame.fill(Qt::blue);
    when_visible("Select a region", [](QDialog *picker) { drag(picker, {12, 20}, {91, 68}); });
    const auto region = select_capture_region(*screen, frame);
    CHECK(region.size() == QSize(80, 49));
    CHECK(region.pixelColor(4, 4) == QColor(Qt::blue));
    when_visible("Select a region", [](QDialog *picker) { picker->reject(); });
    CHECK(select_capture_region(*screen, frame).isNull());
}

void test_review() {
    QTemporaryDir directory;
    const Path root(directory.path().toStdU16String());
    const auto input = root / "source.png", output = root / "review.png";
    Image initial(170, 100, {255, 255, 255, 255});
    CHECK(initial.save_file(input));
    WatchOptions options;
    options.pipeline.require_text = true;
    options.audit_log_path = root / "audit.jsonl";
    bool blocked = false, zoomed = false;
    when_visible("Review protected image", [&](QDialog *dialog) {
        auto *view = dialog->findChild<QGraphicsView *>();
        QPushButton *save = nullptr;
        QPushButton *zoom = nullptr;
        for (auto *button : dialog->findChildren<QPushButton *>()) {
            if (button->text().startsWith("Save"))
                save = button;
            if (button->text() == "Zoom in")
                zoom = button;
        }
        if (view && save && zoom) {
            save->click();
            blocked = !std::filesystem::exists(output);
            const auto scale = view->transform().m11();
            zoom->click();
            zoomed = view->transform().m11() > scale;
            drag(view->viewport(), view->mapFromScene(47, 38), view->mapFromScene(75, 55));
            save->click();
        }
        dialog->accept();
    });
    CHECK(run_desktop(false, false, input, output, options) == 0);
    CHECK(blocked && zoomed);
    auto source = Image::load_file(input);
    auto saved = Image::load_file(output);
    CHECK(source && saved);
    CHECK(source->pixel_at(60, 48).r == 255 && saved->pixel_at(60, 48).r == 0);
    QFile file(qpath(options.audit_log_path));
    CHECK(file.open(QIODevice::ReadOnly));
    auto audit = QJsonDocument::fromJson(file.readAll()).object();
    CHECK(audit.value("painted_boxes").toArray().size() == 1);
    CHECK(!audit.contains("window_title"));
    CHECK(audit.value("approval") == "manual_incomplete");
    CHECK(audit.value("output") == "review.png");
    CHECK(audit.value("input_sha256").toString().toStdString() ==
          sha256_hex(*read_bytes(input, Image::max_encoded_bytes)));
    CHECK(audit.value("output_sha256").toString().toStdString() ==
          sha256_hex(*read_bytes(output, Image::max_encoded_bytes)));
    CHECK(audit.value("output_hash_kind") == "file_bytes");
}
void test_profile_destination() {
    QTemporaryDir dir;
    const Path root(dir.path().toStdU16String());
    const auto input = root / "source.png", policy = root / "policy.json";
    CHECK(Image(64, 32, {255, 255, 255, 255}).save_file(input));
    QFile file(qpath(policy));
    CHECK(file.open(QIODevice::WriteOnly));
    const QByteArray profile = R"({"version":1})";
    CHECK(file.write(profile) == profile.size());
    file.close();
    WatchOptions options;
    options.profile_path = policy;
    when_visible("Review protected image", [](QDialog *dialog) {
        for (auto *button : dialog->findChildren<QPushButton *>())
            if (button->text().startsWith("Save")) button->click();
        dialog->accept();
    });
    CHECK(run_desktop(false, false, input, policy, options) == 0);
    CHECK(file.open(QIODevice::ReadOnly));
    CHECK(file.readAll() == profile);
}
} // namespace

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    try {
        QTimer::singleShot(15000, [] {
            std::cerr << "Desktop test timed out waiting for an action. Visible windows";
            for (auto *widget : QApplication::topLevelWidgets())
                if (widget->isVisible())
                    std::cerr << " [" << widget->windowTitle().toStdString() << ']';
            std::cerr << std::endl;
            std::exit(1);
        });
        test_region();
        std::cout << "Region selection and cancel passed." << std::endl;
        test_review();
        test_profile_destination();
        std::cout << "Private region selection, cancel, zoom, manual approval, export and audit "
                     "passed.\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
