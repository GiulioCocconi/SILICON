/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "simulationSpeedControl.hpp"

#include <algorithm>
#include <limits>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStyleOptionSpinBox>
#include <QTimer>

#include <ui/shell/inputDialogUtils.hpp>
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
  auto* mode = new QComboBox(this);
  mode->setObjectName(QStringLiteral("simulationExecutionMode"));
  mode->setAccessibleName(tr("Simulation execution mode"));
  mode->addItem(tr("Continuous"));
  mode->addItem(tr("Run to settle"));
  layout->addWidget(mode);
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
  updateModeControls();
  callbacks.connect(&speedSettings, &SimulationSpeedSettings::executionModeChanged,
                    [this] { updateModeControls(); });
  callbacks.connect(mode, &QComboBox::currentIndexChanged, [this](int index) {
    auto mode = index == 1 ? simulation::ExecutionMode::RunToSettle
                           : simulation::ExecutionMode::Continuous;
    SimulationSpeedSettings::instance().setExecutionMode(mode);
    SiliconSettings settings("SILICON");
    settings.setValue(settings::ExecutionMode.name,
                      index == 1 ? "run-to-settle" : "continuous");
    settings.sync();
    if (settings.status() != QSettings::NoError)
      inputDialog::warning(this, tr("Settings Error"),
                           tr("Could not write the settings file."));
  });
  callbacks.connect(&speedSettings, &SimulationSpeedSettings::unitsPerSecondChanged,
                    updateSpeedControls);
  const auto persistTimer = new QTimer(this);
  persistTimer->setSingleShot(true);
  persistTimer->setInterval(250);
  const auto persistSpeed = [this, persistTimer] {
    persistTimer->stop();
    SiliconSettings settings("SILICON");
    settings.setValue(settings::UnitsPerSecond.name,
                      SimulationSpeedSettings::instance().unitsPerSecond());
    settings.sync();
    if (settings.status() != QSettings::NoError)
      inputDialog::warning(this, tr("Settings Error"),
                           tr("Could not write the settings file."));
  };
  callbacks.connect(persistTimer, &QTimer::timeout, persistSpeed);
  callbacks.connect(speedSlider, &QSlider::valueChanged, [persistTimer](int value) {
    SimulationSpeedSettings::instance().setUnitsPerSecond(value);
    persistTimer->start();
  });
  callbacks.connect(speedSlider, &QSlider::sliderReleased, [persistTimer, persistSpeed] {
    if (persistTimer->isActive())
      persistSpeed();
  });
  callbacks.connect(speedSpinBox, &QSpinBox::valueChanged, [persistSpeed](int value) {
    SimulationSpeedSettings::instance().setUnitsPerSecond(value);
    persistSpeed();
  });
}

void SimulationSpeedControl::setSimulationActive(const bool active)
{
  simulationActive = active;
  updateModeControls();
}

void SimulationSpeedControl::updateModeControls()
{
  auto*                mode = findChild<QComboBox*>("simulationExecutionMode");
  const QSignalBlocker blocker(mode);
  const bool           continuous = SimulationSpeedSettings::instance().executionMode()
                          == simulation::ExecutionMode::Continuous;
  mode->setCurrentIndex(continuous ? 0 : 1);
  mode->setEnabled(!simulationActive);
  findChild<QSlider*>("simulationSpeedSlider")->setEnabled(continuous);
  findChild<QSpinBox*>("simulationUnitsPerSecond")->setEnabled(continuous);
}

}  // namespace SILICON::ui
