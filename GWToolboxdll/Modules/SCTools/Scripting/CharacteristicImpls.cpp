#include <CharacteristicImpls.h>

#include <enumUtils.h>
#include <InstanceInfo.h>
#include <CharacteristicIO.h>

#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/GameEntities/Camera.h>

#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>

#include <ImGuiCppWrapper.h>

namespace {
    constexpr float eps = 1e-3f;
    const std::string missingContentToken = "/";
    constexpr float indent = 30.f;

    int GetHealthRegenPips(const GW::AgentLiving& agent)
    {
        if (agent.GetIsDead()) return 0;
        const float health_regen_per_second = agent.max_hp * agent.hp_pips;
        return (int)std::ceil(health_regen_per_second / 2.f); // 1 pip = 2 health per second
    }
    std::optional<float> angleToAgent(const GW::AgentLiving& centerAgent, const GW::AgentLiving& positionedAgent, ReferenceFrame refFrame)
    {
        auto forwards = GW::Vec2f{centerAgent.rotation_cos, centerAgent.rotation_sin};
        if (refFrame == ReferenceFrame::Camera) {
            const auto* camera = GW::CameraMgr::GetCamera();
            if (!camera) return std::nullopt;
            const auto view = camera->look_at_target - camera->position;
            forwards = {view.x, view.y};
        }
        if (GW::GetSquaredNorm(forwards) < eps) return std::nullopt;
        if (GW::GetSquareDistance(centerAgent.pos, positionedAgent.pos) < eps) return 0.f;

        forwards = GW::Normalize(forwards);
        const auto toTarget = GW::Normalize(GW::Vec2f{positionedAgent.pos.x - centerAgent.pos.x, positionedAgent.pos.y - centerAgent.pos.y});
        const auto dot = std::clamp(forwards.x * toTarget.x + forwards.y * toTarget.y, -1.f, 1.f);
        constexpr auto radiansToDegree = 180.f / 3.141592741f;
        return std::acos(dot) * radiansToDegree;
    }

    bool skillTypeMatches(SkillType conditioned, GW::Constants::SkillType actual) 
    {
        switch (conditioned) 
        {
            case SkillType::Any:
                return true;
            case SkillType::Spell:
                return actual == GW::Constants::SkillType::Spell;
            case SkillType::Signet:
                return actual == GW::Constants::SkillType::Signet;
            case SkillType::Well:
                return actual == GW::Constants::SkillType::Well;
            case SkillType::Skill:
                return actual == GW::Constants::SkillType::Skill || actual == GW::Constants::SkillType::Skill2;
            case SkillType::Ward:
                return actual == GW::Constants::SkillType::Ward;
            case SkillType::Glyph:
                return actual == GW::Constants::SkillType::Glyph;
            case SkillType::Attack:
                return actual == GW::Constants::SkillType::Attack;
            case SkillType::Preparation:
                return actual == GW::Constants::SkillType::Preparation;
            case SkillType::Trap:
                return actual == GW::Constants::SkillType::Trap;
            case SkillType::Ritual:
                return actual == GW::Constants::SkillType::Ritual;
            case SkillType::WeaponSpell:
                return actual == GW::Constants::SkillType::WeaponSpell;
            case SkillType::Chant:
                return actual == GW::Constants::SkillType::Chant;
            case SkillType::Hex:
                return actual == GW::Constants::SkillType::Hex;
            case SkillType::Enchantment:
                return actual == GW::Constants::SkillType::Enchantment;
            default:
                return false;
        }
    }
}

const GW::AgentLiving* CharacteristicContext::player()
{
    if (!currentPlayer) currentPlayer = GW::Agents::GetControlledCharacter();
    return *currentPlayer;
}

const GW::AgentLiving* CharacteristicContext::target()
{
    if (!currentTarget) currentTarget = GW::Agents::GetTargetAsAgentLiving();
    return *currentTarget;
}

const std::vector<const GW::AgentLiving*>& CharacteristicContext::withModel(const uint16_t modelId)
{
    for (const auto& [id, matches] : models) {
        if (id == modelId) return matches;
    }
    auto& [id, matches] = models.emplace_back();
    id = modelId;
    if (const auto* agents = GW::Agents::GetAgentArray()) {
        for (const auto* agent : *agents) {
            const auto* living = agent ? agent->GetAsAgentLiving() : nullptr;
            if (living && living->player_number == modelId) matches.push_back(living);
        }
    }
    return matches;
}

/// ------------- PositionCharacteristic -------------
PositionCharacteristic::PositionCharacteristic()
{
    if (auto player = GW::Agents::GetControlledCharacter()) 
    {
        position = player->pos;
    }
}
PositionCharacteristic::PositionCharacteristic(InputStream& stream)
{
    stream >> position.x >> position.y >> distance >> comp;
}
void PositionCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << position.x << position.y << distance << comp;
}
std::optional<bool> PositionCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    return compare(GW::GetDistance(position, agent.pos), comp, distance);
}
void PositionCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Distance to position");
    ImGui::SameLine();
    ImGui::InputFloat("x", &position.x, 0.0f, 0.0f);
    ImGui::SameLine();
    ImGui::InputFloat("y", &position.y, 0.0f, 0.0f);
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &distance, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- PositionPolygonCharacteristic -------------
PositionPolygonCharacteristic::PositionPolygonCharacteristic(InputStream& stream)
{
    polygon = readPositions(stream);
    stream >> comp;
}
void PositionPolygonCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    writePositions(stream, polygon);
    stream << comp;
}
std::optional<bool> PositionPolygonCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    if (polygon.size() < 3u) return false;
    const auto isWithin = pointIsInsidePolygon(agent.pos, polygon);
    return (comp == IsIsNot::Is) == isWithin;
}
void PositionPolygonCharacteristic::drawSettings()
{
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    ImGui::Text("within polygon");
    ImGui::SameLine();
    drawPolygonSelector(polygon);
}

/// ------------- DistanceToPlayerCharacteristic -------------
DistanceToPlayerCharacteristic::DistanceToPlayerCharacteristic(InputStream& stream)
{
    stream >> distance >> comp;
}
void DistanceToPlayerCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << distance << comp;
}
std::optional<bool> DistanceToPlayerCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    const auto* player = context.player();
    if (!player) return false;

    return compare(GW::GetDistance(player->pos, agent.pos), comp, distance);
}
void DistanceToPlayerCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Distance to player");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &distance, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- DistanceToTargetCharacteristic -------------
DistanceToTargetCharacteristic::DistanceToTargetCharacteristic(InputStream& stream)
{
    stream >> distance >> comp;
}
void DistanceToTargetCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << distance << comp;
}
std::optional<bool> DistanceToTargetCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    const auto* target = context.target();
    if (!target) return false;

    return compare(GW::GetDistance(target->pos, agent.pos), comp, distance);
}
void DistanceToTargetCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Distance to target");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &distance, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- DistanceToModelIdCharacteristic -------------
DistanceToModelIdCharacteristic::DistanceToModelIdCharacteristic(InputStream& stream)
{
    stream >> modelId >> distance >> comp;
}
void DistanceToModelIdCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << modelId << distance << comp;
}
std::optional<bool> DistanceToModelIdCharacteristic::evaluate(const GW::AgentLiving& reference, CharacteristicContext& context) const
{
    const auto& matches = context.withModel(modelId);
    if (matches.empty()) return false;
    auto nearest = std::numeric_limits<float>::max();
    for (const auto* living : matches)
        nearest = std::min(nearest, GW::GetSquareDistance(reference.pos, living->pos));
    return compare(std::sqrt(nearest), comp, distance);
}
void DistanceToModelIdCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Distance to closest agent of model Id");
    ImGui::SameLine();
    drawModelIDSelector(modelId);
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &distance, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- ClassCharacteristic -------------
ClassCharacteristic::ClassCharacteristic(InputStream& stream)
{
    stream >> primary >> secondary >> comp;
}
void ClassCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << primary << secondary << comp;
}
std::optional<bool> ClassCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto correctClass = (primary == Class::Any || primary == (Class)agent.primary) && (secondary == Class::Any || secondary == (Class)agent.secondary);
    return (comp == IsIsNot::Is) == correctClass;
}
void ClassCharacteristic::drawSettings()
{
    ImGui::Text("Class");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    drawEnumButton(primary, {.last = Class::Dervish, .id = 1});
    ImGui::SameLine();
    ImGui::Text("/");
    ImGui::SameLine();
    drawEnumButton(secondary, {.last = Class::Dervish, .id = 2});
}

/// ------------- NameCharacteristic -------------
NameCharacteristic::NameCharacteristic(InputStream& stream)
{
    name = readStringWithSpaces(stream);
    stream >> comp;
}
void NameCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    writeStringWithSpaces(stream, name);
    stream << comp;
}
std::optional<bool> NameCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto match = InstanceInfo::getInstance().matchesAgentName(agent, name);
    if (!match.has_value()) return std::nullopt;
    return (comp == IsIsNot::Is) == *match;
}
void NameCharacteristic::drawSettings()
{
    ImGui::Text("Name");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    ImGui::InputText("", &name);
}

/// ------------- HPCharacteristic -------------
HPCharacteristic::HPCharacteristic(InputStream& stream)
{
    stream >> hp >> comp;
}
void HPCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << hp << comp;
}
std::optional<bool> HPCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    return compare(100.f * agent.hp, comp, hp);
}
void HPCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(50.f);
    ImGui::Text("Hit points");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("%", &hp, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- HPRegenCharacteristic -------------
HPRegenCharacteristic::HPRegenCharacteristic(InputStream& stream)
{
    stream >> hpRegen >> comp;
}
void HPRegenCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << hpRegen << comp;
}
std::optional<bool> HPRegenCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto pips = GetHealthRegenPips(agent);
    return compare(pips, comp, hpRegen);
}
void HPRegenCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(50.f);
    ImGui::Text("HP regeneration");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputInt("", &hpRegen, 0);
    ImGui::PopItemWidth();
}

/// ------------- SpeedCharacteristic -------------
SpeedCharacteristic::SpeedCharacteristic(InputStream& stream)
{
    stream >> speed >> comp;
}
void SpeedCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << speed << comp;
}
std::optional<bool> SpeedCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    return compare(GW::GetNorm(agent.velocity), comp, speed);
}
void SpeedCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Speed");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &speed, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- WeaponTypeCharacteristic -------------
WeaponTypeCharacteristic::WeaponTypeCharacteristic(InputStream& stream)
{
    stream >> weapon >> comp;
}
void WeaponTypeCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << weapon << comp;
}
std::optional<bool> WeaponTypeCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto correctWeapon = checkWeaponType(weapon, agent.weapon_type);
    return (comp == IsIsNot::Is) == correctWeapon;
}
void WeaponTypeCharacteristic::drawSettings()
{
    ImGui::Text("Weapon Type");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    drawEnumButton(weapon, {.last = WeaponType::Staff, .id = 1});
}

/// ------------- ModelCharacteristic -------------
ModelCharacteristic::ModelCharacteristic(InputStream& stream)
{
    stream >> modelId >> comp;
}
void ModelCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << modelId << comp;
}
std::optional<bool> ModelCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    return compare(agent.player_number, comp, (uint16_t)modelId);
}
void ModelCharacteristic::drawSettings()
{
    ImGui::Text("Model / player number");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    drawModelIDSelector(modelId, "");
}

/// ------------- AllegianceCharacteristic -------------
AllegianceCharacteristic::AllegianceCharacteristic(InputStream& stream)
{
    stream >> agentType >> comp;
}
void AllegianceCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << agentType << comp;
}
std::optional<bool> AllegianceCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    if (agentType == AgentType::Hostile) return compare(agent.allegiance, comp, GW::Constants::Allegiance::Enemy);
    if (agentType == AgentType::Any) return comp == IsIsNot::Is;

    const auto* player = context.player();
    if (!player) return false;
    const auto self = agent.agent_id == player->agent_id;
    if (agentType == AgentType::Self) return self == (comp == IsIsNot::Is);
    if (agentType == AgentType::Friendly) {
        const auto friendly = !self && agent.allegiance != GW::Constants::Allegiance::Enemy;
        return friendly == (comp == IsIsNot::Is);
    }
    if (agentType != AgentType::PartyMember) return false;

    const auto* info = GW::PartyMgr::GetPartyInfo();
    if (!info) return false;
    const auto sameAgent = [&](const auto& member) { return member.agent_id == agent.agent_id; };
    const auto member = !self && (agent.IsPlayer()
        ? std::ranges::any_of(info->players, [&](const auto& p) { return p.login_number == agent.login_number; })
        : std::ranges::any_of(info->heroes, sameAgent) || std::ranges::any_of(info->henchmen, sameAgent));
    return member == (comp == IsIsNot::Is);
}
void AllegianceCharacteristic::drawSettings()
{
    ImGui::Text("Allegiance");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    drawEnumButton(agentType, {.last = AgentType::Hostile, .id = 1});
}

/// ------------- StatusCharacteristic -------------
StatusCharacteristic::StatusCharacteristic(InputStream& stream)
{
    stream >> status >> comp >> skillType;
}
void StatusCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << status << comp << skillType;
}
std::optional<bool> StatusCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto hasCorrectStatus = [&] {
        switch (status) {
            case Status::Enchanted:
                return agent.GetIsEnchanted();
            case Status::WeaponSpelled:
                return agent.GetIsWeaponSpelled();
            case Status::Alive:
                return agent.GetIsAlive();
            case Status::Bleeding:
                return agent.GetIsBleeding();
            case Status::Crippled:
                return agent.GetIsCrippled();
            case Status::DeepWounded:
                return agent.GetIsDeepWounded();
            case Status::Poisoned:
                return agent.GetIsPoisoned();
            case Status::Hexed:
                return agent.GetIsHexed() || agent.GetIsDegenHexed();
            case Status::Idle:
                return agent.GetIsIdle();
            case Status::KnockedDown:
                return agent.GetIsKnockedDown();
            case Status::Moving:
                return agent.GetIsMoving();
            case Status::Attacking:
                return agent.GetIsAttacking();
            case Status::Casting: 
            {
                if (skillType == SkillType::Any)
                    return agent.GetIsCasting();
                else
                {
                    if (!agent.GetIsCasting() || agent.skill == 0) 
                        return false;
                    const auto* data = GW::SkillbarMgr::GetSkillConstantData(static_cast<GW::Constants::SkillID>(agent.skill));
                    return data && skillTypeMatches(skillType, data->type);
                }
            }    
            default:
                return false;
        }
    }();
    return hasCorrectStatus == (comp == IsIsNot::Is);
}
void StatusCharacteristic::drawSettings()
{
    ImGui::Text("Status");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    drawEnumButton(status, {.last = Status::Casting, .id = 1});
    if (status == Status::Casting) 
    {
        ImGui::SameLine();
        drawEnumButton(skillType, {.last = SkillType::Enchantment, .id = 2});
    }
}

/// ------------- SkillCharacteristic -------------
SkillCharacteristic::SkillCharacteristic(InputStream& stream)
{
    stream >> skill >> comp;
}
void SkillCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << skill << comp;
}
std::optional<bool> SkillCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    return compare(agent.skill, comp, (uint16_t)skill);
}
void SkillCharacteristic::drawSettings()
{
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    ImGui::Text("using skill");
    ImGui::SameLine();
    drawSkillIDSelector(skill);
}

/// ------------- BondCharacteristic -------------
BondCharacteristic::BondCharacteristic(InputStream& stream)
{
    stream >> skill >> comp;
}
void BondCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << skill << comp;
}
std::optional<bool> BondCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto bonds = GW::Effects::GetPlayerBuffs();
    if (!bonds) return false;

    const auto isMaintaining = std::ranges::any_of(*bonds, [&](const auto& bond){ return bond.target_agent_id == agent.agent_id && bond.skill_id == skill; });
    return (comp == IsIsNot::Is) == isMaintaining;
}
void BondCharacteristic::drawSettings()
{
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    ImGui::Text("target of player maintained bond");
    ImGui::SameLine();
    drawSkillIDSelector(skill);
}

/// ------------- AngleToPlayerForwardCharacteristic -------------
AngleToPlayerForwardCharacteristic::AngleToPlayerForwardCharacteristic(InputStream& stream)
{
    stream >> angle >> comp;
}
void AngleToPlayerForwardCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << angle << comp;
}
std::optional<bool> AngleToPlayerForwardCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    const auto* player = context.player();
    if (!player) return false;
    const auto actual = angleToAgent(*player, agent, ReferenceFrame::Player);
    return actual && compare(*actual, comp, angle);
}
void AngleToPlayerForwardCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Has angle to player forward");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &angle, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}

/// ------------- AngleToCameraForwardCharacteristic -------------
AngleToCameraForwardCharacteristic::AngleToCameraForwardCharacteristic(InputStream& stream)
{
    stream >> angle >> comp;
}
void AngleToCameraForwardCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << angle << comp;
}
std::optional<bool> AngleToCameraForwardCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    const auto* player = context.player();
    if (!player) return false;
    const auto actual = angleToAgent(*player, agent, ReferenceFrame::Camera);
    return actual && compare(*actual, comp, angle);
}
void AngleToCameraForwardCharacteristic::drawSettings()
{
    ImGui::PushItemWidth(90.f);
    ImGui::Text("Has angle to camera forward");
    ImGui::SameLine();
    drawEnumButton(comp, {.last = ComparisonOperator::NotEquals, .width = 30.f});
    ImGui::SameLine();
    ImGui::InputFloat("", &angle, 0.0f, 0.0f);
    ImGui::PopItemWidth();
}
/// ------------- IsStoredTargetCharacteristic -------------
IsStoredTargetCharacteristic::IsStoredTargetCharacteristic(InputStream& stream)
{
    stream >> comp >> idRestrictionType >> idRestriction;
}
void IsStoredTargetCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    stream << comp << idRestrictionType << idRestriction;
}
std::optional<bool> IsStoredTargetCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext&) const
{
    const auto& instanceInfo = InstanceInfo::getInstance();
    if (idRestrictionType == IdRestriction::Any)
        return instanceInfo.isStoredTarget(agent) == (comp == IsIsNot::Is);

    const auto* stored = instanceInfo.retrieveTarget(idRestriction);
    return (stored && stored->agent_id == agent.agent_id) == (comp == IsIsNot::Is);
}
void IsStoredTargetCharacteristic::drawSettings()
{
    drawEnumButton(comp, {.last = IsIsNot::IsNot, .width = 40.f});
    ImGui::SameLine();
    ImGui::Text("stored target with");
    ImGui::SameLine();
    drawEnumButton(idRestrictionType, {.last = IdRestriction::SpecificId, .id = 1, .width = 80.f});
    if (idRestrictionType == IdRestriction::SpecificId) 
    {
        ImGui::SameLine();
        ImGui::PushItemWidth(100.f);
        ImGui::InputInt("id", &idRestriction, 0);
        ImGui::PopItemWidth();
    }
}

NegationCharacteristic::NegationCharacteristic(InputStream& stream)
{
    std::string token;
    stream >> token;
    characteristic = (token == "X") ? readCharacteristic(stream) : nullptr;
    stream.proceedPastSeparator(3);
}
void NegationCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    if (characteristic)
        characteristic->serialize(stream);
    else
        stream << missingContentToken;

    stream.writeSeparator(3);
}
std::optional<bool> NegationCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    if (!agent.GetIsLivingType() || !characteristic) return false;
    const auto match = characteristic->evaluate(agent, context);
    if (!match.has_value()) return std::nullopt;
    return !*match;
}
void NegationCharacteristic::drawSettings()
{
    ImGui::Text("NOT (");
    ImGui::SameLine();
    if (characteristic) 
    {
        characteristic->drawSettings();
    }
    else 
    {
        characteristic = drawCharacteristicSelector(120.f);
    }
    ImGui::SameLine();
    ImGui::Text(")");
}

/// ------------- DisjunctionCharacteristic -------------
DisjunctionCharacteristic::DisjunctionCharacteristic()
{
    // Adds an empty entry to save a click when creating a new condition
    characteristics.push_back(nullptr);
}
DisjunctionCharacteristic::DisjunctionCharacteristic(InputStream& stream)
{
    while (stream) {
        std::string token;
        stream >> token;
        if (token == "X") {
            if (auto characteristic = readCharacteristic(stream))
                characteristics.push_back(std::move(characteristic));
            else
                break;
            stream.proceedPastSeparator(3);
        }
        else if (token == missingContentToken) {
            characteristics.push_back(nullptr);
            stream.proceedPastSeparator(3);
        }
        else {
            break;
        }
    }
}
void DisjunctionCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    for (const auto& c : characteristics) {
        if (c)
            c->serialize(stream);
        else
            stream << missingContentToken;

        stream.writeSeparator(3);
    }
}
std::optional<bool> DisjunctionCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    std::optional<bool> result = false;
    for (const auto& c : characteristics) {
        if (!c) continue;
        const auto match = c->evaluate(agent, context);
        if (match == true) return true;
        if (!match.has_value()) result.reset();
    }
    return result;
}
void DisjunctionCharacteristic::drawSettings()
{
    ImGui::Text("fulfills ANY of the following:");
    ImGui::Indent(indent);

    int rowToDelete = -1;
    for (int i = 0; i < int(characteristics.size()); ++i) {
        ImGui::PushID(i);

        ImGui::Bullet();
        if (ImGui::Button("X")) {
            if (characteristics[i])
                characteristics[i] = nullptr;
            else
                rowToDelete = i;
        }

        ImGui::SameLine();
        if (characteristics[i])
            characteristics[i]->drawSettings();
        else
            characteristics[i] = drawCharacteristicSelector(120.f);

        ImGui::PopID();
    }
    if (rowToDelete != -1) characteristics.erase(characteristics.begin() + rowToDelete);

    ImGui::Bullet();
    if (ImGui::Button("+")) {
        characteristics.push_back(nullptr);
    }

    ImGui::Unindent(indent);
    ImGui::PopID();
}

/// ------------- ConjunctionCharacteristic -------------
ConjunctionCharacteristic::ConjunctionCharacteristic()
{
    // Adds an empty entry to save a click when creating a new condition
    characteristics.push_back(nullptr);
}
ConjunctionCharacteristic::ConjunctionCharacteristic(InputStream& stream)
{
    while (stream) {
        std::string token;
        stream >> token;
        if (token == "X") {
            if (auto characteristic = readCharacteristic(stream))
                characteristics.push_back(std::move(characteristic));
            else
                break;
            stream.proceedPastSeparator(3);
        }
        else if (token == missingContentToken) {
            characteristics.push_back(nullptr);
            stream.proceedPastSeparator(3);
        }
        else {
            break;
        }
    }
}
void ConjunctionCharacteristic::serialize(OutputStream& stream) const
{
    Characteristic::serialize(stream);

    for (const auto& c : characteristics) {
        if (c)
            c->serialize(stream);
        else
            stream << missingContentToken;

        stream.writeSeparator(3);
    }
}
std::optional<bool> evaluateAllCharacteristics(const std::vector<CharacteristicPtr>& characteristics, const GW::AgentLiving& agent, CharacteristicContext& context)
{
    // Reject cheap mismatches before starting asynchronous decodes or scanning for model IDs.
    const auto expensive = [](const Characteristic& c) {
        const auto type = c.type();
        return type == CharacteristicType::Name || type == CharacteristicType::DistanceToModelId;
    };
    bool deferred = false;
    std::optional<bool> result = true;
    for (const auto secondPass : {false, true}) {
        if (secondPass && !deferred) break;
        for (const auto& c : characteristics) {
            if (!c) continue;
            if (expensive(*c) != secondPass) {
                deferred = true;
                continue;
            }
            const auto match = c->evaluate(agent, context);
            if (match == false) return false;
            if (!match.has_value()) result.reset();
        }
    }
    return result;
}

std::optional<bool> ConjunctionCharacteristic::evaluate(const GW::AgentLiving& agent, CharacteristicContext& context) const
{
    return evaluateAllCharacteristics(characteristics, agent, context);
}
void ConjunctionCharacteristic::drawSettings()
{
    ImGui::Text("fulfills ALL of the following:");
    ImGui::Indent(indent);

    int rowToDelete = -1;
    for (int i = 0; i < int(characteristics.size()); ++i) {
        ImGui::PushID(i);

        ImGui::Bullet();
        if (ImGui::Button("X")) {
            if (characteristics[i])
                characteristics[i] = nullptr;
            else
                rowToDelete = i;
        }

        ImGui::SameLine();
        if (characteristics[i])
            characteristics[i]->drawSettings();
        else
            characteristics[i] = drawCharacteristicSelector(120.f);

        ImGui::PopID();
    }
    if (rowToDelete != -1) characteristics.erase(characteristics.begin() + rowToDelete);

    ImGui::Bullet();
    if (ImGui::Button("+")) {
        characteristics.push_back(nullptr);
    }

    ImGui::Unindent(indent);
    ImGui::PopID();
}
