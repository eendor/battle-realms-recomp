"""Steamworks interface layouts as the game's MSVC x86 build sees them.

Reads the SDK's steam_api.json (one per SDK release, so each interface can be
taken from a release that has the exact version string the game asks for) and
computes, for every virtual method:

  * its vtable slot. MSVC places overloads of one name together, at the
    position of the first declaration, in reverse declaration order;
  * the bytes the callee pops (thiscall: `this` in ECX, arguments on the
    stack, callee cleanup). Every argument occupies at least four bytes;
    64-bit integers, CSteamID, CGameID and double occupy eight;
  * how the result comes back: EAX, EDX:EAX for 64-bit integers, or through a
    hidden pointer (first stack argument, returned in EAX) for class types,
    which is what MSVC does for every member function returning a class.

Usage: steam_vtables.py OUT.json SDK.json:VERSION[,VERSION...] [...]
"""
import json
import re
import sys

EIGHT_BYTE_SCALARS = {"long long", "unsigned long long", "__int64", "unsigned __int64",
                      "double", "int64", "uint64", "int64_t", "uint64_t", "uint64_steamid",
                      "uint64_gameid"}
FOUR_BYTE_SCALARS = {"char", "signed char", "unsigned char", "short", "unsigned short", "int",
                     "unsigned int", "long", "unsigned long", "bool", "float", "int8", "uint8",
                     "int16", "uint16", "int32", "uint32", "uint32_t", "int32_t", "uint8_t",
                     "int8_t", "uint16_t", "int16_t", "size_t", "intp", "uintp"}
CLASS_SIZES = {"CSteamID": 8, "CGameID": 8, "SteamIPAddress_t": 20,
               "SteamNetworkingIdentity": 136, "SteamNetworkingIPAddr": 18}


class Types:
    def __init__(self, sdk):
        self.typedefs = {t["typedef"]: t["type"] for t in sdk.get("typedefs", [])}
        self.enums = {e["enumname"] for e in sdk.get("enums", [])}
        for group in ("interfaces", "structs", "callback_structs"):
            for item in sdk.get(group, []):
                for e in item.get("enums", []):
                    self.enums.add(e["enumname"])
                    self.enums.add(e.get("fqname", e["enumname"]))

    def resolve(self, name):
        name = name.replace("const ", "").strip()
        seen = set()
        while name in self.typedefs and name not in seen:
            seen.add(name)
            name = self.typedefs[name].replace("const ", "").strip()
        return name

    def classify(self, raw):
        """('ptr'|'scalar4'|'scalar8'|'class'|'void', size)."""
        text = raw.replace("const ", "").strip()
        if "*" in text or "&" in text or "(" in text:
            return "ptr", 4
        if text == "void":
            return "void", 0
        base = self.resolve(text)
        if "*" in base or "(" in base:
            return "ptr", 4
        short = base.split("::")[-1]
        if base in EIGHT_BYTE_SCALARS:
            return "scalar8", 8
        if base in FOUR_BYTE_SCALARS or base in self.enums or short in self.enums:
            return "scalar4", 4
        if short in CLASS_SIZES:
            return "class", CLASS_SIZES[short]
        if base.startswith("E") or short.startswith("E"):
            return "scalar4", 4   # enums the json lists under another scope
        raise ValueError(f"unknown type {raw!r} (resolved {base!r})")


def layout(interface, types):
    methods = interface["methods"]
    order, placed = [], set()
    for i, m in enumerate(methods):
        name = m["methodname"]
        if name in placed:
            continue
        placed.add(name)
        group = [x for x in methods if x["methodname"] == name]
        order.extend(reversed(group))
    slots = []
    for slot, m in enumerate(order):
        stack = 0
        params = []
        for p in m.get("params", []):
            kind, size = types.classify(p["paramtype"])
            if kind == "class":
                size = (size + 3) & ~3
            stack += max(4, size)
            params.append(f'{p["paramtype"]} {p["paramname"]}')
        rkind, rsize = types.classify(m["returntype"])
        if rkind == "class":
            ret = "hidden"
            stack += 4
        elif rkind == "scalar8":
            ret = "edx:eax"
        elif rkind == "void":
            ret = "void"
        else:
            ret = "eax"
        slots.append({"slot": slot, "name": m["methodname"], "flat": m["methodname_flat"],
                      "returntype": m["returntype"], "ret": ret, "stack": stack,
                      "params": params})
    return slots


def main():
    out_path = sys.argv[1]
    result = {}
    for spec in sys.argv[2:]:
        path, versions = spec.rsplit(":", 1)
        sdk = json.load(open(path, encoding="utf-8"))
        types = Types(sdk)
        wanted = set(versions.split(","))
        for iface in sdk["interfaces"]:
            version = iface.get("version_string")
            if version in wanted:
                result[version] = {"classname": iface["classname"], "sdk": path,
                                   "slots": layout(iface, types)}
                wanted.discard(version)
        if wanted:
            raise SystemExit(f"{path}: versions not found: {sorted(wanted)}")
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1)
    for version, data in result.items():
        print(f"{version:40s} {data['classname']:22s} {len(data['slots'])} slots")


if __name__ == "__main__":
    main()
