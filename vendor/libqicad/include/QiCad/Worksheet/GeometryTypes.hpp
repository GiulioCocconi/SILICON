/// Storage for the geometry read by the worksheet binder.
#pragma once

#include <vector>

namespace qicad {

    struct Vector2d {
        double horizontal{};
        double vertical{};

        [[nodiscard]] double x() const noexcept { return horizontal; }
        [[nodiscard]] double y() const noexcept { return vertical; }

        friend bool operator==(const Vector2d&, const Vector2d&) = default;
    };

    using Point2d = Vector2d;

    struct Color4f {
        float red{};
        float green{};
        float blue{};
        float alpha{};

        [[nodiscard]] float r() const noexcept { return red; }
        [[nodiscard]] float g() const noexcept { return green; }
        [[nodiscard]] float b() const noexcept { return blue; }
        [[nodiscard]] float a() const noexcept { return alpha; }

        friend bool operator==(const Color4f&, const Color4f&) = default;
    };

    struct Angled {
        double value{};

        [[nodiscard]] static Angled degrees(double value) noexcept { return {value}; }
        [[nodiscard]] double degrees() const noexcept { return value; }

        friend bool operator==(const Angled&, const Angled&) = default;
    };

    namespace geo {
        struct Line2d {
            Point2d start;
            Point2d end;

            friend bool operator==(const Line2d&, const Line2d&) = default;
        };

        struct Box2d {
            Point2d start;
            Point2d end;

            friend bool operator==(const Box2d&, const Box2d&) = default;
        };

        struct Polygon2d {
            std::vector<Point2d> points;

            friend bool operator==(const Polygon2d&, const Polygon2d&) = default;
        };

        struct RigidTransform {
            Point2d position;
            Angled angle;

            friend bool operator==(const RigidTransform&, const RigidTransform&) = default;
        };
    }  // namespace geo

}  // namespace qicad
