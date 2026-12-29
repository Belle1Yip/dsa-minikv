# -*- coding: utf-8 -*-
"""实验数据生成与统计：生成随机工作负载，比较两种策略与不同 Block Size 的表现。

先编译两个实现（Windows 下可执行文件带 .exe 后缀）：
    g++ -std=c++17 -O2 -o contig ContiguousKV/ContiguousKV.cpp ContiguousKV/main.cpp
    g++ -std=c++17 -O2 -o paged  PagedKV/PagedKV.cpp  PagedKV/main.cpp

运行：
    python tests/experiment_data.py --contig ./contig --paged ./paged

输出三组结果：随机负载下的策略对比、总容量固定时 Block Size 扫描、构造的碎片场景。
"""

import argparse
import random
import subprocess


def run(path, n, s, ops):
    inp = f"{n} {s} {len(ops)}\n" + "\n".join(ops) + "\n"
    r = subprocess.run([path], input=inp, capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    return r.stdout.replace("\r\n", "\n").strip("\n").split("\n")


def gen_ops(seed, q=500, nids=20):
    """生成一条随机操作序列：ALLOC 35% / APPEND 30% / FREE 20% / 查询 15%。"""
    rng = random.Random(seed)
    ops = []
    for _ in range(q):
        rid = f"R{rng.randint(0, nids - 1)}"
        r = rng.random()
        if r < 0.35:
            ops.append(f"ALLOC {rid} {rng.randint(1, 40)}")
        elif r < 0.65:
            ops.append(f"APPEND {rid} {rng.randint(1, 20)}")
        elif r < 0.85:
            ops.append(f"FREE {rid}")
        elif r < 0.93:
            ops.append(f"LOOKUP {rid}")
        else:
            ops.append(f"REQUEST {rid}")
    return ops


def metrics(path, n, s, ops, pool):
    """运行一遍操作后追加全量 LOOKUP 与 MEMORY，统计失败次数、利用率与碎片。"""
    probe = ops + [f"LOOKUP {i}" for i in pool] + ["MEMORY"]
    out = run(path, n, s, probe)
    attempts = sum(1 for o in ops if o.startswith(("ALLOC", "APPEND")))
    fails = sum(1 for o, line in zip(ops, out)
                if o.startswith(("ALLOC", "APPEND")) and line == "FAIL")
    lookups = out[len(ops):len(ops) + len(pool)]
    used = sum(int(line.split()[1]) for line in lookups if line.startswith("FOUND"))
    mem = out[-1].split()
    alloc_blocks = sum(1 for x in mem if x != "-")
    free_blocks = n - alloc_blocks
    largest, cur = 0, 0
    for x in mem:
        cur = cur + 1 if x == "-" else 0
        largest = max(largest, cur)
    unused = alloc_blocks * s - used
    return {
        "attempts": attempts, "fails": fails, "used": used,
        "alloc_blocks": alloc_blocks, "free_blocks": free_blocks,
        "largest": largest, "unused": unused,
        "util_alloc": used / (alloc_blocks * s) if alloc_blocks else 0,
        "util_total": used / (n * s),
        "frag": 1 - largest / free_blocks if free_blocks else 0.0,
    }


def agg(rows):
    keys = ["attempts", "fails", "used", "alloc_blocks", "free_blocks",
            "largest", "unused", "util_alloc", "util_total", "frag"]
    return {k: sum(r[k] for r in rows) / len(rows) for k in keys}


def main():
    ap = argparse.ArgumentParser(description="策略对比与 Block Size 实验数据生成")
    ap.add_argument("--contig", default="contig", help="ContiguousKV 可执行文件路径")
    ap.add_argument("--paged", default="paged", help="PagedKV 可执行文件路径")
    args = ap.parse_args()

    pool = [f"R{i}" for i in range(20)]
    ops_by_seed = [gen_ops(s) for s in range(1, 6)]

    print("== strategy random N=64 S=4 seeds1..5 ==")
    for name, path in [("Contiguous", args.contig), ("Paged", args.paged)]:
        a = agg([metrics(path, 64, 4, ops, pool) for ops in ops_by_seed])
        print(f"{name}: attempts={a['attempts']:.0f} fails={a['fails']:.1f} "
              f"failrate={a['fails'] / a['attempts'] * 100:.1f}% used={a['used']:.1f} "
              f"allocBlk={a['alloc_blocks']:.1f} freeBlk={a['free_blocks']:.1f} "
              f"largestFree={a['largest']:.1f} unused={a['unused']:.1f} "
              f"utilAlloc={a['util_alloc'] * 100:.1f}% utilTotal={a['util_total'] * 100:.1f}% "
              f"frag={a['frag']:.3f}")

    print("== block size sweep total capacity 1024 tokens, seeds1..5 ==")
    for name, path in [("Contiguous", args.contig), ("Paged", args.paged)]:
        for s in [2, 4, 8, 16]:
            n = 1024 // s
            a = agg([metrics(path, n, s, ops, pool) for ops in ops_by_seed])
            print(f"{name} S={s} N={n}: fails={a['fails']:.1f} "
                  f"failrate={a['fails'] / a['attempts'] * 100:.1f}% used={a['used']:.1f} "
                  f"allocBlk={a['alloc_blocks']:.1f} unused={a['unused']:.1f} "
                  f"utilAlloc={a['util_alloc'] * 100:.1f}% utilTotal={a['util_total'] * 100:.1f}% "
                  f"largestFree={a['largest']:.1f} frag={a['frag']:.3f}")

    print("== frag scenario ==")
    ops = [f"ALLOC {rid} 8" for rid in "ABCDEFGH"]
    ops += [f"FREE {rid}" for rid in "BDFH"]
    ops += ["MEMORY", "ALLOC BIG 16", "MEMORY", "LOOKUP BIG"]
    for name, path in [("Contiguous", args.contig), ("Paged", args.paged)]:
        out = run(path, 16, 4, ops)
        print(name, out[-3], "| allocBIG:", out[-2], "| mem:", out[-1])
        out2 = run(path, 16, 4, ops[:-3] + ["MEMORY"])
        mem = out2[-1].split()
        free = sum(1 for x in mem if x == "-")
        largest, cur = 0, 0
        for x in mem:
            cur = cur + 1 if x == "-" else 0
            largest = max(largest, cur)
        print(f"  before BIG: freeBlocks={free} largestFree={largest} "
              f"frag={1 - largest / free:.3f} mem={' '.join(mem)}")


if __name__ == "__main__":
    main()
