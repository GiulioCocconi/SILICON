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

#include <QFile>
#include <QLockFile>
#include <QNetworkAccessManager>
#include <QProgressDialog>
#include <QTemporaryDir>

#ifdef Q_OS_WIN
  #include <thread>
#else
  #include <QProcess>
#endif

class QDir;
class QNetworkReply;

namespace SILICON::ui {

/**
 * @brief Downloads and installs the pinned SILICON OSS CAD Suite release.
 *
 * Downloads and extracts the archive into a temporary directory, then moves
 * the extracted suite into place and saves its path in the application settings.
 */
class OssCadSuiteInstaller final : public QProgressDialog {
public:
  /**
   * @brief Creates a progress dialog for one installation.
   * @param parent Parent widget that owns the dialog.
   * @param root Directory that holds the staging and release directories.
   */
  OssCadSuiteInstaller(QWidget& parent, const QDir& root);

  /** @brief Disconnects pending callbacks before destroying the installation resources.
   */
  ~OssCadSuiteInstaller() override;

  /**
   * @brief Prepares the installation directories and starts downloading the asset.
   * @param asset GitHub release asset filename for the current platform.
   */
  void start(const QString& asset);

private:
  /** @brief Requests the asset and connects the download signals. */
  void startDownload(const QString& asset);
  /** @brief Writes available reply data and records any file error. */
  [[nodiscard]] bool saveDownloadData();
  /** @brief Checks the completed download before starting extraction. */
  void downloadFinished();
  /** @brief Starts unpacking the downloaded archive in the staging directory. */
  void startExtraction();
#ifndef Q_OS_WIN
  /** @brief Handles the result of extracting a tar archive. */
  void tarFinished(int exitCode, QProcess::ExitStatus exitStatus);
#endif
  /** @brief Verifies the staged suite and moves it into the release directory. */
  void finishExtraction();
  /** @brief Saves the installed path and closes the progress dialog. */
  void completeInstallation();
  /** @brief Reports an installation error and closes the progress dialog. */
  void fail(const QString& message);

  QString               destination;
  QLockFile             lock;
  QTemporaryDir         staging;
  QFile                 archive;
  QString               writeError;
  QNetworkAccessManager network;
  QNetworkReply*        reply = nullptr;
#ifdef Q_OS_WIN
  // Destroy the worker before removing the staging directory.
  std::jthread zipExtractor;
#else
  QProcess extractor;
#endif
};

/**
 * @brief Opens the installer for the pinned release on the current platform.
 * @param parent Parent widget for the progress dialog and any error messages.
 */
void downloadOssCadSuite(QWidget& parent);

}  // namespace SILICON::ui
