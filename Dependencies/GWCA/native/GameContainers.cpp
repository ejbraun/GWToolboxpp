#include <GWCA/stdafx.h>

#include <GWCA/GameContainers/GamePos.h>

namespace GW {
    float GetDistance(Vec3f p1, Vec3f p2)
    {
        return std::sqrt(GetSquareDistance(p1, p2));
    }

    float GetDistance(const Vec2f& p1, const Vec2f& p2)
    {
        return std::sqrt(GetSquareDistance(p1, p2));
    }

    float GetNorm(Vec3f p)
    {
        return std::sqrt(GetSquaredNorm(p));
    }

    float GetNorm(Vec2f p)
    {
        return std::sqrt(GetSquaredNorm(p));
    }

    Vec2f Rotate(Vec2f v, float rotation)
    {
        return Rotate(v, std::cos(rotation), std::sin(rotation));
    }
}
