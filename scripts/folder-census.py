import collections, importlib.util, os, struct, sys
from pathlib import Path
spec = importlib.util.spec_from_file_location("census", Path(__file__).with_name("import-census.py"))
tools = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tools)
folder, listing, runtime = map(Path, sys.argv[1:4])
served = collections.defaultdict(set)
for line in listing.read_text().splitlines() if listing.exists() else []:
    library, _, name = line.partition("!")
    served[library.lower()].add(name)
shared = set()
for path in runtime.rglob("*.dll"):
    if "x86" in path.parts:
        continue
    names = tools.exports(path)
    served[path.name.lower()] |= names
    if path.name.lower().startswith("raven-"):
        shared |= names
everything = shared.union(*served.values())
files = [path for path in folder.rglob("*") if path.is_file() and path.suffix.lower() in (".dll", ".exe")]
own = {path.name.lower() for path in files}
import json
raw = {}
for path in files:
    try:
        raw[path.name] = {library: sorted(names) for library, names in tools.imports(path.read_bytes()).items()}
    except (ValueError, struct.error, IndexError):
        pass
listing.with_name("imports.json").write_text(json.dumps(raw))
absent, missing = collections.defaultdict(set), collections.defaultdict(set)
for path in files:
    try:
        found = tools.imports(path.read_bytes())
    except (ValueError, struct.error, IndexError):
        continue
    if path.name.lower() == "libstacktrace.dll":
        for library, names in sorted(found.items()):
            print("STACK", library, " ".join(sorted(names)))
    for library, names in found.items():
        library = library.lower()
        if library in own:
            continue
        api = library.startswith(("api-ms-", "ext-ms-"))
        if library not in served and not api:
            absent[library, " ".join(sorted(names)[:12])].add(path.name)
            continue
        for name in names - (everything if api else served[library] | shared):
            missing[library, name].add(path.name)
for (library, names), users in sorted(absent.items()):
    print("ABSENT", library, names, "|", ", ".join(sorted(users)[:4]))
for (library, name), users in sorted(missing.items()):
    print("MISSING", library, name, "|", ", ".join(sorted(users)[:4]))
