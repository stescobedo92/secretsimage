#include "secretsimage/files.hpp"
#include "secretsimage/pipeline.hpp"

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
        if (key != "version" && key != "country" && key != "prefixes" && key != "requireText")
            return failure(ErrorCode::kInvalidArgument, "unknown profile field");
    PipelineOptions options;
    if (obj.contains("country")) {
        if (obj.value("country").toString() != "MX")
            return failure(ErrorCode::kInvalidArgument, "supported country pack is MX");
        options.detector.mexico = true;
    }
    if (obj.contains("requireText") && !obj.value("requireText").isBool())
        return failure(ErrorCode::kInvalidArgument, "requireText must be boolean");
    options.require_text = obj.value("requireText").toBool();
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
