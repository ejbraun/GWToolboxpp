"""Bind the pinned GWCA C interface to the in-process C++ managers."""
from pathlib import Path
import json
import re
import sys

SDK = Path(__file__).resolve().parent.parent / "sdk"
MANIFEST = json.loads((SDK / "exports.json").read_text(encoding="utf-8"))
ALIASES = {
    "GetDistance3D": "GetDistance", "GetDistance2D": "GetDistance",
    "GetNorm3D": "GetNorm", "GetNorm2D": "GetNorm",
    "GetAgentEncNameByAgent": "GetAgentEncName", "GetAgentEncNameById": "GetAgentEncName",
    "InvitePlayerByName": "InvitePlayer", "InvitePlayerById": "InvitePlayer",
    "TravelGHByKey": "TravelGH", "TravelGHForPlayer": "TravelGH",
    "AsyncDecodeStrWithCallback": "AsyncDecodeStr", "AsyncDecodeStrToBuffer": "AsyncDecodeStr",
    "InitializeByName": "Initialize", "InitializeForModule": "Initialize",
    "GetFriendByIndex": "GetFriend", "GetFriendByName": "GetFriend", "GetFriendByUuid": "GetFriend",
    "TravelByRegion": "Travel", "TravelByDistrict": "Travel",
}
CLASSES = {"ProgressBar", "NPCEquipment", "Item", "SkillbarSkill", "Skillbar", "Effect", "MemoryPatcher"}


def wrapper(entry):
    name = entry["name"]
    sig = entry["signature"]
    result, params = sig.split(" __cdecl " + name + "(")
    params = params.removesuffix(") noexcept")
    args = [re.search(r"(\w+)(?:\s*\[\d+\])?$", x)[1] for x in params.split(", ") if x]
    path = name.removeprefix("GW_").split("_")
    method = path.pop().removesuffix("Native")
    if path == ["UI", "Default"]:
        method = path.pop() + "_" + method
    method = ALIASES.get(method, method)
    method = re.sub(r"(Find(?:Nth)?UseOfString)[AW]$", r"\1", method)
    method = re.sub(r"SendChat(?:Channel|Current)[AW]$", "SendChat", method)
    method = re.sub(r"(Get|Set)(?:Number|String|Enum|Flag)Preference$", r"\1Preference", method)
    method = re.sub(r"(Get|Set)CommandLinePref(?:Number|String)$", r"\1CommandLinePref", method)
    prefix = ""
    if path and (path[-1] in CLASSES or path[-1].endswith("Frame") or len(path) > 1):
        owner = path.pop()
        if args and args[0] == "self":
            prefix = args.pop(0) + "->"
        else:
            prefix = owner + "::"
    namespace = "::".join(["GW", *path])
    callback = re.search(r"\bNative\w+Callback callback\b", params)
    pre = []
    if callback:
        pre.append("if (!callback" + (" || !entry" if "entry" in args else "") + ") return false;")
        at = args.index("callback")
        assert args[at + 1] == "context"
        args[at:at + 2] = ["[callback, context](auto... values) { callback(values..., context); }"]
    if method == "GetAbiVersion":
        body = "return Runtime::AbiVersion;"
    else:
        out = "result" if result == "void" and "result" in args else "out" if method == "ComputeCamPos" else None
        if out:
            args.remove(out)
        call = prefix + method + "(" + ", ".join(args) + ")"
        if out:
            body = f"if ({out}) *{out} = {call};"
        elif method == "GetOptions":
            body = """const auto options = self->GetOptions();
    if (buffer) std::copy_n(options.begin(), (std::min)(options.size(), static_cast<size_t>(capacity)), buffer);
    return static_cast<uint32_t>(options.size());"""
        elif method in ("GetPvPItemUpgradesArray", "GetPvPItemInfoArray", "GetCompositeModelInfoArray"):
            body = f"return &{call};"
        elif name in {
                "GW_GameThread_Enqueue", "GW_GameThread_RegisterGameThreadCallback",
                "GW_GameThread_RemoveGameThreadCallbackNative", "GW_Items_RegisterItemClickCallback",
                "GW_Items_RemoveItemClickCallbackNative", "GW_UI_RemoveFrameUIMessageCallbackNative",
                "GW_UI_RemoveCreateUIComponentCallbackNative"}:
            body = f"return Try{call};"
        elif callback and namespace != "GW::StoC":
            body = f"{call};\n    return true;"
        else:
            body = ("return " if result != "void" else "") + call + ";"
    code = "\n    ".join(pre + [body])
    print(f'namespace {namespace} {{\nextern "C" GWCA_API {sig}\n{{\n    {code}\n}}\n}}')


def generate():
    exports = MANIFEST["exports"]
    assert len(exports) == len({e["name"] for e in exports})
    headers = list(dict.fromkeys(e["header"] for e in exports))
    print("#include <GWCA/stdafx.h>")
    print("#include <GWCA/Runtime.h>")
    print("#include <GWCA/GameContainers/GamePos.h>")
    print("#include <GWCA/Managers/UIMgr.h>")
    for header in headers:
        if header not in ("GWCA/Managers/UIMgr.h", "GWCA/GameContainers/GamePos.h"):
            print(f"#include <{header}>")
    print('#include "RuntimeBridge.h"')
    print(f'static_assert(GW::Runtime::Schema == 0x{MANIFEST["schema"]}ULL);')
    print(f'static_assert(GW::Runtime::AbiVersion == {MANIFEST["abi"]});')
    for header in headers:
        text = (SDK / "include" / header).read_text(encoding="utf-8-sig")
        for alias in re.findall(r"using Native\w+Callback\s*=.*?;", text, re.S):
            for e in exports:
                if e["header"] == header and alias.split()[1] in e["signature"]:
                    manager = e["name"].split("_")[1]
                    print(f"namespace GW::{manager} {{ {alias} }}")
                    break
            else:
                raise ValueError(alias)
    for entry in exports:
        wrapper(entry)


if __name__ == "__main__":
    from contextlib import redirect_stdout
    with Path(sys.argv[1]).open("w", encoding="utf-8", newline="\n") as output, redirect_stdout(output):
        generate()
