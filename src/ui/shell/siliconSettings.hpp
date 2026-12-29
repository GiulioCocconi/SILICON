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

#pragma once

#include <core/component.hpp>
#include <filesystem>
#include <functional>
#include <optional>

#include <QSettings>
#include <QString>
#include <QStyleHints>
#include <QVariant>

#include <ui/shell/theme.hpp>

Q_DECLARE_METATYPE(std::filesystem::path)

namespace SILICON::ui {

namespace settings {
  inline constexpr auto LIGHT_THEME = "light";
  inline constexpr auto DARK_THEME  = "dark";
  inline constexpr auto AUTOGENERATE_ALWAYS = "always";
  inline constexpr auto AUTOGENERATE_ASK    = "ask";

  using DefaultProvider = std::function<std::optional<QVariant>()>;
  /**
   * @brief Describes a persisted setting entry.
   */
  struct Definition {
    QString                name;
    DefaultProvider        defaultProvider = [] { return std::nullopt; };
    QVariant               defaultValue;
    std::optional<QString> help = std::nullopt;

    [[nodiscard]] QVariant getResolvedDefault() const
    {
      return defaultProvider().value_or(defaultValue);
    }
  };

  [[nodiscard]] inline std::optional<QVariant> systemThemeDefault()
  {
    switch (QGuiApplication::styleHints()->colorScheme()) {
      case Qt::ColorScheme::Dark: return QString::fromLatin1(DARK_THEME);

      case Qt::ColorScheme::Light: return QString::fromLatin1(LIGHT_THEME);

      default: return std::nullopt;
    }

    std::unreachable();
  }

  inline const Definition Theme = {
      .name            = QStringLiteral("ui/theme"),
      .defaultProvider = systemThemeDefault,
      .defaultValue    = QString::fromLatin1(LIGHT_THEME),
  };

  inline const Definition AutogenerateGraphicalDiagram = {
      .name         = QStringLiteral("ui/autogenerateGraphicalDiagram"),
      .defaultValue = QString::fromLatin1(AUTOGENERATE_ASK),
  };

  inline const Definition ExecutionMode = {
      .name         = QStringLiteral("simulation/mode"),
      .defaultValue = QStringLiteral("continuous"),
  };

  inline const Definition UnitsPerSecond = {
      .name         = QStringLiteral("simulation/unitsPerSecond"),
      .defaultValue = 10,
      .help         = QStringLiteral(
          "Simulation time units advanced per real second in simulation mode. "
                  "0 means maximum speed. Waveform and FST recording are controlled separately."),
  };

  inline const Definition MaxSimulationSteps = {
      .name         = QStringLiteral("simulation/maxSteps"),
      .defaultValue = 100000,
      .help = QStringLiteral("Maximum timestamp batches for a bounded run or Run to "
                             "settle; Continuous has no step limit."),
  };

  inline const Definition MaxTransitionsPerDeltaCycle = {
      .name         = QStringLiteral("simulation/maxTransitionsPerDeltaCycle"),
      .defaultValue = 1000,
      .help         = QStringLiteral(
          "Maximum number of signal transitions allowed within one delta cycle."),
  };

#ifndef __EMSCRIPTEN__
  inline const Definition OssCadSuitePath = {
      .name         = QStringLiteral("tools/ossCadSuitePath"),
      .defaultValue = QString{},
      .help =
          QStringLiteral("Directory containing the SILICON OSS CAD Suite's bin folder."),
  };
#endif

  /**
   * @brief Reads a setting value, falling back to its declared default when unset.
   * @param settings Source settings object.
   * @param setting Setting definition to read.
   * @return The persisted value or the definition default.
   */
  [[nodiscard]] QVariant value(const QSettings& settings, const Definition& setting);
}  // namespace settings

/**
 * @brief Snapshot of the common application settings used at runtime.
 */
struct CommonSettingsValues {
  simulation::ExecutionMode executionMode  = simulation::ExecutionMode::Continuous;
  int                       unitsPerSecond = 10;
  QString                   theme = SILICON::ui::settings::Theme.defaultValue.toString();
  int maxSimulationSteps = SILICON::ui::settings::MaxSimulationSteps.defaultValue.toInt();
  int maxTransitionsPerDeltaCycle =
      SILICON::ui::settings::MaxTransitionsPerDeltaCycle.defaultValue.toInt();
};

/** @brief GUI-thread pacing configuration shared by settings and simulation scenes. */
class SimulationSpeedSettings final : public QObject {
  Q_OBJECT
public:
  static SimulationSpeedSettings& instance();
  [[nodiscard]] int               unitsPerSecond() const noexcept { return value; }
  void                            setUnitsPerSecond(int unitsPerSecond);
  [[nodiscard]] simulation::ExecutionMode executionMode() const { return mode; }
  void setExecutionMode(simulation::ExecutionMode executionMode);

signals:
  void unitsPerSecondChanged(int unitsPerSecond);
  void executionModeChanged();

private:
  SimulationSpeedSettings()       = default;
  int                       value = 10;
  simulation::ExecutionMode mode  = simulation::ExecutionMode::Continuous;
};

/**
 * @brief QSettings wrapper configured to read and write SILICON TOML settings files.
 */
class SiliconSettings : public QSettings {
public:
  /**
   * @brief Opens the user-scoped settings store for a SILICON application.
   * @param appName Application-specific settings namespace.
   * @param parent QObject parent.
   */
  explicit SiliconSettings(const QString& appName, QObject* parent = nullptr);

  /**
   * @brief Returns the registered TOML-backed settings format.
   * @return QSettings format identifier for SILICON settings files.
   */
  [[nodiscard]] static QSettings::Format format();
};

/**
 * @brief Reads the common UI and simulation settings into a typed snapshot.
 * @param settings Source settings object.
 * @return Current common settings values with defaults applied.
 */
[[nodiscard]] CommonSettingsValues readCommonSettings(const QSettings& settings);

/**
 * @brief Converts a persisted theme string into a theme engine mode.
 * @param value Persisted theme identifier.
 * @return Matching theme mode, defaulting to light for unknown values.
 */
[[nodiscard]] SILICON::ui::theme::Mode themeModeFromText(const QString& value);

}  // namespace SILICON::ui
