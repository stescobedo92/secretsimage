#include "secretsimage/files.hpp"
#include "secretsimage/pipeline.hpp"
#include "secretsimage/sha256.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace secretsimage {
Result<PipelineOptions> read_profile(const std::filesystem::path &path) {
    auto bytes = read_bytes(path, 64 * 1024);
    if (!bytes)
        return std::unexpected(bytes.error());
    const auto doc =
        QJsonDocument::fromJson(QByteArrayView(reinterpret_cast<const char *>(bytes->data()),
                                               static_cast<qsizetype>(bytes->size()))
                                    .toByteArray());
    const auto obj = doc.object();
    if (!doc.isObject() || obj.value("version").toDouble() != 1.0)
        return failure(ErrorCode::kInvalidArgument, "expected a version 1 JSON profile");
    for (const auto &key : obj.keys())
        if (key != "version" && key != "country" && key != "prefixes" && key != "requireText" &&
            key != "textRegions" && key != "minTextWords")
            return failure(ErrorCode::kInvalidArgument, "unknown profile field");
    PipelineOptions options;
    options.profile_sha256 = sha256_hex(*bytes);
    if (obj.contains("country")) {
        if (obj.value("country").toString() != "MX")
            return failure(ErrorCode::kInvalidArgument, "supported country pack is MX");
        options.detector.mexico = true;
    }
    if (obj.contains("requireText") && !obj.value("requireText").isBool())
        return failure(ErrorCode::kInvalidArgument, "requireText must be boolean");
    options.require_text = obj.value("requireText").toBool();
    if (obj.contains("minTextWords")) {
        const int minimum = obj.value("minTextWords").toInt(-1);
        if (minimum < 1 || minimum > 64)
            return failure(ErrorCode::kInvalidArgument, "minTextWords must be between 1 and 64");
        options.min_text_words = static_cast<std::size_t>(minimum);
    }
    const auto regions = obj.value("textRegions");
    if (!regions.isUndefined() && (!regions.isArray() || regions.toArray().size() > 32))
        return failure(ErrorCode::kInvalidArgument, "expected up to 32 text regions");
    for (const auto &entry : regions.toArray()) {
        const auto coords = entry.toArray();
        if (coords.size() != 4)
            return failure(ErrorCode::kInvalidArgument, "text region needs x, y, width and height");
        Box region{coords[0].toInt(-1), coords[1].toInt(-1), coords[2].toInt(-1),
                   coords[3].toInt(-1)};
        if (region.x < 0 || region.y < 0 || region.x > 100 || region.y > 100 || region.width <= 0 ||
            region.height <= 0 || region.width > 100 - region.x || region.height > 100 - region.y)
            return failure(ErrorCode::kInvalidArgument,
                           "text region must fit within 0 to 100 percent");
        options.text_regions.push_back(region);
    }
    const auto prefixes = obj.value("prefixes");
    if (!prefixes.isUndefined() && (!prefixes.isArray() || prefixes.toArray().size() > 64))
        return failure(ErrorCode::kInvalidArgument, "expected up to 64 literal prefixes");
    static const QRegularExpression valid(QStringLiteral("\\A[A-Za-z0-9_-]{2,32}\\z"));
    for (const auto &prefix : prefixes.toArray()) {
        if (!prefix.isString() || !valid.match(prefix.toString()).hasMatch())
            return failure(ErrorCode::kInvalidArgument, "invalid identifier prefix");
        options.detector.identifier_prefixes.push_back(prefix.toString().toStdString());
    }
    return options;
}
} // namespace secretsimage
