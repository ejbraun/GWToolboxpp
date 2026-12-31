#pragma once

#include <array>
#include <vector>

#include <GWCA/GameContainers/GamePos.h>

#include <Utils/ShapeGeometry.h>

namespace PlaybookFile {
    struct Card;
}

namespace PlaybookGeometry {
    using Triangle = ShapeGeometry::Triangle;

    bool CardFillRing(const PlaybookFile::Card& card, std::vector<GW::GamePos>& ring);
    bool CardOutline(const PlaybookFile::Card& card, std::vector<GW::GamePos>& outline);
    std::vector<Triangle> CardArrows(const PlaybookFile::Card& card);
    class CardMesh {
    public:
        enum class View { Minimap, MissionMap, WorldMap, Editor, Count };
        explicit CardMesh(const PlaybookFile::Card& card);
        [[nodiscard]] const GW::GamePos* Origin() const { return outline.empty() ? nullptr : &outline.front(); }

        template <class Draw>
        void DrawTriangles(const View view, const float min_thickness, Draw&& draw)
        {
            if (outline.empty()) return;
            for (const auto& t : fill) draw(t);
            for (const auto& t : Stroke(view, min_thickness)) draw(t);
            for (const auto& t : arrows) draw(t);
        }

    private:
        struct Outline {
            float width = -1.f;
            std::vector<Triangle> triangles;
        };
        const std::vector<Triangle>& Stroke(View view, float min_thickness);
        std::vector<GW::GamePos> outline;
        std::vector<Triangle> fill;
        std::vector<Triangle> arrows;
        float thickness;
        std::array<Outline, static_cast<size_t>(View::Count)> strokes;
    };
}
