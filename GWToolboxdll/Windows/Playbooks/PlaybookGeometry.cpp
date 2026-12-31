#include "stdafx.h"

#include <vector>

#include <Windows/Playbooks/PlaybookFile.h>
#include <Windows/Playbooks/PlaybookGeometry.h>
#include <Utils/ShapeGeometry.h>

namespace {
    constexpr float arrow_length_per_thickness = 3.f;

    bool CardRing(const PlaybookFile::Card& card, std::vector<GW::GamePos>& ring)
    {
        ring.clear();
        switch (card.kind) {
            case PlaybookFile::EntryKind::circle:
            case PlaybookFile::EntryKind::instruction:
                ring = ShapeGeometry::CirclePoints(GW::GamePos(card.location.x, card.location.y, 0), card.radius);
                return true;
            case PlaybookFile::EntryKind::polygon:
                if (card.points.size() < 3) return false;
                for (const auto& point : card.points) {
                    ring.push_back(GW::GamePos(point.x, point.y, 0));
                }
                return true;
            case PlaybookFile::EntryKind::line:
                return false;
        }
        return false;
    }

    bool HasArrows(const PlaybookFile::Card& card)
    {
        return card.direction && !card.filled && card.kind != PlaybookFile::EntryKind::circle && card.kind != PlaybookFile::EntryKind::instruction;
    }

    std::vector<ShapeGeometry::Triangle> BuildArrows(const PlaybookFile::Card& card, const std::vector<GW::GamePos>& path)
    {
        const auto size = card.arrow_size > 0.f ? card.arrow_size : static_cast<float>(card.thickness) * arrow_length_per_thickness;
        return ShapeGeometry::Arrows(path, size, card.arrow_spacing);
    }
}

namespace PlaybookGeometry {
    bool CardFillRing(const PlaybookFile::Card& card, std::vector<GW::GamePos>& ring)
    {
        return card.filled && CardRing(card, ring);
    }

    bool CardOutline(const PlaybookFile::Card& card, std::vector<GW::GamePos>& outline)
    {
        if (card.kind == PlaybookFile::EntryKind::line) {
            if (card.points.size() < 2) return false;
            outline = {GW::GamePos(card.points[0].x, card.points[0].y, 0), GW::GamePos(card.points[1].x, card.points[1].y, 0)};
            return true;
        }
        if (!CardRing(card, outline)) return false;
        if (card.kind == PlaybookFile::EntryKind::circle || card.kind == PlaybookFile::EntryKind::instruction || card.filled) outline.push_back(outline.front());
        return true;
    }

    std::vector<Triangle> CardArrows(const PlaybookFile::Card& card)
    {
        std::vector<GW::GamePos> path;
        if (!HasArrows(card) || !CardOutline(card, path)) return {};
        return BuildArrows(card, path);
    }

    CardMesh::CardMesh(const PlaybookFile::Card& card) : thickness(static_cast<float>(card.thickness))
    {
        if (CardFillRing(card, outline)) {
            fill = ShapeGeometry::Fill(outline);
            outline.push_back(outline.front());
        }
        else if (!CardOutline(card, outline)) return;
        if (HasArrows(card)) arrows = BuildArrows(card, outline);
    }

    const std::vector<Triangle>& CardMesh::Stroke(const View view, const float min_thickness)
    {
        auto& stroke = strokes[static_cast<size_t>(view)];
        const auto width = std::max(thickness, min_thickness);
        if (stroke.width != width) {
            stroke.triangles = ShapeGeometry::Stroke(outline, width);
            stroke.width = width;
        }
        return stroke.triangles;
    }
}
