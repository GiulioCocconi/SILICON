#include <QApplication>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QGraphicsSvgItem>
#include <QKeyEvent>
#include <QLineEdit>
#include <QUndoStack>
#include <gtest/gtest.h>
#include <ui/circuit/diagram/graphicalWire.hpp>
#include <ui/shell/theme.hpp>

#include <core/serialization/component_registration.hpp>
#include <ui/circuit/components/graphicalIO.hpp>
#include <ui/circuit/editor/circuitEditor.hpp>
#include <ui/circuit/editor/propertyPanel.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/serialization/gui_component_registration.hpp>

using namespace SILICON::ui;

namespace {
class PropertyPanelTest : public testing::Test {
protected:
  static void SetUpTestSuite()
  {
    static int          argc   = 1;
    static char         name[] = "property_panel_tests";
    static char*        argv[] = {name, nullptr};
    static QApplication app(argc, argv);
    SILICON::core::registerAllComponents(SILICON::core::ComponentRegistry::instance());
    registerAllGUIComponents(GUIComponentFactory::instance());
  }
};
}  // namespace

TEST_F(PropertyPanelTest, MixedParameterCommitsExplicitMinimumAndNonminimumEdits)
{
  for (const int value : {2, 20}) {
    ProjectSession session;
    CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
    auto*          a = new GraphicalClock();
    auto*          b = new GraphicalClock();
    a->applyProperty("highTime", 3);
    b->applyProperty("highTime", 7);
    editor.scene()->addComponent(a, QPointF());
    editor.scene()->addComponent(b, QPointF(100, 0));
    a->setSelected(true);
    b->setSelected(true);
    QDockWidget                                  dock;
    QUndoStack                                   history;
    std::optional<SILICON::project::ProjectInfo> info;
    const QString                                fileName;
    PropertyPanel panel(&dock, editor.scene(), nullptr, &history, info, fileName, [] {});
    panel.refresh();
    auto* spin = dock.findChild<QDoubleSpinBox*>("period");
    ASSERT_NE(spin, nullptr);
    auto* text = spin->findChild<QLineEdit*>();
    ASSERT_NE(text, nullptr);
    EXPECT_TRUE(text->text().isEmpty());
    // Merely leaving the mixed editor must not assign its backing minimum.
    QMetaObject::invokeMethod(spin, "editingFinished", Qt::DirectConnection);
    EXPECT_EQ(history.count(), 0);
    EXPECT_EQ(a->propertyParameters()[0].value, 8);
    EXPECT_EQ(b->propertyParameters()[0].value, 12);

    for (const auto digit : QString::number(value)) {
      QKeyEvent key(QEvent::KeyPress, digit.unicode(), Qt::NoModifier, QString(digit));
      QApplication::sendEvent(text, &key);
    }
    spin->interpretText();
    // Qt refreshes minimum text back to empty because this is still mixed.
    if (value == 2) {
      EXPECT_TRUE(text->text().isEmpty());
    }
    QMetaObject::invokeMethod(spin, "editingFinished", Qt::DirectConnection);
    EXPECT_EQ(history.count(), 1);
    EXPECT_EQ(a->propertyParameters()[0].value, value);
    EXPECT_EQ(b->propertyParameters()[0].value, value);
    history.undo();
    EXPECT_EQ(a->propertyParameters()[0].value, 8);
    EXPECT_EQ(b->propertyParameters()[0].value, 12);
  }
}

TEST_F(PropertyPanelTest, HighImpedanceIndicatorsUseDistinctState)
{
  GraphicalWire wire(1);
  EXPECT_EQ(wire.getBus().getCurrentValue(),
            SILICON::core::BusValue{SILICON::core::State::HIGH_IMPEDANCE});
  EXPECT_EQ(wire.getColor(), ThemeEngine::getColor(theme::ColorToken::Grey));
  wire.getBus()[0]->forceSetCurrentState(SILICON::core::State::UNKNOWN);
  EXPECT_EQ(wire.getColor(), ThemeEngine::getColor(theme::ColorToken::Violet));
  wire.setConnectionError(QString("width mismatch"));
  EXPECT_EQ(wire.getColor(), ThemeEngine::getColor(theme::ColorToken::Error));

  class InspectableOutput : public GraphicalOutputSingle {
  public:
    using GraphicalOutputSingle::getItemShape;
  } output;
  output.setState(SILICON::core::State::HIGH_IMPEDANCE);
  EXPECT_EQ(output.toolTip(), "Z");
  auto* svg = dynamic_cast<QGraphicsSvgItem*>(output.getItemShape());
  ASSERT_NE(svg, nullptr);
  EXPECT_FALSE(svg->boundingRect().isEmpty());

  GraphicalBusInput input;
  input.applyProperty("size", 3);
  input.applyProperty("startValue",
                      SILICON::core::BusValue{SILICON::core::State::HIGH_IMPEDANCE});
  EXPECT_EQ(input.getComponent()->getPropertyValue<SILICON::core::BusValue>("startValue"),
            SILICON::core::BusValue(3, SILICON::core::State::HIGH_IMPEDANCE));
}
