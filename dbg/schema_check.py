#!/usr/bin/env python3
"""Validate a JSON document read from stdin against a schema in docs/schema.

Usage: schema_check.py <schema.json> [<$defs name>] < document.json

Uses python-jsonschema when installed; otherwise falls back to a minimal
validator that covers the keywords our schemas use (type, const, enum,
minimum/maximum, minLength, pattern, required, properties,
additionalProperties: false, dependentRequired, items, oneOf, anyOf, not,
local $ref). Exit code 0 = valid, 1 = invalid, 2 = usage error.
"""
import json
import re
import sys


_TYPES = {"object": dict, "array": list, "string": str, "null": type(None)}


def _is(v, t):
    if t == "boolean":
        return isinstance(v, bool)
    if t == "integer":
        return (isinstance(v, int) and not isinstance(v, bool)) or (
            isinstance(v, float) and v.is_integer())
    if t == "number":
        return isinstance(v, (int, float)) and not isinstance(v, bool)
    return isinstance(v, _TYPES[t])


def _resolve(root, ref):
    node = root
    for part in ref.lstrip("#/").split("/"):
        node = node[part]
    return node


def minimal_errors(v, s, root, path="$"):
    errs = []
    if "$ref" in s:
        errs += minimal_errors(v, _resolve(root, s["$ref"]), root, path)
    if "type" in s:
        types = s["type"] if isinstance(s["type"], list) else [s["type"]]
        if not any(_is(v, t) for t in types):
            return errs + [f"{path}: expected {types}"]
    if "const" in s and v != s["const"]:
        errs.append(f"{path}: expected {s['const']!r}")
    if "enum" in s and v not in s["enum"]:
        errs.append(f"{path}: {v!r} not in {s['enum']}")
    if isinstance(v, (int, float)) and not isinstance(v, bool):
        if "minimum" in s and v < s["minimum"]:
            errs.append(f"{path}: below {s['minimum']}")
        if "maximum" in s and v > s["maximum"]:
            errs.append(f"{path}: above {s['maximum']}")
    if isinstance(v, str):
        if "minLength" in s and len(v) < s["minLength"]:
            errs.append(f"{path}: shorter than {s['minLength']}")
        if "pattern" in s and not re.search(s["pattern"], v):
            errs.append(f"{path}: does not match {s['pattern']}")
    if isinstance(v, dict):
        errs += [f"{path}: missing {r}" for r in s.get("required", []) if r not in v]
        props = s.get("properties", {})
        for k, x in v.items():
            if k in props:
                errs += minimal_errors(x, props[k], root, f"{path}.{k}")
            elif s.get("additionalProperties") is False:
                errs.append(f"{path}: unexpected {k}")
        for k, deps in s.get("dependentRequired", {}).items():
            if k in v and any(d not in v for d in deps):
                errs.append(f"{path}: {k} needs {deps}")
    if isinstance(v, list) and "items" in s:
        for i, x in enumerate(v):
            errs += minimal_errors(x, s["items"], root, f"{path}[{i}]")
    if "oneOf" in s:
        n = sum(1 for sub in s["oneOf"] if not minimal_errors(v, sub, root, path))
        if n != 1:
            errs.append(f"{path}: matches {n} of oneOf")
    if "anyOf" in s and all(minimal_errors(v, sub, root, path) for sub in s["anyOf"]):
        errs.append(f"{path}: matches none of anyOf")
    if "not" in s and not minimal_errors(v, s["not"], root, path):
        errs.append(f"{path}: matches a forbidden schema")
    return errs


def main():
    if len(sys.argv) not in (2, 3):
        print(__doc__.strip().splitlines()[2], file=sys.stderr)
        return 2
    with open(sys.argv[1], encoding="utf-8") as f:
        root = json.load(f)
    schema = root["$defs"][sys.argv[2]] if len(sys.argv) == 3 else root
    try:
        doc = json.load(sys.stdin)
    except json.JSONDecodeError as e:
        print(f"not JSON: {e}", file=sys.stderr)
        return 1

    try:
        import jsonschema  # noqa: PLC0415
        validator = jsonschema.Draft202012Validator(
            {**schema, "$defs": root.get("$defs", {})})
        errs = [f"{'/'.join(map(str, e.path)) or '$'}: {e.message}"
                for e in validator.iter_errors(doc)]
    except ImportError:
        errs = minimal_errors(doc, schema, root)

    for e in errs:
        print(e, file=sys.stderr)
    return 1 if errs else 0


if __name__ == "__main__":
    sys.exit(main())
