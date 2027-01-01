#pragma once

#include <io.h>

#include <cstdint>
#include <memory>
#include <utility>

namespace GW 
{
    struct AgentLiving;
}

// This struct is append only, do NOT change the ordering of the values or add new ones at any place but the end
enum class CharacteristicType : int {
    Position,
    PositionPolygon,
    DistanceToPlayer,
    DistanceToTarget,
    Class,
    Name,
    HP,
    Speed,
    HPRegen,
    WeaponType,
    Model,
    Allegiance,
    Status,
    Skill,
    Bond,
    AngleToPlayerForward,
    AngleToCameraForward,
    DistanceToModelId,
    IsStoredTarget,
    Not,
    And,
    Or,

    Count
};

// References to live agents are valid only for the current scan.
class CharacteristicContext {
public:
    const GW::AgentLiving* player();
    const GW::AgentLiving* target();
    const std::vector<const GW::AgentLiving*>& withModel(uint16_t modelId);

private:
    std::optional<const GW::AgentLiving*> currentPlayer;
    std::optional<const GW::AgentLiving*> currentTarget;
    std::vector<std::pair<uint16_t, std::vector<const GW::AgentLiving*>>> models;
};

class Characteristic {
public:
    virtual ~Characteristic() {}
    virtual CharacteristicType type() const = 0;
    bool check(const GW::AgentLiving& agent) const {
        CharacteristicContext context;
        return evaluate(agent, context) == true;
    }
    // A pending name must survive negation and compound filters until it can be compared.
    virtual std::optional<bool> evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const = 0;
    virtual void drawSettings() = 0;
    virtual void serialize(OutputStream& stream) const { stream << "X" << type(); }
};
using CharacteristicPtr = std::unique_ptr<Characteristic>;

std::optional<bool> evaluateAllCharacteristics(const std::vector<CharacteristicPtr>& characteristics, const GW::AgentLiving& agent, CharacteristicContext& context);
