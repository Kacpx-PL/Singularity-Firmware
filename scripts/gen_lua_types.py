"""Append stubs for new Lua bindings to types/singularity.lua.

Runs before every PlatformIO build, or by hand: python3 scripts/gen_lua_types.py
Existing lines are never changed.
"""

import re
from pathlib import Path

TYPES = {"string": "string", "lstring": "string", "integer": "integer",
         "number": "number", "boolean": "boolean"}


def body_of(src, name):
    m = re.search(r"\bint\s+%s\s*\(\s*lua_State\s*\*\s*\w+\s*\)\s*\{" % re.escape(name), src)
    if not m:
        return ""
    end = re.search(r"^\}", src[m.end():], re.M)
    return src[m.end():m.end() + end.start()] if end else ""


def params_of(body):
    found = {}
    pattern = (r"(?:(\w+)\s*=\s*[^;\n]*?)?\b(?:luaL_(check|opt)|lua_to)"
               r"(string|lstring|integer|number|boolean)\s*\(\s*L\s*,\s*(\d+)")
    for var, kind, typ, idx in re.findall(pattern, body):
        found.setdefault(int(idx), (var, TYPES[typ], kind == "opt"))
    params, used = [], set()
    for i in range(1, max(found, default=0) + 1):
        var, typ, optional = found.get(i, ("", "any", False))
        name = var if var and var != "L" and var not in used else f"arg{i}"
        used.add(name)
        params.append((name, typ, optional))
    return params


def stub(table, func, body):
    params = params_of(body)
    lines = ["---TODO: check the generated types"]
    lines += [f"---@param {n}{'?' if o else ''} {t}" for n, t, o in params]
    if re.search(r"\blua_push(?!cfunction)\w+\s*\(", body):
        lines.append("---@return any ...")
    lines.append(f"function {table}.{func}({', '.join(p[0] for p in params)}) end")
    return "\n".join(lines) + "\n"


def generate(root):
    out = root / "types" / "singularity.lua"
    out.parent.mkdir(exist_ok=True)
    text = out.read_text(encoding="utf-8") if out.exists() else "---@meta _\n"
    new = []
    for path in sorted((root / "src").rglob("*.cpp")):
        src = path.read_text(encoding="utf-8", errors="replace")
        src = re.sub(r"/\*.*?\*/|//[^\n]*", "", src, flags=re.S) if "luaL_Reg" in src else ""
        arrays = {name: re.findall(r'\{\s*"(\w+)"\s*,\s*(\w+)\s*\}', items)
                  for name, items in re.findall(r"luaL_Reg\s+(\w+)\s*\[\]\s*=\s*\{(.*?)\};", src, re.S)}
        pairs = re.findall(r'luaL_newlib\s*\(\s*\w+\s*,\s*(\w+)\s*\)\s*;\s*'
                           r'lua_setglobal\s*\(\s*\w+\s*,\s*"(\w+)"', src)
        for array, table in pairs:
            if not re.search(r"^%s\s*=" % table, text, re.M) and f"{table} = {{}}" not in new:
                new.append(f"{table} = {{}}")
            for func, cfunc in arrays.get(array, []):
                if re.search(r"\bfunction\s+%s\.%s\s*\(" % (table, func), text):
                    continue
                new.append(stub(table, func, body_of(src, cfunc)))
                print(f"[lua types] added {table}.{func}")
    if new:
        out.write_text(text.rstrip("\n") + "\n\n" + "\n".join(new), encoding="utf-8")


try:
    Import("env")  # provided by PlatformIO # type: ignore
    generate(Path(env["PROJECT_DIR"])) # type: ignore
except NameError:
    generate(Path(__file__).resolve().parent.parent)