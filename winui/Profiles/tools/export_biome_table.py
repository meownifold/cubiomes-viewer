"""Export a cubiomes tables/btree*.h search tree as viewer JSON."""

import argparse
import json
import re
from pathlib import Path


def read_table(path):
    source = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(encoding="utf-8"), flags=re.S)
    match = re.search(r"\b(\w+)_order\s*=\s*(\d+)", source)
    if not match:
        raise ValueError("Could not find a cubiomes tree order")
    prefix, order = match.groups()

    def initializer(suffix, dimensions):
        match = re.search(rf"\b{prefix}_{suffix}{dimensions}\s*=\s*\{{(.*?)\}}\s*;", source, re.S)
        if not match:
            raise ValueError(f"Missing {prefix}_{suffix} array")
        return match.group(1)

    steps = [int(x) for x in initializer("steps", r"\[\]").strip(" \t\r\n,").split(",")]
    param_source = initializer("param", r"\[\]\[2\]")
    # Let the JSON parser verify the nested initializer, including every value.
    params = json.loads("[" + param_source.strip(" \t\r\n,").translate(str.maketrans("{}", "[]")) + "]")
    nodes = []
    for item in initializer("nodes", r"\[\]").strip(" \t\r\n,").split(","):
        match = re.fullmatch(r"0[xX]([0-9a-fA-F]{16})(?:[uUlL]+)?", item.strip())
        if not match:
            raise ValueError(f"Invalid 64-bit node: {item.strip()}")
        nodes.append(match.group(1).upper())
    return {"order": int(order), "steps": steps, "parameters": params, "nodes": nodes}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("header", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--biome", action="append", nargs=3, metavar=("ID", "NAME", "#RRGGBB"), default=[])
    args = parser.parse_args()
    table = read_table(args.header)
    if args.biome:
        table["biomes"] = [{"id": int(i), "name": name, "color": color} for i, name, color in args.biome]
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("w", encoding="utf-8", newline="\n") as stream:
        json.dump(table, stream, indent=2)
        stream.write("\n")
