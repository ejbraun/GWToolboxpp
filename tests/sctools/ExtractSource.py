from pathlib import Path
import sys

root, out = map(Path, sys.argv[1:])
modules = root / 'GWToolboxdll/Modules'
parent = (modules / 'PluginSettingsModule.h').read_text()
features = (modules / 'SCTools.cpp').read_text()
header = (modules / 'SCTools.h').read_text()
base = (root / 'plugins/Base/ToolboxPlugin.cpp').read_text()
builtins = (modules / 'BuiltInModule.cpp').read_text(encoding='utf-8-sig')
wrapper = (modules / 'BuiltInModule.h').read_text()
tracker = (modules / 'SCTracker/SCTracker.cpp').read_text(encoding='utf-8-sig')
tracker_header = (modules / 'SCTracker/SCTracker.h').read_text(encoding='utf-8-sig')
parts = [
    base[base.index('std::filesystem::path ToolboxPlugin::GetSettingFile'):base.index('void ToolboxPlugin::Initialize')],
    base[base.index('void ToolboxPlugin::LoadSettings'):],
    parent[parent.index('template <typename Feature, typename Base'):parent.index('template <typename Feature>')],
    header[header.index('class SCTools final'):],
    features[features.index('struct SCTools::Feature'):],
    tracker[tracker.index('void SCTracker::LoadSettings'):tracker.index('void SCTracker::DrawSettings')],
    tracker[tracker.index('void SCTracker::Update(float)'):tracker.index('void SCTracker::RebindPartyAgentsForNewLevel')],
    'bool SCTracker::CanTerminate()',
    tracker_header[tracker_header.index('    {', tracker_header.index('bool CanTerminate() override')):tracker_header.index('    struct PartyMember')],
    wrapper[wrapper.index('class BuiltInModule final'):],
    builtins[builtins.index('namespace {'):],
]
(out / 'Module.inc').write_text('\n'.join(parts))
