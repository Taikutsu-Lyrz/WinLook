#include "screen_tools.h"

#include <QStringList>
#include <algorithm>
#include <utility>
#include <cstring>
#include <utility>
#include <windows.h>
#include <objbase.h>
#include <robuffer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {
QString fromHstring(const winrt::hstring &value)
{
    return QString::fromWCharArray(value.c_str(), int(value.size()));
}

void ensureWinRtApartment()
{
    thread_local struct ThreadApartment {
        bool initialized = false;
        ThreadApartment() { initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
        ~ThreadApartment()
        {
            if (initialized)
                CoUninitialize();
        }
    } apartment;
    (void)apartment;
}

QImage padEdgePixels(const QImage &source, int border)
{
    if (border <= 0 || source.isNull())
        return source;
    QImage padded(source.width() + 2 * border, source.height() + 2 * border, QImage::Format_ARGB32);
    const int sw = source.width();
    const int sh = source.height();
    for (int y = 0; y < padded.height(); ++y) {
        const int sy = qBound(0, y - border, sh - 1);
        const auto *src = reinterpret_cast<const QRgb *>(source.constScanLine(sy));
        auto *dst = reinterpret_cast<QRgb *>(padded.scanLine(y));
        std::fill(dst, dst + border, src[0]);
        std::memcpy(dst + border, src, size_t(sw) * sizeof(QRgb));
        std::fill(dst + border + sw, dst + padded.width(), src[sw - 1]);
    }
    return padded;
}

QImage prepareOcrImage(const QImage &source, int maxDimension)
{
    QImage image = source.convertToFormat(QImage::Format_ARGB32);
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return {};
    const int limit = maxDimension > 0 ? maxDimension : 2600;
    const int smallest = qMin(image.width(), image.height());
    const int largest = qMax(image.width(), image.height());
    // Windows.Media.Ocr accuracy improves markedly on small UI text when upscaled 2x-3x.
    int scale = 1;
    if (smallest < 40 && largest * 3 <= limit - 24)
        scale = 3;
    else if (smallest < 96 && largest * 2 <= limit - 24)
        scale = 2;
    if (scale > 1) {
        image = image.scaled(image.width() * scale, image.height() * scale,
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32);
    }
    const int maxContent = qMax(16, limit - 24);
    if (image.width() > maxContent || image.height() > maxContent) {
        image = image.scaled(maxContent, maxContent, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32);
    }
    return padEdgePixels(image, 12);
}

} // namespace

extern "C" __declspec(dllexport) void winlookOcrLanguages(QVector<OcrLanguageInfo> &output)
{
    QVector<OcrLanguageInfo> languages;
    ensureWinRtApartment();
    try {
        using winrt::Windows::Media::Ocr::OcrEngine;
        for (const auto &language : OcrEngine::AvailableRecognizerLanguages()) {
            const auto tag = fromHstring(language.LanguageTag());
            const auto display = fromHstring(language.DisplayName());
            if (!tag.isEmpty())
                languages.append({tag, display.isEmpty() ? tag : display});
        }
    } catch (const winrt::hresult_error &) {
    }
    std::stable_sort(languages.begin(), languages.end(), [](const auto &a, const auto &b) {
        return QString::localeAwareCompare(a.displayName, b.displayName) < 0;
    });
    output = std::move(languages);
}

static OcrResult recognizeImage(const QImage &image, const QString &languageTag)
{
    OcrResult output;
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        output.error = QStringLiteral("No screen area selected.");
        return output;
    }

    ensureWinRtApartment();
    try {
        using winrt::Windows::Globalization::Language;
        using winrt::Windows::Graphics::Imaging::BitmapAlphaMode;
        using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
        using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
        using winrt::Windows::Media::Ocr::OcrEngine;
        using winrt::Windows::Storage::Streams::Buffer;

        OcrEngine engine{nullptr};
        if (!languageTag.isEmpty()) {
            const auto wide = languageTag.toStdWString();
            if (Language::IsWellFormed(wide)) {
                const Language preferred(wide);
                if (OcrEngine::IsLanguageSupported(preferred))
                    engine = OcrEngine::TryCreateFromLanguage(preferred);
            }
        }
        if (!engine)
            engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            const auto available = OcrEngine::AvailableRecognizerLanguages();
            if (available.Size() > 0)
                engine = OcrEngine::TryCreateFromLanguage(available.GetAt(0));
        }
        if (!engine) {
            output.engineUnavailable = true;
            output.error = QStringLiteral("Install a Windows language pack to use offline OCR.");
            return output;
        }

        const int maxDim = int(OcrEngine::MaxImageDimension());
        const QImage prepared = prepareOcrImage(image, maxDim);
        if (prepared.isNull()) {
            output.error = QStringLiteral("Couldn’t prepare the captured region.");
            return output;
        }

        const size_t rowBytes = size_t(prepared.width()) * 4;
        const size_t totalBytes = rowBytes * size_t(prepared.height());
        if (totalBytes == 0 || totalBytes > 64 * 1024 * 1024) {
            output.error = QStringLiteral("Selected area is too large for OCR.");
            return output;
        }

        Buffer buffer(static_cast<uint32_t>(totalBytes));
        buffer.Length(static_cast<uint32_t>(totalBytes));
        auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();
        uint8_t *destination = nullptr;
        winrt::check_hresult(byteAccess->Buffer(&destination));
        for (int y = 0; y < prepared.height(); ++y)
            std::memcpy(destination + size_t(y) * rowBytes, prepared.constScanLine(y), rowBytes);

        const auto bitmap = SoftwareBitmap::CreateCopyFromBuffer(
            buffer, BitmapPixelFormat::Bgra8, prepared.width(), prepared.height(), BitmapAlphaMode::Ignore);

        const auto recognized = engine.RecognizeAsync(bitmap).get();
        QStringList lines;
        for (const auto &line : recognized.Lines()) {
            const auto text = fromHstring(line.Text()).trimmed();
            if (!text.isEmpty())
                lines.append(text);
        }
        output.ok = true;
        output.lineCount = int(lines.size());
        output.text = lines.join(u'\n');
        return output;
    } catch (const winrt::hresult_error &) {
        output.error = QStringLiteral("Windows OCR couldn’t read the selection.");
        return output;
    }
}

extern "C" __declspec(dllexport) void winlookRecognizeImage(const QImage &image, const QString &language, OcrResult &output)
{
    output = recognizeImage(image, language);
}
