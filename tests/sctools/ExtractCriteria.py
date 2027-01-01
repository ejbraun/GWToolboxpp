"""Exercise SST's real parsers and checks offline, without linking the game or editor."""
from pathlib import Path
import re
import sys

src, out = map(Path, sys.argv[1:])
def read(name):
    return (src / name).read_text(encoding="utf-8")

def part(name, start, end):
    code = read(name)
    i = code.index(start)
    return code[i:code.index(end, i)]

def no_ui(code):
    return re.sub(r"^(bool|void) (\w+::drawSettings\(\))\s*\{.*?^\}",
                  lambda m: f"{m[1]} {m[2]} " + ("{ return false; }" if m[1] == "bool" else "{}"),
                  code, flags=re.M | re.S)

def checks(name):
    text = read(name)
    return no_ui(text[text.index("namespace {"):])

code = [
    part("InstanceInfo.cpp", "void InstanceInfo::storeTarget(", "bool InstanceInfo::isStoredTarget("),
    part("InstanceInfo.cpp", "bool InstanceInfo::isStoredTarget(", "\n}") + "\n}",
    part("io.cpp", "namespace {", "void logMessage("),
    part("enumUtils.h", "template<typename T>\nbool compare", "std::string WStringToString"),
    part("enumUtils.cpp", "bool checkWeaponType(", "std::string makeHotkeyDescription"),
    part("enumUtils.cpp", "bool pointIsInsidePolygon(", "void drawSkillIDSelector"),
    part("CharacteristicIO.cpp", "CharacteristicPtr makeCharacteristic(", "std::optional<CharacteristicType> draw"),
    checks("CharacteristicImpls.cpp"),
    part("ConditionIO.cpp", "ConditionPtr readCondition(", "ConditionPtr drawConditionSelector("),
    re.sub(r"\b(eps|indent|missingContentToken)\b", r"condition_\1", checks("ConditionImpls.cpp")),
    part("ActionImpls.h", "class ChangeTargetAction", "class UseItemAction"),
    part("ActionImpls.cpp", "ChangeTargetAction::ChangeTargetAction()", "void ChangeTargetAction::drawSettings()"),
    "void ChangeTargetAction::drawSettings() {}",
    "ActionPtr readAction(InputStream& stream) { ActionType type{}; stream >> type; switch (type) {",
    part("ActionIO.cpp", "case ActionType::ChangeTarget:\n            return std::make_shared", "case ActionType::UseItem:"),
    "default: return nullptr; } }",
    "ActionPtr readV10Action(InputStream&) { return nullptr; }",
    "ConditionPtr readV10Condition(InputStream&) { return nullptr; }",
    part("../SpeedrunScriptingTools.h", "struct Script {", "class SpeedrunScriptingTools"),
    part("../SpeedrunScriptingTools.cpp", "std::string serialize(const Script&", "std::string serialize(const Group&"),
    part("../SpeedrunScriptingTools.cpp", "std::optional<Script> deserializeScript(", "std::optional<Group> deserializeGroup("),
]
out.write_text("\n".join(code), encoding="utf-8")

source = "../SpeedrunScriptingTools.cpp"
scheduler = [
    part(source, "enum CheckType", "std::string serialize(const Script&"),
    part(source, "bool canBeRunInOutPost(", "bool drawConditionSetSelector("),
    part(source, "void SpeedrunScriptingTools::clear()", "SpeedrunScriptingTools::SpeedrunScriptingTools()"),
    part(source, "void SpeedrunScriptingTools::Update(", "void SpeedrunScriptingTools::Initialize("),
    part(source, "bool SpeedrunScriptingTools::triggerScripts(", "void SpeedrunScriptingTools::SignalTerminate("),
]
out.with_name("Scheduler.inc").write_text("\n".join(scheduler), encoding="utf-8")
