#pragma once

#include "Document.h"

#include <QImage>

namespace pp {

class ToneEngine
{
public:
    static PhotoTone suggest(const QImage &linearSample);
};

}
