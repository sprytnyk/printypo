#include "ToneEngine.h"

#include <QRgba64>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace pp {

namespace {

struct Stats {
    double mean = 0.0;
    double p25 = 0.0;
    double p50 = 0.0;
    double p995 = 0.0;
};

Stats analyse(const QImage &image)
{
    Stats stats;
    if (image.isNull())
        return stats;
    const QImage source = image.format() == QImage::Format_RGBA64_Premultiplied
                              ? image
                              : image.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    if (source.format() != QImage::Format_RGBA64_Premultiplied || source.width() <= 0 ||
        source.height() <= 0)
        return stats;

    const int bins = 1024;
    std::vector<double> histogram(bins, 0.0);
    double sum = 0.0;
    double count = 0.0;

    auto accumulate = [&](const QRgba64 &pixel) {
        const quint16 alpha = pixel.alpha();
        if (alpha == 0)
            return;
        const double scale = 65535.0 / alpha;
        const double red = std::min(1.0, pixel.red() * scale / 65535.0);
        const double green = std::min(1.0, pixel.green() * scale / 65535.0);
        const double blue = std::min(1.0, pixel.blue() * scale / 65535.0);
        const double luminance = 0.2126 * red + 0.7152 * green + 0.0722 * blue;
        sum += luminance;
        ++count;
        const int bin = std::clamp(static_cast<int>(luminance * (bins - 1)), 0, bins - 1);
        histogram[bin] += 1.0;
    };

    const qsizetype pixelBytes = qsizetype(sizeof(QRgba64));
    // Both paths read width whole pixels from the start of the line, so a
    // stride shorter than the pixel data would read past the scanline. Qt
    // should never hand us one; refusing it keeps the fallback honest.
    if (source.bytesPerLine() < source.width() * pixelBytes)
        return stats;
    // The fast path reads whole 64-bit pixels straight out of the scanline, so
    // it is only taken when the layout actually is that: a stride of whole
    // pixels, starting at an address aligned for QRgba64.
    const bool direct = source.bytesPerLine() % pixelBytes == 0;

    for (int y = 0; y < source.height(); ++y) {
        const uchar *line = source.constScanLine(y);
        if (direct && reinterpret_cast<quintptr>(line) % alignof(QRgba64) == 0) {
            const QRgba64 *pixels = reinterpret_cast<const QRgba64 *>(line);
            for (int x = 0; x < source.width(); ++x)
                accumulate(pixels[x]);
        } else {
            // Same pixels, read bytewise, so an unexpected layout can never be
            // interpreted as RGBA64 or read past the scanline.
            for (int x = 0; x < source.width(); ++x) {
                QRgba64 pixel = qRgba64(0, 0, 0, 0);
                std::memcpy(&pixel, line + x * pixelBytes, sizeof(QRgba64));
                accumulate(pixel);
            }
        }
    }
    if (count <= 0.0)
        return stats;
    stats.mean = sum / count;

    auto percentile = [&](double fraction) {
        const double target = fraction * count;
        double running = 0.0;
        for (int i = 0; i < bins; ++i) {
            running += histogram[i];
            if (running >= target)
                return static_cast<double>(i) / (bins - 1);
        }
        return 1.0;
    };
    stats.p25 = percentile(0.25);
    stats.p50 = percentile(0.50);
    stats.p995 = percentile(0.995);
    return stats;
}

} // namespace

PhotoTone ToneEngine::suggest(const QImage &linearSample)
{
    PhotoTone tone;
    if (linearSample.isNull())
        return tone;
    const Stats stats = analyse(linearSample);
    if (stats.mean <= 0.0)
        return tone;

    if (stats.mean < 0.16) {
        tone.exposureEv = std::min(0.35, std::log2(0.18 / stats.mean));
        if (stats.p995 > 0.0)
            tone.exposureEv =
                std::min(tone.exposureEv, std::max(0.0, std::log2(0.98 / stats.p995)));
        // Keep the lift small when even the highlights are dark.
        if (stats.p995 < 0.22)
            tone.exposureEv = std::min(tone.exposureEv, 0.15);
    } else if (stats.p25 > 0.25 && stats.p25 < 0.75) {
        // Stop darkening as soon as one of these brightness limits is reached.
        const double meanScale = 0.48 / stats.mean;
        const double medianScale = 0.50 / stats.p50;
        const double lowerQuartileScale = 0.25 / stats.p25;
        const double minimumScale = std::max({meanScale, medianScale, lowerQuartileScale});
        tone.exposureEv = std::clamp(std::log2(minimumScale), -0.35, 0.0);
    }

    if (tone.exposureEv > 0.0)
        tone.shadowLift = std::clamp((0.16 - stats.p50) * 0.6, 0.0, 0.12);
    const double highlightAfterDarkening = stats.p995 * std::exp2(std::min(0.0, tone.exposureEv));
    if (highlightAfterDarkening > 0.95)
        tone.highlightCompress = std::min(0.06, (highlightAfterDarkening - 0.95) * 1.2);
    return tone;
}

} // namespace pp
