#pragma once

#include <QImageReader>
#include <QImageWriter>
#include <QStringList>

inline QStringList builtInTargets(const QString &extension)
{
    if (extension == QStringLiteral("docx"))
        return {QStringLiteral("txt"), QStringLiteral("pdf"), QStringLiteral("html")};
    if (extension == QStringLiteral("txt"))
        return {QStringLiteral("pdf"), QStringLiteral("html")};
    if (extension == QStringLiteral("json"))
        return {QStringLiteral("yaml"), QStringLiteral("jsonl")};
    if (extension == QStringLiteral("jsonl") || extension == QStringLiteral("ndjson"))
        return {QStringLiteral("json")};
    static const auto readable = QImageReader::supportedImageFormats();
    static const auto writable = QImageWriter::supportedImageFormats();
    if (!readable.contains(extension.toLatin1()))
        return {};
    const auto input = extension == QStringLiteral("jpeg") ? QStringLiteral("jpg") : extension;
    QStringList targets;
    for (const auto &format : {QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("webp"),
                               QStringLiteral("bmp"), QStringLiteral("tiff"), QStringLiteral("ico")}) {
        if (format != input && writable.contains(format.toLatin1()))
            targets.push_back(format);
    }
    return targets;
}
