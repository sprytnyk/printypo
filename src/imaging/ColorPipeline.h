#pragma once

#include "ImageSource.h"
#include "Result.h"

#include <QImage>

#include <stop_token>

namespace pp {

class ColorPipeline
{
public:
    static QImage toLinear(const SourceImage &source, const ColorRecipe &recipe,
                           int maxDimension = 0, const std::stop_token &token = {});

    static QImage linearToSrgb(const QImage &linearPremultiplied, bool grayscale = false,
                               const std::stop_token &token = {});

    static int bandsFor(const QSize &size);

    static QImage linearToSrgbBanded(const QImage &linearPremultiplied, bool grayscale, int bands,
                                     const std::stop_token &token = {});

    static QImage srgbToLinear(const QImage &srgbArgb, const std::stop_token &token = {});

    static QColor linearColor(QRgb srgb);

    static QImage toSrgb(const SourceImage &source, const ColorRecipe &recipe, int maxDimension = 0,
                         const std::stop_token &token = {});

    static bool recipeIsIdentity(const ColorRecipe &recipe);

    static QByteArray srgbProfileBytes();
};

}
