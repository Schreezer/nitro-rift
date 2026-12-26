#!/usr/bin/env python3
"""Split the compile list UBT writes with -WriteOutdatedActions, so that several free runners can share the work.

  actions.py count  all.json
  actions.py shard  all.json out.json I N files.txt   compile share I (0-based) of N, plus the shared headers it needs;
                                                      files.txt lists the results to hand on
  actions.py rest   all.json out.json                 everything whose results are not on disk yet
Run the result with UnrealBuildTool -Mode=Execute -Actions=out.json. Prints counts only.
"""
import collections, json, os, re, sys


def load(p):
    with open(p, encoding="utf-8-sig") as f:
        return json.load(f)


def save(doc, keep, path):
    """keep: actions to run. Prerequisites that are not run are taken as done. Ids are the index in the list."""
    new = {a["Id"]: i for i, a in enumerate(keep)}
    out = []
    for i, a in enumerate(keep):
        b = dict(a, Id=i)
        b["PrerequisiteActions"] = [new[p] for p in a["PrerequisiteActions"] if p in new]
        out.append(b)
    with open(path, "w") as f:
        json.dump({"Environment": doc.get("Environment", {}), "Actions": out}, f)


def is_object(a):
    return a["Type"] == "Compile" and any(p.endswith(".o") for p in a["ProducedItems"])


def is_pch(a):
    return any(p.endswith((".gch", ".pch")) for p in a["ProducedItems"])


def closure(byid, roots):
    seen, todo = set(), list(roots)
    while todo:
        i = todo.pop()
        if i not in seen:
            seen.add(i)
            todo += byid[i]["PrerequisiteActions"]
    return seen


def main():
    cmd, src = sys.argv[1:3]
    doc = load(src)
    acts = doc["Actions"]
    byid = {a["Id"]: a for a in acts}
    if cmd == "count":
        print(len(acts), "actions", dict(collections.Counter(a["Type"] for a in acts)),
              "| objects", sum(map(is_object, acts)), "| shared headers", sum(map(is_pch, acts)))
        m = collections.Counter()
        for a in filter(is_object, acts):
            g = re.search(r"/([^/]+)/[^/]+\.o$", next(p for p in a["ProducedItems"] if p.endswith(".o")))
            m[g.group(1)] += 1
        print(len(m), "modules; largest:", ", ".join(f"{k} {v}" for k, v in m.most_common(30)))
        return
    if cmd == "shard":
        out, i, n, listing = sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), sys.argv[6]
        # Objects that share a precompiled header stay together as far as possible: sort by it, then cut into N runs.
        objs = [a for a in acts if is_object(a) and not is_pch(a)]
        def header(a):
            return min((p for p in a["PrerequisiteActions"] if is_pch(byid[p])), default=-1)
        objs.sort(key=lambda a: (header(a), a["ProducedItems"][0]))
        mine = objs[len(objs) * i // n: len(objs) * (i + 1) // n]
        need = closure(byid, [a["Id"] for a in mine])
        keep = [a for a in acts if a["Id"] in need]
        save(doc, keep, out)
        with open(listing, "w") as f:
            f.write("".join(p + "\n" for a in mine for p in a["ProducedItems"]))
        print(f"share {i + 1}/{n}: {len(mine)} objects of {len(objs)}, {sum(map(is_pch, keep))} shared headers, {len(keep)} actions")
        return
    if cmd == "rest":
        done = {a["Id"] for a in acts if is_object(a) and a["ProducedItems"] and all(map(os.path.exists, a["ProducedItems"]))}
        todo = [a for a in acts if a["Id"] not in done]
        # A shared header is only worth building if an object still needs it.
        used = {p for a in todo if not is_pch(a) for p in a["PrerequisiteActions"]}
        todo = [a for a in todo if not is_pch(a) or a["Id"] in used]
        save(doc, todo, sys.argv[3])
        print(f"{len(done)} objects already built, {len(todo)} actions left", dict(collections.Counter(a["Type"] for a in todo)),
              "of them objects", sum(map(is_object, todo)))
        return
    sys.exit("unknown command " + cmd)


main()
