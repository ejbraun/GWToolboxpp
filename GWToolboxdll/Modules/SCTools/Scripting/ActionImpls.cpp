#include <ActionImpls.h>

#include <ConditionIO.h>
#include <CharacteristicIO.h>
#include <ActionIO.h>
#include <InstanceInfo.h>
#include <QuestInfo.h>
#include <ScriptVariables.h>
#include <enumUtils.h>

#include <GWCA/Managers/AgentMgr.h>
#include <GWCA/Managers/SkillbarMgr.h>
#include <GWCA/Managers/GameThreadMgr.h>
#include <GWCA/Managers/ItemMgr.h>
#include <GWCA/Managers/ChatMgr.h>
#include <GWCA/Managers/StoCMgr.h>
#include <GWCA/Managers/MapMgr.h>
#include <GWCA/Managers/EffectMgr.h>
#include <GWCA/Managers/UIMgr.h>
#include <GWCA/Managers/PartyMgr.h>
#include <GWCA/Managers/CameraMgr.h>
#include <GWCA/Managers/QuestMgr.h>

#include <GWCA/Packets/Opcodes.h>
#include <GWCA/Packets/StoC.h>

#include <GWCA/GameEntities/Agent.h>
#include <GWCA/GameEntities/Skill.h>
#include <GWCA/GameEntities/Party.h>
#include <GWCA/GameEntities/Quest.h>
#include <GWCA/GameEntities/Camera.h>

#include <GWCA/Utilities/Scanner.h>

#include <ImGuiCppWrapper.h>
#include <thread>
#include <atomic>
#include <span>
#include <numbers>

namespace {
    const std::string missingContentToken = "/";
    const std::string endOfListToken = ">";
    constexpr float indent = 25.f;
    constexpr double eps = 1e-3;

    std::chrono::milliseconds ReadActionPing()
    {
        struct LatencyFrameContext {
            uint8_t unused[0x20];
            uint32_t averagePing;
            uint32_t unused24;
            uint32_t currentPing;
        };
        static_assert(sizeof(LatencyFrameContext) == 0x2c);
        // Match LatencyWidget's DnStat context, resolving it again because frames can be recreated.
        const auto frame = GW::UI::GetFrameByLabel(L"DnStat");
        const auto context = frame && frame->IsCreated() && !frame->IsBeingDestroyed()
            ? static_cast<const LatencyFrameContext*>(GW::UI::GetFrameContext(frame)) : nullptr;
        const auto measured = context ? std::max(context->currentPing, context->averagePing) : 0;
        return std::chrono::milliseconds{std::clamp(measured ? measured : 250u, 50u, 5000u)};
    }

    GW::Constants::Bag toGwcaBag(Bag bag)
    {
        switch (bag) {
            case Bag::Backpack:
                return GW::Constants::Bag::Backpack;
            case Bag::BeltPouch:
                return GW::Constants::Bag::Belt_Pouch;
            case Bag::Bag1:
                return GW::Constants::Bag::Bag_1;
            case Bag::Bag2:
                return GW::Constants::Bag::Bag_2;
            case Bag::EquipmentPack:
                return GW::Constants::Bag::Equipment_Pack;
            default:
                return GW::Constants::Bag::Backpack;
        }
    }
    bool isEquippable(GW::Constants::ItemType type)
    {
        switch (type) {
            case GW::Constants::ItemType::Axe:
            case GW::Constants::ItemType::Boots:
            case GW::Constants::ItemType::Bow:
            case GW::Constants::ItemType::Chestpiece:
            case GW::Constants::ItemType::Offhand:
            case GW::Constants::ItemType::Gloves:
            case GW::Constants::ItemType::Hammer:
            case GW::Constants::ItemType::Headpiece:
            case GW::Constants::ItemType::Leggings:
            case GW::Constants::ItemType::Wand:
            case GW::Constants::ItemType::Shield:
            case GW::Constants::ItemType::Staff:
            case GW::Constants::ItemType::Sword:
            case GW::Constants::ItemType::Daggers:
            case GW::Constants::ItemType::Scythe:
            case GW::Constants::ItemType::Spear:
                return true;
            default:
                return false;
        }
    }
    GW::Item* FindMatchingItem(Bag bagId, uint8_t slot)
    {
        const auto* bag = GW::Items::GetBag(toGwcaBag(bagId));
        if (!bag) return nullptr;
        for (auto item : bag->items)
            if (item && item->slot == slot) return item;
        return nullptr;
    }
    GW::Item* FindMatchingItem(GW::Constants::Bag _bag_idx, uint32_t model_id, std::optional<uint32_t> modstruct = std::nullopt)
    {
        GW::Bag* bag = GW::Items::GetBag(_bag_idx);
        if (!bag) return nullptr;
        for (auto item : bag->items) {
            if (!item) continue;

            auto modStructFound = !modstruct.has_value();
            for (size_t i = 0; !modStructFound && i < item->mod_struct_size; i++)
                modStructFound = *modstruct == item->mod_struct[i].mod;

            if (modStructFound && item->model_id == model_id)
                return item;
        }
        return nullptr;
    }
    GW::Item* FindMatchingItem(uint32_t model_id, std::optional<uint32_t> modstruct = std::nullopt)
    {
        constexpr size_t bags_size = static_cast<size_t>(GW::Constants::Bag::Equipment_Pack) + 1;

        GW::Item* item = nullptr;
        for (size_t i = static_cast<size_t>(GW::Constants::Bag::Backpack); i < bags_size && !item; i++)
            item = FindMatchingItem(static_cast<GW::Constants::Bag>(i), model_id, modstruct);
        if (!item)
            item = FindMatchingItem(GW::Constants::Bag::Equipped_Items, model_id, modstruct);
        return item;
    }
    std::optional<std::pair<GW::Constants::Bag, uint32_t>> findEmptyItemSlot()
    {
        using GW::Constants::Bag;
        for (const auto bagSlot : {Bag::Backpack, Bag::Belt_Pouch, Bag::Bag_1, Bag::Bag_2, Bag::Equipment_Pack})
        {
            const auto bag = GW::Items::GetBag(bagSlot);
            if (!bag) continue;

            for (uint32_t itemSlot = 0; itemSlot < bag->items.size(); ++itemSlot)
            {
                if (!bag->items[itemSlot]) return std::pair{bagSlot, itemSlot};
            }
        }
        return std::nullopt;
    }
    void SafeEquip(GW::Item* item)
    {
        using namespace std::chrono_literals;
        GW::AgentLiving* p = GW::Agents::GetControlledCharacter();
        const GW::Skillbar* s = GW::SkillbarMgr::GetPlayerSkillbar();
        if (!item || !p || p->GetIsDead() || p->GetIsKnockedDown() || (s && s->cast_array.size() > 0)) return;
        if (p->skill) {
            GW::GameThread::Enqueue([]{ GW::UI::Keypress(GW::UI::ControlAction_CancelAction); });
            std::this_thread::sleep_for(10ms);
        }
        if (!p->GetIsIdle() && !p->GetIsMoving()) {
            GW::Agents::Move(p->pos);
            std::this_thread::sleep_for(10ms);
        }
        GW::GameThread::Enqueue([item]() {
            GW::Items::EquipItem(item);
        });
    }
    const GW::AgentLiving* findAgentWithId(uint32_t id)
    {
        const auto agents = GW::Agents::GetAgentArray();
        if (!agents) return nullptr;
        for (const auto* agent : *agents) {
            if (!agent) continue;
            if (const auto living = agent->GetAsAgentLiving(); living && living->player_number == id) return living;
        }
        return nullptr;
    }
    float angleToAgent(const GW::AgentLiving* player, const GW::AgentLiving* agent)
    {
        if (GW::GetSquareDistance(player->pos, agent->pos) < eps) return 0.f;
        constexpr auto radiansToDegree = 180.f / 3.141592741f;
        const auto angleBetweenNormalizedVectors = [](GW::Vec2f a, GW::Vec2f b) {
            return std::acos(a.x * b.x + a.y * b.y);
        };
        const auto forwards = GW::Normalize(GW::Vec2f{player->rotation_cos, player->rotation_sin});
        const auto toTarget = GW::Normalize(GW::Vec2f{agent->pos.x - player->pos.x, agent->pos.y - player->pos.y});
        return angleBetweenNormalizedVectors(forwards, toTarget) * radiansToDegree;
    }

    std::optional<std::pair<size_t, size_t>> getHeroWithSkill(GW::Constants::SkillID skillId, std::optional<GW::Constants::HeroID> heroId)
    {
        const auto heroSkillSlot = [&](GW::AgentID agentId) -> std::optional<size_t>
        {
            const auto skillBarArray = GW::SkillbarMgr::GetSkillbarArray();
            if (!skillBarArray) return {};
            const auto agentSkillBar = std::ranges::find_if(*skillBarArray, [&](const auto& skillbar){ return skillbar.agent_id == agentId; });
            if (agentSkillBar == skillBarArray->end()) return {};
            if (const auto skillBarSkill = agentSkillBar->GetSkillById(skillId); skillBarSkill && skillBarSkill->GetRecharge() == 0)
                return skillBarSkill - &agentSkillBar->skills[0];
            return {};
        };

        const auto partyInfo = GW::PartyMgr::GetPartyInfo();
        if (!partyInfo)
            return {};
        const auto& party_heros = partyInfo->heroes;
        if (!party_heros.valid())
            return {};

        const auto player = GW::Agents::GetControlledCharacter();
        if (!player)
            return {};

        for (auto heroIt = party_heros.begin(); heroIt != party_heros.end(); ++heroIt)
        {
            if (heroIt->owner_player_id != player->login_number || (heroId && heroIt->hero_id != heroId.value())) continue;
            if (const auto skillSlot = heroSkillSlot(heroIt->agent_id))
                return std::pair{heroIt - party_heros.begin(), *skillSlot};
        }
        return {};
    }

    int GetHealthRegenPips(const GW::AgentLiving* agent)
    {
        if (!agent || agent->GetIsDead()) return 0;
        const float health_regen_per_second = agent->max_hp * agent->hp_pips;
        return (int)std::ceil(health_regen_per_second / 2.f); // 1 pip = 2 health per second
    }
} // namespace

struct MovementAction::MoveState {
    enum class Dispatch { Pending, Accepted, Rejected };
    GW::GamePos destination{}, origin{};
    uint32_t agentId = 0;
    bool wasMoving = false;
    unsigned attempts = 0;
    std::chrono::steady_clock::time_point queuedAt{}, firstDispatchAt{}, nextCheckAt{};
    std::chrono::milliseconds ping{0}, retryInterval{250};
    std::atomic_bool active = true;
    std::atomic<Dispatch> dispatch = Dispatch::Pending;
};

MovementAction::~MovementAction()
{
    finalAction();
}

void MovementAction::initialAction()
{
    finalAction();
    Action::initialAction();
}

void MovementAction::finalAction()
{
    if (moveState) {
        moveState->active = false;
        moveState.reset();
    }
    Action::finalAction();
}

void MovementAction::beginMove(const GW::GamePos destination)
{
    const auto player = GW::Agents::GetControlledCharacter();
    if (!player || player->GetIsDead() || !std::isfinite(destination.x) || !std::isfinite(destination.y)) return;

    const auto state = moveState = std::make_shared<MoveState>();
    state->agentId = player->agent_id;
    state->destination = destination;
    queueMove(state);
}

void MovementAction::queueMove(const std::shared_ptr<MoveState>& state)
{
    state->queuedAt = std::chrono::steady_clock::now();
    state->dispatch = MoveState::Dispatch::Pending;
    // Queued retries must not outlive a cleared script or its movement action.
    GW::GameThread::Enqueue([state] {
        if (!state->active) return;
        const auto player = GW::Agents::GetControlledCharacter();
        if (!player || player->agent_id != state->agentId || player->GetIsDead()
            || GW::Map::GetInstanceType() == GW::Constants::InstanceType::Loading) {
            state->dispatch = MoveState::Dispatch::Rejected;
            return;
        }
        if (state->attempts && player->GetIsMoving()) {
            state->dispatch = MoveState::Dispatch::Accepted;
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        if (!state->attempts++) {
            state->firstDispatchAt = now;
            state->origin = player->pos;
            state->wasMoving = player->GetIsMoving();
            state->ping = state->retryInterval = ReadActionPing();
        }
        state->nextCheckAt = now + state->retryInterval;
        state->dispatch = GW::Agents::Move(state->destination) ? MoveState::Dispatch::Accepted : MoveState::Dispatch::Rejected;
    });
}

ActionStatus MovementAction::movementStatus(const float accuracy) const
{
    const auto state = moveState;
    if (!state || !state->active) return ActionStatus::Error;
    const auto dispatch = state->dispatch.load();
    if (dispatch == MoveState::Dispatch::Rejected) {
        logMessage("Move request was rejected.");
        return ActionStatus::Error;
    }
    const auto now = std::chrono::steady_clock::now();
    if (dispatch == MoveState::Dispatch::Pending) {
        const auto startedAt = state->attempts ? state->firstDispatchAt : state->queuedAt;
        const auto timeout = state->attempts ? std::max(std::chrono::milliseconds{1000}, 4 * state->ping) : std::chrono::milliseconds{30000};
        if (now - startedAt < timeout) return ActionStatus::Running;
        logMessage("Move timed out before a queued request was dispatched.");
        return ActionStatus::Error;
    }
    const auto player = GW::Agents::GetControlledCharacter();
    if (!player || player->agent_id != state->agentId || player->GetIsDead()) return ActionStatus::Error;
    const auto moving = player->GetIsMoving();
    if (GW::GetDistance(player->pos, state->destination) <= std::max(accuracy, 1.f)
        || (moving && (!state->wasMoving || GW::GetDistance(player->pos, state->origin) > 1.f))) {
        return ActionStatus::Complete;
    }
    if (now < state->nextCheckAt) return ActionStatus::Running;
    const auto ping = ReadActionPing();
    state->ping = std::max(state->ping, ping);
    state->nextCheckAt = now + ping;
    if (now - state->firstDispatchAt >= std::max(std::chrono::milliseconds{1000}, 4 * state->ping)) {
        logMessage(std::format("Move to ({:.1f}, {:.1f}) timed out waiting for movement to start (ping allowance: {} ms).",
            state->destination.x, state->destination.y, state->ping.count()));
        return ActionStatus::Error;
    }
    state->retryInterval = ping;
    if (!moving) queueMove(state);
    return ActionStatus::Running;
}

/// ------------- MoveToAction -------------
MoveToAction::MoveToAction()
{
    if (auto player = GW::Agents::GetControlledCharacter())
    {
        pos = player->pos;
    }
}
MoveToAction::MoveToAction(InputStream& stream)
{
    stream >> pos.x >> pos.y >> accuracy >> moveBehaviour;
}
void MoveToAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << pos.x << pos.y << accuracy << moveBehaviour;
}
void MoveToAction::initialAction()
{
    MovementAction::initialAction();

    hasBegunWalking = false;

    if (moveBehaviour == MoveToBehaviour::ImmediateFinish) {
        beginMove(pos);
        return;
    }
    GW::GameThread::Enqueue([pos = this->pos]() -> void {
        GW::Agents::Move(pos);
    });
}
ActionStatus MoveToAction::isComplete() const
{
    if (moveBehaviour == MoveToBehaviour::ImmediateFinish) return movementStatus(accuracy);

    const auto player = GW::Agents::GetControlledCharacter();
    if (!player) return ActionStatus::Error;

    const auto distance = GW::GetDistance(player->pos, pos);

    if (distance > GW::Constants::Range::Compass)
    {
        return ActionStatus::Error; // We probably teled
    }

    if (!player->GetIsMoving() && distance > accuracy + eps)
    {
        if (moveBehaviour == MoveToBehaviour::RepeatIfIdle)
        {
            constexpr auto radius = 5;
            float px = pos.x + float(rand() % radius - radius / 2) / radius;
            float py = pos.y + float(rand() % radius - radius / 2) / radius;

            const auto now = std::chrono::steady_clock::now();
            const auto elapsedTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lastMovePacketTime).count();
            if (elapsedTime > 50) {
                lastMovePacketTime = now;
                GW::GameThread::Enqueue([pos = GW::GamePos{px, py, pos.zplane}]{
                    GW::Agents::Move(pos);
                });
            }
        }
        else if (hasBegunWalking)
        {
            return ActionStatus::Complete;
        }
    }

    hasBegunWalking |= player->GetIsMoving();

    return distance < accuracy + eps ? ActionStatus::Complete : ActionStatus::Running;
}
void MoveToAction::drawSettings(){
    ImGui::PushID(drawId());

    ImGui::Text("Move to:");
    ImGui::PushItemWidth(90);
    ImGui::SameLine();
    ImGui::InputFloat("x", &pos.x, 0.0f, 0.0f);
    ImGui::SameLine();
    ImGui::InputFloat("y", &pos.y, 0.0f, 0.0f);
    ImGui::SameLine();
    ImGui::InputFloat("Accuracy", &accuracy, 0.0f, 0.0f);
    ImGui::SameLine();
    drawEnumButton(moveBehaviour, {.last = MoveToBehaviour::ImmediateFinish, .width = 310.f});
    ImGui::PopItemWidth();

    ImGui::PopID();
}
/// ------------- MoveToTargetPositionAction -------------
MoveToTargetPositionAction::MoveToTargetPositionAction(InputStream& stream)
{
    stream >> targetDistance >> moveBehaviour >> accuracy;
}
void MoveToTargetPositionAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << targetDistance << moveBehaviour << accuracy;
}
void MoveToTargetPositionAction::initialAction()
{
    MovementAction::initialAction();

    hasBegunWalking = false;
    const auto player = GW::Agents::GetControlledCharacter();
    const auto target = GW::Agents::GetTargetAsAgentLiving();
    hasTarget = target;
    if (!player || !hasTarget) return;

    pos = target->pos;
    if (targetDistance > 0.f) {
        const auto direction = GW::Normalize(pos - player->pos);
        pos = pos - direction * targetDistance;
    }
    if (moveBehaviour == MoveToBehaviour::ImmediateFinish) {
        beginMove(pos);
        return;
    }
    GW::GameThread::Enqueue([pos = this->pos]() -> void {
        GW::Agents::Move(pos);
    });
}
ActionStatus MoveToTargetPositionAction::isComplete() const
{
    if (!hasTarget) return ActionStatus::Error;
    if (moveBehaviour == MoveToBehaviour::ImmediateFinish) return movementStatus(accuracy);

    const auto player = GW::Agents::GetControlledCharacter();
    if (!player) return ActionStatus::Error;

    const auto distance = GW::GetDistance(player->pos, pos);

    if (distance > GW::Constants::Range::Compass) {
        return ActionStatus::Error; // We probably teled
    }

    if (!player->GetIsMoving() && distance > accuracy + eps) {
        if (moveBehaviour == MoveToBehaviour::RepeatIfIdle) {
            constexpr auto radius = 5;
            float px = pos.x + float(rand() % radius - radius / 2) / radius;
            float py = pos.y + float(rand() % radius - radius / 2) / radius;

            const auto now = std::chrono::steady_clock::now();
            const auto elapsedTime = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - lastMovePacketTime).count();
            if (elapsedTime > 50) {
                lastMovePacketTime = now;
                GW::GameThread::Enqueue([pos = GW::GamePos{px, py, pos.zplane}] {
                    GW::Agents::Move(pos);
                });
            }
        }
        else if (hasBegunWalking) {
            return ActionStatus::Complete;
        }
    }

    hasBegunWalking |= player->GetIsMoving();

    return distance < accuracy + eps ? ActionStatus::Complete : ActionStatus::Running;
}
void MoveToTargetPositionAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Move to distance from current target");
    ImGui::SameLine();
    ImGui::PushItemWidth(90.f);
    ImGui::InputFloat("Distance", &targetDistance, 0.0f, 0.0f);
    if (moveBehaviour != MoveToBehaviour::ImmediateFinish) {
        ImGui::SameLine();
        ImGui::InputFloat("Accuracy", &accuracy, 0.0f, 0.0f);
    }
    ImGui::SameLine();
    drawEnumButton(moveBehaviour, {.last = MoveToBehaviour::ImmediateFinish, .width = 310.f});
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- MoveInchwiseAction -------------
MoveInchwiseAction::MoveInchwiseAction(InputStream& stream)
{
    stream >> forward >> right >> refFrame;
}
void MoveInchwiseAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << forward << right << refFrame;
}
void MoveInchwiseAction::initialAction()
{
    Action::initialAction();

     const auto removeZ = [](const GW::Vec3f& v) { return GW::Vec2f{v.x, v.y}; };

    const auto position = [&]() -> GW::Vec2f {
        const auto player = GW::Agents::GetControlledCharacter();
        if (!player) return {};

        if (refFrame == ReferenceFrame::Player) {
            constexpr auto pi = 3.141592741f;

            const auto forwardsVec = GW::Normalize(GW::Vec2f{player->rotation_cos, player->rotation_sin});
            const auto rightVec = GW::Vec2f{std::cos(player->rotation_angle + pi / 2), std::sin(player->rotation_angle + pi / 2)};

            return player->pos + forward * forwardsVec + right * rightVec;
        }
        else {
            const auto camera = GW::CameraMgr::GetCamera();
            if (!camera) return player->pos;

            const auto forwardsVec = GW::Normalize(removeZ(camera->look_at_target - camera->position));
            const auto rightVec = GW::Vec2f{forwardsVec.y, -forwardsVec.x}; // Cross product with up vector (0,0,-1)

            return player->pos + forward * forwardsVec + right * rightVec;
        }
    }();
    GW::GameThread::Enqueue([position]{ GW::Agents::Move(position); });
}
ActionStatus MoveInchwiseAction::isComplete() const
{
    const auto player = GW::Agents::GetControlledCharacter();
    if (!player) return ActionStatus::Error;

    return player->GetIsMoving() ? ActionStatus::Running : ActionStatus::Complete;
}
void MoveInchwiseAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Move inchwise:");
    ImGui::SameLine();
    ImGui::PushItemWidth(90.f);
    ImGui::InputFloat("Forwards", &forward, 0.0f, 0.0f);
    ImGui::SameLine();
    ImGui::InputFloat("Right", &right, 0.0f, 0.0f);
    ImGui::SameLine();
    ImGui::Text("based on");
    ImGui::SameLine();
    drawEnumButton(refFrame, {.last = ReferenceFrame::Camera, .width = 180.f});
    ImGui::PopItemWidth();

    ImGui::PopID();
}

struct SkillCastAction::CastState {
    enum class Dispatch { Pending, Dispatching, Accepted, Rejected };
    GW::HookEntry hook;
    GW::Constants::SkillID skillId = GW::Constants::SkillID::No_Skill;
    uint32_t agentId = 0;
    size_t slot = 0;
    std::chrono::steady_clock::time_point queuedAt = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point dispatchedAt{}, nextCheckAt{};
    std::chrono::duration<float> castAllowance{};
    std::chrono::milliseconds ping{250};
    std::atomic_bool active = true;
    std::atomic<Dispatch> dispatch = Dispatch::Pending;
    std::atomic<ActionStatus> result = ActionStatus::Running;
};

SkillCastAction::~SkillCastAction()
{
    finalAction();
}

void SkillCastAction::initialAction()
{
    finalAction();
    Action::initialAction();
}

void SkillCastAction::finalAction()
{
    if (castState) {
        castState->active = false;
        GW::UI::RemoveUIMessageCallback(&castState->hook);
        castState.reset();
    }
    Action::finalAction();
}

void SkillCastAction::beginCast(const size_t slot)
{
    const auto player = GW::Agents::GetControlledCharacter();
    const auto bar = GW::SkillbarMgr::GetPlayerSkillbar();
    if (!player || !bar || !bar->IsValid() || slot >= std::size(bar->skills) || bar->agent_id != player->agent_id) return;
    const auto& skill = bar->skills[slot];
    const auto data = GW::SkillbarMgr::GetSkillConstantData(skill.skill_id);
    if (skill.skill_id == GW::Constants::SkillID::No_Skill || skill.GetRecharge() || !data) return;
    if (!std::isfinite(data->activation) || !std::isfinite(data->aftercast)) return;

    const auto state = castState = std::make_shared<CastState>();
    state->skillId = skill.skill_id;
    state->agentId = player->agent_id;
    state->slot = slot;
    state->castAllowance = std::chrono::duration<float>{std::clamp(2.f * (data->activation + data->aftercast), 0.f, 30.f)};

    // Short casts can evade player->skill polling; require the completion events also used by Skill Monitor.
    for (const auto message : {GW::UI::UIMessage::kAgentSkillActivated, GW::UI::UIMessage::kAgentSkillActivatedInstantly, GW::UI::UIMessage::kAgentSkillCancelled, GW::UI::UIMessage::kAgentSkillInterrupted}) {
        GW::UI::RegisterUIMessageCallback(&state->hook, message,
            [state](GW::HookStatus* status, const GW::UI::UIMessage message, void* wparam, void*) {
                const auto dispatch = state->dispatch.load();
                const auto packet = static_cast<GW::UI::UIPacket::kAgentSkillPacket*>(wparam);
                if (!state->active || (status && status->blocked)
                    || (dispatch != CastState::Dispatch::Dispatching && dispatch != CastState::Dispatch::Accepted)
                    || !packet || packet->agent_id != state->agentId || packet->skill_id != state->skillId) return;
                auto expected = ActionStatus::Running;
                state->result.compare_exchange_strong(expected,
                    (message == GW::UI::UIMessage::kAgentSkillCancelled || message == GW::UI::UIMessage::kAgentSkillInterrupted) ? ActionStatus::Error : ActionStatus::Complete);
            }, 0x8000);
    }

    const auto target = GW::Agents::GetTargetAsAgentLiving();
    // Script replacement can cancel a queued request; keep its state alive without capturing the action itself.
    GW::GameThread::Enqueue([state, targetId = target ? target->agent_id : 0] {
        if (!state->active) return;
        const auto player = GW::Agents::GetControlledCharacter();
        const auto bar = GW::SkillbarMgr::GetPlayerSkillbar();
        if (!player || player->agent_id != state->agentId || !bar || !bar->IsValid() || bar->agent_id != state->agentId
            || bar->skills[state->slot].skill_id != state->skillId || bar->skills[state->slot].GetRecharge()) {
            state->dispatch = CastState::Dispatch::Rejected;
            return;
        }
        state->ping = ReadActionPing();
        state->dispatchedAt = std::chrono::steady_clock::now();
        state->nextCheckAt = state->dispatchedAt + state->ping;
        state->dispatch = CastState::Dispatch::Dispatching;
        state->dispatch = GW::SkillbarMgr::UseSkill(static_cast<uint32_t>(state->slot), targetId)
            ? CastState::Dispatch::Accepted : CastState::Dispatch::Rejected;
    });
}

ActionStatus SkillCastAction::isComplete() const
{
    const auto state = castState;
    if (!state || !state->active) return ActionStatus::Error;
    const auto dispatch = state->dispatch.load();
    if (dispatch == CastState::Dispatch::Rejected || state->result == ActionStatus::Error) {
        logMessage(std::format("Use skill {} was rejected or interrupted.", static_cast<uint32_t>(state->skillId)));
        return ActionStatus::Error;
    }
    if (dispatch == CastState::Dispatch::Accepted && state->result == ActionStatus::Complete) return ActionStatus::Complete;
    const auto now = std::chrono::steady_clock::now();
    if (dispatch != CastState::Dispatch::Accepted) {
        if (now - state->queuedAt < std::chrono::seconds{30}) return ActionStatus::Running;
        logMessage(std::format("Use skill {} timed out before the request was dispatched.", static_cast<uint32_t>(state->skillId)));
        return ActionStatus::Error;
    }
    if (now < state->nextCheckAt) return ActionStatus::Running;
    const auto player = GW::Agents::GetControlledCharacter();
    if (!player || player->agent_id != state->agentId) return ActionStatus::Error;

    const auto ping = ReadActionPing();
    state->ping = std::max(state->ping, ping);
    state->nextCheckAt = now + ping;
    const auto timeout = state->castAllowance + std::max(std::chrono::milliseconds{1000}, 4 * state->ping);
    if (now - state->dispatchedAt >= timeout) {
        logMessage(std::format("Use skill {} timed out waiting for cast completion (ping allowance: {} ms).",
            static_cast<uint32_t>(state->skillId), state->ping.count()));
        return ActionStatus::Error;
    }
    return ActionStatus::Running;
}

/// ------------- CastAction -------------
CastAction::CastAction(InputStream& stream)
{
    stream >> id;
}
void CastAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void CastAction::initialAction()
{
    SkillCastAction::initialAction();
    const auto bar = GW::SkillbarMgr::GetPlayerSkillbar();
    if (!bar || !bar->IsValid() || id == GW::Constants::SkillID::No_Skill) return;
    const auto skills = std::span<GW::SkillbarSkill>{bar->skills};
    const auto skill = std::ranges::find_if(skills, [&](const auto& s) { return s.skill_id == id && s.GetRecharge() == 0; });
    if (skill != skills.end()) beginCast(static_cast<size_t>(skill - skills.begin()));
}
void CastAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Use skill");
    ImGui::SameLine();
    drawSkillIDSelector(id);

    ImGui::PopID();
}

/// ------------- CastBySlotAction -------------
CastBySlotAction::CastBySlotAction(InputStream& stream)
{
    stream >> slot;
}
void CastBySlotAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << slot;
}
void CastBySlotAction::initialAction()
{
    SkillCastAction::initialAction();
    if (slot < 1 || slot > 8) return;
    beginCast(static_cast<size_t>(slot - 1));
}
void CastBySlotAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Use skill");
    ImGui::PushItemWidth(40.f);
    ImGui::SameLine();
    ImGui::InputInt("Slot", reinterpret_cast<int*>(&slot), 0);
    if (slot < 1) slot = 1;
    if (slot > 8) slot = 8;
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- ChangeTargetAction -------------
ChangeTargetAction::ChangeTargetAction()
{
    // Adds an empty entry to save a click when creating a new condition
    characteristics.push_back(nullptr);
}
ChangeTargetAction::ChangeTargetAction(InputStream& stream)
{
    stream >> sorting >> preferNonHexed >> requireSameModelIdAsTarget >> rotateThroughTargets;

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
void ChangeTargetAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << sorting << preferNonHexed << requireSameModelIdAsTarget << rotateThroughTargets;

    for (const auto& c : characteristics) {
        if (c) c->serialize(stream);
        else stream << missingContentToken;

        stream.writeSeparator(3);
    }
}
void ChangeTargetAction::initialAction()
{
    Action::initialAction();
    targetSearchStarted.reset();
    if (!selectTarget(std::chrono::steady_clock::duration::zero())) targetSearchStarted = std::chrono::steady_clock::now();
}

ActionStatus ChangeTargetAction::isComplete() const
{
    if (!targetSearchStarted) return ActionStatus::Complete;
    if (!selectTarget(std::chrono::steady_clock::now() - *targetSearchStarted)) return ActionStatus::Running;
    targetSearchStarted.reset();
    return ActionStatus::Complete;
}

bool ChangeTargetAction::selectTarget(const std::chrono::steady_clock::duration elapsed) const
{
    using namespace std::chrono_literals;
    CharacteristicContext context;
    const auto* player = context.player();
    const auto* currentTarget = context.target();
    const auto* agents = GW::Agents::GetAgentArray();
    if (!player || !agents) return elapsed >= 200ms;

    if (rotateThroughTargets) {
        const auto instance = InstanceInfo::getInstance().getInstanceId();
        if (rotationInstance != instance) {
            recentlyTargetedEnemies.clear();
            rotationInstance = instance;
        }
        if (currentTarget) recentlyTargetedEnemies.insert(currentTarget->agent_id);
    }

    const GW::AgentLiving* currentBestTarget = nullptr;
    const auto isNewBest = [&](const GW::AgentLiving* agent)
    {
        if (!currentBestTarget) return true;
        // Rotate must advance even when the current target is the only unhexed match.
        if (rotateThroughTargets) {
            if (currentBestTarget == currentTarget) return true;
            if (agent == currentTarget) return false;
            const auto seen = recentlyTargetedEnemies.contains(agent->agent_id);
            if (seen != recentlyTargetedEnemies.contains(currentBestTarget->agent_id)) return !seen;
        }
        if (preferNonHexed) {
            const auto hexed = agent->GetIsHexed() || agent->GetIsDegenHexed();
            if (hexed != (currentBestTarget->GetIsHexed() || currentBestTarget->GetIsDegenHexed())) return !hexed;
        }

        switch (sorting) {
            case Sorting::ClosestToPlayer:
                return GW::GetSquareDistance(player->pos, agent->pos) < GW::GetSquareDistance(player->pos, currentBestTarget->pos);
            case Sorting::FurthestFromPlayer:
                return GW::GetSquareDistance(player->pos, agent->pos) > GW::GetSquareDistance(player->pos, currentBestTarget->pos);
            case Sorting::ClosestToTarget:
                return currentTarget
                    ? GW::GetSquareDistance(currentTarget->pos, agent->pos) < GW::GetSquareDistance(currentTarget->pos, currentBestTarget->pos)
                    : GW::GetSquareDistance(player->pos, agent->pos) < GW::GetSquareDistance(player->pos, currentBestTarget->pos); // Fallback: Closest to player
            case Sorting::FurthestFromTarget:
                return currentTarget
                    ? GW::GetSquareDistance(currentTarget->pos, agent->pos) > GW::GetSquareDistance(currentTarget->pos, currentBestTarget->pos)
                    : GW::GetSquareDistance(player->pos, agent->pos) < GW::GetSquareDistance(player->pos, currentBestTarget->pos); // Fallback: Closest to player
            case Sorting::LowestHp:
                return agent->hp < currentBestTarget->hp;
            case Sorting::HighestHp:
                return agent->hp > currentBestTarget->hp;
            case Sorting::ModelID:
                return agent->player_number < currentBestTarget->player_number;
            default:
                return false;
        }
    };

    bool pending = false;
    const auto testAgent = [&](const GW::Agent* agent)
    {
        if (!agent || !agent->GetIsLivingType()) return;

        const auto living = agent->GetAsAgentLiving();
        if (currentTarget && requireSameModelIdAsTarget && living->player_number != currentTarget->player_number) return;
        const auto match = evaluateAllCharacteristics(characteristics, *living, context);
        if (match == false || !isNewBest(living) || !GW::Agents::CanTargetAgent(living)) return;
        if (!match.has_value()) pending = true;
        else currentBestTarget = living;
    };

    for (const auto* agent : *agents)
    {
        testAgent(agent);
        if (currentBestTarget && sorting == Sorting::AgentId && !rotateThroughTargets &&
            (!preferNonHexed || (!currentBestTarget->GetIsHexed() && !currentBestTarget->GetIsDegenHexed()))) break;
    }

    // An unresolved candidate can still outrank the first match.
    if (pending && elapsed < 1s) return false;
    if (!currentBestTarget) {
        // A spawn or movement trigger can precede the agent's allegiance or position update.
        return elapsed >= 200ms || std::ranges::none_of(characteristics, [](const auto& c) {
            return c && (c->type() == CharacteristicType::Allegiance || c->type() == CharacteristicType::DistanceToPlayer);
        });
    }

    if (rotateThroughTargets)
    {
        if (recentlyTargetedEnemies.contains(currentBestTarget->agent_id))
        {
            recentlyTargetedEnemies.clear();
        }
        recentlyTargetedEnemies.insert(currentBestTarget->agent_id);
    }

    GW::GameThread::Enqueue([id = currentBestTarget->agent_id] { GW::Agents::ChangeTarget(id); });
    return true;
}
void ChangeTargetAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Select target with characteristics");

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
    if (ImGui::Button("+")) characteristics.push_back(nullptr);

    ImGui::Text("Sorting:");
    ImGui::SameLine();
    drawEnumButton(sorting, {.last = Sorting::ModelID, .id = 20, .width = 150.f});

    ImGui::SameLine();
    ImGui::Checkbox("Rotate", &rotateThroughTargets);

    ImGui::SameLine();
    ImGui::Checkbox("Require same model as target", &requireSameModelIdAsTarget);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Only matches the selected target's model ID. Clear this to rotate across different enemy types.");

    ImGui::SameLine();
    ImGui::Checkbox("Prefer non-hexed", &preferNonHexed);

    ImGui::PopID();
}

/// ------------- UseItemAction -------------
UseItemAction::UseItemAction(InputStream& stream)
{
    stream >> id;
}
void UseItemAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void UseItemAction::initialAction()
{
    Action::initialAction();

    const auto item = FindMatchingItem(id);
    if (!item) return;

    GW::GameThread::Enqueue([item]() -> void {
        GW::Items::UseItem(item);
    });
}
void UseItemAction::drawSettings()
{
    const auto item = FindMatchingItem(id);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";

    ImGui::PushID(drawId());

    ImGui::Text("Use item:");
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("model ID", &id, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- EquipItemAction -------------
EquipItemAction::EquipItemAction(InputStream& stream)
{
    stream >> id >> modstruct >> hasModstruct;
}
void EquipItemAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id << modstruct << hasModstruct;
}
void EquipItemAction::initialAction()
{
    Action::initialAction();

    const auto item = FindMatchingItem(id, hasModstruct ? std::optional{modstruct} : std::nullopt);
    if (!item) return;

    GW::GameThread::Enqueue([item] { SafeEquip(item); });
}
void EquipItemAction::drawSettings()
{
    const auto item = FindMatchingItem(id, hasModstruct ? std::optional{modstruct} : std::nullopt);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";
    ImGui::PushID(drawId());

    ImGui::Text("Equip item:");
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("model ID", &id, 0);
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (hasModstruct)
    {
        ImGui::PushItemWidth(100.f);
        ImGui::Text("0x");
        ImGui::SameLine();
        ImGui::InputInt("Modstruct", &modstruct, 0, 0, ImGuiInputTextFlags_CharsHexadecimal);
        ImGui::SameLine();
        if (ImGui::Button("X"))
        {
            hasModstruct = false;
            modstruct = 0;
        }
        ImGui::PopItemWidth();
    }
    else
    {
        if (ImGui::Button("Add modstruct"))
        {
            hasModstruct = true;
        }
    }

    ImGui::PopID();
}

/// ------------- EquipItemBySlotAction -------------
EquipItemBySlotAction::EquipItemBySlotAction(InputStream& stream)
{
    stream >> bag >> slot;
}
void EquipItemBySlotAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << bag << slot;
}
void EquipItemBySlotAction::initialAction()
{
    Action::initialAction();

    const auto item = FindMatchingItem(bag, (uint8_t)slot);
    if (!item) return;

    GW::GameThread::Enqueue([item] {
        SafeEquip(item);
    });
}
void EquipItemBySlotAction::drawSettings()
{
    const auto item = FindMatchingItem(bag, (uint8_t)slot);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";
    ImGui::PushID(drawId());

    ImGui::Text("Equip item by slot:");
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::SameLine();
    drawEnumButton(bag, {.last = Bag::EquipmentPack, .width = 120.f});
    ImGui::SameLine();
    ImGui::PushItemWidth(80.f);
    ImGui::InputInt("Slot", &slot, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- UnequipItemAction -------------
UnequipItemAction::UnequipItemAction(InputStream& stream)
{
    stream >> slot;
}
void UnequipItemAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << slot;
}
void UnequipItemAction::initialAction()
{
    Action::initialAction();

    const auto equippedItemsBag = GW::Items::GetBag(GW::Constants::Bag::Equipped_Items);
    if (!equippedItemsBag || equippedItemsBag->items.size() < (uint32_t)slot + 1) return;
    const auto equippedItem = equippedItemsBag->items[(uint32_t)slot];

    const auto emptySlot = findEmptyItemSlot();
    if (!emptySlot) return;

    GW::GameThread::Enqueue([equippedItem, bag = emptySlot->first, itemSlot = emptySlot->second]{ GW::Items::MoveItem(equippedItem, bag, itemSlot); });
}
void UnequipItemAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Unequip item in slot");
    ImGui::SameLine();
    drawEnumButton(slot, {.last = EquippedItemSlot::Hands, .width = 90.f});

    ImGui::PopID();
}

/// ------------- SendDialogAction -------------
SendDialogAction::SendDialogAction(InputStream& stream)
{
    stream >> id;
}
void SendDialogAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void SendDialogAction::initialAction()
{
    Action::initialAction();

    GW::GameThread::Enqueue([id = this->id]() -> void {
        GW::Agents::SendDialog(id);
    });
}
void SendDialogAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Send Dialog:");
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("ID", &id, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- GoToTargetAction -------------
std::map<uint32_t, std::vector<bool*>> gotoTargetDialogPoppedUp;

GoToTargetAction::GoToTargetAction(InputStream& stream) : GoToTargetAction()
{
    stream >> finishCondition;
}
void GoToTargetAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << finishCondition;
}
void GoToTargetAction::initialAction()
{
    Action::initialAction();
    requestActive = std::make_shared<std::atomic_bool>(true);

    started_at = std::chrono::steady_clock::now();
    dialogHasPoppedUp = false;
    const auto target = GW::Agents::GetTargetAsAgentLiving();
    target_id = target ? target->agent_id : 0;
    if (!target || target->allegiance == GW::Constants::Allegiance::Enemy) return;

    auto result = gotoTargetDialogPoppedUp.insert({target_id, std::vector{&dialogHasPoppedUp}});
    if (!result.second) {
        result.first->second.push_back(&dialogHasPoppedUp);
    }

    GW::GameThread::Enqueue([active = finishCondition == GoToTargetFinishCondition::None ? nullptr : requestActive, id = target_id] {
        if (active && !*active) return;
        if (const auto agent = GW::Agents::GetAgentByID(id)) GW::Agents::InteractAgent(agent);
    });
}
void GoToTargetAction::finalAction()
{
    if (requestActive) *requestActive = false;
    requestActive.reset();
    for (auto it = gotoTargetDialogPoppedUp.begin(); it != gotoTargetDialogPoppedUp.end();) {
        std::erase(it->second, &dialogHasPoppedUp);
        it = it->second.empty() ? gotoTargetDialogPoppedUp.erase(it) : std::next(it);
    }
    target_id = 0;
    Action::finalAction();
}
ActionStatus GoToTargetAction::isComplete() const
{
    if (finishCondition == GoToTargetFinishCondition::None) return ActionStatus::Complete;
    const auto agent = GW::Agents::GetAgentByID(target_id);
    const auto target = agent ? agent->GetAsAgentLiving() : nullptr;
    if (!target || target->GetIsDead() || target->allegiance == GW::Constants::Allegiance::Enemy) return ActionStatus::Error;
    if (std::chrono::steady_clock::now() - started_at >= std::chrono::seconds(60)) {
        logMessage("Talk with NPC timed out waiting for movement or a dialog.");
        return ActionStatus::Error;
    }
    switch (finishCondition)
    {
        case GoToTargetFinishCondition::StoppedMovingNextToTarget:
        {
            if (!target || target->allegiance == GW::Constants::Allegiance::Enemy) return ActionStatus::Error;

            const auto player = GW::Agents::GetControlledCharacter();
            if (!player) return ActionStatus::Error;

            const auto distance = GW::GetDistance(player->pos, target->pos);
            const auto isMoving = player->GetIsMoving();

            constexpr auto dialogDistance = 101.f;
            return ((!isMoving && distance < dialogDistance) || distance > GW::Constants::Range::Compass) ? ActionStatus::Complete : ActionStatus::Running;
        }
        case GoToTargetFinishCondition::DialogOpen:
            return dialogHasPoppedUp ? ActionStatus::Complete : ActionStatus::Running;
        default:
            return ActionStatus::Complete;
    }
}
void GoToTargetAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Talk with NPC. Finish action");
    ImGui::SameLine();
    drawEnumButton(finishCondition, {.last = GoToTargetFinishCondition::DialogOpen, .width = 250.f});

    ImGui::PopID();
}

/// ------------- WaitAction -------------
WaitAction::WaitAction(InputStream& stream)
{
    stream >> waitTime;
}
void WaitAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << waitTime;
}
void WaitAction::initialAction()
{
    Action::initialAction();

    startTime = std::chrono::steady_clock::now();
}
ActionStatus WaitAction::isComplete() const
{
    const auto now = std::chrono::steady_clock::now();
    const auto elapsedTime = std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime).count();
    return (elapsedTime > waitTime) ? ActionStatus::Complete : ActionStatus::Running;
}
void WaitAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Wait for:");
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("ms", &waitTime, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- SendChatAction -------------
SendChatAction::SendChatAction(InputStream& stream)
{
    stream >> channel;
    message = readStringWithSpaces(stream);
}
void SendChatAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << channel;
    writeStringWithSpaces(stream, message);
}
namespace {
    std::string evaluateVariables(std::string_view string)
    {
        const auto variables = ScriptVariableManager::getInstance().list();

        auto result = std::string{string};

        for (const auto& [name, value] : variables) {
            while (true)
            {
                const auto index = result.find("$" + name);
                if (index == std::string::npos) break;
                result.replace(index, name.size() + 1, std::to_string(value.value));
            }
        }

        return result;
    }
}
void SendChatAction::initialAction()
{
    Action::initialAction();

    if (channel == Channel::Log)
    {
        logMessage(message);
        return;
    }

    const auto channelId = [&]() -> char {
        switch (channel) {
            case Channel::All:
                return '!';
            case Channel::Guild:
                return '@';
            case Channel::Team:
                return '#';
            case Channel::Trade:
                return '$';
            case Channel::Alliance:
                return '%';
            case Channel::Whisper:
                return '"';
            case Channel::Emote:
                return '/';
            default:
                return '#';
        }
    }();

    GW::GameThread::Enqueue([channelId, message = evaluateVariables(this->message)] { GW::Chat::SendChat(channelId, message.c_str()); });
}

void SendChatAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Send Chat Message:");
    ImGui::SameLine();
    drawEnumButton(channel, {.last = Channel::Log});
    ImGui::PushItemWidth(300.f);
    ImGui::SameLine();
    ImGui::InputText("", &message);
    ImGui::PopItemWidth();
    ImGui::ShowHelp("$VARIABLENAME will get replaced with the current value of a variable.");

    ImGui::PopID();
}

ActionBehaviourFlags SendChatAction::behaviour() const
{
    if (channel == Channel::All || channel == Channel::Trade)
    {
        return ActionBehaviourFlag::ImmediateFinish;
    }
    return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost;
}

/// ------------- CancelAction -------------
void CancelAction::initialAction()
{
    Action::initialAction();
    GW::GameThread::Enqueue([]{ GW::UI::Keypress(GW::UI::ControlAction_CancelAction); });
}

void CancelAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Cancel Action");

    ImGui::PopID();
}

/// ------------- DropBuffAction -------------
DropBuffAction::DropBuffAction(InputStream& stream)
{
    stream >> id;
}
void DropBuffAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void DropBuffAction::initialAction()
{
    Action::initialAction();

    const auto buff = GW::Effects::GetPlayerBuffBySkillId(id);
    if (!buff) return;

    GW::GameThread::Enqueue([buffId = buff->buff_id]() -> void {
        GW::Effects::DropBuff(buffId);
    });
}
void DropBuffAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Drop buff");
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    drawSkillIDSelector(id);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- ConditionedAction -------------
ConditionedAction::ConditionedAction(InputStream& stream)
{
    std::string read;
    const auto readCond = [&](auto& condition)
    {
        stream >> read;
        if (read == missingContentToken)
            condition = nullptr;
        else if (read == "C")
            condition = readCondition(stream);
        else
            throw std::runtime_error("Invalid string");

        stream.proceedPastSeparator(2);
    };
    const auto readActionSequence = [&](auto& sequence) {
        size_t size;
        stream >> size;
        for (size_t i = 0; i < size; ++i) {
            if (stream.isAtSeparator() || !(stream >> read)) continue;

            if (read == missingContentToken)
                sequence.push_back(nullptr);
            else if (read == "A")
                sequence.push_back(readAction(stream));
            else
                throw std::runtime_error("Invalid string");

            stream.proceedPastSeparator(2);
        }
    };

    try
    {
        readCond(cond);
        readActionSequence(actionsIf);
        readActionSequence(actionsElse);

        size_t actionsElseIfSize;
        stream >> actionsElseIfSize;

        for (size_t i = 0; i < actionsElseIfSize; ++i) {
            actionsElseIf.push_back({});
            readCond(actionsElseIf.back().first);
            readActionSequence(actionsElseIf.back().second);
        }
    }
    catch(...)
    {
    }
}
void ConditionedAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    const auto writeCondition = [&](const auto& condition)
    {
        if (condition)
            condition->serialize(stream);
        else
            stream << missingContentToken;
        stream.writeSeparator(2);
    };
    const auto writeActionSequence = [&](const auto& sequence)
    {
        stream << sequence.size();
        for (const auto& action : sequence)
        {
            if (action)
                action->serialize(stream);
            else
                stream << missingContentToken;
            stream.writeSeparator(2);
        }
    };

    writeCondition(cond);
    writeActionSequence(actionsIf);
    writeActionSequence(actionsElse);

    stream << actionsElseIf.size();
    for (const auto& [condEI, actionsEI] : actionsElseIf)
    {
        writeCondition(condEI);
        writeActionSequence(actionsEI);
    }
}
void ConditionedAction::initialAction()
{
    Action::initialAction();

    currentlyExecutedActions = {};

    bool foundActions = false;
    if (cond && cond->check())
    {
        foundActions = true;
        currentlyExecutedActions = actionsIf;
    }
    else
    {
        for (const auto& [condEI, actionsEI] : actionsElseIf)
        {
            if (condEI && condEI->check())
            {
                foundActions = true;
                currentlyExecutedActions = actionsEI;
                break;
            }
        }
    }
    if (!foundActions)
    {
        currentlyExecutedActions = actionsElse;
    }

    while (!currentlyExecutedActions.empty())
    {
        auto& front = currentlyExecutedActions.front();
        if (!front)
            currentlyExecutedActions.erase(currentlyExecutedActions.begin(), currentlyExecutedActions.begin() + 1);
        else if (front->behaviour().test(ActionBehaviourFlag::ImmediateFinish))
        {
            front->initialAction();
            front->finalAction();
            currentlyExecutedActions.erase(currentlyExecutedActions.begin(), currentlyExecutedActions.begin() + 1);
        }
        else
        {
            front->initialAction();
            break;
        }
    }
}
ActionStatus ConditionedAction::isComplete() const
{
    if (currentlyExecutedActions.empty()) return ActionStatus::Complete;
    const auto first = currentlyExecutedActions.front();

    const auto finishFirstAction = [&]
    {
        if (currentlyExecutedActions.front()) {
            currentlyExecutedActions.front()->finalAction();
        }
        currentlyExecutedActions.erase(currentlyExecutedActions.begin());

        if (!currentlyExecutedActions.empty())
        {
            if (const auto second = currentlyExecutedActions.front()) second->initialAction();
        }
        return currentlyExecutedActions.empty() ? ActionStatus::Complete : ActionStatus::Running;
    };

    if (first)
    {
        const auto status = first->checkCompletion();
        switch (status)
        {
            case ActionStatus::Running:
                return ActionStatus::Running;
            case ActionStatus::Complete:
                return finishFirstAction();
            case ActionStatus::Stopped:
                return ActionStatus::Stopped;
            default:
                first->finalAction();
                currentlyExecutedActions.clear();
                return ActionStatus::Error;
        }
    }
    else
    {
        return finishFirstAction();
    }
}
void ConditionedAction::finalAction()
{
    if (!currentlyExecutedActions.empty() && currentlyExecutedActions.front()) {
        currentlyExecutedActions.front()->finalAction();
    }
    currentlyExecutedActions.clear();
    Action::finalAction();
}
void ConditionedAction::drawSettings()
{
    const auto drawActionsSelector = [](auto& actions)
    {
        ImGui::Indent(indent);

        std::optional<int> rowToDelete;
        std::optional<std::pair<int, int>> rowsToSwap;

        for (int i = 0; i < int(actions.size()); ++i)
        {
            ImGui::PushID(i);

            ImGui::Bullet();
            if (ImGui::Button("X", ImVec2(20, 0)))
            {
                if (actions[i])
                    actions[i] = nullptr;
                else
                    rowToDelete = i;
            }
            ImGui::SameLine();
            if (ImGui::Button("^", ImVec2(20, 0)) && i > 0)
                rowsToSwap = {i - 1, i};
            ImGui::SameLine();
            if (ImGui::Button("v", ImVec2(20, 0)) && i + 1 < int(actions.size())) rowsToSwap = {i, i + 1};

            ImGui::SameLine();
            if (actions[i])
                actions[i]->drawSettings();
            else
                actions[i] = drawActionSelector(100.f);

            ImGui::PopID();
        }
        if (rowToDelete) actions.erase(actions.begin() + *rowToDelete);
        if (rowsToSwap) std::swap(*(actions.begin() + rowsToSwap->first), *(actions.begin() + rowsToSwap->second));

        ImGui::Bullet();
        if (ImGui::Button("Add row"))
        {
            actions.push_back(nullptr);
        }

        ImGui::Unindent(indent);
    };

    ImGui::PushID(drawId());

    ImGui::PushID(0);
    if (cond)
    {
        if (ImGui::Button("Remove"))
            cond = nullptr;
        else
        {
            ImGui::SameLine();
            cond->drawSettings();
        }
    }
    else
        cond = drawConditionSelector(120.f);
    drawActionsSelector(actionsIf);
    ImGui::PopID();

    ImGui::Indent(indent);

    int elseIfIndex = 0;
    std::optional<int> elseIfToDelete;
    std::optional<std::pair<int, int>> elseIfToSwap;

    for (auto& [condEI, actionsEI] : actionsElseIf) {
        ImGui::PushID(1 + elseIfIndex);
        if (ImGui::Button("X", ImVec2(20, 0))) elseIfToDelete = elseIfIndex;
        ImGui::SameLine();
        if (ImGui::Button("^", ImVec2(20, 0)) && elseIfIndex > 0) elseIfToSwap = {elseIfIndex - 1, elseIfIndex};
        ImGui::SameLine();
        if (ImGui::Button("v", ImVec2(20, 0)) && elseIfIndex + 1 < int(actionsElseIf.size())) elseIfToSwap = {elseIfIndex, elseIfIndex + 1};
        ImGui::SameLine();
        if (condEI)
        {
            if (ImGui::Button("Remove"))
                condEI = nullptr;
            else
            {
                ImGui::SameLine();
                ImGui::Text("Else");
                ImGui::SameLine();
                condEI->drawSettings();
            }
        }
        else
        {
            ImGui::Text("Else If");
            ImGui::SameLine();
            condEI = drawConditionSelector(120.f);
        }

        drawActionsSelector(actionsEI);
        ImGui::PopID();

        ++elseIfIndex;
    }
    if (elseIfToDelete) actionsElseIf.erase(actionsElseIf.begin() + elseIfToDelete.value());
    if (elseIfToSwap) std::swap(*(actionsElseIf.begin() + elseIfToSwap->first), *(actionsElseIf.begin() + elseIfToSwap->second));

    if (!actionsElse.empty())
    {
        ImGui::PushID(1 + actionsElseIf.size());
        if (ImGui::Button("X")) actionsElse.clear();
        ImGui::SameLine();
        ImGui::Text("Else");

        drawActionsSelector(actionsElse);
        ImGui::PopID();
    }

    if (ImGui::Button("Add else if"))
        actionsElseIf.push_back({nullptr, {}});

    if (actionsElse.empty())
    {
        ImGui::SameLine();
        if (ImGui::Button("Add else"))
            actionsElse.push_back(nullptr);
    }

    ImGui::Unindent(indent);

    ImGui::PopID();
}
ActionBehaviourFlags ConditionedAction::behaviour() const
{
    ActionBehaviourFlags flags = ActionBehaviourFlag::All;
    for (const auto& action : actionsIf)
    {
        if (action) flags &= action->behaviour();
    }
    for (const auto& action : actionsElse)
    {
        if (action) flags &= action->behaviour();
    }
    for (const auto& branch : actionsElseIf) {
        for (const auto& action : branch.second) {
            if (action) flags &= action->behaviour();
        }
    }
    return flags;
}

/// ------------- RepopMinipetAction -------------
std::map<uint32_t, std::vector<bool*>> repopMinipets;
RepopMinipetAction::RepopMinipetAction(InputStream& stream)
{
    stream >> itemModelId >> agentModelId;
}
void RepopMinipetAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << itemModelId << agentModelId;
}
void RepopMinipetAction::initialAction()
{
    Action::initialAction();
    requestActive = std::make_shared<std::atomic_bool>(true);

    agentHasSpawned = false;
    hasUsedItem = false;
    started_at = std::chrono::steady_clock::now();

    auto result = repopMinipets.insert({agentModelId, std::vector{&agentHasSpawned}});
    if (!result.second) {
        result.first->second.push_back(&agentHasSpawned);
    }
}
void RepopMinipetAction::finalAction()
{
    if (requestActive) *requestActive = false;
    requestActive.reset();
    for (auto it = repopMinipets.begin(); it != repopMinipets.end();) {
        std::erase(it->second, &agentHasSpawned);
        it = it->second.empty() ? repopMinipets.erase(it) : std::next(it);
    }
    agentHasSpawned = false;
    hasUsedItem = false;
    Action::finalAction();
}

ActionStatus RepopMinipetAction::isComplete() const
{
    if (hasUsedItem && agentHasSpawned) return ActionStatus::Complete;
    if (std::chrono::steady_clock::now() - started_at >= std::chrono::seconds(30)) {
        logMessage("Repop minipet timed out waiting for the item cooldown or spawn event.");
        return ActionStatus::Error;
    }
    if (!hasUsedItem) {
        const auto& instanceInfo = InstanceInfo::getInstance();
        if (!instanceInfo.canPopAgent()) return ActionStatus::Running;

        const auto item = FindMatchingItem(itemModelId);
        if (!item) return ActionStatus::Error;
        const auto needsToUnpop = instanceInfo.hasMinipetPopped();
        GW::GameThread::Enqueue([active = requestActive, needsToUnpop, id = item->item_id]() -> void {
            if (!*active) return;
            if (const auto item = GW::Items::GetItemById(id)) {
                if (needsToUnpop) GW::Items::UseItem(item);
                GW::Items::UseItem(item);
            }
        });
        hasUsedItem = true;
    }

    return (hasUsedItem && agentHasSpawned) ? ActionStatus::Complete : ActionStatus::Running;
}

void RepopMinipetAction::drawSettings()
{
    const auto item = FindMatchingItem(itemModelId);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";

    ImGui::PushID(drawId());

    ImGui::Text("(Unpop and) repop minipet as soon as its available:");
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::SameLine();
    ImGui::InputInt("Item model ID", &itemModelId, 0);
    ImGui::SameLine();
    drawModelIDSelector(agentModelId, "Agent model ID");
    ImGui::PopItemWidth();

    ImGui::PopID();
}

typedef void(__cdecl* Ping_pt)(GW::CallTargetType callType, GW::AgentID id);
Ping_pt Ping_Func = 0;

/// ------------- PingHardModeAction -------------
void PingHardModeAction::initialAction()
{
    Action::initialAction();

    if (!GW::Effects::GetPlayerEffectBySkillId(GW::Constants::SkillID::Hard_mode)) return;

    const auto player = GW::Agents::GetControlledCharacter();
    if (!player) return;

    if (!Ping_Func) {
        const auto address = GW::Scanner::Find("\xc7\x45\xf0\x23", "xxxx", -0x22);
        if (GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)) Ping_Func = (Ping_pt)address;
    }
    if (!Ping_Func) {
        return;
    }

    GW::GameThread::Enqueue([pingId = player->agent_id]() {
        Ping_Func((GW::CallTargetType) 0x4, pingId); // 0x4 = HardMode
    });
}
void PingHardModeAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Ping hard mode");

    ImGui::PopID();
}

/// ------------- PingTargetAction -------------
void PingTargetAction::initialAction()
{
    Action::initialAction();

    const auto currentTarget = GW::Agents::GetTargetAsAgentLiving();
    if (!currentTarget) return;

    if (!Ping_Func) {
        const auto address = GW::Scanner::Find("\xc7\x45\xf0\x23", "xxxx", -0x22);
        if (GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)) Ping_Func = (Ping_pt)address;
    }
    if (!Ping_Func) {
        return;
    }

    if (const auto currentInstanceId = InstanceInfo::getInstance().getInstanceId(); currentInstanceId != instanceId) {
        instanceId = currentInstanceId;
        pingedTargets.clear();
    }

    if (onlyOncePerInstance && pingedTargets.contains(currentTarget->agent_id)) return;
    pingedTargets.insert(currentTarget->agent_id);

    GW::GameThread::Enqueue([id = currentTarget->agent_id]()
    {
        Ping_Func(GW::CallTargetType::AttackingOrTargetting, id);
    });
}
void PingTargetAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Ping current target");
    ImGui::SameLine();
    ImGui::Checkbox("Ping same agent only once per instance", &onlyOncePerInstance);

    ImGui::PopID();
}

/// ------------- AutoAttackTargetAction -------------
void AutoAttackTargetAction::initialAction()
{
    Action::initialAction();

    const auto currentTarget = GW::Agents::GetTargetAsAgentLiving();
    if (!currentTarget || currentTarget->allegiance != GW::Constants::Allegiance::Enemy) return;

    GW::GameThread::Enqueue([currentTarget]{ GW::Agents::InteractAgent(currentTarget); });
}
void AutoAttackTargetAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Auto-attack current target");

    ImGui::PopID();
}

/// ------------- ChangeWeaponSetAction -------------
ChangeWeaponSetAction::ChangeWeaponSetAction(InputStream& stream)
{
    stream >> id;
}
void ChangeWeaponSetAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void ChangeWeaponSetAction::initialAction()
{
    Action::initialAction();

    GW::UI::Keypress((GW::UI::ControlAction)((uint32_t)GW::UI::ControlAction_ActivateWeaponSet1 + id - 1));
}

void ChangeWeaponSetAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Switch to weapon set:");
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("Slot", &id, 0);
    if (id < 1) id = 1;
    if (id > 4) id = 4;
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- StoreTargetAction -------------
StoreTargetAction::StoreTargetAction(InputStream& stream)
{
    stream >> id;
}
void StoreTargetAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void StoreTargetAction::initialAction()
{
    Action::initialAction();
    InstanceInfo::getInstance().storeTarget(GW::Agents::GetTargetAsAgentLiving(), id);
}

void StoreTargetAction::drawSettings()
{
    ImGui::PushID(drawId());
    ImGui::PushItemWidth(100.f);

    ImGui::Text("Store current target as");
    ImGui::SameLine();
    ImGui::InputInt("ID", &id, 0);

    ImGui::PopItemWidth();
    ImGui::PopID();
}

/// ------------- RestoreTargetAction -------------
RestoreTargetAction::RestoreTargetAction(InputStream& stream)
{
    stream >> id;
}
void RestoreTargetAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void RestoreTargetAction::initialAction()
{
    Action::initialAction();
    const auto agent = InstanceInfo::getInstance().retrieveTarget(id);
    if (!agent) return;

    GW::GameThread::Enqueue([id = agent->agent_id]{ GW::Agents::ChangeTarget(id); });
}

void RestoreTargetAction::drawSettings()
{
    ImGui::PushID(drawId());
    ImGui::PushItemWidth(100.f);

    ImGui::Text("Restore target");
    ImGui::SameLine();
    ImGui::InputInt("ID", &id, 0);

    ImGui::PopItemWidth();
    ImGui::PopID();
}

/// ------------- StopScriptAction -------------
void StopScriptAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Stop script");

    ImGui::PopID();
}

/// ------------- EnterCriticalSectionAction -------------
void EnterCriticalSectionAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Disallow other scripts to start in parallel");

    ImGui::PopID();
}

/// ------------- LeaveCriticalSectionAction -------------
void LeaveCriticalSectionAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Allow other scripts to start in parallel");

    ImGui::PopID();
}

/// ------------- LogOutAction -------------
void LogOutAction::initialAction()
{
    Action::initialAction();

    auto packet = GW::UI::UIPacket::kLogout{.unknown = 0, .character_select = 0};
    SendUIMessage(GW::UI::UIMessage::kLogout, &packet);
}

void LogOutAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Log out");

    ImGui::PopID();
}

/// ------------- UseHeroSkillAction -------------
UseHeroSkillAction::UseHeroSkillAction(InputStream& stream)
{
    stream >> hero >> skill;
}
void UseHeroSkillAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << hero << skill;
}
void UseHeroSkillAction::initialAction()
{
    Action::initialAction();

    const auto heroAndSkillSlot = getHeroWithSkill(skill, hero != GW::Constants::HeroID::NoHero ? std::optional{hero} : std::nullopt);
    if (!heroAndSkillSlot) return;
    const auto& [heroSlot, skillSlot] = heroAndSkillSlot.value();

    const auto controlKey = [&] {
        switch (heroSlot)
        {
            case 0:
                return GW::UI::ControlAction_Hero1Skill1 + skillSlot;
            case 1:
                return GW::UI::ControlAction_Hero2Skill1 + skillSlot;
            case 2:
                return GW::UI::ControlAction_Hero3Skill1 + skillSlot;
            case 3:
                return GW::UI::ControlAction_Hero4Skill1 + skillSlot;
            case 4:
                return GW::UI::ControlAction_Hero5Skill1 + skillSlot;
            case 5:
                return GW::UI::ControlAction_Hero6Skill1 + skillSlot;
            default:
                return GW::UI::ControlAction_Hero7Skill1 + skillSlot;
        }
    }();

    GW::GameThread::Enqueue([controlKey = static_cast<GW::UI::ControlAction>(controlKey)] { GW::UI::Keypress(controlKey); });
}

void UseHeroSkillAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Use skill");
    ImGui::SameLine();
    drawSkillIDSelector(skill);
    ImGui::SameLine();
    ImGui::Text("on hero");
    ImGui::SameLine();
    drawEnumButton(hero, {.last = GW::Constants::HeroID::Devona, .width = 130.f});

    ImGui::PopID();
}

/// ------------- ClearTargetAction -------------
void ClearTargetAction::initialAction()
{
    Action::initialAction();
    GW::GameThread::Enqueue([] {
        GW::UI::Keypress(GW::UI::ControlAction_ClearTarget);
    });
}

void ClearTargetAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Clear Target");

    ImGui::PopID();
}

/// ------------- WaitUntilAction -------------
WaitUntilAction::WaitUntilAction(InputStream& stream)
{
    std::string read;
    stream >> read;
    if (read == missingContentToken)
        condition = nullptr;
    else if (read == "C")
        condition = readCondition(stream);
}
void WaitUntilAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    if (condition)
        condition->serialize(stream);
    else
        stream << missingContentToken;
}

void WaitUntilAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Wait until is fulfilled: ");
    ImGui::SameLine();
    if (condition)
        condition->drawSettings();
    else
        condition = drawConditionSelector(120.f);

    ImGui::PopID();
}
ActionStatus WaitUntilAction::isComplete() const
{
    if (!condition || condition->check())
        return ActionStatus::Complete;
    return ActionStatus::Running;
}

/// ------------- GWKeyAction -------------
GWKeyAction::GWKeyAction(InputStream& stream)
{
    stream >> action;
}
void GWKeyAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << action;
}
void GWKeyAction::initialAction()
{
    Action::initialAction();
    GW::GameThread::Enqueue([action = this->action]{ GW::UI::Keypress(action); });
}

void GWKeyAction::drawSettings()
{
    ImGui::PushID(drawId());
    ImGui::Text("Guild Wars Key");
    ImGui::SameLine();
    drawEnumButton(action, {.first = GW::UI::ControlAction_Interact, .last = GW::UI::ControlAction_OpenHeroCommander7, .width = 400.f});
    ImGui::PopID();
}

/// ------------- SetVariableAction -------------
SetVariableAction::SetVariableAction(InputStream& stream)
{
    name = readStringWithSpaces(stream);
    stream >> value >> preserveThroughInstanceLoad;
}
void SetVariableAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    writeStringWithSpaces(stream, name);
    stream << value << preserveThroughInstanceLoad;
}
void SetVariableAction::initialAction()
{
    Action::initialAction();
    ScriptVariableManager::getInstance().set(name, {value, preserveThroughInstanceLoad});
}

void SetVariableAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::PushItemWidth(200.f);
    ImGui::Text("Set variable");
    ImGui::SameLine();
    ImGui::InputText("Name", &name);

    ImGui::PopItemWidth();

    ImGui::SameLine();
    ImGui::PushItemWidth(100.f);
    ImGui::InputInt("Value", &value, 0);
    ImGui::PopItemWidth();

    ImGui::SameLine();
    ImGui::Checkbox("Preserve through instance load", &preserveThroughInstanceLoad);

    ImGui::PopID();
}

/// ------------- IncrementVariableAction -------------
IncrementVariableAction::IncrementVariableAction(InputStream& stream)
{
    name = readStringWithSpaces(stream);
}
void IncrementVariableAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    writeStringWithSpaces(stream, name);
}
void IncrementVariableAction::initialAction()
{
    Action::initialAction();

    auto& scriptManager = ScriptVariableManager::getInstance();
    if (auto value = scriptManager.get(name))
    {
        value->value += 1;
        scriptManager.set(name, *value);
    }
}

void IncrementVariableAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::PushItemWidth(200.f);
    ImGui::Text("Increment variable");
    ImGui::SameLine();
    ImGui::InputText("Name", &name);

    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- DecrementVariableAction -------------
DecrementVariableAction::DecrementVariableAction(InputStream& stream)
{
    name = readStringWithSpaces(stream);
}
void DecrementVariableAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    writeStringWithSpaces(stream, name);
}
void DecrementVariableAction::initialAction()
{
    Action::initialAction();

    auto& scriptManager = ScriptVariableManager::getInstance();
    if (auto value = scriptManager.get(name)) {
        value->value -= 1;
        scriptManager.set(name, *value);
    }
}

void DecrementVariableAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::PushItemWidth(200.f);
    ImGui::Text("Decrement variable");
    ImGui::SameLine();
    ImGui::InputText("Name", &name);

    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- AbandonQuestAction -------------
AbandonQuestAction::AbandonQuestAction(InputStream& stream)
{
    name = readStringWithSpaces(stream);
}
void AbandonQuestAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    writeStringWithSpaces(stream, name);
}
void AbandonQuestAction::initialAction()
{
    Action::initialAction();

    const auto questLog = GW::QuestMgr::GetQuestLog();
    if (!questLog || name.empty()) return;

    if (const auto quest = QuestInfo::getInstance().getQuest(name))
    {
        GW::QuestMgr::AbandonQuest(GW::QuestMgr::GetQuest(quest->id));
    }
}

void AbandonQuestAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::PushItemWidth(200.f);
    ImGui::Text("Abandon quest");
    ImGui::SameLine();
    ImGui::InputText("Name", &name);

    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- MoveItemToSlotAction -------------
MoveItemToSlotAction::MoveItemToSlotAction(InputStream& stream)
{
    stream >> id >> modstruct >> hasModstruct >> bagId >> slot;
}
void MoveItemToSlotAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id << modstruct << hasModstruct << bagId << slot;
}
void MoveItemToSlotAction::initialAction()
{
    Action::initialAction();

    const auto item = FindMatchingItem(id, hasModstruct ? std::optional{modstruct} : std::nullopt);
    const auto bag = GW::Items::GetBag(toGwcaBag(bagId));

    if (!item || !bag || slot < 0)
    {
        return;
    }
    if (item->bag->bag_id() == toGwcaBag(bagId) && item->slot == slot)
    {
        return;
    }
    if (bag->bag_id() == GW::Constants::Bag::Equipment_Pack && !isEquippable(item->type))
    {
        return;
    }

    GW::GameThread::Enqueue([item, bag, slot = this->slot] { GW::Items::MoveItem(item, bag, slot); });

}

void MoveItemToSlotAction::drawSettings()
{
    const auto item = FindMatchingItem(id, hasModstruct ? std::optional{modstruct} : std::nullopt);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";
    ImGui::PushID(drawId());

    ImGui::Text("Move item to slot:");
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("model ID", &id, 0);
    ImGui::PopItemWidth();
    ImGui::SameLine();
    if (hasModstruct) {
        ImGui::PushItemWidth(100.f);
        ImGui::Text("0x");
        ImGui::SameLine();
        ImGui::InputInt("Modstruct", &modstruct, 0, 0, ImGuiInputTextFlags_CharsHexadecimal);
        ImGui::SameLine();
        if (ImGui::Button("X")) {
            hasModstruct = false;
            modstruct = 0;
        }
        ImGui::PopItemWidth();
    }
    else {
        if (ImGui::Button("Add modstruct")) {
            hasModstruct = true;
        }
    }
    ImGui::SameLine();
    drawEnumButton(bagId, {.last = Bag::EquipmentPack, .width = 120.f});
    ImGui::SameLine();
    ImGui::PushItemWidth(50.f);
    ImGui::InputInt("Slot", &slot, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- KeyboardMoveAction -------------
KeyboardMoveAction::KeyboardMoveAction()
{
    if (const auto player = GW::Agents::GetControlledCharacter())
    {
        targetPosition = player->pos;
    }
}
KeyboardMoveAction::KeyboardMoveAction(InputStream& stream)
{
    stream >> targetPosition.x >> targetPosition.y >> movementDirection;
}
void KeyboardMoveAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << targetPosition.x << targetPosition.y << movementDirection;
}

typedef void(__cdecl* SideWalk_pt)(float* position, float* direction, float distance, int flag1, int flag2, uint32_t unknown);
SideWalk_pt SideWalk_Func = 0;
void KeyboardMoveAction::initialAction()
{
    Action::initialAction();
    requestActive = std::make_shared<std::atomic_bool>(true);
    startedWalking = false;
    started_at = std::chrono::steady_clock::now();

    const auto player = GW::Agents::GetControlledCharacter();
    if (!player || GW::GetDistance(player->pos, targetPosition) < 5.f) return;

    if (!SideWalk_Func)
    {
        const auto address = GW::Scanner::Find("\xd9\x46\x04\xd9\x5d\xfc\xd9\x45\x0c\xd9\x45", "xxxxxxxxxx", -0x27);
        if (GW::Scanner::IsValidPtr(address, GW::ScannerSection::Section_TEXT)) SideWalk_Func = (SideWalk_pt)address;
    }
    if (!SideWalk_Func)
    {
        return;
    }
    GW::GameThread::Enqueue([active = requestActive, playerPos = player->pos, direction = targetPosition - player->pos, movementDirection = movementDirection]() mutable {
        if (!*active) return;
        auto normalizedDirection = GW::Normalize(direction);
        const int forwardsFlag = movementDirection == MovementDirection::Backwards ? -1 : 0;
        const int sideWaysFlag = movementDirection == MovementDirection::Right ? 1 : (movementDirection == MovementDirection::Left ? -1 : 0);
        SideWalk_Func(reinterpret_cast<float*>(&playerPos), reinterpret_cast<float*>(&normalizedDirection), std::min(GW::GetNorm(direction), 1000.f), forwardsFlag, sideWaysFlag, 1);
    });
}

void KeyboardMoveAction::finalAction()
{
    if (requestActive) *requestActive = false;
    requestActive.reset();
    Action::finalAction();
}
ActionStatus KeyboardMoveAction::isComplete() const
{
    const auto player = GW::Agents::GetControlledCharacter();
    if (!player) return ActionStatus::Complete;
    if (!startedWalking && !player->GetIsMoving() && GW::GetDistance(player->pos, targetPosition) < 5.f) return ActionStatus::Complete;
    if (!SideWalk_Func) return ActionStatus::Error;
    if (!startedWalking && !player->GetIsMoving()
        && std::chrono::steady_clock::now() - started_at >= std::chrono::seconds(5)) {
        logMessage("Keyboard movement timed out before the character started moving.");
        return ActionStatus::Error;
    }

    const auto isMoving = player->GetIsMoving();
    startedWalking |= isMoving;

    if (GW::GetDistance(player->pos, targetPosition) < 5.f || (!isMoving && startedWalking))
    {
        GW::GameThread::Enqueue([playerPos = player->pos, direction = targetPosition - player->pos, movementDirection = movementDirection]() mutable {
            auto normalizedDirection = GW::Normalize(direction);
            const int forwardsFlag = movementDirection == MovementDirection::Backwards ? -1 : 0;
            const int sideWaysFlag = movementDirection == MovementDirection::Right ? 1 : (movementDirection == MovementDirection::Left ? -1 : 0);
            SideWalk_Func(reinterpret_cast<float*>(&playerPos), reinterpret_cast<float*>(&normalizedDirection), std::min(GW::GetNorm(direction), 1000.f), forwardsFlag, sideWaysFlag, 1);
        });
        return ActionStatus::Complete;
    }
    return ActionStatus::Running;
}

void KeyboardMoveAction::drawSettings()
{
    ImGui::PushID(drawId());
    ImGui::PushItemWidth(90);

    ImGui::Text("Keyboard move");

    ImGui::SameLine();
    drawEnumButton(movementDirection, {.last = MovementDirection::Backwards, .width = 150.f});

    ImGui::SameLine();
    ImGui::Text("to");
    ImGui::SameLine();
    ImGui::InputFloat("x", &targetPosition.x, 0.0f, 0.0f);
    ImGui::SameLine();
    ImGui::InputFloat("y", &targetPosition.y, 0.0f, 0.0f);

    ImGui::SameLine();
    ImGui::ShowHelp("Beta: No pathfinding, only walks in a straight line. Walks a maximum of 1000 inches.");

    ImGui::PopItemWidth();
    ImGui::PopID();
}

/// ------------- RandomAction -------------
RandomAction::RandomAction(InputStream& stream)
{
    std::string read;
    const auto readActionSequence = [&](auto& sequence) {
        size_t size;
        stream >> size;
        for (size_t i = 0; i < size; ++i) {
            if (stream.isAtSeparator() || !(stream >> read)) continue;

            if (read == missingContentToken)
                sequence.push_back(nullptr);
            else if (read == "A")
                sequence.push_back(readAction(stream));
            else
                throw std::runtime_error("Invalid string");

            stream.proceedPastSeparator(2);
        }
    };

    try {
        readActionSequence(actions);
    } catch (...) {}
}

void RandomAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    const auto writeActionSequence = [&](const auto& sequence) {
        stream << sequence.size();
        for (const auto& action : sequence) {
            if (action)
                action->serialize(stream);
            else
                stream << missingContentToken;
            stream.writeSeparator(2);
        }
    };

    writeActionSequence(actions);
}

void RandomAction::initialAction()
{
    Action::initialAction();
    if (actions.empty())
    {
        currentAction = nullptr;
        return;
    }

    currentAction = actions[rand() % actions.size()];
    if (currentAction)
    {
        currentAction->initialAction();
    }
}

void RandomAction::finalAction()
{
    if (currentAction) {
        currentAction->finalAction();
        currentAction = nullptr;
    }
    Action::finalAction();
}

ActionStatus RandomAction::isComplete() const
{
    if (!currentAction) return ActionStatus::Complete;

    switch (const auto status = currentAction->checkCompletion())
    {
        case ActionStatus::Running:
            return ActionStatus::Running;
        default:
            currentAction->finalAction();
            currentAction = nullptr;
            return status;
    }
}
void RandomAction::drawSettings()
{
    const auto drawActionsSelector = [](auto& actions) {
        ImGui::Indent(indent);

        std::optional<int> rowToDelete;
        std::optional<std::pair<int, int>> rowsToSwap;

        for (int i = 0; i < int(actions.size()); ++i) {
            ImGui::PushID(i);

            ImGui::Bullet();
            if (ImGui::Button("X", ImVec2(20, 0))) {
                if (actions[i])
                    actions[i] = nullptr;
                else
                    rowToDelete = i;
            }
            ImGui::SameLine();
            if (ImGui::Button("^", ImVec2(20, 0)) && i > 0) rowsToSwap = {i - 1, i};
            ImGui::SameLine();
            if (ImGui::Button("v", ImVec2(20, 0)) && i + 1 < int(actions.size())) rowsToSwap = {i, i + 1};

            ImGui::SameLine();
            if (actions[i])
                actions[i]->drawSettings();
            else
                actions[i] = drawActionSelector(100.f);

            ImGui::PopID();
        }
        if (rowToDelete) actions.erase(actions.begin() + *rowToDelete);
        if (rowsToSwap) std::swap(*(actions.begin() + rowsToSwap->first), *(actions.begin() + rowsToSwap->second));

        ImGui::Bullet();
        if (ImGui::Button("Add row")) {
            actions.push_back(nullptr);
        }

        ImGui::Unindent(indent);
    };

    ImGui::Text("Do one of the foillowing at random:");
    ImGui::PushID(drawId());
    drawActionsSelector(actions);
    ImGui::PopID();
}

ActionBehaviourFlags RandomAction::behaviour() const
{
    ActionBehaviourFlags flags = ActionBehaviourFlag::All;
    for (const auto& action : actions)
    {
        if (action)
            flags &= action->behaviour();
    }
    return flags;
}

/// ------------- AddHeroAction -------------
AddHeroAction::AddHeroAction(InputStream& stream)
{
    stream >> heroId;
}

void AddHeroAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << heroId;
}

void AddHeroAction::initialAction()
{
    Action::initialAction();

    if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return;

    if (heroId != GW::Constants::HeroID::NoHero)
    {
        GW::GameThread::Enqueue([heroId = this->heroId] { GW::PartyMgr::AddHero(heroId); });
    }
}

void AddHeroAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Add");
    ImGui::SameLine();
    drawEnumButton(heroId, {.last = GW::Constants::HeroID::Devona, .width = 130.f});
    ImGui::SameLine();
    ImGui::Text("to the party");

    ImGui::PopID();
}

/// ------------- KickHeroAction -------------
KickHeroAction::KickHeroAction(InputStream& stream)
{
    stream >> heroId;
}

void KickHeroAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << heroId;
}

void KickHeroAction::initialAction()
{
    Action::initialAction();

    if (GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return;

    if (heroId != GW::Constants::HeroID::NoHero)
    {
        GW::GameThread::Enqueue([heroId = this->heroId]{ GW::PartyMgr::KickHero(heroId); });
    }
    else
    {
        GW::GameThread::Enqueue([heroId = this->heroId]{ GW::PartyMgr::KickAllHeroes(); });
    }
}

void KickHeroAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Kick");
    ImGui::SameLine();
    drawEnumButton(heroId, {.last = GW::Constants::HeroID::Devona, .width = 130.f, .renamedEntries = {{GW::Constants::HeroID::NoHero, "All heroes"}}});
    ImGui::SameLine();
    ImGui::Text("from the party");

    ImGui::PopID();
}

/// ------------- LoadSkillbarAction -------------
LoadSkillbarAction::LoadSkillbarAction(InputStream& stream)
{
    stream >> heroId >> build;
}

void LoadSkillbarAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << heroId << build;
}

void LoadSkillbarAction::initialAction()
{
    const auto getHeroAgentId = [](GW::Constants::HeroID heroId) -> std::optional<size_t>
    {
        const auto partyInfo = GW::PartyMgr::GetPartyInfo();
        if (!partyInfo || !partyInfo->heroes.valid()) return std::nullopt;
        const auto player = GW::Agents::GetControlledCharacter();
        if (!player) return std::nullopt;

        const auto it = std::ranges::find_if(partyInfo->heroes, [&](const GW::HeroPartyMember& hero){return hero.owner_player_id == player->login_number && hero.hero_id == heroId;});
        return it != partyInfo->heroes.end() ? (it->agent_id) : std::optional<size_t>{};
    };

    Action::initialAction();

    if (build.empty() || GW::Map::GetInstanceType() != GW::Constants::InstanceType::Outpost) return;

    if (heroId == GW::Constants::HeroID::NoHero)
    {
        GW::GameThread::Enqueue([build = this->build] {
            GW::SkillbarMgr::LoadSkillTemplate(GW::Agents::GetControlledCharacterId(), build.c_str());
        });
    }
    else if (const auto heroAgentId = getHeroAgentId(heroId)) {
        auto id = heroAgentId.value();
        GW::GameThread::Enqueue([id, build = this->build] {
            GW::SkillbarMgr::LoadSkillTemplate(id, build.c_str());
        });
    }
}

void LoadSkillbarAction::drawSettings()
{
    ImGui::PushID(drawId());

    ImGui::Text("Load skillbar");
    ImGui::SameLine();
    ImGui::PushItemWidth(300.f);
    if (ImGui::InputText("", &build))
    {
        std::erase_if(build, [](char c){return std::isspace(c);});
    }
    ImGui::PopItemWidth();
    ImGui::SameLine();
    ImGui::Text("on");
    ImGui::SameLine();
    drawEnumButton(heroId, {.last = GW::Constants::HeroID::Devona, .width = 130.f, .renamedEntries = {{GW::Constants::HeroID::NoHero, "Player"}}});

    ImGui::PopID();
}

/// ------------- DropItemAction -------------
DropItemAction::DropItemAction(InputStream& stream)
{
    stream >> id;
}
void DropItemAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void DropItemAction::initialAction()
{
    Action::initialAction();

    const auto item = FindMatchingItem(id);
    if (!item) return;

    // The GWCA function only drops one item instead of the full stack; TODO figure out why
    GW::GameThread::Enqueue([item]() -> void { GW::Items::DropItem(item, item->quantity); });
}
void DropItemAction::drawSettings()
{
    const auto item = FindMatchingItem(id);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";

    ImGui::PushID(drawId());

    ImGui::Text("Drop item:");
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("model ID", &id, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}

/// ------------- DestroyItemAction -------------
DestroyItemAction::DestroyItemAction(InputStream& stream)
{
    stream >> id;
}
void DestroyItemAction::serialize(OutputStream& stream) const
{
    Action::serialize(stream);

    stream << id;
}
void DestroyItemAction::initialAction()
{
    Action::initialAction();

    const auto item = FindMatchingItem(id);
    if (!item) return;

    GW::GameThread::Enqueue([item]() -> void { GW::Items::DestroyItem(item->item_id); });
}
void DestroyItemAction::drawSettings()
{
    const auto item = FindMatchingItem(id);
    const auto itemName = item ? InstanceInfo::getInstance().getDecodedItemName(item->item_id) : "";

    ImGui::PushID(drawId());

    ImGui::Text("Destroy item:");
    ImGui::SameLine();
    ImGui::Text("%s", itemName.c_str());
    ImGui::PushItemWidth(90.f);
    ImGui::SameLine();
    ImGui::InputInt("model ID", &id, 0);
    ImGui::PopItemWidth();

    ImGui::PopID();
}
