#!/usr/bin/env python3
"""macOS ARM method profiler using the system `sample` stack profiler."""
import argparse
import collections
import os
import re
import signal
import shutil
import subprocess
import tempfile
import time

def pretty_tree(text):
    lines = text.splitlines()
    output, depths, seen = [], {}, set()
    in_tree = False
    for line in lines:
        if line.startswith("CALL TREE / EXACT EDGES"):
            in_tree = True
            output.append(line)
            continue
        if not in_tree:
            output.append(line)
            continue
        if not line.startswith("└── ") or " -> " not in line:
            output.append(line)
            continue
        body = line[4:]
        parent, child = body.split(" -> ", 1)
        parent_depth = depths.get(parent, 0)
        if parent not in seen:
            output.append("    " * parent_depth + parent)
            seen.add(parent)
        output.append("    " * (parent_depth + 1) + "└── " + child)
        child_name = child.split(" [", 1)[0]
        depths[child_name] = parent_depth + 1
    return "\n".join(output) + "\n"


def parse_samples(path, stage):
    methods, edges = collections.Counter(), collections.Counter()
    stack_re = re.compile(r"^(\s*)(\d+)\s+(.+?)\s*$")
    stack = []
    in_call_graph = False
    keywords_by_stage = {"parse": ("PcapReader", "extract_udp_payload", "for_each_mold"),
                         "decode": ("ItchDecoder",),
                         "book-update": ("LobEngine", "PriceBook", "OrderMap", "OrderPool"),
                         "publish": ("publish_event", "Publication", "BookPublisher")}
    for line in open(path, encoding="utf-8", errors="replace"):
        if line.startswith("Call graph:"):
            in_call_graph = True
            continue
        if line.startswith("Total number in stack"):
            break
        if not in_call_graph:
            continue
        match = stack_re.match(line)
        if match:
            indent, count, name = len(match.group(1)), int(match.group(2)), match.group(3)
        else:
            # Some macOS releases omit the sample count on symbolized lines.
            # Keep their indentation so the call relationships remain usable.
            indent = len(line) - len(line.lstrip())
            count, name = 1, line.strip()
            if not name or name.startswith(("Call graph", "Total number", "Binary images", "Process:", "+ !")):
                continue
        if not any(key in name for key in ("::", "method_profile_runtime", "latency_profile")):
            continue
        name = name.split("  (in ", 1)[0].strip()
        while stack and stack[-1][0] >= indent:
            stack.pop()
        parent = stack[-1][1] if stack else None
        stack.append((indent, name))
        if stage != "all":
            keywords = keywords_by_stage[stage]
            if not any(key in name for key in keywords):
                continue
            if parent and any(key in parent for key in keywords):
                edges[(parent, name)] += count
        methods[name] += count
    return methods, edges


def print_report(methods, edges, seconds, stage):
    total = sum(methods.values()) or 1
    print(f"\nMETHOD PROFILE — macOS sample backend — stage: {stage}")
    print(f"sampling duration: {seconds:.1f}s, stack samples: {total}\n")
    print("method                                                        samples       %\n"
          "------------------------------------------------------------ ----------- ----------")
    for name, count in methods.most_common(80):
        print(f"{name[:59]:<60}{count:>11}{100.0 * count / total:>10.2f}")
    print("\nCALL TREE / HOT CALL EDGES (sampled)\n")
    children = collections.defaultdict(list)
    for (parent, child), count in edges.items():
        children[parent].append((child, count))
    roots = [name for name in methods if name not in {child for _, child in edges}]
    printed = 0
    def walk(name, prefix=""):
        nonlocal printed
        if printed >= 80:
            return
        print(f"{prefix}└── {name} [{methods[name]} samples]\n")
        printed += 1
        for child, count in sorted(children.get(name, []), key=lambda item: item[1], reverse=True)[:12]:
            print(f"{prefix}    └── {child} [{count} samples, {100.0 * count / total:.2f}%]")
            printed += 1
    for root in sorted(roots, key=lambda name: methods[name], reverse=True)[:12]:
        walk(root)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("pcap")
    parser.add_argument("stage", nargs="?", default="all",
                        choices=("all", "parse", "decode", "book-update", "publish"))
    parser.add_argument("--seconds", type=float, default=10.0)
    parser.add_argument("--repeat", type=int, default=1000000000)
    parser.add_argument("--warmup", type=int, default=1)
    parser.add_argument("--binary", default="./build/method_profile_runtime")
    args = parser.parse_args()
    if not os.path.exists(args.binary):
        print(f"{args.binary} not found; building method_profile_runtime...", flush=True)
        result = subprocess.run(["cmake", "--build", "build", "--target", "method_profile_runtime", "-j2"])
        if result.returncode != 0 or not os.path.exists(args.binary):
            raise SystemExit(f"unable to build profiler binary: {args.binary}")
    sample_binary = "/usr/bin/sample" if os.path.exists("/usr/bin/sample") else shutil.which("sample")
    if not sample_binary or os.path.basename(sample_binary) != "sample" or sample_binary.startswith("/opt/anaconda"):
        raise SystemExit("macOS /usr/bin/sample not found; Anaconda's sample wrapper cannot be used")
    with tempfile.NamedTemporaryFile(prefix="method_profile_", suffix=".txt", delete=False) as output:
        sample_path = output.name
    process = subprocess.Popen([args.binary, args.pcap, "0", "1", args.stage, str(args.warmup)],
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    try:
        stdout, stderr = process.communicate(timeout=max(10, int(args.seconds) + 5))
    finally:
        if process.poll() is None:
            process.kill(); process.wait(timeout=5)
    if process.returncode != 0:
        raise SystemExit(stderr or f"profiler exited with code {process.returncode}")
    print(pretty_tree(stdout), end="")


if __name__ == "__main__":
    main()
