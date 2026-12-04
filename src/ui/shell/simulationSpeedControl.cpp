/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
 */

#include "simulationSpeedControl.hpp"

#include <algorithm>
#include <limits>

#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStyleOptionSpinBox>

#include <ui/shell/siliconSettings.hpp>

namespace SILICON::ui {

SimulationSpeedControl::SimulationSpeedControl(QWidget* parent) : QWidget(parent)
{
  setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);

  const auto speedSlider = new QSlider(Qt::Horizontal, this);
  speedSlider->setObjectName(QStringLiteral("simulationSpeedSlider"));
  speedSlider->setRange(0, 1000);
  speedSlider->setFixedWidth(120);
  speedSlider->setAccessibleName(tr("Simulation speed"));

  const auto speedSpinBox = new QSpinBox(this);
  speedSpinBox->setObjectName(QStringLiteral("simulationUnitsPerSecond"));
  speedSpinBox->setRange(0, std::numeric_limits<int>::max());
  speedSpinBox->setSuffix(tr(" units/s"));
  speedSpinBox->setSpecialValueText(tr("max"));
  speedSpinBox->setKeyboardTracking(false);
  speedSpinBox->setAccessibleName(tr("Simulation units per second"));
  auto valueFont = speedSpinBox->font();
  if (valueFont.pixelSize() > 0)
    valueFont.setPixelSize(std::max(10, valueFont.pixelSize() - 2));
  else
    valueFont.setPointSizeF(std::max(8.0, valueFont.pointSizeF() - 1.0));
  speedSpinBox->setFont(valueFont);

  const auto speedLabel = new QLabel(tr("Speed"), this);
  speedLabel->setBuddy(speedSpinBox);
  const auto help = *settings::UnitsPerSecond.help;
  speedLabel->setToolTip(help);
  speedSlider->setToolTip(help);
  speedSpinBox->setToolTip(help);

  const auto layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 8, 0);
  layout->setSpacing(4);
  layout->addWidget(speedLabel);
  layout->addWidget(speedSlider);
  layout->addWidget(speedSpinBox);

  const auto updateSpeedControls = [speedSlider, speedSpinBox](int value) {
    const QSignalBlocker sliderBlocker(speedSlider);
    const QSignalBlocker spinBoxBlocker(speedSpinBox);
    speedSlider->setMaximum(std::max(speedSlider->maximum(), value));
    speedSlider->setValue(value);
    speedSpinBox->setValue(value);
    QStyleOptionSpinBox option;
    option.initFrom(speedSpinBox);
    option.frame         = speedSpinBox->hasFrame();
    option.buttonSymbols = speedSpinBox->buttonSymbols();
    const auto textSize =
        speedSpinBox->fontMetrics().size(Qt::TextSingleLine, speedSpinBox->text());
    speedSpinBox->setFixedWidth(speedSpinBox->style()
                                    ->sizeFromContents(QStyle::CT_SpinBox, &option,
                                                       textSize + QSize(4, 0),
                                                       speedSpinBox)
                                    .width());
  };
  auto& speedSettings = SimulationSpeedSettings::instance();
  updateSpeedControls(speedSettings.unitsPerSecond());
  callbacks.connect(&speedSettings, &SimulationSpeedSettings::unitsPerSecondChanged,
                    updateSpeedControls);
  const auto changeSpeed = [](int value) {
    SiliconSettings settings("SILICON");
    settings.setValue(settings::UnitsPerSecond.name, value);
    settings.sync();
    SimulationSpeedSettings::instance().setUnitsPerSecond(value);
  };
  callbacks.connect(speedSlider, &QSlider::valueChanged, changeSpeed);
  callbacks.connect(speedSpinBox, &QSpinBox::valueChanged, changeSpeed);
}

}  // namespace SILICON::ui
