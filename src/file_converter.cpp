#include "file_converter.h"
#include "converter_formats.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QCache>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QPointer>
#include <QProgressBar>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <memory>
#include <utility>

namespace {

const auto cliName = QStringLiteral("filee-cli.exe");
const auto imageCliName = QStringLiteral("magick.exe");
const auto imageVersion = QStringLiteral("7.1.2-36");
constexpr qint64 archiveBytes = 12189111;
constexpr auto archiveSha256 = "1d8f948f7ed789a74f69bf3dedc60c3935bbef69f283406cee01d35868c6d971";
constexpr qint64 imageCliBytes = 32596144;

QString imageFolder()
{
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    return local.isEmpty() ? QString{} : QDir(local).filePath(QStringLiteral("WinLook/Plugins/FileConverter/") + imageVersion);
}

const QByteArray legacyImagePolicy = QByteArrayLiteral(R"xml(<?xml version="1.0"?>
<policymap>
  <policy domain="delegate" rights="none" pattern="*"/>
  <policy domain="filter" rights="none" pattern="*"/>
  <policy domain="path" rights="none" pattern="@*"/>
  <policy domain="coder" rights="none" pattern="*"/>
  <policy domain="coder" rights="read|write" pattern="{JPEG,PNG,WEBP,BMP,BMP2,BMP3,GIF,TIFF,ICO,ICON,AVIF,HEIC}"/>
  <policy domain="resource" name="memory" value="128MiB"/>
  <policy domain="resource" name="map" value="256MiB"/>
  <policy domain="resource" name="disk" value="256MiB"/>
  <policy domain="resource" name="width" value="16KP"/>
  <policy domain="resource" name="height" value="16KP"/>
  <policy domain="resource" name="list-length" value="32"/>
  <policy domain="resource" name="time" value="90"/>
  <policy domain="resource" name="thread" value="2"/>
</policymap>
)xml");

const QByteArray imagePolicy = QByteArray(legacyImagePolicy).replace("AVIF,HEIC}",
    "AVIF,HEIC,JXL,JP2,QOI,TGA,PPM,PGM,PBM,PAM,DDS,PCX}\"/>\n"
    "  <policy domain=\"coder\" rights=\"read\" pattern=\"PSD");

const QStringList imageTargets{QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("webp"),
    QStringLiteral("bmp"), QStringLiteral("gif"), QStringLiteral("tiff"), QStringLiteral("ico"),
    QStringLiteral("avif"), QStringLiteral("jxl"), QStringLiteral("jp2"), QStringLiteral("qoi"),
    QStringLiteral("tga"), QStringLiteral("dds"), QStringLiteral("pcx"), QStringLiteral("ppm"),
    QStringLiteral("pgm"), QStringLiteral("pbm"), QStringLiteral("pam")};

QString imageFormat(const QString &extension)
{
    if (extension == QStringLiteral("jpg") || extension == QStringLiteral("jpeg"))
        return QStringLiteral("JPEG");
    if (extension == QStringLiteral("tif") || extension == QStringLiteral("tiff"))
        return QStringLiteral("TIFF");
    if (imageTargets.contains(extension) || extension == QStringLiteral("psd"))
        return extension.toUpper();
    return {};
}

QString validateExecutable(const QString &path)
{
    const QFileInfo file(path);
    return file.isAbsolute() && file.isFile() && file.isExecutable() &&
        file.fileName().compare(cliName, Qt::CaseInsensitive) == 0 ? file.absoluteFilePath() : QString{};
}

QString inputFormat(const QString &path)
{
    const QFileInfo file(path);
    const auto name = file.fileName().toLower();
    for (const auto &compound : {QStringLiteral("tar.gz"), QStringLiteral("tar.bz2"),
                                 QStringLiteral("tar.xz"), QStringLiteral("tar.zst")}) {
        if (name.endsWith(QLatin1Char('.') + compound))
            return compound;
    }
    return file.suffix().toLower();
}

bool formatId(const QString &value)
{
    static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9._+-]{0,31}$"));
    return pattern.match(value).hasMatch();
}

class ConversionPanel final : public QWidget {
public:
    ConversionPanel(QWidget *parent, QString cli, const QStringList &files, std::function<void()> close,
                    FileConverter::FormatPicker pickFormat, const std::function<QLabel *(const QString &)> &label,
                    const std::function<QAbstractButton *(const QString &, bool)> &button)
        : QWidget(parent), program(std::move(cli)),
          native(QFileInfo(program).fileName().compare(QStringLiteral("WinLookConverter.exe"), Qt::CaseInsensitive) == 0), lightweight(QFileInfo(program).fileName() == imageCliName), closePanel(std::move(close))
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);
        status = label(QStringLiteral("Checking available formats…"));
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        layout->addWidget(status);
        formats = button(QString(), false);
        formats->setAccessibleName(QStringLiteral("Output format"));
        connect(formats, &QAbstractButton::clicked, this, [this, pickFormat = std::move(pickFormat)] {
            pickFormat(formats, targets, target, [panel = QPointer<ConversionPanel>(this)](QString format) {
                if (panel && panel->formats->isEnabled() && panel->targets.contains(format))
                    panel->setTarget(format);
            });
        });
        auto *formatRow = new QWidget;
        choices = formatRow;
        auto *formatLayout = new QHBoxLayout(formatRow);
        formatLayout->setContentsMargins(0, 0, 0, 0);
        formatLayout->addWidget(label(QStringLiteral("Convert to")));
        formatLayout->addWidget(formats, 1);
        formatRow->hide();
        layout->addWidget(formatRow);
        folder = button(QStringLiteral("Save next to the originals"), false);
        folder->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        folder->setToolTip(QStringLiteral("Choose a different output folder"));
        folder->hide();
        layout->addWidget(folder);
        connect(folder, &QAbstractButton::clicked, this, [this] {
            const auto initial = output.isEmpty() ? QFileInfo(inputs.first()).absolutePath() : output;
            const auto selected = QFileDialog::getExistingDirectory(this, QStringLiteral("Save converted files"), initial);
            if (!selected.isEmpty()) {
                output = selected;
                folder->setText(folder->fontMetrics().elidedText(QDir::toNativeSeparators(output), Qt::ElideMiddle,
                    qMax(40, folder->width() - 22)));
                folder->setToolTip(QDir::toNativeSeparators(output));
            }
        });
        progress = new QProgressBar;
        progress->setRange(0, 0);
        progress->setTextVisible(false);
        progress->setAccessibleName(QStringLiteral("File conversion progress"));
        layout->addWidget(progress);
        start = button(QStringLiteral("Convert"), true);
        start->setEnabled(false);
        layout->addWidget(start, 0, Qt::AlignRight);
        connect(start, &QAbstractButton::clicked, this, [this] { convert(); });
        for (const auto &path : files) {
            const QFileInfo source(path);
            const auto extension = inputFormat(path);
            if (!source.isAbsolute() || !source.isFile() || !formatId(extension)) {
                status->setText(QStringLiteral("Drop individual files with a supported extension."));
                progress->hide();
                return;
            }
            inputs.append(source.absoluteFilePath());
            extensions.append(extension);
        }
        extensions.removeDuplicates();
        if (native) {
            targets = FileConverter::nativeTargets(inputs);
            extensions.clear();
        } else if (lightweight) {
            for (const auto &extension : std::as_const(extensions)) {
                if (imageFormat(extension).isEmpty()) {
                    status->setText(QStringLiteral("The image engine couldn’t match this file type."));
                    progress->hide();
                    return;
                }
            }
            targets = imageTargets;
            extensions.clear();
        }
        lookupFormats();
    }

    ~ConversionPanel() override
    {
        for (auto *process : findChildren<QProcess *>(QString(), Qt::FindDirectChildrenOnly))
            process->disconnect(this);
    }

private:
    using Reply = std::function<void(int, QByteArrayView, QByteArrayView)>;

    void run(const QStringList &args, Reply reply, bool lookup,
             const QString &input = {}, const QString &outputFile = {})
    {
        auto *process = new QProcess(this);
        process->setWorkingDirectory(QFileInfo(program).absolutePath());
        if (native) {
            auto environment = QProcessEnvironment::systemEnvironment();
            const auto runtime = QCoreApplication::applicationDirPath();
            environment.insert(QStringLiteral("PATH"), QDir::toNativeSeparators(runtime) + u';' +
                environment.value(QStringLiteral("PATH")));
            environment.insert(QStringLiteral("QT_PLUGIN_PATH"), runtime + u';' +
                environment.value(QStringLiteral("QT_PLUGIN_PATH")));
            process->setProcessEnvironment(environment);
        }
        if (lightweight) {
            auto environment = QProcessEnvironment::systemEnvironment();
            environment.insert(QStringLiteral("MAGICK_CONFIGURE_PATH"), QFileInfo(program).absolutePath());
            environment.insert(QStringLiteral("MAGICK_OCL_DEVICE"), QStringLiteral("off"));
            process->setProcessEnvironment(environment);
            process->setStandardInputFile(input);
            process->setStandardOutputFile(outputFile);
        }
        auto result = std::make_shared<std::pair<QByteArray, QByteArray>>();
        const auto read = [process, result] {
            result->first.append(process->readAllStandardOutput());
            result->second.append(process->readAllStandardError());
            if (result->first.size() + result->second.size() > 2 * 1024 * 1024)
                process->kill();
        };
        connect(process, &QProcess::readyReadStandardOutput, this, read);
        connect(process, &QProcess::readyReadStandardError, this, read);
        connect(process, &QProcess::errorOccurred, this, [process, reply](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
                return;
            const auto explanation = process->errorString().toUtf8();
            process->deleteLater();
            reply(-1, {}, explanation);
        });
        connect(process, &QProcess::finished, this, [process, result, reply, read](int code, QProcess::ExitStatus exit) {
            read();
            process->deleteLater();
            reply(exit == QProcess::NormalExit ? code : -1, result->first, result->second);
        });
        if (lookup) {
            QTimer::singleShot(20000, process, [process] {
                if (process->state() != QProcess::NotRunning)
                    process->kill();
            });
        }
        process->start(program, args);
    }

    void lookupFormats()
    {
        if (extensions.isEmpty()) {
            progress->hide();
            if (targets.isEmpty()) {
                status->setText(QStringLiteral("Filee has no common output format for these files. Its optional engines may add more formats."));
                return;
            }
            const bool textOnly = native && extensionsForNotice();
            status->setText(textOnly ? QStringLiteral("Exports document text without the original layout or images.")
                : inputs.size() > 1 ? tr("%n files will use the selected format.", nullptr, int(inputs.size())) : QString());
            status->setVisible(textOnly || inputs.size() > 1);
            setTarget(targets.first());
            choices->show();
            folder->show();
            start->setEnabled(true);
            return;
        }

        const auto extension = extensions.takeFirst();
        const QFileInfo engine(program);
        const auto key = program + u'|' + QString::number(engine.lastModified().toMSecsSinceEpoch()) + u'|' + extension;
        static QCache<QString, QStringList> lookupCache(128);
        const auto apply = [this](QStringList available) {
            if (haveTargets)
                available.removeIf([this](const auto &item) { return !targets.contains(item); });
            targets = std::move(available);
            if (targets.isEmpty())
                extensions.clear();
            haveTargets = true;
            lookupFormats();
        };
        if (const auto *cached = lookupCache.object(key)) {
            apply(*cached);
            return;
        }
        run({QStringLiteral("formats"), extension, QStringLiteral("--json")},
            [this, extension, key, apply](int code, QByteArrayView result, QByteArrayView) {
                const auto object = QJsonDocument::fromJson(result.toByteArray()).object();
                const auto advertised = object.value(QStringLiteral("targets"));
                if (code != 0 || !advertised.isArray()) {
                    progress->hide();
                    status->setText(QStringLiteral("Filee couldn’t list formats for .%1. Use a current Filee release and a supported input file.").arg(extension));
                    return;
                }
                QStringList available;
                for (const auto &entry : advertised.toArray()) {
                    const auto id = entry.toString();
                    if (formatId(id) && !available.contains(id))
                        available.append(id);
                }
                lookupCache.insert(key, new QStringList(available));
                apply(std::move(available));
            }, true);
    }

    bool extensionsForNotice() const
    {
        return std::any_of(inputs.cbegin(), inputs.cend(), [](const auto &file) {
            return inputFormat(file) == QStringLiteral("docx");
        });
    }

    void setTarget(const QString &format)
    {
        target = format;
        formats->setText(format.toUpper() + QStringLiteral("  ▾"));
        formats->setAccessibleDescription(format.toUpper());
    }

    void convert()
    {
        if (finished) {
            QDesktopServices::openUrl(QUrl::fromLocalFile(resultFolder));
            closePanel();
            return;
        }
        if (!formatId(target) || !targets.contains(target))
            return;
        formats->setEnabled(false);
        folder->setEnabled(false);
        start->setEnabled(false);
        progress->show();
        if (lightweight)
            convertImage();
        else
            convertBatch();
    }

    void convertImage()
    {
        status->setText(tr("Converting %n file(s)…", nullptr, int(inputs.size())));
        while (nextInput < inputs.size()) {
            const QFileInfo input(inputs.at(nextInput++));
            const QDir outputFolder(output.isEmpty() ? input.absolutePath() : output);
            const auto destination = outputFolder.filePath(input.completeBaseName() + u'.' + target);
            if (QFileInfo::exists(destination)) {
                ++skipped;
                continue;
            }
            auto temporary = std::make_shared<QTemporaryDir>(outputFolder.filePath(QStringLiteral(".winlook-image-XXXXXX")));
            if (!temporary->isValid()) {
                if (failure.isEmpty())
                    failure = QStringLiteral("Couldn’t write to the selected output folder.");
                continue;
            }
            const auto staged = temporary->filePath(QStringLiteral("image"));
            QStringList args{imageFormat(inputFormat(input.absoluteFilePath())) + QStringLiteral(":-[0]"),
                QStringLiteral("-auto-orient"), QStringLiteral("-depth"), QStringLiteral("8")};
            if (target == QStringLiteral("jpg") || target == QStringLiteral("pcx") ||
                target == QStringLiteral("ppm") || target == QStringLiteral("pgm") || target == QStringLiteral("pbm"))
                args << QStringLiteral("-background") << QStringLiteral("white")
                     << QStringLiteral("-alpha") << QStringLiteral("remove");
            if (target == QStringLiteral("ico"))
                args << QStringLiteral("-resize") << QStringLiteral("256x256>");
            if (target == QStringLiteral("jpg") || target == QStringLiteral("webp") || target == QStringLiteral("avif"))
                args << QStringLiteral("-quality") << QStringLiteral("85");
            args << (imageFormat(target) + QStringLiteral(":-"));
            run(args, [this, temporary, staged, destination, outputFolder](int code, QByteArrayView, QByteArrayView errors) {
                if (code == 0 && QFileInfo(staged).size() > 0 && QFile::rename(staged, destination)) {
                    ++converted;
                    if (resultFolder.isEmpty())
                        resultFolder = outputFolder.absolutePath();
                } else if (QFileInfo::exists(destination)) {
                    ++skipped;
                } else if (failure.isEmpty()) {
                    failure = QString::fromUtf8(errors).simplified().left(240);
                    if (failure.isEmpty())
                        failure = QStringLiteral("An image could not be written.");
                }
                convertImage();
            }, false, input.absoluteFilePath(), staged);
            return;
        }
        finishConversion();
    }

    void convertBatch()
    {
        if (nextInput >= inputs.size()) {
            finishConversion();
            return;
        }
        status->setText(tr("Converting %n file(s)…", nullptr, int(inputs.size())));
        const auto destination = output.isEmpty() ? QFileInfo(inputs.at(nextInput)).absolutePath() : output;
        QStringList args{QStringLiteral("convert"), QStringLiteral("--to"), target,
                         QStringLiteral("--json"), QStringLiteral("--quiet"), QStringLiteral("--skip"),
                         QStringLiteral("--output"), destination};
        qsizetype commandLength = program.size() + destination.size() + 96;
        // Leave room for Windows argument quoting and the executable path.
        while (nextInput < inputs.size()) {
            const auto &path = inputs.at(nextInput);
            commandLength += path.size() + 3;
            if (nextInput > batchFirst && (commandLength > 26000 ||
                (output.isEmpty() && QFileInfo(path).absolutePath() != destination)))
                break;
            args.append(path);
            ++nextInput;
        }
        const auto count = nextInput - batchFirst;
        batchFirst = nextInput;
        run(args, [this, count](int code, QByteArrayView response, QByteArrayView errors) {
            const auto result = QJsonDocument::fromJson(response.toByteArray()).object();
            if (result.isEmpty()) {
                failure = QString::fromUtf8(errors).simplified().left(300);
                if (failure.isEmpty())
                    failure = QStringLiteral("The converter did not return a result.");
                finishConversion();
                return;
            }
            qsizetype successes = 0;
            for (const auto &entry : result.value(QStringLiteral("files")).toArray()) {
                const auto file = entry.toObject();
                const auto outputs = file.value(QStringLiteral("outputs")).toArray();
                const auto state = file.value(QStringLiteral("state")).toString();
                if (state == QStringLiteral("done") && !outputs.isEmpty()) {
                    ++successes;
                    if (resultFolder.isEmpty()) {
                        const QFileInfo first(outputs.first().toString());
                        if (first.isAbsolute() && first.exists())
                            resultFolder = first.absolutePath();
                    }
                } else if (state == QStringLiteral("skipped")) {
                    ++skipped;
                } else if (failure.isEmpty()) {
                    failure = file.value(QStringLiteral("error")).toString().simplified().left(300);
                }
            }
            converted += qMin(count, successes);
            if (failure.isEmpty() && code != 0)
                failure = QStringLiteral("The converter couldn’t convert one or more files.");
            convertBatch();
        }, false);
    }

    void finishConversion()
    {
        progress->hide();
        finished = true;
        auto summary = QStringLiteral("Converted %1 of %2 files.").arg(converted).arg(inputs.size());
        if (skipped > 0)
            summary += QLatin1Char('\n') + tr("%n existing output file(s) kept.", nullptr, int(skipped));
        if (!failure.isEmpty())
            summary += QLatin1Char('\n') + failure;
        status->setText(summary);
        status->show();
        start->setText(QStringLiteral("Open output folder"));
        start->setEnabled(!resultFolder.isEmpty());
    }

    QString program, target, output, resultFolder, failure;
    const bool native, lightweight;
    const std::function<void()> closePanel;
    QWidget *choices = nullptr;
    QStringList inputs, extensions, targets;
    qsizetype nextInput = 0, batchFirst = 0, converted = 0, skipped = 0;
    bool haveTargets = false, finished = false;
    QLabel *status = nullptr;
    QAbstractButton *formats = nullptr;
    QAbstractButton *folder = nullptr, *start = nullptr;
    QProgressBar *progress = nullptr;
};

}

QString FileConverter::executable(const QString &custom)
{
    if (const auto installed = lightweightExecutable(); !installed.isEmpty())
        return installed;
    return fileeExecutable(custom);
}

bool FileConverter::supportsLightweight(const QStringList &files)
{
    return std::all_of(files.cbegin(), files.cend(), [](const QString &file) {
        return !imageFormat(inputFormat(file)).isEmpty();
    });
}

QStringList FileConverter::nativeTargets(const QStringList &files)
{
    if (files.isEmpty())
        return {};
    auto result = builtInTargets(inputFormat(files.first()));
    for (const auto &file : files) {
        const auto supported = builtInTargets(inputFormat(file));
        result.removeIf([&](const auto &format) { return !supported.contains(format); });
    }
    return result;
}

QString FileConverter::nativeExecutable(const QString &custom)
{
    const QFileInfo file(custom);
    if (file.isAbsolute() && file.isExecutable() && file.isFile() &&
        file.fileName().compare(QStringLiteral("WinLookConverter.exe"), Qt::CaseInsensitive) == 0)
        return file.absoluteFilePath();
    return {};
}

QString FileConverter::fileeExecutable(const QString &custom)
{
    if (const auto path = resolveFileeSelection(custom); !path.isEmpty())
        return path;
    const auto key = QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{C8686E06-8327-40A2-B0F7-3DEDD61D9248}_is1");
    for (const auto &hive : {QStringLiteral("HKEY_CURRENT_USER\\"), QStringLiteral("HKEY_LOCAL_MACHINE\\")}) {
        const QSettings install(hive + key, QSettings::NativeFormat);
        const auto location = install.value(QStringLiteral("InstallLocation")).toString();
        if (!location.isEmpty()) {
            const auto path = validateExecutable(QDir(location).filePath(cliName));
            if (!path.isEmpty())
                return path;
        }
    }
    for (const auto &base : {qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs"),
                             qEnvironmentVariable("ProgramFiles")}) {
        if (!base.isEmpty()) {
            const auto path = validateExecutable(QDir(base).filePath(QStringLiteral("Filee/") + cliName));
            if (!path.isEmpty())
                return path;
        }
    }
    return {};
}

QString FileConverter::resolveFileeSelection(const QString &path)
{
    const QFileInfo file(path);
    if (file.isAbsolute() && file.isFile() &&
        file.fileName().compare(QStringLiteral("Filee.exe"), Qt::CaseInsensitive) == 0)
        return validateExecutable(file.absoluteDir().filePath(cliName));
    return validateExecutable(path);
}

QString FileConverter::lightweightExecutable()
{
    const auto folder = imageFolder();
    if (folder.isEmpty())
        return {};
    const QFileInfo binary(QDir(folder).filePath(imageCliName));
    QFile policy(QDir(folder).filePath(QStringLiteral("policy.xml")));
    if (!binary.isFile() || binary.size() != imageCliBytes || !policy.open(QIODevice::ReadOnly))
        return {};
    const auto installedPolicy = policy.read(imagePolicy.size() + 1);
    if (installedPolicy != imagePolicy) {
        if (installedPolicy != legacyImagePolicy)
            return {};
        policy.close();
        QSaveFile updated(policy.fileName());
        if (!updated.open(QIODevice::WriteOnly) || updated.write(imagePolicy) != imagePolicy.size() || !updated.commit())
            return {};
    }
    return binary.absoluteFilePath();
}

qint64 FileConverter::downloadSize()
{
    return archiveBytes;
}

bool FileConverter::removeLightweight()
{
    const auto executable = lightweightExecutable();
    if (executable.isEmpty())
        return true;
    if (!QFile::remove(executable))
        return false;
    const QDir folder(imageFolder());
    for (const auto &file : {QStringLiteral("policy.xml"), QStringLiteral("LICENSE.txt"), QStringLiteral("NOTICE.txt")})
        QFile::remove(folder.filePath(file));
    QDir().rmdir(folder.absolutePath());
    return true;
}

void FileConverter::download(QWidget *parent, std::function<void(QString)> finished, std::function<void(int)> progress)
{
    if (!lightweightExecutable().isEmpty()) {
        finished({});
        return;
    }
    const auto target = imageFolder();
    const auto root = QFileInfo(target).absolutePath();
    if (target.isEmpty() || !QDir().mkpath(root)) {
        finished(QStringLiteral("Couldn’t create the converter folder."));
        return;
    }
    struct Download {
        explicit Download(const QString &root) : directory(QDir(root).filePath(QStringLiteral(".install-XXXXXX"))) {}
        QTemporaryDir directory;
        QFile archive;
        QCryptographicHash hash{QCryptographicHash::Sha256};
    };
    auto download = std::make_shared<Download>(root);
    download->archive.setFileName(download->directory.filePath(QStringLiteral("ImageMagick.7z")));
    if (!download->directory.isValid() || !download->archive.open(QIODevice::WriteOnly)) {
        finished(QStringLiteral("Couldn’t stage the converter download."));
        return;
    }

    auto *network = new QNetworkAccessManager(parent);
    const QUrl url(QStringLiteral("https://github.com/ImageMagick/ImageMagick/releases/download/%1/ImageMagick-%1-portable-Q16-x64.7z").arg(imageVersion));
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "WinLook");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(25000);
    auto *reply = network->get(request);
    reply->setReadBufferSize(256 * 1024);
    const auto write = [reply, download] {
        if (reply->bytesAvailable() > archiveBytes - download->archive.pos())
            return false;
        const auto bytes = reply->readAll();
        download->hash.addData(bytes);
        return download->archive.write(bytes) == bytes.size();
    };
    QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, write] {
        if (!write())
            reply->abort();
    });
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply, [progress](qint64 received, qint64) {
        progress(qBound(0, int(received * 100 / archiveBytes), 99));
    });
    QObject::connect(reply, &QNetworkReply::finished, parent, [parent, network, reply, download, target, write, finished, progress] {
        network->deleteLater();
        if (reply->error() != QNetworkReply::NoError || !write() || !download->archive.flush() ||
            download->archive.size() != archiveBytes || download->hash.result().toHex() != archiveSha256) {
            finished(QStringLiteral("The converter download failed or didn’t match the official checksum."));
            return;
        }
        download->archive.close();
        const auto payload = download->directory.filePath(QStringLiteral("converter"));
        if (!QDir().mkpath(payload)) {
            finished(QStringLiteral("Couldn’t prepare the converter files."));
            return;
        }
        progress(-1);
        auto *unpack = new QProcess(parent);
        unpack->setProgram(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/tar.exe")));
        unpack->setArguments({QStringLiteral("-xf"), download->archive.fileName(), QStringLiteral("-C"), payload,
            QStringLiteral("--"), imageCliName, QStringLiteral("LICENSE.txt"), QStringLiteral("NOTICE.txt")});
        QObject::connect(unpack, &QProcess::errorOccurred, parent, [unpack, finished](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                unpack->deleteLater();
                finished(QStringLiteral("Windows couldn’t unpack the converter."));
            }
        });
        QObject::connect(unpack, &QProcess::finished, parent,
            [unpack, download, payload, target, finished](int code, QProcess::ExitStatus exit) {
            unpack->deleteLater();
            const QDir staged(payload);
            QSaveFile policy(staged.filePath(QStringLiteral("policy.xml")));
            if (exit != QProcess::NormalExit || code != 0 || QFileInfo(staged.filePath(imageCliName)).size() != imageCliBytes ||
                !policy.open(QIODevice::WriteOnly) || policy.write(imagePolicy) != imagePolicy.size() || !policy.commit() ||
                !QDir().rename(payload, target)) {
                finished(QStringLiteral("Couldn’t install the converter files."));
                return;
            }
            finished({});
        });
        QTimer::singleShot(30000, unpack, [unpack] {
            if (unpack->state() != QProcess::NotRunning)
                unpack->kill();
        });
        unpack->start();
    });
}

QWidget *FileConverter::createPanel(QWidget *parent, const QString &executable, const QStringList &files,
                                    std::function<void()> close, FormatPicker pickFormat,
                                    std::function<QLabel *(const QString &)> label,
                                    std::function<QAbstractButton *(const QString &, bool)> button)
{
    return new ConversionPanel(parent, executable, files, std::move(close), std::move(pickFormat), label, button);
}
