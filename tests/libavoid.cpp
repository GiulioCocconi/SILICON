#include <gtest/gtest.h>

#include "libavoid/libavoid.h"
#include "libavoid/qtgeomtypes.h"
#include "ui/circuit/diagram/interactiveWireRouter.hpp"
#include "ui/circuit/diagram/wireRouting.hpp"

#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <algorithm>
#include <string>
#include <vector>

using namespace SILICON::core;
using namespace SILICON::ui;

namespace {

Avoid::Polygon rectangle(double left, double top, double right, double bottom)
{
  Avoid::Polygon poly(4);
  poly.setPoint(0, Avoid::Point(left, top));
  poly.setPoint(1, Avoid::Point(right, top));
  poly.setPoint(2, Avoid::Point(right, bottom));
  poly.setPoint(3, Avoid::Point(left, bottom));
  return poly;
}

bool segmentCrossesRectInterior(const QPointF& a, const QPointF& b, const QRectF& rect)
{
  const QRectF normalized = rect.normalized();

  if (a.y() == b.y()) {
    const double y = a.y();
    if (y <= normalized.top() || y >= normalized.bottom())
      return false;

    const double minX = std::min(a.x(), b.x());
    const double maxX = std::max(a.x(), b.x());
    return std::max(minX, normalized.left()) < std::min(maxX, normalized.right());
  }

  if (a.x() == b.x()) {
    const double x = a.x();
    if (x <= normalized.left() || x >= normalized.right())
      return false;

    const double minY = std::min(a.y(), b.y());
    const double maxY = std::max(a.y(), b.y());
    return std::max(minY, normalized.top()) < std::min(maxY, normalized.bottom());
  }

  return normalized.contains(a) || normalized.contains(b);
}

bool isNativeOrthogonalRoute(const Avoid::Polygon& route)
{
  for (std::size_t i = 1; i < route.size(); ++i) {
    if (route.at(i - 1).x != route.at(i).x && route.at(i - 1).y != route.at(i).y)
      return false;
  }
  return true;
}

void expectNoConsecutiveDuplicates(const std::vector<QPointF>& route)
{
  for (size_t i = 1; i < route.size(); ++i)
    EXPECT_NE(route[i - 1], route[i]);
}

void configureHyperedgeRouter(Avoid::Router& router)
{
  constexpr qreal GRID_SIZE = 10.0;
  configureOrthogonalRouter(router, GRID_SIZE);
  router.setRoutingOption(Avoid::improveHyperedgeRoutesMovingJunctions, true);
}

std::vector<QPointF> snappedDisplayRoute(Avoid::ConnRef& connector)
{
  return extractOrthogonalRoute(connector, 10.0);
}

Avoid::ConnEnd pinnedTerminal(Avoid::Router& router, const QPointF position,
                              const Avoid::ConnDirFlags direction)
{
  constexpr double SIZE = 10.0;
  QRectF bounds(position.x() - SIZE / 2.0, position.y() - SIZE / 2.0, SIZE, SIZE);
  if (direction == Avoid::ConnDirRight)
    bounds.moveRight(position.x());
  else if (direction == Avoid::ConnDirLeft)
    bounds.moveLeft(position.x());
  else if (direction == Avoid::ConnDirDown)
    bounds.moveBottom(position.y());
  else if (direction == Avoid::ConnDirUp)
    bounds.moveTop(position.y());

  auto                   polygon      = Avoid::rectangleFromQRectF(bounds);
  auto*                  shape        = new Avoid::ShapeRef(&router, polygon);
  constexpr unsigned int PIN_CLASS_ID = 1;
  new Avoid::ShapeConnectionPin(shape, PIN_CLASS_ID, position.x() - bounds.left(),
                                position.y() - bounds.top(), false, 0.0, direction);
  return Avoid::ConnEnd(shape, PIN_CLASS_ID);
}

Avoid::ConnEnd pinnedTerminal(Avoid::ShapeRef* shape, const QRectF& bounds,
                              const QPointF position, const Avoid::ConnDirFlags direction,
                              const unsigned int PIN_CLASS_ID)
{
  new Avoid::ShapeConnectionPin(shape, PIN_CLASS_ID, position.x() - bounds.left(),
                                position.y() - bounds.top(), false, 0.0, direction);
  return Avoid::ConnEnd(shape, PIN_CLASS_ID);
}

}  // namespace

TEST(InteractiveWireRouterTest, MovingPinnedComponentReroutesItsWire)
{
  InteractiveWireRouter                 router({{1, QRectF(-20, -10, 20, 20), {{0, 0}}},
                                                {2, QRectF(100, -10, 20, 20), {{100, 0}}}},
                                               {{11, 1, {{0, 0}, {100, 0}}}}, 10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(0, -10, 20, 20)}};
  const auto                            routed = router.routeComponents(moves);
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 1U);
  EXPECT_EQ(routed->front().points.front(), QPointF(20, 0));
  EXPECT_EQ(routed->front().points.back(), QPointF(100, 0));
  EXPECT_TRUE(isOrthogonalRoute(routed->front().points));
}

TEST(InteractiveWireRouterTest, MovingComponentKeepsTwoAttachedWiresAtTheirPorts)
{
  InteractiveWireRouter router(
      {{1, QRectF(-20, -20, 40, 40), {{0, -20}, {0, 20}}},
       {2, QRectF(-20, -100, 40, 20), {{0, -80}}},
       {3, QRectF(-20, 80, 40, 20), {{0, 80}}}},
      {{11, 1, {{0, -20}, {0, -80}}}, {12, 2, {{0, 20}, {0, 80}}}}, 10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(0, -20, 40, 40)}};
  const auto                            routed = router.routeComponents(moves);
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 2U);
  EXPECT_EQ((*routed)[0].points.front(), QPointF(20, -20));
  EXPECT_EQ((*routed)[0].points.back(), QPointF(0, -80));
  EXPECT_EQ((*routed)[1].points.front(), QPointF(20, 20));
  EXPECT_EQ((*routed)[1].points.back(), QPointF(0, 80));
  EXPECT_TRUE(isOrthogonalRoute((*routed)[0].points));
  EXPECT_TRUE(isOrthogonalRoute((*routed)[1].points));
}

TEST(InteractiveWireRouterTest, PinnedPortInsidePaintBoundsStillMoves)
{
  InteractiveWireRouter router(
      {{1, QRectF(-20, -10, 21, 20), {{0, 0}}}, {2, QRectF(99, -10, 21, 20), {{100, 0}}}},
      {{11, 1, {{0, 0}, {100, 0}}}}, 10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(0, -10, 21, 20)}};
  const auto                            routed = router.routeComponents(moves);
  ASSERT_TRUE(routed);
  EXPECT_EQ(routed->front().points.front(), QPointF(20, 0));
  EXPECT_EQ(routed->front().points.back(), QPointF(100, 0));
}

TEST(InteractiveWireRouterTest, PortOutsideCollisionBoundsKeepsItsPosition)
{
  InteractiveWireRouter                 router({{1, QRectF(0, -10, 90, 20), {{100, 0}}},
                                                {2, QRectF(200, -10, 90, 20), {{200, 0}}}},
                                               {{11, 1, {{100, 0}, {200, 0}}}}, 10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(20, -10, 90, 20)}};
  testing::internal::CaptureStderr();
  const auto        routed      = router.routeComponents(moves);
  const std::string diagnostics = testing::internal::GetCapturedStderr();
  EXPECT_EQ(diagnostics.find("ShapeConnectionPin constructor"), std::string::npos)
      << diagnostics;
  ASSERT_TRUE(routed);
  EXPECT_EQ(routed->front().points.front(), QPointF(120, 0));
  EXPECT_EQ(routed->front().points.back(), QPointF(200, 0));
}

TEST(InteractiveWireRouterTest, MovingComponentCannotRerouteUnattachedWire)
{
  InteractiveWireRouter                 router({{1, QRectF(40, 40, 20, 20), {}}},
                                               {{11, 1, {{0, 0}, {100, 0}}}}, 10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(40, -10, 20, 20)}};
  EXPECT_FALSE(router.routeComponents(moves));
}

TEST(InteractiveWireRouterTest, MovingComponentLeavesOtherNetFixed)
{
  const std::vector<QPointF>            other{{0, 60}, {100, 60}};
  InteractiveWireRouter                 router({{1, QRectF(-20, -10, 20, 20), {{0, 0}}},
                                                {2, QRectF(100, -10, 20, 20), {{100, 0}}}},
                                               {{11, 1, {{0, 0}, {100, 0}}}, {12, 2, other}}, 10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(0, -10, 20, 20)}};
  const auto                            routed = router.routeComponents(moves);
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 2U);
  EXPECT_EQ((*routed)[0].points.front(), QPointF(20, 0));
  EXPECT_EQ((*routed)[1].points, other);
}

TEST(InteractiveWireRouterTest, BendAndEdgeUseLibavoidConstraints)
{
  InteractiveWireRouter router({}, {{11, 1, {{0, 0}, {30, 0}, {30, 40}, {80, 40}}}}, 10);
  const auto            bend = router.routeWireBend(11, 1, QPointF(40, 20));
  ASSERT_TRUE(bend);
  EXPECT_TRUE(pointOnOrthogonalRoute(QPointF(40, 20), bend->front().points));
  EXPECT_EQ(bend->front().points.front(), QPointF(0, 0));
  EXPECT_EQ(bend->front().points.back(), QPointF(80, 40));

  const auto edge = router.routeWireEdge(11, 1, QPointF(20, 0));
  ASSERT_TRUE(edge);
  EXPECT_TRUE(pointOnOrthogonalRoute(QPointF(50, 20), edge->front().points));
  EXPECT_EQ(edge->front().points.front(), QPointF(0, 0));
  EXPECT_EQ(edge->front().points.back(), QPointF(80, 40));
}

TEST(InteractiveWireRouterTest, BranchFollowsDraggedTrunkEdge)
{
  InteractiveWireRouter router(
      {}, {{11, 1, {{0, 0}, {100, 0}}}, {12, 1, {{50, 0}, {50, 50}}}}, 10);
  const auto routed = router.routeWireEdge(11, 0, QPointF(0, 20));
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 2U);
  EXPECT_TRUE(pointOnOrthogonalRoute(QPointF(50, 20), (*routed)[0].points));
  EXPECT_EQ((*routed)[1].points.front(), QPointF(50, 20));
  EXPECT_EQ((*routed)[1].points.back(), QPointF(50, 50));
}

TEST(InteractiveWireRouterTest, DraggingBranchEndpointLeavesTrunkInPlace)
{
  InteractiveWireRouter router(
      {}, {{11, 1, {{0, 0}, {100, 0}}}, {12, 1, {{50, 0}, {50, 50}}}}, 10);
  const auto routed = router.routeWireEndpoint(12, 0, QPointF(70, 20));
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 2U);
  EXPECT_EQ((*routed)[0].points, (std::vector<QPointF>{{0, 0}, {100, 0}}));
  EXPECT_EQ((*routed)[1].points.front(), QPointF(70, 20));
  EXPECT_EQ((*routed)[1].points.back(), QPointF(50, 50));
  EXPECT_FALSE(orthogonalRoutesTouch((*routed)[1].points, (*routed)[0].points));
}

TEST(InteractiveWireRouterTest, DraggingBranchFromSplitTrunkLeavesBothArmsInPlace)
{
  InteractiveWireRouter router({},
                               {{11, 1, {{0, 0}, {50, 0}}},
                                {12, 1, {{50, 0}, {100, 0}}},
                                {13, 1, {{50, 0}, {50, 50}}}},
                               10);
  const auto            routed = router.routeWireEndpoint(13, 0, QPointF(70, 20));
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 3U);
  EXPECT_EQ((*routed)[0].points, (std::vector<QPointF>{{0, 0}, {50, 0}}));
  EXPECT_EQ((*routed)[1].points, (std::vector<QPointF>{{50, 0}, {100, 0}}));
  EXPECT_EQ((*routed)[2].points.front(), QPointF(70, 20));
  EXPECT_FALSE(orthogonalRoutesTouch((*routed)[2].points, (*routed)[0].points));
  EXPECT_FALSE(orthogonalRoutesTouch((*routed)[2].points, (*routed)[1].points));
}

TEST(InteractiveWireRouterTest, DraggingDetachedEndpointBackOntoWire)
{
  InteractiveWireRouter router(
      {}, {{11, 1, {{0, 0}, {100, 0}}}, {12, 2, {{70, 20}, {70, 50}}}}, 10);
  const auto routed = router.routeWireEndpoint(12, 0, QPointF(70, 0));
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 2U);
  EXPECT_EQ((*routed)[0].points, (std::vector<QPointF>{{0, 0}, {100, 0}}));
  EXPECT_EQ((*routed)[1].points.front(), QPointF(70, 0));
  EXPECT_TRUE(orthogonalRoutesTouch((*routed)[0].points, (*routed)[1].points));
}

TEST(InteractiveWireRouterTest, TerminalEdgeAddsDoglegWithoutMovingTerminals)
{
  InteractiveWireRouter router({}, {{11, 1, {{0, 0}, {60, 0}}}}, 10);
  const auto            routed = router.routeWireEdge(11, 0, QPointF(0, 20));
  ASSERT_TRUE(routed);
  EXPECT_EQ(routed->front().points.front(), QPointF(0, 0));
  EXPECT_EQ(routed->front().points.back(), QPointF(60, 0));
  EXPECT_TRUE(pointOnOrthogonalRoute(QPointF(30, 20), routed->front().points));
}

TEST(InteractiveWireRouterTest, TerminalEdgeDragRejectsWrongPortDirections)
{
  InteractiveWireRouter router({{1, QRectF(-20, -10, 20, 20), {{0, 0}}},
                                {2, QRectF(100, -10, 20, 20), {{100, 0}}}},
                               {{11, 1, {{0, 0}, {100, 0}}}}, 10);
  const auto            routed = router.routeWireEdge(11, 0, QPointF(0, 20));
  // Translating the complete terminal span would leave both ports vertically,
  // although their outward directions are horizontal.
  EXPECT_FALSE(routed);
}

TEST(InteractiveWireRouterTest, DragLeavesAnotherNetFixed)
{
  const std::vector<QPointF> other{{0, 60}, {100, 60}};
  InteractiveWireRouter router({}, {{11, 1, {{0, 0}, {100, 0}}}, {12, 2, other}}, 10);
  const auto            routed = router.routeWireEdge(11, 0, QPointF(0, 20));
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 2U);
  EXPECT_EQ((*routed)[1].points, other);
}

TEST(InteractiveWireRouterTest, PreviewsAlwaysStartFromOriginalGeometry)
{
  const std::vector<QPointF> original{{0, 0}, {30, 0}, {30, 40}, {80, 40}};
  InteractiveWireRouter      router({}, {{11, 1, original}}, 10);

  const auto first = router.routeWireBend(11, 1, QPointF(40, 20));
  ASSERT_TRUE(first);
  const auto different = router.routeWireEdge(11, 1, QPointF(20, 0));
  ASSERT_TRUE(different);
  const auto repeated = router.routeWireBend(11, 1, QPointF(40, 20));
  ASSERT_TRUE(repeated);
  EXPECT_EQ(repeated->front().points, first->front().points);
  EXPECT_FALSE(router.routeWireBend(11, 0, QPointF(40, 20)));
  EXPECT_FALSE(router.routeWireEdge(11, original.size(), QPointF(0, 10)));
}

TEST(InteractiveWireRouterTest, MovedPortKeepsFanoutJunctionAttached)
{
  InteractiveWireRouter                 router({{1, QRectF(-20, -10, 20, 20), {{0, 0}}}},
                                               {{11, 1, {{0, 0}, {50, 0}}},
                                                {12, 1, {{50, 0}, {50, 40}}},
                                                {13, 1, {{50, 0}, {100, 0}}}},
                                               10);
  const std::vector<ComponentRouteMove> moves{{1, QRectF(0, -10, 20, 20)}};
  const auto                            routed = router.routeComponents(moves);
  ASSERT_TRUE(routed);
  ASSERT_EQ(routed->size(), 3U);
  EXPECT_EQ((*routed)[0].points.front(), QPointF(20, 0));
  EXPECT_EQ((*routed)[0].points.back(), QPointF(50, 0));
  EXPECT_EQ((*routed)[1].points.front(), QPointF(50, 0));
  EXPECT_EQ((*routed)[2].points.front(), QPointF(50, 0));
}

TEST(WireRoutingTest, NormalizationPreservesIntentionalRetracedEdges)
{
  const std::vector<QPointF> route{{0, 0}, {20, 0}, {0, 0}, {0, 30}};
  const auto                 normalized = canonicalizeOrthogonalRoute(route);
  EXPECT_EQ(normalized, route);
  EXPECT_EQ(canonicalizeOrthogonalRoute(normalized), normalized);
}

TEST(WireRoutingTest, SelfIntersectionAllowsConnectedBendsButRejectsCrossings)
{
  EXPECT_FALSE(orthogonalRouteSelfIntersects(
      std::vector<QPointF>{{0, 0}, {40, 0}, {40, 20}, {80, 20}, {80, 40}}));
  EXPECT_FALSE(orthogonalRouteSelfIntersects(
      std::vector<QPointF>{{0, 0}, {40, 0}, {40, 0}, {40, 20}}));
  EXPECT_TRUE(orthogonalRouteSelfIntersects(
      std::vector<QPointF>{{0, 0}, {40, 0}, {40, 40}, {20, 40}, {20, -20}}));
  EXPECT_TRUE(
      orthogonalRouteSelfIntersects(std::vector<QPointF>{{0, 0}, {40, 0}, {0, 0}}));
  EXPECT_TRUE(orthogonalRouteSelfIntersects(
      std::vector<QPointF>{{0, 0}, {40, 0}, {40, 40}, {0, 40}, {0, 0}}));
}

TEST(WireRoutingTest, DetectsOnlyObstacleInteriorCrossings)
{
  const std::vector<QRectF>  obstacles{QRectF(20, 20, 20, 20)};
  const std::vector<QPointF> alongBoundary{{0, 20}, {60, 20}};
  const std::vector<QPointF> acrossInterior{{0, 30}, {60, 30}};
  EXPECT_FALSE(orthogonalRouteCrossesObstacleInterior(alongBoundary, obstacles));
  EXPECT_TRUE(orthogonalRouteCrossesObstacleInterior(acrossInterior, obstacles));
}

TEST(LibavoidTest, RoutesAroundObstacle)
{
  Avoid::Router router(Avoid::PolyLineRouting);

  auto  obstacle_polygon = rectangle(40.0, -10.0, 60.0, 10.0);
  auto* obstacle         = new Avoid::ShapeRef(&router, obstacle_polygon, 1);
  auto* connector = new Avoid::ConnRef(&router, Avoid::ConnEnd(Avoid::Point(0.0, 0.0)),
                                       Avoid::ConnEnd(Avoid::Point(100.0, 0.0)), 2);

  ASSERT_TRUE(router.processTransaction());
  ASSERT_TRUE(connector->needsRepaint());

  Avoid::PolyLine& route = connector->displayRoute();

  ASSERT_GE(route.size(), 3U);
  EXPECT_TRUE(route.ps.front().equals(Avoid::Point(0.0, 0.0)));
  EXPECT_TRUE(route.ps.back().equals(Avoid::Point(100.0, 0.0)));

  bool deviates_from_blocked_line = false;
  for (const auto& point : route.ps) {
    if (point.y != 0.0) {
      deviates_from_blocked_line = true;
      break;
    }
  }
  EXPECT_TRUE(deviates_from_blocked_line);

  router.deleteConnector(connector);
  router.deleteShape(obstacle);
}

TEST(LibavoidTest, CoincidentEndpointsKeepTheirOwnDirections)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  const std::vector<std::pair<Avoid::Point, Avoid::ConnDirFlags>> targets = {
      {{100, 0}, Avoid::ConnDirRight},
      {{-100, 0}, Avoid::ConnDirLeft},
      {{0, 100}, Avoid::ConnDirDown},
      {{0, -100}, Avoid::ConnDirUp}};
  std::vector<Avoid::ConnRef*> connectors;
  for (const auto& [target, direction] : targets) {
    auto* connector = new Avoid::ConnRef(
        &router, Avoid::ConnEnd(Avoid::Point(0, 0), direction), Avoid::ConnEnd(target));
    connector->setRoutingType(Avoid::ConnType_Orthogonal);
    connectors.push_back(connector);
  }

  ASSERT_TRUE(router.processTransaction());
  for (std::size_t i = 0; i < connectors.size(); ++i) {
    const auto& route = connectors[i]->displayRoute();
    ASSERT_EQ(route.size(), 2U);
    EXPECT_TRUE(route.at(0).equals(Avoid::Point(0, 0)));
    EXPECT_TRUE(route.at(1).equals(targets[i].first));
  }
}

TEST(LibavoidTest, DensePinnedRowsKeepTerminalsAndAvoidObstacles)
{
  constexpr int COUNT = 12;
  for (const bool transpose : {false, true}) {
    SCOPED_TRACE(transpose);
    auto point = [transpose](const double x, const double y) {
      return transpose ? QPointF(y, x) : QPointF(x, y);
    };
    auto bounds = [transpose](const QRectF& rect) {
      return transpose ? QRectF(rect.top(), rect.left(), rect.height(), rect.width())
                       : rect;
    };
    Avoid::Router router(Avoid::OrthogonalRouting);
    const QRectF  sourceBounds   = bounds(QRectF(-240, -330, 40, 660));
    const QRectF  targetBounds   = bounds(QRectF(200, -330, 40, 660));
    const QRectF  blockedBounds  = bounds(QRectF(-40, -150, 80, 300));
    auto          sourcePolygon  = Avoid::rectangleFromQRectF(sourceBounds);
    auto          targetPolygon  = Avoid::rectangleFromQRectF(targetBounds);
    auto          blockedPolygon = Avoid::rectangleFromQRectF(blockedBounds);
    auto*         sourceShape    = new Avoid::ShapeRef(&router, sourcePolygon);
    auto*         targetShape    = new Avoid::ShapeRef(&router, targetPolygon);
    new Avoid::ShapeRef(&router, blockedPolygon);
    std::vector<Avoid::ConnRef*> connectors;
    for (int i = 0; i < COUNT; ++i) {
      const auto source =
          pinnedTerminal(sourceShape, sourceBounds, point(-200, -110 + i * 20),
                         transpose ? Avoid::ConnDirDown : Avoid::ConnDirRight, i + 1);
      const auto target =
          pinnedTerminal(targetShape, targetBounds, point(200, 110 - i * 20),
                         transpose ? Avoid::ConnDirUp : Avoid::ConnDirLeft, i + 1);
      auto* connector = new Avoid::ConnRef(&router, source, target);
      connector->setRoutingType(Avoid::ConnType_Orthogonal);
      connectors.push_back(connector);
    }

    ASSERT_TRUE(router.processTransaction());
    for (int i = 0; i < COUNT; ++i) {
      SCOPED_TRACE(i);
      const auto route = snappedDisplayRoute(*connectors[i]);
      ASSERT_GE(route.size(), 2U);
      EXPECT_EQ(route.front(), point(-200, -110 + i * 20));
      EXPECT_EQ(route.back(), point(200, 110 - i * 20));
      EXPECT_TRUE(isOrthogonalRoute(route));
      EXPECT_FALSE(orthogonalRouteSelfIntersects(route));
      const auto coordinate = [transpose](const QPointF p) {
        return transpose ? p.y() : p.x();
      };
      EXPECT_GT(coordinate(route[1]), coordinate(route.front()));
      EXPECT_LT(coordinate(route[route.size() - 2]), coordinate(route.back()));
      for (std::size_t j = 1; j < route.size(); ++j)
        for (const auto& obstacle : {sourceBounds, targetBounds, blockedBounds})
          EXPECT_FALSE(segmentCrossesRectInterior(route[j - 1], route[j], obstacle))
              << "segment " << route[j - 1].x() << ',' << route[j - 1].y() << " -> "
              << route[j].x() << ',' << route[j].y() << " obstacle " << obstacle.left()
              << ',' << obstacle.top() << ' ' << obstacle.width() << 'x'
              << obstacle.height();
    }
  }
}

TEST(LibavoidTest, DenseGridRoutesRemainCompleteAcrossTransactions)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  router.setRoutingOption(Avoid::useWeightedAStar, true);
  router.setRoutingOption(Avoid::performOrthogonalNudging, false);
  router.setRoutingParameter(Avoid::segmentPenalty, 50.0);
  std::vector<QRectF> obstacles;
  constexpr int       SIDE = 12;
  for (int row = 0; row < SIDE; ++row) {
    for (int column = 0; column < SIDE; ++column) {
      const QRectF bounds(column * 100, row * 100, 40, 40);
      obstacles.push_back(bounds);
      auto polygon = Avoid::rectangleFromQRectF(bounds);
      new Avoid::ShapeRef(&router, polygon);
    }
  }

  std::vector<Avoid::ConnRef*> connectors;
  for (int row = 0; row < SIDE; ++row) {
    auto* connector = new Avoid::ConnRef(
        &router, Avoid::ConnEnd(Avoid::Point(-20, row * 100 + 60), Avoid::ConnDirRight),
        Avoid::ConnEnd(Avoid::Point(SIDE * 100, (SIDE - row) * 100 - 40),
                       Avoid::ConnDirLeft));
    connector->setRoutingType(Avoid::ConnType_Orthogonal);
    connectors.push_back(connector);
  }

  // Reuse the visibility graph with different destinations. A search must clear
  // all of its pending and visited state before the next connector/transaction.
  for (int pass = 0; pass < 2; ++pass) {
    for (int row = 0; row < SIDE; ++row) {
      const int targetRow = pass == 0 ? SIDE - row - 1 : row;
      connectors[row]->setDestEndpoint(Avoid::ConnEnd(
          Avoid::Point(SIDE * 100, targetRow * 100 + 60), Avoid::ConnDirLeft));
    }
    ASSERT_TRUE(router.processTransaction());
    for (int row = 0; row < SIDE; ++row) {
      SCOPED_TRACE(row);
      SCOPED_TRACE(pass);
      const int  targetRow = pass == 0 ? SIDE - row - 1 : row;
      const auto route     = snappedDisplayRoute(*connectors[row]);
      ASSERT_GE(route.size(), 2U);
      EXPECT_EQ(route.front(), QPointF(-20, row * 100 + 60));
      EXPECT_EQ(route.back(), QPointF(SIDE * 100, targetRow * 100 + 60));
      EXPECT_TRUE(isOrthogonalRoute(route));
      EXPECT_FALSE(orthogonalRouteSelfIntersects(route));
      for (std::size_t point = 1; point < route.size(); ++point)
        for (const auto& obstacle : obstacles)
          EXPECT_FALSE(
              segmentCrossesRectInterior(route[point - 1], route[point], obstacle));
    }
  }
}

TEST(WireRoutingTest, RoutesAroundBufferedObstacle)
{
  const QPointF start(0.0, 0.0);
  const QPointF end(100.0, 0.0);
  const QRectF  obstacle(QPointF(40.0, -10.0), QPointF(60.0, 10.0));
  const qreal   clearance = 10.0;

  const QRectF bufferedObstacle =
      obstacle.normalized().adjusted(-clearance, -clearance, clearance, clearance);
  const auto route =
      SILICON::core::routeOrthogonalWire(start, end, {bufferedObstacle}, 10.0);

  ASSERT_GE(route.size(), 3U);
  EXPECT_EQ(route.front(), start);
  EXPECT_EQ(route.back(), end);
  expectNoConsecutiveDuplicates(route);

  for (size_t i = 1; i < route.size(); ++i)
    EXPECT_FALSE(segmentCrossesRectInterior(route[i - 1], route[i], bufferedObstacle));
}

TEST(WireRoutingTest, ConnectsPortsInsideBufferedComponentBounds)
{
  const QPointF             start(80, 20);
  const QPointF             end(180, 20);
  const std::vector<QRectF> obstacles = {QRectF(-25, -5, 110, 50),
                                         QRectF(175, -5, 110, 50)};
  const auto                route     = routeOrthogonalWire(start, end, obstacles, 10);

  ASSERT_GE(route.size(), 2U);
  EXPECT_EQ(route.front(), start);
  EXPECT_EQ(route.back(), end);
  EXPECT_TRUE(isOrthogonalRoute(route));
  EXPECT_FALSE(orthogonalRouteSelfIntersects(route));
}

TEST(WireRoutingTest, RoutesVerticalPairsAroundBufferedObstacle)
{
  const QPointF start(0.0, -50.0);
  const QPointF end(0.0, 50.0);
  const QRectF  obstacle(QPointF(-10.0, -10.0), QPointF(10.0, 10.0));
  const qreal   clearance = 10.0;

  const QRectF bufferedObstacle =
      obstacle.normalized().adjusted(-clearance, -clearance, clearance, clearance);
  const auto route =
      SILICON::core::routeOrthogonalWire(start, end, {bufferedObstacle}, 10.0);

  ASSERT_GE(route.size(), 3U);
  EXPECT_EQ(route.front(), start);
  EXPECT_EQ(route.back(), end);
  expectNoConsecutiveDuplicates(route);
  for (size_t i = 1; i < route.size(); ++i)
    EXPECT_FALSE(segmentCrossesRectInterior(route[i - 1], route[i], bufferedObstacle));
}

TEST(WireRoutingTest, CanonicalizesDuplicateAndCollinearPoints)
{
  const std::vector<QPointF> route = {{0, 0},   {0, 0},   {10, 0}, {20, 0},
                                      {20, 10}, {20, 20}, {30, 20}};

  const auto canonical = SILICON::core::canonicalizeOrthogonalRoute(route);

  const std::vector<QPointF> expected = {{0, 0}, {20, 0}, {20, 20}, {30, 20}};
  EXPECT_EQ(canonical, expected);
  EXPECT_TRUE(SILICON::core::isOrthogonalRoute(canonical));
}

TEST(WireRoutingTest, DetectsOnlyPositiveLengthSharedSegments)
{
  using SILICON::core::orthogonalRoutesShareSegment;

  EXPECT_TRUE(orthogonalRoutesShareSegment(std::vector<QPointF>{{0, 0}, {30, 0}},
                                           std::vector<QPointF>{{10, 0}, {40, 0}}));
  EXPECT_FALSE(orthogonalRoutesShareSegment(std::vector<QPointF>{{0, 0}, {30, 0}},
                                            std::vector<QPointF>{{30, 0}, {50, 0}}));
  EXPECT_FALSE(orthogonalRoutesShareSegment(std::vector<QPointF>{{0, 0}, {30, 0}},
                                            std::vector<QPointF>{{10, -10}, {10, 10}}));
  EXPECT_FALSE(orthogonalRoutesShareSegment(std::vector<QPointF>{{0, 0}, {30, 0}},
                                            std::vector<QPointF>{{0, 10}, {30, 10}}));
}

TEST(WireRoutingTest, DetectsAmbiguousEndpointJunctionsButAllowsCrossovers)
{
  using SILICON::core::orthogonalRoutesIntersect;

  EXPECT_TRUE(orthogonalRoutesIntersect(std::vector<QPointF>{{0, 0}, {30, 0}},
                                        std::vector<QPointF>{{30, 0}, {50, 0}}));
  EXPECT_FALSE(orthogonalRoutesIntersect(std::vector<QPointF>{{0, 0}, {30, 0}},
                                         std::vector<QPointF>{{10, -10}, {10, 10}}));
  EXPECT_TRUE(orthogonalRoutesIntersect(std::vector<QPointF>{{0, 0}, {30, 0}},
                                        std::vector<QPointF>{{30, -10}, {30, 10}}));
  EXPECT_FALSE(orthogonalRoutesIntersect(std::vector<QPointF>{{0, 0}, {30, 0}},
                                         std::vector<QPointF>{{0, 10}, {30, 10}}));
}

TEST(WireRoutingTest, SharesPointTouchCrossingAndJunctionGeometry)
{
  const std::vector<QPointF> trunk    = {{0, 0}, {40, 0}};
  const std::vector<QPointF> branch   = {{20, 0}, {20, 30}};
  const std::vector<QPointF> crossing = {{10, -10}, {10, 10}};

  EXPECT_TRUE(pointOnOrthogonalRoute(QPointF(20, 0), trunk));
  EXPECT_FALSE(pointOnOrthogonalRoute(QPointF(20, 1), trunk));
  EXPECT_TRUE(orthogonalRoutesTouch(trunk, branch));
  EXPECT_FALSE(orthogonalRoutesTouch(trunk, crossing));
  EXPECT_EQ(orthogonalRouteCrossingCount(trunk, crossing), 1U);
  EXPECT_EQ(orthogonalRouteIncidentArmCount(QPointF(20, 0), {trunk, branch}), 3U);
}

TEST(LibavoidHyperedgeTest, RoutesFanoutAsJunctionTree)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  Avoid::ConnEndList terminals = {
      pinnedTerminal(router, QPointF(0, 0), Avoid::ConnDirRight),
      pinnedTerminal(router, QPointF(100, -40), Avoid::ConnDirLeft),
      pinnedTerminal(router, QPointF(100, 40), Avoid::ConnDirLeft),
  };
  const auto index = router.hyperedgeRerouter()->registerHyperedgeForRerouting(terminals);

  ASSERT_TRUE(router.processTransaction());
  const auto changes = router.hyperedgeRerouter()->newAndDeletedObjectLists(index);
  EXPECT_FALSE(changes.newJunctionList.empty());
  EXPECT_GE(changes.newConnectorList.size(), terminals.size());

  std::vector<std::vector<QPointF>> routes;
  for (Avoid::ConnRef* connector : changes.newConnectorList) {
    routes.push_back(snappedDisplayRoute(*connector));
    EXPECT_TRUE(isOrthogonalRoute(routes.back()));
    expectNoConsecutiveDuplicates(routes.back());
  }
  for (std::size_t i = 0; i < routes.size(); ++i) {
    for (std::size_t j = i + 1; j < routes.size(); ++j)
      EXPECT_FALSE(orthogonalRoutesShareSegment(routes[i], routes[j]));
  }
}

TEST(LibavoidHyperedgeTest, ReportsEveryRegisteredNetAfterRouting)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  auto registerFanout = [&](const qreal y) {
    Avoid::ConnEndList terminals = {
        pinnedTerminal(router, QPointF(0, y), Avoid::ConnDirRight),
        pinnedTerminal(router, QPointF(100, y - 20), Avoid::ConnDirLeft),
        pinnedTerminal(router, QPointF(100, y + 20), Avoid::ConnDirLeft),
    };
    return router.hyperedgeRerouter()->registerHyperedgeForRerouting(terminals);
  };

  const auto first  = registerFanout(0);
  const auto second = registerFanout(100);
  ASSERT_TRUE(router.processTransaction());

  const auto firstChanges  = router.hyperedgeRerouter()->newAndDeletedObjectLists(first);
  const auto secondChanges = router.hyperedgeRerouter()->newAndDeletedObjectLists(second);
  EXPECT_FALSE(firstChanges.newConnectorList.empty());
  EXPECT_FALSE(secondChanges.newConnectorList.empty());
}

TEST(LibavoidHyperedgeTest, DenseFanoutConnectsEveryTerminal)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);
  router.setRoutingOption(Avoid::improveHyperedgeRoutesMovingJunctions, false);
  std::vector<QPointF> positions{{-60, -60}};
  Avoid::ConnEndList   terminals{
      pinnedTerminal(router, positions.front(), Avoid::ConnDirRight)};
  for (int row = 0; row < 6; ++row) {
    for (int column = 0; column < 6; ++column) {
      positions.emplace_back(column * 100 + 60, row * 100 + 60);
      terminals.push_back(pinnedTerminal(router, positions.back(), Avoid::ConnDirLeft));
      auto obstacle =
          rectangle(column * 100, row * 100, column * 100 + 40, row * 100 + 40);
      new Avoid::ShapeRef(&router, obstacle);
    }
  }
  const auto index = router.hyperedgeRerouter()->registerHyperedgeForRerouting(terminals);
  ASSERT_TRUE(router.processTransaction());
  const auto changes = router.hyperedgeRerouter()->newAndDeletedObjectLists(index);
  std::vector<std::vector<QPointF>> routes;
  for (auto* connector : changes.newConnectorList) {
    routes.push_back(snappedDisplayRoute(*connector));
    ASSERT_GE(routes.back().size(), 2U);
    EXPECT_TRUE(isOrthogonalRoute(routes.back()));
  }
  ASSERT_FALSE(routes.empty());
  for (const QPointF position : positions)
    EXPECT_TRUE(std::ranges::any_of(
        routes,
        [&](const auto& route) { return pointOnOrthogonalRoute(position, route); }))
        << position.x() << ',' << position.y();

  std::vector<bool> reached(routes.size());
  reached.front() = true;
  for (std::size_t pass = 0; pass < routes.size(); ++pass)
    for (std::size_t first = 0; first < routes.size(); ++first)
      for (std::size_t second = 0; second < routes.size(); ++second)
        if (reached[first] && orthogonalRoutesTouch(routes[first], routes[second]))
          reached[second] = true;
  EXPECT_TRUE(std::ranges::all_of(reached, [](const bool value) { return value; }));
}

TEST(LibavoidHyperedgeTest, NudgesDistinctNetsApartAfterGridSnapping)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  const auto firstSource = pinnedTerminal(router, QPointF(0, 0), Avoid::ConnDirRight);
  const auto firstTarget = pinnedTerminal(router, QPointF(100, 0), Avoid::ConnDirLeft);
  auto*      first       = new Avoid::ConnRef(&router, firstSource, firstTarget);
  first->setRoutingType(Avoid::ConnType_Orthogonal);

  const auto secondSource = pinnedTerminal(router, QPointF(20, 0), Avoid::ConnDirRight);
  const auto secondTarget = pinnedTerminal(router, QPointF(80, 0), Avoid::ConnDirLeft);
  auto*      second       = new Avoid::ConnRef(&router, secondSource, secondTarget);
  second->setRoutingType(Avoid::ConnType_Orthogonal);

  ASSERT_TRUE(router.processTransaction());
  Avoid::PolyLine firstSharedRoute;
  firstSharedRoute.ps = {Avoid::Point(0, 0), Avoid::Point(100, 0)};
  first->set_route(firstSharedRoute);
  Avoid::PolyLine secondSharedRoute;
  secondSharedRoute.ps = {Avoid::Point(20, 0), Avoid::Point(80, 0)};
  second->set_route(secondSharedRoute);
  Avoid::ConnRefListVector groups(2);
  groups[0].push_back(first);
  groups[1].push_back(second);
  ASSERT_TRUE(router.separateOrthogonalRouteGroups(groups, 10.0));
  const auto firstRoute  = snappedDisplayRoute(*first);
  const auto secondRoute = snappedDisplayRoute(*second);
  EXPECT_TRUE(isOrthogonalRoute(firstRoute));
  EXPECT_TRUE(isOrthogonalRoute(secondRoute));
  EXPECT_FALSE(orthogonalRoutesIntersect(firstRoute, secondRoute));
  EXPECT_EQ(firstRoute.front(), QPointF(0, 0));
  EXPECT_EQ(firstRoute.back(), QPointF(100, 0));
  EXPECT_EQ(firstRoute[1].y(), firstRoute.front().y());
  EXPECT_EQ(firstRoute[firstRoute.size() - 2].y(), firstRoute.back().y());
  EXPECT_EQ(secondRoute.front(), QPointF(20, 0));
  EXPECT_EQ(secondRoute.back(), QPointF(80, 0));
}

TEST(LibavoidHyperedgeTest, ReservesFixedEndpointStubsBeforeSeparatingGroups)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  auto connector = [&](const std::vector<Avoid::Point>& points) {
    auto* result = new Avoid::ConnRef(&router, Avoid::ConnEnd(points.front()),
                                      Avoid::ConnEnd(points.back()));
    result->setRoutingType(Avoid::ConnType_Orthogonal);
    return result;
  };
  auto* first  = connector({{20, 150}, {20, 170}, {60, 170}, {60, 190}});
  auto* second = connector({{60, 320}, {90, 320}, {90, 430}, {170, 430}});
  auto* third  = connector({{150, 150}, {130, 150}, {130, 430}, {110, 430}});
  ASSERT_TRUE(router.processTransaction());

  auto setRoute = [](Avoid::ConnRef* target, const std::vector<Avoid::Point>& points) {
    Avoid::PolyLine route;
    route.ps = points;
    target->set_route(route);
  };
  setRoute(first, {{20, 150}, {20, 170}, {60, 170}, {60, 190}});
  setRoute(second, {{60, 320}, {90, 320}, {90, 430}, {170, 430}});
  setRoute(third, {{150, 150}, {130, 150}, {130, 430}, {110, 430}});

  Avoid::ConnRefListVector groups(3);
  groups[0].push_back(first);
  groups[1].push_back(second);
  groups[2].push_back(third);
  ASSERT_TRUE(router.separateOrthogonalRouteGroups(groups, 10.0));

  const auto firstRoute  = snappedDisplayRoute(*first);
  const auto secondRoute = snappedDisplayRoute(*second);
  const auto thirdRoute  = snappedDisplayRoute(*third);
  EXPECT_FALSE(orthogonalRoutesIntersect(firstRoute, secondRoute));
  EXPECT_FALSE(orthogonalRoutesIntersect(firstRoute, thirdRoute));
  EXPECT_FALSE(orthogonalRoutesIntersect(secondRoute, thirdRoute));
  EXPECT_EQ(secondRoute.front(), QPointF(60, 320));
  EXPECT_EQ(secondRoute.back(), QPointF(170, 430));
  EXPECT_EQ(thirdRoute.front(), QPointF(150, 150));
  EXPECT_EQ(thirdRoute.back(), QPointF(110, 430));
}

TEST(LibavoidHyperedgeTest, SeparatesFixedPinBranchesIndependently)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  auto          connector = [&](const std::vector<Avoid::Point>& points) {
    auto* result = new Avoid::ConnRef(&router, Avoid::ConnEnd(points.front()),
                                               Avoid::ConnEnd(points.back()));
    result->setRoutingType(Avoid::ConnType_Orthogonal);
    return result;
  };
  auto* first  = connector({{0, 0}, {100, 0}});
  auto* second = connector({{100, 0}, {200, 0}});
  auto* other  = connector({{30, 0}, {70, 0}});
  ASSERT_TRUE(router.processTransaction());
  auto setRoute = [](Avoid::ConnRef* target, std::vector<Avoid::Point> points) {
    Avoid::PolyLine route;
    route.ps = std::move(points);
    target->set_route(route);
  };
  setRoute(first, {{0, 0}, {100, 0}});
  setRoute(second, {{100, 0}, {200, 0}});
  setRoute(other, {{30, 0}, {70, 0}});
  ASSERT_TRUE(router.separateOrthogonalRouteGroups({{first, second}, {other}}, 10.0));
  const auto firstRoute  = snappedDisplayRoute(*first);
  const auto secondRoute = snappedDisplayRoute(*second);
  const auto otherRoute  = snappedDisplayRoute(*other);
  EXPECT_EQ(firstRoute.front(), QPointF(0, 0));
  EXPECT_EQ(firstRoute.back(), QPointF(100, 0));
  EXPECT_EQ(secondRoute, (std::vector<QPointF>{{100, 0}, {200, 0}}));
  for (const auto& path : mergeOrthogonalRoutes({firstRoute, secondRoute}))
    EXPECT_FALSE(orthogonalRoutesIntersect(path, otherRoute));
}

TEST(LibavoidHyperedgeTest, ReroutesBetweenOppositeTerminalEscapeCorridors)
{
  Avoid::Router                          router(Avoid::OrthogonalRouting);
  std::vector<std::vector<Avoid::Point>> paths{
      {{10, 1000}, {10, 10}, {1000, 10}, {1000, 0}, {20, 0}},
      {{190, -1000}, {190, 90}, {-1000, 90}, {-1000, 100}, {180, 100}},
      {{0, 0}, {100, 0}, {100, 100}, {200, 100}}};
  Avoid::ConnRefListVector groups;
  for (const auto& path : paths) {
    auto* connector = new Avoid::ConnRef(&router, Avoid::ConnEnd(path.front()),
                                         Avoid::ConnEnd(path.back()));
    connector->setRoutingType(Avoid::ConnType_Orthogonal);
    groups.push_back({connector});
  }
  ASSERT_TRUE(router.processTransaction());
  for (size_t i = 0; i < paths.size(); ++i) {
    Avoid::PolyLine route;
    route.ps = paths[i];
    groups[i].front()->set_route(route);
  }
  ASSERT_TRUE(router.separateOrthogonalRouteGroups(groups, 10.0));
  const auto rerouted = snappedDisplayRoute(*groups.back().front());
  ASSERT_GE(rerouted.size(), 2U);
  EXPECT_EQ(rerouted.front(), QPointF(0, 0));
  EXPECT_EQ(rerouted.back(), QPointF(200, 100));
  EXPECT_EQ(rerouted[1].y(), 0);
  EXPECT_GT(rerouted[1].x(), 0);
  EXPECT_EQ(rerouted[rerouted.size() - 2].y(), 100);
  EXPECT_LT(rerouted[rerouted.size() - 2].x(), 200);
  EXPECT_TRUE(isOrthogonalRoute(rerouted));
  EXPECT_FALSE(orthogonalRouteSelfIntersects(rerouted));
  for (size_t i = 0; i + 1 < groups.size(); ++i)
    for (const auto& route : mergeOrthogonalRoutes({rerouted}))
      EXPECT_FALSE(
          orthogonalRoutesIntersect(route, snappedDisplayRoute(*groups[i].front())));
}

TEST(LibavoidHyperedgeTest, RejectsDistinctNetsWithAnImmovableSharedTerminal)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  auto*         first  = new Avoid::ConnRef(&router, Avoid::ConnEnd(Avoid::Point(0, 0)),
                                            Avoid::ConnEnd(Avoid::Point(100, 0)));
  auto*         second = new Avoid::ConnRef(&router, Avoid::ConnEnd(Avoid::Point(0, 0)),
                                            Avoid::ConnEnd(Avoid::Point(100, 100)));
  first->setRoutingType(Avoid::ConnType_Orthogonal);
  second->setRoutingType(Avoid::ConnType_Orthogonal);
  ASSERT_TRUE(router.processTransaction());
  EXPECT_FALSE(router.separateOrthogonalRouteGroups({{first}, {second}}, 10.0));
}

TEST(LibavoidTest, DirectionalPointEndpointsRemainAtGraphicalPorts)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  const QRectF inputBounds(160, -40, 100, 80);
  const QRectF logicBounds(200, 40, 140, 180);
  auto         inputPolygon = Avoid::rectangleFromQRectF(inputBounds);
  auto         logicPolygon = Avoid::rectangleFromQRectF(logicBounds);
  new Avoid::ShapeRef(&router, inputPolygon);
  new Avoid::ShapeRef(&router, logicPolygon);

  const QPointF source(210, 20);
  const QPointF target(240, 60);
  auto*         connector = new Avoid::ConnRef(
      &router, Avoid::ConnEnd(Avoid::pointFromQPointF(source), Avoid::ConnDirDown),
      Avoid::ConnEnd(Avoid::pointFromQPointF(target), Avoid::ConnDirUp));
  connector->setRoutingType(Avoid::ConnType_Orthogonal);

  ASSERT_TRUE(router.processTransaction());
  const auto route = snappedDisplayRoute(*connector);
  ASSERT_GE(route.size(), 2U);
  EXPECT_TRUE(isNativeOrthogonalRoute(connector->displayRoute()));
  EXPECT_TRUE(isOrthogonalRoute(route));
  EXPECT_EQ(route.front(), source);
  EXPECT_EQ(route.back(), target);
  for (const QPointF& point : route) {
    EXPECT_GE(point.y(), source.y());
    EXPECT_LE(point.y(), target.y());
  }
}

TEST(LibavoidTest, CentersFacingPortDoglegWhenChannelIsClear)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureOrthogonalRouter(router, 10.0);

  const QPointF source(20, 20);
  const QPointF target(80, 100);
  auto*         connector = new Avoid::ConnRef(
      &router, Avoid::ConnEnd(Avoid::pointFromQPointF(source), Avoid::ConnDirDown),
      Avoid::ConnEnd(Avoid::pointFromQPointF(target), Avoid::ConnDirUp));
  connector->setRoutingType(Avoid::ConnType_Orthogonal);

  ASSERT_TRUE(router.processTransaction());
  const auto                 route    = snappedDisplayRoute(*connector);
  const std::vector<QPointF> expected = {source, QPointF(source.x(), 60),
                                         QPointF(target.x(), 60), target};
  EXPECT_EQ(route, expected);
}

TEST(LibavoidTest, DoesNotCenterFacingPortDoglegThroughObstacle)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureOrthogonalRouter(router, 10.0);

  const QPointF source(20, 20);
  const QPointF target(80, 100);
  const QRectF  blockedMiddle(40, 50, 20, 20);
  auto          blockedPolygon = Avoid::rectangleFromQRectF(blockedMiddle);
  new Avoid::ShapeRef(&router, blockedPolygon);
  auto* connector = new Avoid::ConnRef(
      &router, Avoid::ConnEnd(Avoid::pointFromQPointF(source), Avoid::ConnDirDown),
      Avoid::ConnEnd(Avoid::pointFromQPointF(target), Avoid::ConnDirUp));
  connector->setRoutingType(Avoid::ConnType_Orthogonal);

  ASSERT_TRUE(router.processTransaction());
  const auto route = snappedDisplayRoute(*connector);
  ASSERT_GE(route.size(), 2U);
  for (size_t i = 1; i < route.size(); ++i)
    EXPECT_FALSE(segmentCrossesRectInterior(route[i - 1], route[i], blockedMiddle));
}

TEST(LibavoidTest, ShapePinRoutesRetainExactPinCoordinates)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  const QRectF sourceBounds(160, -40, 100, 80);
  const QRectF targetBounds(200, 40, 140, 180);
  auto         sourcePolygon = Avoid::rectangleFromQRectF(sourceBounds);
  auto         targetPolygon = Avoid::rectangleFromQRectF(targetBounds);
  auto*        sourceShape   = new Avoid::ShapeRef(&router, sourcePolygon);
  auto*        targetShape   = new Avoid::ShapeRef(&router, targetPolygon);

  const QPointF source(210, 20);
  const QPointF target(240, 60);
  const auto    sourceEnd =
      pinnedTerminal(sourceShape, sourceBounds, source, Avoid::ConnDirDown, 1);
  const auto targetEnd =
      pinnedTerminal(targetShape, targetBounds, target, Avoid::ConnDirUp, 2);
  EXPECT_EQ(Avoid::toQPointF(sourceEnd.position()), source);
  EXPECT_EQ(Avoid::toQPointF(targetEnd.position()), target);
  EXPECT_EQ(sourceEnd.directions(), Avoid::ConnDirDown);
  EXPECT_EQ(targetEnd.directions(), Avoid::ConnDirUp);
  auto* connector = new Avoid::ConnRef(&router, sourceEnd, targetEnd);
  connector->setRoutingType(Avoid::ConnType_Orthogonal);

  ASSERT_TRUE(router.processTransaction());
  ASSERT_GE(connector->route().size(), 2U);
  EXPECT_EQ(Avoid::toQPointF(connector->route().at(0)), source);
  EXPECT_EQ(Avoid::toQPointF(connector->route().at(connector->route().size() - 1)),
            target);

  const auto& displayRoute = connector->displayRoute();
  ASSERT_GE(displayRoute.size(), 2U);
  EXPECT_EQ(Avoid::toQPointF(displayRoute.at(0)), source);
  EXPECT_EQ(Avoid::toQPointF(displayRoute.at(displayRoute.size() - 1)), target);
  EXPECT_TRUE(isNativeOrthogonalRoute(displayRoute));
  for (const Avoid::Point& point : displayRoute.ps) {
    EXPECT_GE(point.y, source.y());
    EXPECT_LE(point.y, target.y());
  }
}

TEST(LibavoidHyperedgeTest, RoutesCrossCoupledLatchWithoutSharedNetSegments)
{
  Avoid::Router router(Avoid::OrthogonalRouting);
  configureHyperedgeRouter(router);

  const QRectF topBounds(20, -20, 100, 40);
  const QRectF bottomBounds(20, 40, 100, 40);
  const QRectF topOutBounds(160, -30, 40, 60);
  const QRectF bottomOutBounds(160, 30, 40, 60);
  auto         topPolygon       = Avoid::rectangleFromQRectF(topBounds);
  auto         bottomPolygon    = Avoid::rectangleFromQRectF(bottomBounds);
  auto         topOutPolygon    = Avoid::rectangleFromQRectF(topOutBounds);
  auto         bottomOutPolygon = Avoid::rectangleFromQRectF(bottomOutBounds);
  auto*        topShape         = new Avoid::ShapeRef(&router, topPolygon);
  auto*        bottomShape      = new Avoid::ShapeRef(&router, bottomPolygon);
  auto*        topOutShape      = new Avoid::ShapeRef(&router, topOutPolygon);
  auto*        bottomOutShape   = new Avoid::ShapeRef(&router, bottomOutPolygon);

  Avoid::ConnEndList firstNet = {
      pinnedTerminal(topShape, topBounds, QPointF(100, 0), Avoid::ConnDirRight, 1),
      pinnedTerminal(bottomShape, bottomBounds, QPointF(40, 50), Avoid::ConnDirLeft, 2),
      pinnedTerminal(topOutShape, topOutBounds, QPointF(180, 0), Avoid::ConnDirLeft, 3),
  };
  Avoid::ConnEndList secondNet = {
      pinnedTerminal(bottomShape, bottomBounds, QPointF(100, 60), Avoid::ConnDirRight, 4),
      pinnedTerminal(topShape, topBounds, QPointF(40, 10), Avoid::ConnDirLeft, 5),
      pinnedTerminal(bottomOutShape, bottomOutBounds, QPointF(180, 60),
                     Avoid::ConnDirLeft, 6),
  };
  const auto first = router.hyperedgeRerouter()->registerHyperedgeForRerouting(firstNet);
  ASSERT_TRUE(router.processTransaction());
  const auto firstChanges = router.hyperedgeRerouter()->newAndDeletedObjectLists(first);
  for (Avoid::JunctionRef* junction : firstChanges.newJunctionList)
    junction->setPositionFixed(true);
  std::vector<std::vector<QPointF>> firstRoutes;
  for (Avoid::ConnRef* connector : firstChanges.newConnectorList) {
    auto route = snappedDisplayRoute(*connector);
    if (route.size() < 2)
      continue;
    if (connector->route().size() >= 2)
      connector->setFixedExistingRoute();
    firstRoutes.push_back(std::move(route));
  }

  const auto second =
      router.hyperedgeRerouter()->registerHyperedgeForRerouting(secondNet);
  ASSERT_TRUE(router.processTransaction());
  const auto secondChanges = router.hyperedgeRerouter()->newAndDeletedObjectLists(second);
  for (Avoid::JunctionRef* junction : secondChanges.newJunctionList)
    junction->setPositionFixed(true);
  std::vector<std::vector<QPointF>> secondRoutes;
  for (Avoid::ConnRef* connector : secondChanges.newConnectorList) {
    auto route = snappedDisplayRoute(*connector);
    if (route.size() < 2)
      continue;
    if (connector->route().size() >= 2)
      connector->setFixedExistingRoute();
    secondRoutes.push_back(std::move(route));
  }

  const QRectF inputBounds(-40, 40, 20, 60);
  auto         inputPolygon = Avoid::rectangleFromQRectF(inputBounds);
  auto*        inputShape   = new Avoid::ShapeRef(&router, inputPolygon);
  const auto   inputSource =
      pinnedTerminal(inputShape, inputBounds, QPointF(-20, 70), Avoid::ConnDirRight, 7);
  const auto inputTarget =
      pinnedTerminal(bottomShape, bottomBounds, QPointF(40, 70), Avoid::ConnDirLeft, 8);
  auto* inputConnector = new Avoid::ConnRef(&router, inputSource, inputTarget);
  inputConnector->setRoutingType(Avoid::ConnType_Orthogonal);
  ASSERT_TRUE(router.processTransaction());

  Avoid::ConnRefListVector routeGroups = {
      firstChanges.newConnectorList,
      secondChanges.newConnectorList,
      Avoid::ConnRefList{inputConnector},
  };
  ASSERT_TRUE(router.separateOrthogonalRouteGroups(routeGroups, 10.0));
  firstRoutes.clear();
  secondRoutes.clear();
  for (Avoid::ConnRef* connector : firstChanges.newConnectorList)
    firstRoutes.push_back(snappedDisplayRoute(*connector));
  for (Avoid::ConnRef* connector : secondChanges.newConnectorList)
    secondRoutes.push_back(snappedDisplayRoute(*connector));

  for (const auto& firstRoute : firstRoutes) {
    for (const auto& secondRoute : secondRoutes)
      EXPECT_FALSE(orthogonalRoutesShareSegment(firstRoute, secondRoute));
  }

  const auto inputRoute = snappedDisplayRoute(*inputConnector);
  ASSERT_GE(inputRoute.size(), 2U);
  EXPECT_TRUE(
      (inputRoute.front() == QPointF(-20, 70) && inputRoute.back() == QPointF(40, 70))
      || (inputRoute.front() == QPointF(40, 70)
          && inputRoute.back() == QPointF(-20, 70)));
  for (const auto& route : firstRoutes)
    EXPECT_FALSE(orthogonalRoutesShareSegment(route, inputRoute));
  for (const auto& route : secondRoutes)
    EXPECT_FALSE(orthogonalRoutesShareSegment(route, inputRoute));

  const std::array expectedTerminals = {
      QPointF(100, 0),  QPointF(40, 50), QPointF(180, 0),
      QPointF(100, 60), QPointF(40, 10), QPointF(180, 60),
  };
  for (const QPointF terminal : expectedTerminals) {
    const auto routeHasTerminal = [&](const auto& route) {
      return !route.empty() && (route.front() == terminal || route.back() == terminal);
    };
    EXPECT_TRUE(std::ranges::any_of(firstRoutes, routeHasTerminal)
                || std::ranges::any_of(secondRoutes, routeHasTerminal));
  }
}

TEST(WireRoutingTest, MergesFanoutIntoTerminalToJunctionSegments)
{
  const std::vector<std::vector<QPointF>> routes = {
      {{0, 0}, {40, 0}, {40, -20}, {100, -20}},
      {{0, 0}, {70, 0}, {100, 0}},
      {{0, 0}, {70, 0}, {70, 60}, {100, 60}}};

  const auto merged = SILICON::core::mergeOrthogonalRoutes(routes);

  EXPECT_EQ(merged.size(), 5U);
  for (const auto& path : merged)
    EXPECT_TRUE(SILICON::core::isOrthogonalRoute(path));
  EXPECT_TRUE(std::ranges::any_of(merged, [](const auto& path) {
    return path.front() == QPointF(0, 0) && path.back() == QPointF(40, 0);
  }));
  EXPECT_TRUE(std::ranges::any_of(merged, [](const auto& path) {
    return path.front() == QPointF(40, 0) && path.back() == QPointF(70, 0);
  }));
}

TEST(WireRoutingTest, RejectsClosedInputRoutes)
{
  EXPECT_THROW(
      (void)mergeOrthogonalRoutes({{{0, 0}, {40, 0}, {40, 40}, {0, 40}, {0, 0}}}),
      std::invalid_argument);
}

TEST(WireRoutingTest, KeepsComponentTerminalsAsPathEndpoints)
{
  const QPointF port(40, 0);
  const auto    routes = mergeOrthogonalRoutes({{{0, 0}, port}, {port, {80, 0}}});
  ASSERT_EQ(routes.size(), 2U);
  for (const auto& route : routes)
    EXPECT_TRUE(route.front() == port || route.back() == port);
}

TEST(WireRoutingTest, RemovesRedundantCyclesBeforeExtractingPaths)
{
  const auto routes =
      mergeOrthogonalRoutes({{{0, 0}, {40, 0}, {40, 40}}, {{40, 40}, {0, 40}, {0, 0}}});
  ASSERT_FALSE(routes.empty());
  for (const auto& route : routes) {
    ASSERT_GE(route.size(), 2U);
    EXPECT_NE(route.front(), route.back());
    EXPECT_TRUE(isOrthogonalRoute(route));
    EXPECT_FALSE(orthogonalRouteSelfIntersects(route));
  }
  for (const QPointF corner : {QPointF(0, 0), QPointF(40, 40)})
    EXPECT_TRUE(std::ranges::any_of(routes, [&](const auto& route) {
      return pointOnOrthogonalRoute(corner, route);
    }));
}

TEST(WireRoutingTest, RemovesRetracedSpursWithoutCreatingCrossNetJunctions)
{
  const std::vector<QPointF> crossing{{100, -10}, {100, 30}};
  const auto routes = mergeOrthogonalRoutes({{{0, 0}, {100, 0}, {90, 0}, {90, 20}}});
  ASSERT_EQ(routes.size(), 1U);
  EXPECT_EQ(routes.front(), (std::vector<QPointF>{{0, 0}, {90, 0}, {90, 20}}));
  EXPECT_FALSE(orthogonalRoutesIntersect(routes.front(), crossing));
}

TEST(LibavoidQtGeomTypesTest, ConvertsPoint)
{
  const QPointF      qt_point(12.5, -7.25);
  const Avoid::Point avoid_point = Avoid::pointFromQPointF(qt_point);

  EXPECT_DOUBLE_EQ(avoid_point.x, qt_point.x());
  EXPECT_DOUBLE_EQ(avoid_point.y, qt_point.y());
  EXPECT_EQ(Avoid::toQPointF(avoid_point), qt_point);
}

TEST(LibavoidQtGeomTypesTest, ConvertsRectangleAndBox)
{
  const QRectF           qt_rect(QPointF(10.0, 20.0), QPointF(30.0, 50.0));
  const Avoid::Rectangle avoid_rect = Avoid::rectangleFromQRectF(qt_rect);
  const Avoid::Box       avoid_box  = avoid_rect.offsetBoundingBox(0.0);

  EXPECT_EQ(Avoid::toQRectF(avoid_box), qt_rect);
}

TEST(LibavoidQtGeomTypesTest, ConvertsPolygon)
{
  const QPolygonF qt_polygon(
      {QPointF(0.0, 0.0), QPointF(10.0, 0.0), QPointF(10.0, 15.0), QPointF(0.0, 15.0)});

  const Avoid::Polygon avoid_polygon         = Avoid::polygonFromQPolygonF(qt_polygon);
  const QPolygonF      round_tripped_polygon = Avoid::toQPolygonF(avoid_polygon);

  ASSERT_EQ(avoid_polygon.size(), static_cast<size_t>(qt_polygon.size()));
  EXPECT_EQ(round_tripped_polygon, qt_polygon);
}

namespace {
class CancellingRouter : public Avoid::Router {
public:
  CancellingRouter() : Router(Avoid::OrthogonalRouting) {}
  unsigned checks = 0, cancelAt = 2;
  unsigned phase     = Avoid::TransactionPhaseRouteSearch;
  bool     completed = false;
  bool     shouldContinueTransactionWithProgress(unsigned, unsigned current, unsigned,
                                                 double) override
  {
    if (current == Avoid::TransactionPhaseCompleted)
      completed = true;
    return current != phase || ++checks < cancelAt;
  }
};
}  // namespace

TEST(LibavoidCancellation, SearchCleansUpAndCanRetry)
{
  CancellingRouter router;
  EXPECT_FALSE(router.transactionAborted());
  router.setRoutingOption(Avoid::performOrthogonalNudging, false);
  auto* conn = new Avoid::ConnRef(&router, Avoid::ConnEnd(Avoid::Point(0, 0)),
                                  Avoid::ConnEnd(Avoid::Point(100, 100)));
  router.processTransaction();
  EXPECT_TRUE(router.transactionAborted());
  EXPECT_TRUE(router.completed);
  EXPECT_TRUE(conn->displayRoute().empty());
  router.cancelAt = 100000;
  EXPECT_TRUE(router.processTransaction());
  EXPECT_FALSE(router.transactionAborted());
  EXPECT_GE(conn->displayRoute().size(), 2u);
}

TEST(LibavoidCancellation, SeparationRestoresCompleteRoutes)
{
  CancellingRouter router;
  router.phase    = Avoid::TransactionPhaseOrthogonalNudgingY;
  router.cancelAt = 100000;
  router.setRoutingOption(Avoid::performOrthogonalNudging, false);
  auto* conn = new Avoid::ConnRef(&router, Avoid::ConnEnd(Avoid::Point(0, 0)),
                                  Avoid::ConnEnd(Avoid::Point(100, 100)));
  router.processTransaction();
  auto original   = conn->displayRoute();
  router.checks   = 0;
  router.cancelAt = 2;
  EXPECT_FALSE(router.separateOrthogonalRouteGroups({{conn}}, 10));
  EXPECT_TRUE(router.transactionAborted());
  EXPECT_EQ(conn->displayRoute().ps, original.ps);
}

TEST(WireRouteMerging, CancellationDiscardsPartialGeometry)
{
  std::vector<std::vector<QPointF>> routes;
  for (int i = 0; i < 300; ++i)
    routes.push_back({QPointF(i, 0), QPointF(i, 100)});
  unsigned checks = 0;
  EXPECT_TRUE(mergeOrthogonalRoutes(routes, [&] { return ++checks < 310; }).empty());
  EXPECT_EQ(checks, 310u);
  EXPECT_FALSE(mergeOrthogonalRoutes({{{0, 0}, {100, 0}}}, [] { return true; }).empty());
}
