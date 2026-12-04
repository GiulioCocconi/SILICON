/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
 */

#pragma once

#include <QWidget>
#include <ui/lifetime.hpp>

namespace SILICON::ui {

/** @brief Edits the shared simulation speed from the status bar. */
class SimulationSpeedControl final : public QWidget {
  Q_OBJECT
public:
  explicit SimulationSpeedControl(QWidget* parent = nullptr);

private:
  CallbackScope callbacks;
};

}  // namespace SILICON::ui
