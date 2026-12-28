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

#include "ossCadSuiteInstaller.hpp"

#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QSysInfo>

#ifdef Q_OS_WIN
  #include <core/serialization/zipArchive.hpp>
  #include <exception>
#endif

#include <ui/shell/siliconSettings.hpp>

namespace SILICON::ui {
namespace {
  const auto releaseTag         = QStringLiteral(SILICON_OSS_CAD_SUITE_VERSION);
  const auto title              = QStringLiteral("SILICON OSS CAD Suite");
  const auto suiteDirectoryName = QStringLiteral("suite");

  QString releaseAsset()
  {
    const auto cpu = QSysInfo::buildCpuArchitecture();
#if defined(Q_OS_WIN)
    if (cpu == QStringLiteral("x86_64"))
      return QStringLiteral("silicon-oss-windows-x64.zip");
#elif defined(Q_OS_LINUX)
    QString arch;
    if (cpu == QStringLiteral("x86_64"))
      arch = QStringLiteral("x64");
    else if (cpu == QStringLiteral("arm64"))
      arch = cpu;
    else
      return {};
    return QStringLiteral("silicon-oss-linux-%1.tgz").arg(arch);
#endif
    return {};
  }

}  // namespace

OssCadSuiteInstaller::OssCadSuiteInstaller(QWidget& parent, const QDir& root)
  : QProgressDialog(&parent),
    destination(root.filePath(releaseTag)),
    lock(root.filePath(releaseTag + QStringLiteral(".lock"))),
    staging(root.filePath(QStringLiteral(".install-XXXXXX")))
{
  setWindowTitle(title);
  setWindowModality(Qt::ApplicationModal);
  setAutoClose(false);
  setAutoReset(false);
  setMinimumDuration(0);
  setCancelButtonText(tr("Cancel"));
  connect(this, &QProgressDialog::canceled, this, &QObject::deleteLater);
}

OssCadSuiteInstaller::~OssCadSuiteInstaller()
{
  if (reply)
    reply->disconnect(this);
#ifndef Q_OS_WIN
  extractor.disconnect(this);
#endif
}

void OssCadSuiteInstaller::start(const QString& asset)
{
  // Keep the lock until the staged files have moved into the release directory.
  lock.setStaleLockTime(0);
  if (!lock.tryLock()) {
    fail(tr("Could not lock the installation directory. Another SILICON process may "
            "be installing this release."));
    return;
  }

  if (QFileInfo::exists(destination)) {
    fail(tr("The installation directory %1 already exists.")
             .arg(QDir::toNativeSeparators(destination)));
    return;
  }

#ifndef Q_OS_WIN
  const auto tar = QStandardPaths::findExecutable(QStringLiteral("tar"));
  if (tar.isEmpty()) {
    fail(tr("SILICON needs the tar executable to extract the package."));
    return;
  }
#endif

  if (!staging.isValid() || !QDir(staging.path()).mkdir(suiteDirectoryName)) {
    fail(tr("Could not create a temporary installation directory."));
    return;
  }
#ifndef Q_OS_WIN
  extractor.setProgram(tar);
  extractor.setWorkingDirectory(staging.filePath(suiteDirectoryName));
#endif

  archive.setFileName(staging.filePath(asset));
  if (!archive.open(QIODevice::WriteOnly)) {
    fail(tr("Could not create the download file. %1").arg(archive.errorString()));
    return;
  }

  startDownload(asset);
}

void OssCadSuiteInstaller::startDownload(const QString& asset)
{
  setLabelText(tr("Downloading SILICON OSS CAD Suite %1…").arg(releaseTag));
  setRange(0, 0);

  QNetworkRequest request{
      QUrl(QStringLiteral("https://github.com/GiulioCocconi/silicon-oss-cad-suite/"
                          "releases/download/%1/%2")
               .arg(releaseTag, asset))};
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(60000);
  reply = network.get(request);

  connect(reply, &QNetworkReply::readyRead, this, [this] {
    if (!saveDownloadData())
      reply->abort();
  });
  connect(reply, &QNetworkReply::downloadProgress, this,
          [this](qint64 received, qint64 total) {
            if (total > 0) {
              setRange(0, 100);
              setValue(static_cast<int>(100.0 * received / total));
            }
          });
  connect(reply, &QNetworkReply::finished, this, &OssCadSuiteInstaller::downloadFinished);
  show();
}

bool OssCadSuiteInstaller::saveDownloadData()
{
  const auto bytes = reply->readAll();
  if (archive.write(bytes) == bytes.size())
    return true;
  writeError = archive.errorString();
  return false;
}

void OssCadSuiteInstaller::downloadFinished()
{
  if (wasCanceled())
    return;
  if (!writeError.isEmpty()) {
    fail(tr("Could not write the download file. %1").arg(writeError));
    return;
  }
  if (reply->error() != QNetworkReply::NoError) {
    fail(tr("Could not download %1. %2").arg(releaseTag, reply->errorString()));
    return;
  }
  if (!saveDownloadData() || !archive.flush()) {
    fail(tr("Could not write the download file. %1").arg(archive.errorString()));
    return;
  }
  archive.close();
  startExtraction();
}

void OssCadSuiteInstaller::startExtraction()
{
  setLabelText(tr("Extracting SILICON OSS CAD Suite…"));
  setRange(0, 0);
#ifdef Q_OS_WIN
  const auto zipPath    = archive.filesystemFileName();
  const auto outputPath = QDir(staging.filePath(suiteDirectoryName)).filesystemPath();
  zipExtractor          = std::jthread([this, zipPath, outputPath](std::stop_token stop) {
    QString error;
    try {
      SILICON::archive::extractZip(zipPath, outputPath, stop);
    } catch (const std::exception& exception) {
      error = QString::fromUtf8(exception.what());
    }

    if (stop.stop_requested())
      return;
    QMetaObject::invokeMethod(
        this,
        [this, error] {
          if (wasCanceled())
            return;
          if (!error.isEmpty()) {
            fail(tr("Could not extract the package. %1").arg(error));
            return;
          }
          finishExtraction();
        },
        Qt::QueuedConnection);
  });
#else
  extractor.setArguments({QStringLiteral("-xf"), archive.fileName(),
                          QStringLiteral("--no-same-owner"),
                          QStringLiteral("--no-same-permissions")});
  connect(&extractor, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
              fail(tr("Could not start tar. %1").arg(extractor.errorString()));
          });
  connect(&extractor, &QProcess::finished, this, &OssCadSuiteInstaller::tarFinished);
  extractor.start();
#endif
}

#ifndef Q_OS_WIN
void OssCadSuiteInstaller::tarFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
  if (wasCanceled())
    return;
  if (exitStatus != QProcess::NormalExit || exitCode != 0) {
    const auto error = QString::fromLocal8Bit(extractor.readAllStandardError()).trimmed();
    fail(tr("Could not extract the package. %1").arg(error));
    return;
  }
  finishExtraction();
}
#endif

void OssCadSuiteInstaller::finishExtraction()
{
  const QDir extractedDirectory(staging.filePath(suiteDirectoryName));
#ifdef Q_OS_WIN
  const auto binary = QStringLiteral("bin/yosys.exe");
#else
  const auto binary = QStringLiteral("bin/yosys");
#endif
  const QFileInfo yosys(extractedDirectory.filePath(binary));
  if (!yosys.isFile() || !yosys.isExecutable()) {
    fail(tr("The extracted package does not contain an executable Yosys."));
    return;
  }

  if (!QDir().rename(extractedDirectory.path(), destination)) {
    fail(
        tr("Could not move the suite to %1.").arg(QDir::toNativeSeparators(destination)));
    return;
  }
  completeInstallation();
}

void OssCadSuiteInstaller::completeInstallation()
{
  SiliconSettings store(QStringLiteral("SILICON"));
  store.setValue(settings::OssCadSuitePath.name, destination);
  store.sync();

  const auto installedPath = QDir::toNativeSeparators(destination);
  if (store.status() != QSettings::NoError) {
    fail(tr("The suite is installed at %1, but SILICON could not save its path.")
             .arg(installedPath));
    return;
  }

  hide();
  QMessageBox::information(parentWidget(), title, tr("Using %1.").arg(installedPath));
  deleteLater();
}

void OssCadSuiteInstaller::fail(const QString& message)
{
  hide();
  QMessageBox::warning(parentWidget(), title, message);
  deleteLater();
}

void downloadOssCadSuite(QWidget& parent)
{
  const auto asset = releaseAsset();
  if (asset.isEmpty()) {
    QMessageBox::warning(&parent, title,
                         QObject::tr("There is no suite package for this platform."));
    return;
  }

  const auto appData =
      QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  const QDir root(QDir(appData).filePath(QStringLiteral("oss-cad-suite")));
  if (appData.isEmpty() || !QDir().mkpath(root.absolutePath())) {
    QMessageBox::warning(&parent, title,
                         QObject::tr("Could not create the installation directory."));
    return;
  }

  (new OssCadSuiteInstaller(parent, root))->start(asset);
}

}  // namespace SILICON::ui
