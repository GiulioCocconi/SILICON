#pragma once

#include <QObject>

#include <boost/log/core.hpp>
#include <boost/log/sinks/sink.hpp>
#include <boost/shared_ptr.hpp>

namespace SILICON::ui {

class GraphicalLogStream : public QObject {
  Q_OBJECT

public:
  static GraphicalLogStream& instance();
  ~GraphicalLogStream() override;

signals:
  void lineReceived(QString line);

private:
  explicit GraphicalLogStream(QObject* parent);

  boost::shared_ptr<boost::log::core>        core;
  boost::shared_ptr<boost::log::sinks::sink> sink;
};

}  // namespace SILICON::ui
