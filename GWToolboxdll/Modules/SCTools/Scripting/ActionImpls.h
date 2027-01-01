#pragma once

#include <io.h>
#include <Enums.h>
#include <Action.h>
#include <Condition.h>
#include <Characteristic.h>
#include <commonIncludes.h>

#include <GWCA/GameContainers/GamePos.h>
#include <GWCA/GameEntities/Agent.h>

#include <GWCA/Constants/Constants.h>
#include <GWCA/Constants/Skills.h>
#include <GWCA/Constants/Constants.h>

#include <GWCA/Utilities/Hook.h>
#include <GWCA/Managers/UIMgr.h>

#include <atomic>
#include <chrono>
#include <map>
#include <unordered_set>

extern std::map<uint32_t, std::vector<bool*>> gotoTargetDialogPoppedUp;
extern std::map<uint32_t, std::vector<bool*>> repopMinipets;

class MovementAction : public Action {
public:
    ~MovementAction() override;
    void initialAction() override;
    void finalAction() override;

protected:
    void beginMove(GW::GamePos destination);
    ActionStatus movementStatus(float accuracy) const;

private:
    struct MoveState;
    std::shared_ptr<MoveState> moveState;
    static void queueMove(const std::shared_ptr<MoveState>& state);
};

class MoveToAction : public MovementAction {
public:
    MoveToAction();
    MoveToAction(InputStream&);
    ActionType type() const final { return ActionType::MoveTo; }
    void initialAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

protected:
    bool canRetry() const override { return moveBehaviour == MoveToBehaviour::ImmediateFinish; }

private:
    GW::GamePos pos{};
    float accuracy = GW::Constants::Range::Adjacent;
    MoveToBehaviour moveBehaviour = MoveToBehaviour::RepeatIfIdle;
    mutable std::chrono::steady_clock::time_point lastMovePacketTime = std::chrono::steady_clock::now();
    mutable bool hasBegunWalking = false;
};

class MoveToTargetPositionAction : public MovementAction {
public:
    MoveToTargetPositionAction() = default;
    MoveToTargetPositionAction(InputStream&);
    ActionType type() const final { return ActionType::MoveToTargetPosition; }
    void initialAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

protected:
    bool canRetry() const override { return moveBehaviour == MoveToBehaviour::ImmediateFinish; }

private:
    float accuracy = 0.f;
    float targetDistance = 0.f;
    MoveToBehaviour moveBehaviour = MoveToBehaviour::RepeatIfIdle;

    GW::GamePos pos{}; // Set in initial action
    mutable std::chrono::steady_clock::time_point lastMovePacketTime = std::chrono::steady_clock::now();
    mutable bool hasBegunWalking = false;
    mutable bool hasTarget = false;
};

class MoveInchwiseAction : public Action {
public:
    MoveInchwiseAction() = default;
    MoveInchwiseAction(InputStream&);
    ActionType type() const final { return ActionType::MoveInchwise; }
    void initialAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    float forward = 1.;
    float right = 0.;
    ReferenceFrame refFrame = ReferenceFrame::Camera;
};

class SkillCastAction : public Action {
public:
    ~SkillCastAction() override;
    void initialAction() override;
    void finalAction() override;
    ActionStatus isComplete() const override;

protected:
    bool canRetry() const override { return true; }
    void beginCast(size_t slot);

private:
    struct CastState;
    std::shared_ptr<CastState> castState;
};

class CastAction : public SkillCastAction {
public:
    CastAction() = default;
    CastAction(InputStream&);
    ActionType type() const final { return ActionType::Cast; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;

private:
    GW::Constants::SkillID id = GW::Constants::SkillID::No_Skill;
};

class CastBySlotAction : public SkillCastAction {
public:
    CastBySlotAction() = default;
    CastBySlotAction(InputStream&);
    ActionType type() const final { return ActionType::CastBySlot; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;

private:
    int slot = 1;
};

class ChangeTargetAction : public Action 
{
public:
    ChangeTargetAction();
    ChangeTargetAction(InputStream&);
    ActionType type() const final { return ActionType::ChangeTarget; }
    void initialAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    Sorting sorting = Sorting::AgentId;
    bool preferNonHexed = false;
    bool requireSameModelIdAsTarget = false;
    bool rotateThroughTargets = false;
    bool selectTarget(std::chrono::steady_clock::duration elapsed) const;
    mutable std::optional<std::chrono::steady_clock::time_point> targetSearchStarted;
    mutable int rotationInstance = -1;
    mutable std::unordered_set<GW::AgentID> recentlyTargetedEnemies;
    
    std::vector<CharacteristicPtr> characteristics{};
};

class UseItemAction : public Action {
public:
    UseItemAction() = default;
    UseItemAction(InputStream&);
    ActionType type() const final { return ActionType::UseItem; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
};

class EquipItemAction : public Action {
public:
    EquipItemAction() = default;
    EquipItemAction(InputStream&);
    ActionType type() const final { return ActionType::EquipItem; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
    int modstruct = 0;
    bool hasModstruct = false;
};

class EquipItemBySlotAction : public Action {
public:
    EquipItemBySlotAction() = default;
    EquipItemBySlotAction(InputStream&);
    ActionType type() const final { return ActionType::EquipItemBySlot; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    Bag bag = Bag::EquipmentPack;
    int slot = 1;
};

class UnequipItemAction : public Action {
public:
    UnequipItemAction() = default;
    UnequipItemAction(InputStream&);
    ActionType type() const final { return ActionType::UnequipItem; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    EquippedItemSlot slot = EquippedItemSlot::Mainhand;
};

class SendDialogAction : public Action {
public:
    SendDialogAction() = default;
    SendDialogAction(InputStream&);
    ActionType type() const final { return ActionType::SendDialog; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
};

class GoToTargetAction : public Action {
public:
    GoToTargetAction() = default;
    GoToTargetAction(InputStream&);
    ActionType type() const final { return ActionType::GoToTarget; }
    void initialAction() final;
    void finalAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

protected:
    bool canRetry() const override { return finishCondition != GoToTargetFinishCondition::None; }

private:
    GoToTargetFinishCondition finishCondition = GoToTargetFinishCondition::DialogOpen;

    GW::AgentID target_id = 0;
    std::chrono::steady_clock::time_point started_at{};
    mutable bool dialogHasPoppedUp = false;
    std::shared_ptr<std::atomic_bool> requestActive;
};

class WaitAction : public Action {
public:
    WaitAction() = default;
    WaitAction(InputStream&);
    ActionType type() const final { return ActionType::Wait; }
    void initialAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int waitTime = 1000;
    std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
};

class SendChatAction : public Action {
public:
    SendChatAction() = default;
    SendChatAction(InputStream&);
    ActionType type() const final { return ActionType::SendChat; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final;

private:
    Channel channel = Channel::All;
    std::string message;
};

class CancelAction : public Action {
public:
    CancelAction() = default;
    CancelAction(InputStream&){}
    ActionType type() const final { return ActionType::Cancel; }
    void initialAction() final;
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }
};

class DropBuffAction : public Action {
public:
    DropBuffAction() = default;
    DropBuffAction(InputStream&);
    ActionType type() const final { return ActionType::DropBuff; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;

private:
    GW::Constants::SkillID id = GW::Constants::SkillID::No_Skill;
};

class ConditionedAction : public Action {
public:
    ConditionedAction() = default;
    ConditionedAction(InputStream&);
    ActionType type() const final { return ActionType::Conditioned; }
    void initialAction() final;
    void finalAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final;

private:
    ConditionPtr cond = nullptr;
    std::vector<ActionPtr> actionsIf = {};
    std::vector<ActionPtr> actionsElse = {};
    std::vector<std::pair<ConditionPtr, std::vector<ActionPtr>>> actionsElseIf = {};
    mutable std::vector<ActionPtr> currentlyExecutedActions = {};
};

class RepopMinipetAction : public Action {
public:
    RepopMinipetAction() = default;
    RepopMinipetAction(InputStream&);
    ActionType type() const final { return ActionType::RepopMinipet; }
    void initialAction() final;
    void finalAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

protected:
    bool canRetry() const override { return true; }

private:
    int itemModelId = 36651;
    uint16_t agentModelId = 350;

    mutable GW::HookEntry hook;
    mutable bool agentHasSpawned = false;
    mutable bool hasUsedItem = false;
    std::chrono::steady_clock::time_point started_at{};
    std::shared_ptr<std::atomic_bool> requestActive;
};

class PingHardModeAction : public Action {
public:
    PingHardModeAction() = default;
    PingHardModeAction(InputStream&) : PingHardModeAction(){}
    ActionType type() const final { return ActionType::PingHardMode; }
    void initialAction() final;
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }
};

class PingTargetAction : public Action {
public:
    PingTargetAction() = default;
    PingTargetAction(InputStream&) : PingTargetAction() {}
    ActionType type() const final { return ActionType::PingTarget; }
    void initialAction() final;
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    bool onlyOncePerInstance = true;
    int instanceId = 0;
    std::unordered_set<GW::AgentID> pingedTargets;
};

class AutoAttackTargetAction : public Action {
public:
    AutoAttackTargetAction() = default;
    AutoAttackTargetAction(InputStream&) : AutoAttackTargetAction() {}
    ActionType type() const final { return ActionType::AutoAttackTarget; }
    void initialAction() final;
    void drawSettings() final;
};

class ChangeWeaponSetAction : public Action {
public:
    ChangeWeaponSetAction() = default;
    ChangeWeaponSetAction(InputStream&);
    ActionType type() const final { return ActionType::ChangeWeaponSet; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 1;
};

class StoreTargetAction : public Action {
public:
    StoreTargetAction() = default;
    StoreTargetAction(InputStream&);
    ActionType type() const final { return ActionType::StoreTarget; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
};

class RestoreTargetAction : public Action {
public:
    RestoreTargetAction() = default;
    RestoreTargetAction(InputStream&);
    ActionType type() const final { return ActionType::RestoreTarget; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::ImmediateFinish | ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
};

class StopScriptAction : public Action {
public:
    StopScriptAction() = default;
    StopScriptAction(InputStream&){}
    ActionType type() const final { return ActionType::StopScript; }
    ActionStatus isComplete() const final { return ActionStatus::Stopped; }
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }
};

class EnterCriticalSectionAction : public Action {
public:
    EnterCriticalSectionAction() = default;
    EnterCriticalSectionAction(InputStream&) {}
    ActionType type() const final { return ActionType::EnterCriticalSection; }
    ActionStatus isComplete() const final { return ActionStatus::CompleteAndEnteringCriticalSection; }
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }
};

class LeaveCriticalSectionAction : public Action {
public:
    LeaveCriticalSectionAction() = default;
    LeaveCriticalSectionAction(InputStream&) {}
    ActionType type() const final { return ActionType::LeaveCriticalSection; }
    ActionStatus isComplete() const final { return ActionStatus::CompleteAndLeavingCriticalSection; }
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }
};

class LogOutAction : public Action {
public:
    LogOutAction() = default;
    LogOutAction(InputStream&) {}
    ActionType type() const final { return ActionType::LogOut; }
    void initialAction() final;
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }
};

class UseHeroSkillAction : public Action {
public:
    UseHeroSkillAction() = default;
    UseHeroSkillAction(InputStream&);
    ActionType type() const final { return ActionType::UseHeroSkill; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;

private:
    GW::Constants::HeroID hero = GW::Constants::HeroID::NoHero;
    GW::Constants::SkillID skill = GW::Constants::SkillID::No_Skill;
};

class ClearTargetAction : public Action {
public:
    ClearTargetAction() = default;
    ClearTargetAction(InputStream&) {}
    ActionType type() const final { return ActionType::ClearTarget; }
    void initialAction() final;
    void drawSettings() final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }
};

class WaitUntilAction : public Action {
public:
    WaitUntilAction() = default;
    WaitUntilAction(InputStream&);
    ActionType type() const final { return ActionType::WaitUntil; }
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    ConditionPtr condition = nullptr;
};

class GWKeyAction : public Action {
public:
    GWKeyAction() = default;
    GWKeyAction(InputStream&);
    ActionType type() const final { return ActionType::GWKey; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    GW::UI::ControlAction action = GW::UI::ControlAction::ControlAction_Interact;
};

class SetVariableAction : public Action {
public:
    SetVariableAction() = default;
    SetVariableAction(InputStream&);
    ActionType type() const final { return ActionType::SetVariable; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    std::string name = "";
    int value = 0;
    bool preserveThroughInstanceLoad = false;
};

class IncrementVariableAction : public Action {
public:
    IncrementVariableAction() = default;
    IncrementVariableAction(InputStream&);
    ActionType type() const final { return ActionType::IncrementVariable; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    std::string name = "";
};

class DecrementVariableAction : public Action {
public:
    DecrementVariableAction() = default;
    DecrementVariableAction(InputStream&);
    ActionType type() const final { return ActionType::DecrementVariable; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    std::string name = "";
};

class AbandonQuestAction : public Action {
public:
    AbandonQuestAction() = default;
    AbandonQuestAction(InputStream&);
    ActionType type() const final { return ActionType::AbandonQuest; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    std::string name = "";
};

class MoveItemToSlotAction : public Action {
public:
    MoveItemToSlotAction() = default;
    MoveItemToSlotAction(InputStream&);
    ActionType type() const final { return ActionType::MoveItemToSlot; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
    int modstruct = 0;
    bool hasModstruct = false;
    Bag bagId = Bag::Backpack;
    int slot = 0;
};

class KeyboardMoveAction : public Action {
public:
    KeyboardMoveAction();
    KeyboardMoveAction(InputStream&);
    ActionType type() const final { return ActionType::KeyboardMove; }
    void initialAction() final;
    void finalAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

protected:
    bool canRetry() const override { return true; }

private:
    GW::GamePos targetPosition{};
    MovementDirection movementDirection = MovementDirection::Right;
    mutable bool startedWalking = false;
    std::chrono::steady_clock::time_point started_at{};
    std::shared_ptr<std::atomic_bool> requestActive;
};

class RandomAction : public Action {
public:
    RandomAction() = default;
    RandomAction(InputStream&);
    ActionType type() const final { return ActionType::Random; }
    void initialAction() final;
    void finalAction() final;
    ActionStatus isComplete() const final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final;

private:
    std::vector<ActionPtr> actions = {};
    mutable ActionPtr currentAction = nullptr;
};

class AddHeroAction : public Action {
public:
    AddHeroAction() = default;
    AddHeroAction(InputStream&);
    ActionType type() const final { return ActionType::AddHero; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    GW::Constants::HeroID heroId = GW::Constants::HeroID::NoHero;
};

class KickHeroAction : public Action {
public:
    KickHeroAction() = default;
    KickHeroAction(InputStream&);
    ActionType type() const final { return ActionType::KickHero; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    GW::Constants::HeroID heroId = GW::Constants::HeroID::Norgu;
};

class LoadSkillbarAction : public Action {
public:
    LoadSkillbarAction() = default;
    LoadSkillbarAction(InputStream&);
    ActionType type() const final { return ActionType::LoadSkillbar; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost | ActionBehaviourFlag::ImmediateFinish; }

private:
    GW::Constants::HeroID heroId = GW::Constants::HeroID::NoHero;
    std::string build = "";
};

class DropItemAction : public Action {
public:
    DropItemAction() = default;
    DropItemAction(InputStream&);
    ActionType type() const final { return ActionType::DropItem; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;

private:
    int id = 0;
};

class DestroyItemAction : public Action {
public:
    DestroyItemAction() = default;
    DestroyItemAction(InputStream&);
    ActionType type() const final { return ActionType::DestroyItem; }
    void initialAction() final;
    void drawSettings() final;
    void serialize(OutputStream&) const final;
    ActionBehaviourFlags behaviour() const final { return ActionBehaviourFlag::CanBeRunInOutpost; }

private:
    int id = 0;
};
