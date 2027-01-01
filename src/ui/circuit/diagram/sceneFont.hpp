// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QFont>

namespace SILICON::ui {

// Scene labels scale with the scene transform, independently of paint-device DPI.
inline QFont sceneFont(const QString& family, int pixelSize,
                       QFont::Weight weight = QFont::Normal)
{
  QFont font(family);
  font.setPixelSize(pixelSize);
  font.setWeight(weight);
  return font;
}

}  // namespace SILICON::ui
