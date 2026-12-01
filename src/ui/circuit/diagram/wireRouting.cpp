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

#include "wireRouting.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <deque>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include <libavoid/libavoid.h>
#include <libavoid/qtgeomtypes.h>
#include <utils/ranges_wrapper.hpp>

namespace SILICON::core {

namespace {

  std::vector<QPointF> snapOrthogonalRoute(std::vector<QPointF> points,
                                           const qreal          gridSize)
  {
    Q_ASSERT(gridSize > 0);
    if (points.size() < 2)
      return {};

    const QPointF first      = points.front();
    const QPointF last       = points.back();
    const auto    coordinate = [gridSize](qreal value, qreal a, qreal b) {
      return value == a ? a : value == b ? b : std::round(value / gridSize) * gridSize;
    };
    for (auto& point : points)
      point = {coordinate(point.x(), first.x(), last.x()),
               coordinate(point.y(), first.y(), last.y())};

    return canonicalizeOrthogonalRoute(std::move(points));
  }

  QPointF nearestPointOutside(const QPointF point, const QRectF& rect)
  {
    const QRectF normalized = rect.normalized();
    if (!normalized.contains(point))
      return point;

    struct Candidate {
      QPointF point;
      qreal   distanceSquared;
    };

    const std::array candidates = {
        Candidate{QPointF(normalized.left(), point.y()),
                  (point.x() - normalized.left()) * (point.x() - normalized.left())},
        Candidate{QPointF(normalized.right(), point.y()),
                  (point.x() - normalized.right()) * (point.x() - normalized.right())},
        Candidate{QPointF(point.x(), normalized.top()),
                  (point.y() - normalized.top()) * (point.y() - normalized.top())},
        Candidate{QPointF(point.x(), normalized.bottom()),
                  (point.y() - normalized.bottom()) * (point.y() - normalized.bottom())},
    };

    const auto closest =
        std::ranges::min_element(candidates, {}, &Candidate::distanceSquared);
    return closest->point;
  }

}  // namespace

void configureOrthogonalRouter(Avoid::Router& router, const qreal gridSize)
{
  Q_ASSERT(gridSize > 0);

  // A shared run between different logical nets is ambiguous. Give it a prohibitive
  // cost and nudge overlapping connectors by at least one complete grid lane so
  // snapping cannot collapse them back onto the same coordinates.
  router.setRoutingPenalty(Avoid::segmentPenalty, 500.0);
  router.setRoutingPenalty(Avoid::fixedSharedPathPenalty, 1'000'000.0);
  router.setRoutingPenalty(Avoid::idealNudgingDistance, gridSize);

  router.setRoutingOption(Avoid::nudgeOrthogonalSegmentsConnectedToShapes, true);
  router.setRoutingOption(Avoid::improveHyperedgeRoutesMovingJunctions, false);
  router.setRoutingOption(Avoid::penaliseOrthogonalSharedPathsAtConnEnds, true);
  router.setRoutingOption(Avoid::nudgeOrthogonalTouchingColinearSegments, true);
  router.setRoutingOption(Avoid::nudgeSharedPathsWithCommonEndPoint, true);
}

std::vector<QPointF> extractOrthogonalRoute(Avoid::ConnRef& connector,
                                            const qreal     gridSize)
{
  Q_ASSERT(gridSize > 0);

  // Vendored libavoid guarantees that its post-processed orthogonal display route is
  // still terminal-complete and orthogonal. Quantize it to the editor grid and remove
  // redundant vertices in one place for every routing workflow.
  const auto& route = connector.displayRoute();
  if (route.size() < 2)
    return {};

  std::vector<QPointF> points;
  points.reserve(route.size());
  for (std::size_t i = 0; i < route.size(); ++i)
    points.push_back(Avoid::toQPointF(route.at(i)));

  points = snapOrthogonalRoute(std::move(points), gridSize);
  Q_ASSERT(isOrthogonalRoute(points));
  return points;
}

bool matchesConnectionDirection(const QPointF delta, const Avoid::ConnDirFlags direction)
{
  if (direction == Avoid::ConnDirAll)
    return true;
  if (delta.y() == 0 && delta.x() < 0)
    return bool(direction & Avoid::ConnDirLeft);
  if (delta.y() == 0 && delta.x() > 0)
    return bool(direction & Avoid::ConnDirRight);
  if (delta.x() == 0 && delta.y() < 0)
    return bool(direction & Avoid::ConnDirUp);
  if (delta.x() == 0 && delta.y() > 0)
    return bool(direction & Avoid::ConnDirDown);
  return false;
}

bool isOrthogonalRoute(const std::span<const QPointF> points)
{
  for (std::size_t i = 1; i < points.size(); ++i) {
    if (points[i - 1].x() != points[i].x() && points[i - 1].y() != points[i].y())
      return false;
  }
  return true;
}

bool orthogonalRouteSelfIntersects(const std::span<const QPointF> points)
{
  Q_ASSERT(isOrthogonalRoute(points));

  for (std::size_t i = 1; i < points.size(); ++i) {
    const QPointF& a = points[i - 1];
    const QPointF& b = points[i];
    if (a == b)
      continue;

    bool adjacent = true;
    for (std::size_t j = i + 1; j < points.size(); ++j) {
      const QPointF& c = points[j - 1];
      const QPointF& d = points[j];
      if (c == d)
        continue;
      const bool sharesVertex = adjacent;
      adjacent = false;

      const bool firstHorizontal = a.y() == b.y();
      const bool secondHorizontal = c.y() == d.y();
      if (firstHorizontal == secondHorizontal) {
        const qreal firstAxis = firstHorizontal ? a.y() : a.x();
        const qreal secondAxis = secondHorizontal ? c.y() : c.x();
        if (firstAxis != secondAxis)
          continue;
        const qreal overlapStart = firstHorizontal
                                       ? std::max(std::min(a.x(), b.x()), std::min(c.x(), d.x()))
                                       : std::max(std::min(a.y(), b.y()), std::min(c.y(), d.y()));
        const qreal overlapEnd = firstHorizontal
                                     ? std::min(std::max(a.x(), b.x()), std::max(c.x(), d.x()))
                                     : std::min(std::max(a.y(), b.y()), std::max(c.y(), d.y()));
        if (overlapStart < overlapEnd || (!sharesVertex && overlapStart == overlapEnd))
          return true;
      } else {
        const QPointF& h1 = firstHorizontal ? a : c;
        const QPointF& h2 = firstHorizontal ? b : d;
        const QPointF& v1 = firstHorizontal ? c : a;
        const QPointF& v2 = firstHorizontal ? d : b;
        if (!sharesVertex && v1.x() >= std::min(h1.x(), h2.x())
            && v1.x() <= std::max(h1.x(), h2.x())
            && h1.y() >= std::min(v1.y(), v2.y())
            && h1.y() <= std::max(v1.y(), v2.y()))
          return true;
      }
    }
  }
  return false;
}

bool orthogonalRouteCrossesObstacleInterior(
    const std::span<const QPointF> route, const std::span<const QRectF> obstacles)
{
  for (std::size_t i = 1; i < route.size(); ++i) {
    const auto& a = route[i - 1];
    const auto& b = route[i];
    for (const auto& obstacle : obstacles) {
      const QRectF rect = obstacle.normalized();
      if (a.y() == b.y() && a.y() > rect.top() && a.y() < rect.bottom()
          && std::max(std::min(a.x(), b.x()), rect.left())
                 < std::min(std::max(a.x(), b.x()), rect.right()))
        return true;
      if (a.x() == b.x() && a.x() > rect.left() && a.x() < rect.right()
          && std::max(std::min(a.y(), b.y()), rect.top())
                 < std::min(std::max(a.y(), b.y()), rect.bottom()))
        return true;
    }
  }
  return false;
}

bool pointOnOrthogonalRoute(const QPointF point, const std::span<const QPointF> route)
{
  if (route.empty())
    return false;
  if (route.size() == 1)
    return point == route.front();

  auto inRange = [](const qreal value, const qreal first, const qreal second) {
    const auto [minimum, maximum] = std::minmax(first, second);
    return value >= minimum && value <= maximum;
  };
  for (std::size_t i = 1; i < route.size(); ++i) {
    const QPointF& first  = route[i - 1];
    const QPointF& second = route[i];
    if (first.y() == second.y() && point.y() == first.y()
        && inRange(point.x(), first.x(), second.x()))
      return true;
    if (first.x() == second.x() && point.x() == first.x()
        && inRange(point.y(), first.y(), second.y()))
      return true;
  }
  return false;
}

bool orthogonalRoutesTouch(const std::span<const QPointF> first,
                           const std::span<const QPointF> second)
{
  return (!first.empty()
          && (pointOnOrthogonalRoute(first.front(), second)
              || pointOnOrthogonalRoute(first.back(), second)))
         || (!second.empty()
             && (pointOnOrthogonalRoute(second.front(), first)
                 || pointOnOrthogonalRoute(second.back(), first)));
}

bool orthogonalRoutesShareSegment(const std::span<const QPointF> first,
                                  const std::span<const QPointF> second)
{
  auto segmentsOverlap = [](const QPointF& a, const QPointF& b, const QPointF& c,
                            const QPointF& d) {
    const bool firstHorizontal  = a.y() == b.y();
    const bool secondHorizontal = c.y() == d.y();
    if (firstHorizontal != secondHorizontal)
      return false;

    if (firstHorizontal) {
      if (a.y() != c.y())
        return false;
      const auto firstMin  = std::min(a.x(), b.x());
      const auto firstMax  = std::max(a.x(), b.x());
      const auto secondMin = std::min(c.x(), d.x());
      const auto secondMax = std::max(c.x(), d.x());
      return std::max(firstMin, secondMin) < std::min(firstMax, secondMax);
    }

    if (a.x() != c.x())
      return false;
    const auto firstMin  = std::min(a.y(), b.y());
    const auto firstMax  = std::max(a.y(), b.y());
    const auto secondMin = std::min(c.y(), d.y());
    const auto secondMax = std::max(c.y(), d.y());
    return std::max(firstMin, secondMin) < std::min(firstMax, secondMax);
  };

  for (std::size_t i = 1; i < first.size(); ++i) {
    for (std::size_t j = 1; j < second.size(); ++j) {
      if (segmentsOverlap(first[i - 1], first[i], second[j - 1], second[j]))
        return true;
    }
  }
  return false;
}

bool orthogonalRoutesIntersect(const std::span<const QPointF> first,
                               const std::span<const QPointF> second)
{
  auto segmentsCreateJunction = [&](const QPointF& a, const QPointF& b, const QPointF& c,
                                    const QPointF& d) {
    const bool firstHorizontal  = a.y() == b.y();
    const bool secondHorizontal = c.y() == d.y();
    if (firstHorizontal && secondHorizontal) {
      return a.y() == c.y()
             && std::max(std::min(a.x(), b.x()), std::min(c.x(), d.x()))
                    <= std::min(std::max(a.x(), b.x()), std::max(c.x(), d.x()));
    }
    if (!firstHorizontal && !secondHorizontal) {
      return a.x() == c.x()
             && std::max(std::min(a.y(), b.y()), std::min(c.y(), d.y()))
                    <= std::min(std::max(a.y(), b.y()), std::max(c.y(), d.y()));
    }

    const QPointF& horizontalStart = firstHorizontal ? a : c;
    const QPointF& horizontalEnd   = firstHorizontal ? b : d;
    const QPointF& verticalStart   = firstHorizontal ? c : a;
    const QPointF& verticalEnd     = firstHorizontal ? d : b;
    const QPointF  intersection(verticalStart.x(), horizontalStart.y());
    const bool     liesOnBoth =
        intersection.x() >= std::min(horizontalStart.x(), horizontalEnd.x())
        && intersection.x() <= std::max(horizontalStart.x(), horizontalEnd.x())
        && intersection.y() >= std::min(verticalStart.y(), verticalEnd.y())
        && intersection.y() <= std::max(verticalStart.y(), verticalEnd.y());
    if (!liesOnBoth)
      return false;
    return intersection == first.front() || intersection == first.back()
           || intersection == second.front() || intersection == second.back();
  };

  for (std::size_t i = 1; i < first.size(); ++i) {
    for (std::size_t j = 1; j < second.size(); ++j) {
      if (segmentsCreateJunction(first[i - 1], first[i], second[j - 1], second[j]))
        return true;
    }
  }
  return false;
}

std::size_t orthogonalRouteCrossingCount(const std::span<const QPointF> first,
                                         const std::span<const QPointF> second)
{
  std::size_t crossings = 0;
  for (std::size_t i = 1; i < first.size(); ++i) {
    for (std::size_t j = 1; j < second.size(); ++j) {
      const QPointF& a                = first[i - 1];
      const QPointF& b                = first[i];
      const QPointF& c                = second[j - 1];
      const QPointF& d                = second[j];
      const bool     firstHorizontal  = a.y() == b.y();
      const bool     secondHorizontal = c.y() == d.y();
      if (firstHorizontal == secondHorizontal)
        continue;

      const QPointF& horizontalStart = firstHorizontal ? a : c;
      const QPointF& horizontalEnd   = firstHorizontal ? b : d;
      const QPointF& verticalStart   = firstHorizontal ? c : a;
      const QPointF& verticalEnd     = firstHorizontal ? d : b;
      if (verticalStart.x() > std::min(horizontalStart.x(), horizontalEnd.x())
          && verticalStart.x() < std::max(horizontalStart.x(), horizontalEnd.x())
          && horizontalStart.y() > std::min(verticalStart.y(), verticalEnd.y())
          && horizontalStart.y() < std::max(verticalStart.y(), verticalEnd.y()))
        ++crossings;
    }
  }
  return crossings;
}

std::size_t
orthogonalRouteIncidentArmCount(const QPointF                            point,
                                const std::vector<std::vector<QPointF>>& routes)
{
  enum Direction : unsigned int {
    Left  = 1U << 0,
    Right = 1U << 1,
    Up    = 1U << 2,
    Down  = 1U << 3,
  };

  unsigned int directions = 0;
  for (const auto& route : routes) {
    for (std::size_t i = 1; i < route.size(); ++i) {
      const QPointF& first  = route[i - 1];
      const QPointF& second = route[i];
      if (first.y() == second.y() && point.y() == first.y()) {
        const qreal minimum = std::min(first.x(), second.x());
        const qreal maximum = std::max(first.x(), second.x());
        if (point.x() < minimum || point.x() > maximum)
          continue;
        if (point.x() > minimum)
          directions |= Left;
        if (point.x() < maximum)
          directions |= Right;
      } else if (first.x() == second.x() && point.x() == first.x()) {
        const qreal minimum = std::min(first.y(), second.y());
        const qreal maximum = std::max(first.y(), second.y());
        if (point.y() < minimum || point.y() > maximum)
          continue;
        if (point.y() > minimum)
          directions |= Up;
        if (point.y() < maximum)
          directions |= Down;
      }
    }
  }
  return std::popcount(directions);
}

std::vector<QPointF> canonicalizeOrthogonalRoute(std::vector<QPointF> points)
{
  points.erase(std::ranges::unique(points).begin(), points.end());
  for (std::size_t i = 1; i + 1 < points.size();) {
    const QPointF& previous   = points[i - 1];
    const QPointF& current    = points[i];
    const QPointF& next       = points[i + 1];
    const bool     vertical   = previous.x() == current.x() && current.x() == next.x();
    const bool     horizontal = previous.y() == current.y() && current.y() == next.y();
    const bool between = vertical
                             ? (current.y() - previous.y()) * (current.y() - next.y()) <= 0
                             : (current.x() - previous.x()) * (current.x() - next.x()) <= 0;
    if ((vertical || horizontal) && between) {
      points.erase(points.begin() + static_cast<std::ptrdiff_t>(i));
      continue;
    }
    ++i;
  }
  return points;
}

std::vector<std::vector<QPointF>>
mergeOrthogonalRoutes(const std::vector<std::vector<QPointF>>& routes,
                      const std::function<bool()>&             progress)
{
  using Point = std::pair<int, int>;
  using Edge  = std::pair<Point, Point>;

  auto pointKey = [](const QPointF& point) {
    return Point{static_cast<int>(point.x()), static_cast<int>(point.y())};
  };
  auto edgeKey = [](Point a, Point b) {
    if (b < a)
      std::swap(a, b);
    return Edge{a, b};
  };
  auto pointOnSegment = [](const Point& point, const Edge& segment) {
    const auto& [a, b] = segment;
    if (a.first == b.first)
      return point.first == a.first && point.second >= std::min(a.second, b.second)
             && point.second <= std::max(a.second, b.second);
    return point.second == a.second && point.first >= std::min(a.first, b.first)
           && point.first <= std::max(a.first, b.first);
  };

  std::vector<Edge> sourceSegments;
  std::set<Point>   terminals;
  for (const auto& route : routes) {
    if (progress && !progress())
      return {};
    if (route.size() > 1 && route.front() == route.back())
      throw std::invalid_argument("A wire route must have distinct endpoints");
    if (route.size() >= 2) {
      terminals.insert(pointKey(route.front()));
      terminals.insert(pointKey(route.back()));
    }
    for (std::size_t i = 1; i < route.size(); ++i) {
      const Point a = pointKey(route[i - 1]);
      const Point b = pointKey(route[i]);
      if (a != b)
        sourceSegments.push_back(edgeKey(a, b));
    }
  }

  std::set<Edge> edges;
  for (std::size_t i = 0; i < sourceSegments.size(); ++i) {
    if (progress && !progress())
      return {};
    const Edge&     segment = sourceSegments[i];
    std::set<Point> cuts    = {segment.first, segment.second};

    for (std::size_t j = 0; j < sourceSegments.size(); ++j) {
      if (progress && j % 256 == 0 && !progress())
        return {};
      if (i == j)
        continue;
      const Edge& other = sourceSegments[j];
      if (pointOnSegment(other.first, segment))
        cuts.insert(other.first);
      if (pointOnSegment(other.second, segment))
        cuts.insert(other.second);

      const bool vertical      = segment.first.first == segment.second.first;
      const bool otherVertical = other.first.first == other.second.first;
      if (vertical != otherVertical) {
        const Point intersection = vertical
                                       ? Point{segment.first.first, other.first.second}
                                       : Point{other.first.first, segment.first.second};
        if (pointOnSegment(intersection, segment) && pointOnSegment(intersection, other))
          cuts.insert(intersection);
      }
    }

    std::vector<Point> ordered(cuts.begin(), cuts.end());
    if (segment.first.first == segment.second.first) {
      std::ranges::sort(ordered, {}, [](const Point& point) { return point.second; });
    }
    for (std::size_t j = 1; j < ordered.size(); ++j)
      edges.insert(edgeKey(ordered[j - 1], ordered[j]));
  }

  // Independently routed branches can meet again and form redundant cycles.
  // Keep a spanning forest before extracting paths, preserving every terminal
  // and connection without ever constructing a closed path.
  std::map<Point, Point> parents;
  for (const auto& [a, b] : edges) {
    parents.emplace(a, a);
    parents.emplace(b, b);
  }
  auto root = [&parents](Point point) {
    while (parents.at(point) != point) {
      parents.at(point) = parents.at(parents.at(point));
      point             = parents.at(point);
    }
    return point;
  };
  std::erase_if(edges, [&](const Edge& edge) {
    const Point first  = root(edge.first);
    const Point second = root(edge.second);
    if (first == second)
      return true;
    parents.at(second) = first;
    return false;
  });

  std::map<Point, std::set<Point>> adjacency;
  for (const auto& [a, b] : edges) {
    adjacency[a].insert(b);
    adjacency[b].insert(a);
  }

  // Retraced portions and removed cycle edges can leave dangling geometry.
  // Retain only branches needed to connect terminals: an artificial leaf
  // would become an electrical endpoint and could short a crossing net.
  std::deque<Point> leaves;
  for (const auto& [point, neighbors] : adjacency)
    if (neighbors.size() == 1 && !terminals.contains(point))
      leaves.push_back(point);
  while (!leaves.empty()) {
    const Point point = leaves.front();
    leaves.pop_front();
    auto& neighbors = adjacency.at(point);
    if (neighbors.size() != 1)
      continue;
    const Point neighbor = *neighbors.begin();
    neighbors.clear();
    adjacency.at(neighbor).erase(point);
    edges.erase(edgeKey(point, neighbor));
    if (adjacency.at(neighbor).size() == 1 && !terminals.contains(neighbor))
      leaves.push_back(neighbor);
  }

  std::set<Edge>                    visited;
  std::vector<std::vector<QPointF>> result;
  auto appendPath = [&](const Point& start, const Point& firstNeighbor) {
    std::vector<QPointF> path     = {QPointF(start.first, start.second)};
    Point                previous = start;
    Point                current  = firstNeighbor;
    visited.insert(edgeKey(previous, current));

    while (true) {
      path.emplace_back(current.first, current.second);
      if (adjacency.at(current).size() != 2 || terminals.contains(current))
        break;
      const auto& neighbors = adjacency.at(current);
      const Point next      = *std::ranges::find_if(
          neighbors, [&](const Point& candidate) { return candidate != previous; });
      const Edge nextEdge = edgeKey(current, next);
      if (visited.contains(nextEdge))
        break;
      previous = current;
      current  = next;
      visited.insert(nextEdge);
    }
    result.push_back(canonicalizeOrthogonalRoute(std::move(path)));
  };

  for (const auto& [point, neighbors] : adjacency) {
    if (progress && !progress())
      return {};
    if (neighbors.size() == 2 && !terminals.contains(point))
      continue;
    for (const Point& neighbor : neighbors) {
      if (!visited.contains(edgeKey(point, neighbor)))
        appendPath(point, neighbor);
    }
  }
  if (visited.size() != edges.size())
    throw std::logic_error("Wire route merging left an unvisited cycle");
  return result;
}

std::vector<QPointF> routeOrthogonalWire(const QPointF start, const QPointF end,
                                         const std::vector<QRectF>& obstacleRects,
                                         const qreal                gridSize,
                                         const Avoid::ConnDirFlags  startDirection,
                                         const Avoid::ConnDirFlags  endDirection)
{
  if (start == end)
    return {start};

  Avoid::Router router(Avoid::OrthogonalRouting);
  configureOrthogonalRouter(router, gridSize);

  QPointF routedStart = start;
  QPointF routedEnd   = end;

  for (const QRectF& obstacleRect : obstacleRects) {
    const QRectF normalized = obstacleRect.normalized();
    if (startDirection == Avoid::ConnDirAll)
      routedStart = nearestPointOutside(routedStart, normalized);
    if (endDirection == Avoid::ConnDirAll)
      routedEnd = nearestPointOutside(routedEnd, normalized);
  }

  std::vector<Avoid::Rectangle> obstacles;
  std::vector<QRectF>           shapeBounds;
  obstacles.reserve(obstacleRects.size());

  for (const QRectF& obstacleRect : obstacleRects) {
    const QRectF normalized = obstacleRect.normalized();
    if (normalized.isEmpty())
      continue;

    obstacles.push_back(Avoid::rectangleFromQRectF(normalized));
    shapeBounds.push_back(normalized);
  }

  std::vector<Avoid::ShapeRef*> shapeRefs;
  shapeRefs.reserve(obstacles.size());
  unsigned int nextId = 1;

  for (auto& obstacle : obstacles) {
    shapeRefs.push_back(new Avoid::ShapeRef(&router, obstacle, nextId++));
  }

  auto makeEnd = [&](QPointF point, Avoid::ConnDirFlags direction, unsigned int pinId) {
    if (direction != Avoid::ConnDirAll) {
      for (const auto [i, shape] : shapeRefs | SILICON::views::enumerate) {
        const auto bounds = shapeBounds[i];
        if (!bounds.contains(point))
          continue;
        new Avoid::ShapeConnectionPin(shape, pinId, point.x() - bounds.left(),
                                      point.y() - bounds.top(), false, 0.0, direction);
        return Avoid::ConnEnd(shape, pinId);
      }
    }
    return Avoid::ConnEnd(Avoid::pointFromQPointF(point), direction);
  };
  auto* connector = new Avoid::ConnRef(&router, makeEnd(routedStart, startDirection, 1),
                                       makeEnd(routedEnd, endDirection, 2), nextId);
  connector->setRoutingType(Avoid::ConnType_Orthogonal);

  if (!router.processTransaction())
    return {};

  auto routedPoints = extractOrthogonalRoute(*connector, gridSize);

  if (routedPoints.empty() || !connector->hasValidRoute()
      || connector->hasCrossingObstacles())
    return {};

  // Snapping a projected terminal can place it back on the actual port. In that
  // case the port is already reached; adding the projection would double back.
  if (routedPoints.front() != routedStart && routedPoints.front() != start)
    routedPoints.insert(routedPoints.begin(), routedStart);

  if (routedPoints.front() != start)
    routedPoints.insert(routedPoints.begin(), start);

  if (routedPoints.back() != routedEnd && routedPoints.back() != end)
    routedPoints.push_back(routedEnd);

  if (routedPoints.back() != end)
    routedPoints.push_back(end);

  // Only the actual ports are fixed terminals. Projected collision-boundary
  // coordinates can be fractional and must be snapped after restoring the ports.
  routedPoints = snapOrthogonalRoute(std::move(routedPoints), gridSize);
  if (routedPoints.size() < 2 || !isOrthogonalRoute(routedPoints))
    return {};
  if (!matchesConnectionDirection(routedPoints[1] - routedPoints.front(), startDirection)
      || !matchesConnectionDirection(
          routedPoints[routedPoints.size() - 2] - routedPoints.back(), endDirection))
    return {};
  for (const QRectF& obstacle : obstacleRects) {
    if (obstacle.contains(start) || obstacle.contains(end))
      continue;
    if (orthogonalRouteCrossesObstacleInterior(routedPoints, std::span(&obstacle, 1)))
      return {};
  }
  return routedPoints;
}

}  // namespace SILICON::core
