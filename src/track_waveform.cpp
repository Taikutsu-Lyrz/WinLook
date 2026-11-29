#include "track_waveform.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlobj.h>
#include <wrl/client.h>

namespace {
using Microsoft::WRL::ComPtr;

constexpr int waveformBins = 480;
constexpr qint64 ticksPerMillisecond = 10000;
constexpr qint64 ticksPerSecond = 1000 * ticksPerMillisecond;
constexpr qint64 maxDuration = 2 * 60 * 60 * ticksPerSecond;
constexpr DWORD audioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
constexpr DWORD mediaSource = static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE);
constexpr DWORD allStreams = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);

class MediaFoundation
{
public:
    MediaFoundation()
    {
        if (!startup || !shutdown || !createReader || !createMediaType
            || FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
            return;
        initialized = true;
        started = SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));
    }

    ~MediaFoundation()
    {
        if (started)
            shutdown();
        if (initialized)
            CoUninitialize();
        if (readwrite)
            FreeLibrary(readwrite);
        if (platform)
            FreeLibrary(platform);
    }

    bool ready() const { return started; }

private:
    template <typename Function>
    static Function load(HMODULE module, const char *name)
    {
        return module ? std::bit_cast<Function>(GetProcAddress(module, name)) : nullptr;
    }

    HMODULE platform = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE readwrite = LoadLibraryExW(L"mfreadwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&MFStartup) startup = load<decltype(startup)>(platform, "MFStartup");
    decltype(&MFShutdown) shutdown = load<decltype(shutdown)>(platform, "MFShutdown");
    bool initialized = false;
    bool started = false;

public:
    const decltype(&MFCreateSourceReaderFromURL) createReader =
        load<decltype(&MFCreateSourceReaderFromURL)>(readwrite, "MFCreateSourceReaderFromURL");
    const decltype(&MFCreateMediaType) createMediaType = load<decltype(&MFCreateMediaType)>(platform, "MFCreateMediaType");
};

qint64 sourceDuration(IMFSourceReader &reader)
{
    PROPVARIANT value{};
    qint64 duration = 0;
    if (SUCCEEDED(reader.GetPresentationAttribute(mediaSource, MF_PD_DURATION, &value)) && value.vt == VT_UI8
        && value.uhVal.QuadPart <= static_cast<quint64>(maxDuration)) {
        duration = static_cast<qint64>(value.uhVal.QuadPart);
    }
    PropVariantClear(&value);
    return duration;
}

bool readFormat(IMFSourceReader &reader, UINT32 &sampleRate, UINT32 &channels)
{
    ComPtr<IMFMediaType> format;
    GUID subtype{};
    UINT32 bits = 0;
    return SUCCEEDED(reader.GetCurrentMediaType(audioStream, &format))
        && SUCCEEDED(format->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFAudioFormat_PCM
        && SUCCEEDED(format->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) && bits == 16
        && SUCCEEDED(format->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels)) && channels > 0 && channels <= 32
        && SUCCEEDED(format->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sampleRate))
        && sampleRate > 0 && sampleRate <= 384000;
}

const QStringList audioExtensions{QStringLiteral("wav"), QStringLiteral("mp3"), QStringLiteral("m4a"),
    QStringLiteral("aac"), QStringLiteral("flac"), QStringLiteral("wma"), QStringLiteral("mp4")};

QString trackName(const QString &name)
{
    const QFileInfo file(name);
    const auto value = audioExtensions.contains(file.suffix(), Qt::CaseInsensitive) ? file.completeBaseName() : name;
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{N}]+"));
    return QString(value).normalized(QString::NormalizationForm_C).toCaseFolded()
        .replace(separators, QStringLiteral(" ")).simplified();
}

bool localAudioFile(const QFileInfo &file)
{
    const auto path = file.absoluteFilePath();
    if (!file.isAbsolute() || path.startsWith(QStringLiteral("//")) ||
        !audioExtensions.contains(file.suffix(), Qt::CaseInsensitive) || !file.isFile())
        return false;
    const auto attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES &&
        !(attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS));
}
}

TrackWaveform readTrackWaveform(const QString &path, qint64 expectedDurationMs, const std::function<bool()> &canceled)
{
    const QFileInfo file(path);
    if (canceled() || !file.isFile() || !file.isNativePath() || file.size() > 2ll * 1024 * 1024 * 1024)
        return {};

    MediaFoundation mediaFoundation;
    if (!mediaFoundation.ready())
        return {};

    const auto nativePath = QDir::toNativeSeparators(file.absoluteFilePath()).toStdWString();
    ComPtr<IMFSourceReader> reader;
    if (FAILED(mediaFoundation.createReader(nativePath.c_str(), nullptr, &reader))
        || FAILED(reader->SetStreamSelection(allStreams, FALSE))
        || FAILED(reader->SetStreamSelection(audioStream, TRUE))) {
        return {};
    }

    const auto duration = sourceDuration(*reader.Get());
    if (duration <= 0)
        return {};
    if (qAbs(expectedDurationMs - duration / ticksPerMillisecond) > qMax<qint64>(1250, expectedDurationMs / 100))
        return {{}, WaveformError::DurationMismatch};

    ComPtr<IMFMediaType> pcm;
    if (FAILED(mediaFoundation.createMediaType(&pcm))
        || FAILED(pcm->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio))
        || FAILED(pcm->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM))
        || FAILED(pcm->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16))
        || FAILED(reader->SetCurrentMediaType(audioStream, nullptr, pcm.Get()))) {
        return {};
    }

    UINT32 sampleRate = 0;
    UINT32 channels = 0;
    if (!readFormat(*reader.Get(), sampleRate, channels))
        return {};

    QVector<int> maxima(waveformBins);
    bool hasSamples = false;
    while (!canceled()) {
        LONGLONG timestamp = 0;
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(audioStream, 0, nullptr, &flags, &timestamp, &sample))
            || (flags & MF_SOURCE_READERF_ERROR)) {
            return {};
        }
        if ((flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) && !readFormat(*reader.Get(), sampleRate, channels))
            return {};
        if (sample && timestamp >= -ticksPerSecond && timestamp < duration) {
            ComPtr<IMFMediaBuffer> buffer;
            BYTE *bytes = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&bytes, nullptr, &length)))
                return {};

            const auto pcmFrameCount = qint64(length / (channels * sizeof(std::int16_t)));
            const auto *frames = reinterpret_cast<const std::int16_t *>(bytes);
            hasSamples |= pcmFrameCount > 0;
            for (qint64 frame = 0; frame < pcmFrameCount;) {
                const auto frameTime = timestamp + frame * ticksPerSecond / sampleRate;
                if (frameTime >= duration)
                    break;
                const auto bin = int(qMax<qint64>(0, frameTime) * waveformBins / duration);
                const auto nextTime = ((bin + 1) * duration + waveformBins - 1) / waveformBins;
                const auto nextFrame = ((nextTime - timestamp) * sampleRate + ticksPerSecond - 1) / ticksPerSecond;
                const auto end = qMin(pcmFrameCount, qMax(frame + 1, nextFrame));
                const auto *last = frames + end * channels;
                for (auto *value = frames + frame * channels; value < last; ++value)
                    maxima[bin] = std::max(maxima[bin], std::abs(int(*value)));
                frame = end;
            }
            buffer->Unlock();
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
            if (!hasSamples)
                return {};
            QVector<float> peaks;
            peaks.reserve(waveformBins);
            for (const auto peak : maxima)
                peaks.append(float(peak) / 32768.0f);
            return {std::move(peaks), WaveformError::None};
        }
    }
    return {};
}

TrackWaveform findTrackWaveform(const QString &title, const QString &artist, const QString &musicFolder,
                                qint64 expectedDurationMs, const std::function<bool()> &canceled, bool appleMusic)
{
    if (title.isEmpty() || expectedDurationMs <= 0 || canceled())
        return {};
    const QUrl url(title);
    const QFileInfo supplied(url.isLocalFile() ? url.toLocalFile() : title);
    if (localAudioFile(supplied)) {
        const auto exact = readTrackWaveform(supplied.absoluteFilePath(), expectedDurationMs, canceled);
        if (exact.error == WaveformError::None)
            return exact;
    }

    const auto song = trackName(title);
    const auto performer = trackName(artist);
    const auto matches = [&](const QString &value) {
        const auto name = trackName(value);
        static const QRegularExpression trackPrefix(QStringLiteral("^\\d{1,3}(?: \\d{1,3})? "));
        const auto numbered = trackPrefix.match(name);
        const auto withoutNumber = numbered.hasMatch() ? name.mid(numbered.capturedLength()) : name;
        return name == song || withoutNumber == song || (!performer.isEmpty() &&
            (withoutNumber == performer + u' ' + song || withoutNumber == song + u' ' + performer));
    };
    QSet<QString> inspected;
    const auto scan = [&](const QFileInfo &candidate) -> TrackWaveform {
        if (canceled() || !localAudioFile(candidate) || !matches(candidate.fileName()))
            return {};
        const auto key = candidate.absoluteFilePath().toCaseFolded();
        if (inspected.contains(key) || inspected.size() >= 4)
            return {};
        inspected.insert(key);
        return readTrackWaveform(candidate.absoluteFilePath(), expectedDurationMs, canceled);
    };

    PWSTR recent = nullptr;
    const bool haveRecent = SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Recent, KF_FLAG_DONT_VERIFY, nullptr, &recent));
    const auto recentFolder = haveRecent && recent ? QString::fromWCharArray(recent) : QString{};
    CoTaskMemFree(recent);
    if (!recentFolder.isEmpty()) {
        const auto links = QDir(recentFolder).entryInfoList({QStringLiteral("*.lnk")}, QDir::Files, QDir::Time);
        for (qsizetype i = 0; i < qMin<qsizetype>(48, links.size()) && !canceled(); ++i) {
            const auto &link = links.at(i);
            if (!matches(link.completeBaseName()))
                continue;
            const auto found = scan(QFileInfo(link.symLinkTarget()));
            if (found.error == WaveformError::None)
                return found;
        }
    }

    if (musicFolder.isEmpty() || canceled())
        return {};
    QStringList patterns;
    for (const auto &extension : audioExtensions)
        patterns.append(QStringLiteral("*.") + extension);
    const auto scanFolder = [&](const QString &folder) -> TrackWaveform {
        QDirIterator music(folder, patterns, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        for (int count = 0; count < 2500 && inspected.size() < 4 && !canceled() && music.hasNext(); ++count) {
            music.next();
            const auto found = scan(music.fileInfo());
            if (found.error == WaveformError::None)
                return found;
        }
        return {};
    };
    if (appleMusic) {
        const auto found = scanFolder(QDir(musicFolder).filePath(QStringLiteral("Apple Music")));
        if (found.error == WaveformError::None)
            return found;
    }
    return scanFolder(musicFolder);
}
