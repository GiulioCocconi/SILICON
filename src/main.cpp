/*
  Copyright (c) 2025. Giulio Cocconi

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

#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QEvent>
#include <QEventLoop>
#include <QFont>
#include <QFontDatabase>
#include <QIcon>
#include <QLabel>
#include <QMainWindow>

#ifdef SILICON_HAS_FONTCONFIG
  #include <fontconfig/fontconfig.h>
#endif

#include <iostream>
#include <memory>

#ifdef __EMSCRIPTEN__
  #include <cstdio>
  #include <exception>
#endif

#include <core/serialization/component_registration.hpp>
#include <logging/logger.hpp>

#include <ui/serialization/gui_component_registration.hpp>
#include <ui/shell/icons.hpp>
#include <ui/shell/siliconWindow.hpp>
#include <ui/shell/style/siliconStyle.hpp>

using namespace SILICON::logging;
using namespace SILICON::ui;

#if defined(__linux__) && defined(SILICON_HAS_SANITIZERS)
extern "C" const char* __lsan_default_suppressions()
{
  // Qt's Wayland platform plugin can leave proxies behind while it shuts down.
  // They are allocated and owned by Qt/libwayland, outside SILICON's control.
  return "leak:wl_display_read_events\n"
         "leak:QtWaylandClient::QWaylandDisplay::createSurface\n";
}
#endif

#ifdef __EMSCRIPTEN__
namespace {
class WasmApplication final : public QApplication {
public:
  WasmApplication() : QApplication(args.argc, args.argv) {}

  bool notify(QObject* receiver, QEvent* event) override
  {
    // Callback-local handlers report expected errors. Stop on an unexpected
    // event-handler failure rather than let native EH escape to the browser
    // or resume Qt with partially unwound state.
    try {
      return QApplication::notify(receiver, event);
    } catch (const std::exception& error) {
      qFatal("SILICON event handler failed: %s", error.what());
    } catch (...) {
      qFatal("SILICON event handler failed with an unknown exception");
    }
  }

private:
  // Qt retains references to its arguments for the application's lifetime.
  inline static struct {
    int   argc;
    char  name[8];
    char* argv[2];
  } args{1, "SILICON", {args.name, nullptr}};
};
}  // namespace
#endif

int siliconMain(int argc, char** argv)
{
  Logger::initialize();
  Logger::addConsoleSink(std::clog);
  Logger::setMinimumLevel(LogLevel::Debug);

  int exitCode = 0;

  {
#ifdef __EMSCRIPTEN__
    auto application = std::make_unique<WasmApplication>();
#else
    QApplication app(argc, argv);
#endif
    QApplication::setApplicationName("SILICON");
    QApplication::setApplicationVersion(SILICON_VERSION);

    // LOAD THE FONTS
    QFontDatabase::addApplicationFont(":/fonts/Chango.ttf");
    QFontDatabase::addApplicationFont(":/fonts/Quicksand.ttf");
    QFontDatabase::addApplicationFont(":/fonts/NovaMono.ttf");

    // Installing a style resets Qt's class-specific fonts. Assign them afterwards.
    QApplication::setStyle(new SiliconStyle);

    QFont regular("Quicksand");
    regular.setPixelSize(14);
    QApplication::setFont(regular);

    QFont bold = regular;
    bold.setWeight(QFont::Bold);
    QApplication::setFont(bold, "QPushButton");

    QFont monospace("NovaMono");
    monospace.setPixelSize(14);
    monospace.setFixedPitch(true);
    QApplication::setFont(monospace, "QPlainTextEdit");

    QApplication::setWindowIcon(Icon("silicon"));

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("SILICON: Simulation of Interconnected Logical\
  Inputs, Circuits, and Output Nodes");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.process(*qApp);

#ifdef __MINGW32__
    QFont font = QApplication::font();
    font.setHintingPreference(QFont::PreferNoHinting);
    QApplication::setFont(font);
#endif

    // Register all components explicitly
    ComponentRegistry::instance();
    registerAllComponents(ComponentRegistry::instance());

    static GUIComponentFactory& guiFactory = GUIComponentFactory::instance();
    registerAllGUIComponents(guiFactory);

    {
      auto mainWindow = std::make_unique<SiliconWindow>();
      mainWindow->resize(QGuiApplication::primaryScreen()->size() * 0.6);
      mainWindow->show();

      Logger::setMinimumLevel(LogLevel::Debug);

      Logger uiLog("ui");
      uiLog.info("SILICON UI started");

#ifdef __EMSCRIPTEN__
      mainWindow->loadProjectFromBrowser();

      // Qt's exec() preserves the stack by throwing a JS 'unwind'. Native Wasm
      // exceptions run C++ destructors during that unwind, destroying the UI.
      // The browser already drives Qt's dispatcher. Keep the entire ownership
      // tree (controllers, callback contexts, log sink, etc.) until page unload.
      // Retain RAII until startup succeeds so an initialization error cleans up.
      (void)mainWindow.release();
      (void)application.release();
      return 0;
#else
      exitCode = QApplication::exec();
      mainWindow->close();
#endif
    }

    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QCoreApplication::processEvents(QEventLoop::AllEvents);
    QFontDatabase::removeAllApplicationFonts();
  }

#ifdef SILICON_HAS_FONTCONFIG
  FcFini();
#endif

  Logger::shutdown();
  return exitCode;
}

int main(int argc, char** argv)
{
#ifdef __EMSCRIPTEN__
  try {
    return siliconMain(argc, argv);
  } catch (const std::exception& error) {
    std::fprintf(stderr, "SILICON startup failed: %s\n", error.what());
  } catch (...) {
    std::fputs("SILICON startup failed with an unknown exception\n", stderr);
  }
  Logger::shutdown();
  return 1;
#else
  return siliconMain(argc, argv);
#endif
}
