#!/usr/bin/env python3
"""Summarise a UBT -WriteOutdatedActions file: counts only, no engine text."""
import collections, json, re, sys
a = json.load(open(sys.argv[1]))["Actions"]
print(len(a), "actions", dict(collections.Counter(x.get("Type") for x in a)))
m = collections.Counter()
for x in a:
    if x.get("Type") == "Compile":
        s = " ".join(map(str, x.get("ProducedItems", [])))
        g = re.search(r"/Intermediate/Build/.*?/([^/]+)/[^/]+\.o\b", s)
        m[g.group(1) if g else "?"] += 1
print(len(m), "modules; largest:", ", ".join(f"{k} {v}" for k, v in m.most_common(40)))
