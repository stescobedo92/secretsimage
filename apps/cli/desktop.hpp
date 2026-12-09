#pragma once
#include "secretsimage/clipboard.hpp"
#include <QPixmap>
class QScreen;
namespace secretsimage {
QImage select_capture_region(QScreen &screen, const QPixmap &frame);
int run_desktop(bool resident, bool observe, const std::filesystem::path &input,
                const std::filesystem::path &output, const WatchOptions &options);
} // namespace secretsimage
