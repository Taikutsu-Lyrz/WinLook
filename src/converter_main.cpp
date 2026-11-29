#include "converter_formats.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPdfWriter>
#include <QProcess>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QXmlStreamReader>
#include <cstdio>

namespace {
constexpr qsizetype payloadLimit = 2 * 1024 * 1024;

bool convertLocalImage(const QString &source, const QString &destination, const QString &target)
{
    QImageReader reader(source, QFileInfo(source).suffix().toLower().toLatin1());
    reader.setAutoTransform(true);
    const auto dimensions = reader.size();
    if (dimensions.isEmpty() || qint64(dimensions.width()) * dimensions.height() > 32 * 1024 * 1024)
        return false;
    const auto image = reader.read();
    QImageWriter writer(destination, target.toLatin1());
    return !image.isNull() && writer.write(image);
}

QByteArray convertLocal(const QByteArray &input, const QString &extension, const QString &target, bool &ok)
{
    ok = true;
    if (extension == QStringLiteral("json")) {
        const auto document = QJsonDocument::fromJson(input);
        if (document.isNull()) {
            ok = false;
            return {};
        }
        if (target == QStringLiteral("yaml"))
            return document.toJson(QJsonDocument::Indented); // JSON flow syntax is valid YAML 1.2.
        QByteArray result;
        const auto array = document.isArray() ? document.array() : QJsonArray{document.object()};
        for (const auto &value : array) {
            auto line = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
            result += line.mid(1, line.size() - 2) + '\n';
        }
        return result;
    }
    if (extension == QStringLiteral("jsonl") || extension == QStringLiteral("ndjson")) {
        QJsonArray result;
        for (const auto &line : input.split('\n')) {
            if (line.trimmed().isEmpty())
                continue;
            const auto item = QJsonDocument::fromJson("[" + line + "]");
            if (item.array().size() != 1) {
                ok = false;
                return {};
            }
            result.append(item.array().first());
        }
        return QJsonDocument(result).toJson(QJsonDocument::Indented);
    }

    QString text;
    if (extension == QStringLiteral("docx")) {
        QXmlStreamReader xml(input);
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isDTD())
                break;
            if (xml.namespaceUri() != u"http://schemas.openxmlformats.org/wordprocessingml/2006/main" &&
                xml.namespaceUri() != u"http://purl.oclc.org/ooxml/wordprocessingml/main")
                continue;
            if (xml.isStartElement() && xml.name() == u"t")
                text += xml.readElementText();
            else if (xml.isStartElement() && xml.name() == u"tab")
                text += u'\t';
            else if ((xml.isStartElement() && xml.name() == u"br") || (xml.isEndElement() && xml.name() == u"p"))
                text += u'\n';
        }
        if (xml.hasError() || !xml.atEnd() || text.trimmed().isEmpty()) {
            ok = false;
            return {};
        }
    } else {
        text = QString::fromUtf8(input);
    }
    if (target == QStringLiteral("txt"))
        return text.toUtf8();
    QTextDocument document;
    document.setPlainText(text);
    if (target == QStringLiteral("html"))
        return document.toHtml().toUtf8();
    QByteArray result;
    QBuffer buffer(&result);
    buffer.open(QIODevice::WriteOnly);
    {
        QPdfWriter pdf(&buffer);
        document.print(&pdf);
    }
    ok = result.startsWith("%PDF");
    return result;
}

QByteArray readDocument(const QFileInfo &source, bool &ok)
{
    if (source.suffix().compare(QStringLiteral("docx"), Qt::CaseInsensitive) != 0) {
        QFile file(source.absoluteFilePath());
        ok = file.open(QIODevice::ReadOnly) && file.size() <= payloadLimit;
        return ok ? file.read(payloadLimit + 1) : QByteArray{};
    }
    QProcess tar;
    tar.setProcessChannelMode(QProcess::ForwardedErrorChannel);
    tar.start(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/tar.exe")),
        {QStringLiteral("-xOf"), source.absoluteFilePath(), QStringLiteral("--"), QStringLiteral("word/document.xml")});
    if (!tar.waitForStarted(3000))
        return {};
    QElapsedTimer clock;
    clock.start();
    QByteArray xml;
    while (tar.state() != QProcess::NotRunning) {
        tar.waitForReadyRead(50);
        xml += tar.readAllStandardOutput();
        if (xml.size() > payloadLimit || clock.elapsed() > 15000) {
            tar.kill();
            tar.waitForFinished(1000);
            return {};
        }
    }
    xml += tar.readAllStandardOutput();
    ok = xml.size() <= payloadLimit && tar.exitStatus() == QProcess::NormalExit && tar.exitCode() == 0;
    return xml;
}

QJsonObject convertFile(const QFileInfo &source, const QString &target, const QDir &folder)
{
    const auto extension = source.suffix().toLower();
    if (!source.isAbsolute() || !source.isFile() || !builtInTargets(extension).contains(target))
        return {{QStringLiteral("error"), QStringLiteral("Unsupported input or output format.")}};
    const auto output = folder.absoluteFilePath(source.completeBaseName() + u'.' + target);
    const auto skipped = QJsonObject{{QStringLiteral("state"), QStringLiteral("skipped")}};
    if (QFileInfo::exists(output))
        return skipped;
    QTemporaryDir temp(folder.filePath(QStringLiteral(".winlook-convert-XXXXXX")));
    if (!temp.isValid())
        return {{QStringLiteral("error"), QStringLiteral("Couldn’t prepare the output folder.")}};
    const auto staged = temp.filePath(QStringLiteral("result"));
    bool ok = false;
    if (QImageReader::supportedImageFormats().contains(extension.toLatin1())) {
        ok = convertLocalImage(source.absoluteFilePath(), staged, target);
    } else {
        const auto input = readDocument(source, ok);
        if (ok && input.size() <= payloadLimit) {
            const auto bytes = convertLocal(input, extension, target, ok);
            QFile file(staged);
            ok = ok && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
        } else {
            ok = false;
        }
    }
    if (ok && QFile::rename(staged, output))
        return {{QStringLiteral("state"), QStringLiteral("done")}, {QStringLiteral("outputs"), QJsonArray{output}}};
    if (QFileInfo::exists(output))
        return skipped;
    return {{QStringLiteral("error"), QStringLiteral("Couldn’t convert the file. Check its format and size.")}};
}

void writeResult(const QJsonObject &result)
{
    const auto json = QJsonDocument(result).toJson(QJsonDocument::Compact);
    std::fwrite(json.constData(), 1, size_t(json.size()), stdout);
    std::fputc('\n', stdout);
}
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    const auto args = app.arguments();
    if (args.size() == 4 && args.at(1) == QStringLiteral("formats") && args.at(3) == QStringLiteral("--json")) {
        writeResult({{QStringLiteral("targets"), QJsonArray::fromStringList(builtInTargets(args.at(2).toLower()))}});
        return 0;
    }
    if (args.size() < 10 || args.at(1) != QStringLiteral("convert") || args.at(2) != QStringLiteral("--to") ||
        args.mid(4, 4) != QStringList{QStringLiteral("--json"), QStringLiteral("--quiet"), QStringLiteral("--skip"), QStringLiteral("--output")}) {
        std::fputs("Usage: WinLookConverter formats <extension> --json | convert --to <format> --json --quiet --skip --output <folder> <files...>\n", stderr);
        return 2;
    }
    const QDir folder(args.at(8));
    if (!folder.isAbsolute() || !folder.exists()) {
        std::fputs("The output directory must exist.\n", stderr);
        return 2;
    }
    QJsonArray results;
    bool failed = false;
    for (qsizetype index = 9; index < args.size(); ++index) {
        const auto result = convertFile(QFileInfo(args.at(index)), args.at(3), folder);
        failed = failed || result.contains(QStringLiteral("error"));
        results.append(result);
    }
    writeResult({{QStringLiteral("files"), results}});
    return failed ? 1 : 0;
}
