# -*- coding: utf-8 -*-
"""随机差分测试：用 Python 模型生成随机操作序列，对照两个实现程序的输出。

先编译两个实现（Windows 下可执行文件带 .exe 后缀）：
    g++ -std=c++17 -O2 -o contig ContiguousKV/ContiguousKV.cpp ContiguousKV/main.cpp
    g++ -std=c++17 -O2 -o paged  PagedKV/PagedKV.cpp  PagedKV/main.cpp

运行：
    python tests/oracle_test.py --contig ./contig --paged ./paged
"""

import argparse
import random
import subprocess
import sys


def ceil_div(a, b):
    return (a - 1) // b + 1


class Model:
    """按题目规则实现的参考模型：contig 为连续分配，paged 为分页式分配。"""

    def __init__(self, n, s, mode):
        self.n, self.s, self.mode = n, s, mode
        self.owner = [""] * n
        self.used = [0] * n
        self.reqs = {}

    def alloc(self, rid, cnt):
        if rid in self.reqs or cnt <= 0:
            return False
        need = ceil_div(cnt, self.s)
        if need > self.n:
            return False
        if self.mode == "contig":
            start, run, idxs = None, 0, None
            for k in range(self.n):
                if not self.owner[k]:
                    if run == 0:
                        start = k
                    run += 1
                    if run == need:
                        idxs = list(range(start, start + need))
                        break
                else:
                    run = 0
            if idxs is None:
                return False
        else:
            free = [k for k in range(self.n) if not self.owner[k]]
            if len(free) < need:
                return False
            idxs = free[:need]
        rem = cnt
        for k in idxs:
            self.owner[k] = rid
            self.used[k] = min(rem, self.s)
            rem -= self.used[k]
        self.reqs[rid] = [cnt, idxs]
        return True

    def append(self, rid, cnt):
        if rid not in self.reqs or cnt <= 0:
            return False
        tok, idxs = self.reqs[rid]
        tail = idxs[-1]
        tail_free = self.s - self.used[tail]
        if cnt <= tail_free:
            self.used[tail] += cnt
            self.reqs[rid][0] += cnt
            return True
        extra = cnt - tail_free
        need = ceil_div(extra, self.s)
        if self.mode == "contig":
            if need > self.n - tail - 1:
                return False
            new_idx = list(range(tail + 1, tail + 1 + need))
            if any(self.owner[k] for k in new_idx):
                return False
        else:
            free = [k for k in range(self.n) if not self.owner[k]]
            if len(free) < need:
                return False
            new_idx = free[:need]
        self.used[tail] = self.s
        rem = extra
        for k in new_idx:
            self.owner[k] = rid
            self.used[k] = min(rem, self.s)
            rem -= self.used[k]
        idxs.extend(new_idx)
        self.reqs[rid][0] += cnt
        return True

    def free(self, rid):
        if rid not in self.reqs:
            return False
        for k in self.reqs[rid][1]:
            self.owner[k] = ""
            self.used[k] = 0
        del self.reqs[rid]
        return True

    def run(self, ops):
        out = []
        for op in ops:
            p = op.split()
            if p[0] == "ALLOC":
                out.append("OK" if self.alloc(p[1], int(p[2])) else "FAIL")
            elif p[0] == "APPEND":
                out.append("OK" if self.append(p[1], int(p[2])) else "FAIL")
            elif p[0] == "FREE":
                out.append("OK" if self.free(p[1]) else "FAIL")
            elif p[0] == "LOOKUP":
                if p[1] in self.reqs:
                    out.append(f"FOUND {self.reqs[p[1]][0]} {len(self.reqs[p[1]][1])}")
                else:
                    out.append("NOT FOUND")
            elif p[0] == "REQUEST":
                if p[1] in self.reqs:
                    tok, idxs = self.reqs[p[1]]
                    out.append(f"{tok} {len(idxs)} " + " ".join(map(str, idxs)))
                else:
                    out.append("NOT FOUND")
            elif p[0] == "MEMORY":
                out.append(" ".join(x if x else "-" for x in self.owner))
        return out


def hash31(s):
    h = 0
    for ch in s.encode():
        h = h * 31 + ch
    return h


def collision_pair(bucket):
    """找一对在同一桶内碰撞的 ID（按实现中的 31 倍滚动哈希），用于构造冲突用例。"""
    seen = {}
    cand = [f"{a}{b}" for a in "ABCDEFGH" for b in "0123456789"] + list("ABCDEFGHIJKLMNOP")
    for c in cand:
        b = hash31(c) % bucket
        if b in seen and seen[b] != c:
            return [seen[b], c]
        seen[b] = c
    return []


def run_binary(path, n, s, ops):
    inp = f"{n} {s} {len(ops)}\n" + "\n".join(ops) + "\n"
    r = subprocess.run([path], input=inp, capture_output=True, text=True)
    if r.returncode != 0:
        print("BINFAIL", path, r.returncode, r.stderr)
        sys.exit(1)
    return r.stdout.replace("\r\n", "\n").strip("\n").split("\n") if ops else []


EDGE_OPS = [
    "ALLOC A 8", "ALLOC A 8", "ALLOC B 0", "APPEND Z 1", "FREE Z", "LOOKUP Z",
    "APPEND A 4", "REQUEST A", "APPEND A 1", "ALLOC B 4", "APPEND A 1",
    "FREE B", "APPEND A 1", "REQUEST A", "MEMORY", "FREE A", "ALLOC A 1",
    "REQUEST A", "LOOKUP A", "APPEND A 0", "ALLOC C 100", "MEMORY",
]


def gen_ops(rng):
    n = rng.randint(1, 12)
    s = rng.randint(1, 5)
    pool = ["R0", "R1", "R2", "R3", "R4", "R5", "A", "B"] + collision_pair(n)
    ops = []
    for _ in range(rng.randint(50, 250)):
        r = rng.random()
        rid = rng.choice(pool)
        if r < 0.30:
            ops.append(f"ALLOC {rid} {rng.choice([0, 1, 2, 3, 4, 5, 8, 13, 20])}")
        elif r < 0.55:
            ops.append(f"APPEND {rid} {rng.choice([0, 1, 2, 3, 4, 6, 9, 15])}")
        elif r < 0.70:
            ops.append(f"FREE {rid}")
        elif r < 0.80:
            ops.append(f"LOOKUP {rid}")
        elif r < 0.90:
            ops.append(f"REQUEST {rid}")
        else:
            ops.append("MEMORY")
    return n, s, ops


def main():
    ap = argparse.ArgumentParser(description="随机差分测试（Python 模型对照两个实现）")
    ap.add_argument("--contig", default="contig", help="ContiguousKV 可执行文件路径")
    ap.add_argument("--paged", default="paged", help="PagedKV 可执行文件路径")
    ap.add_argument("--seeds", type=int, default=300, help="随机种子个数（默认 300）")
    args = ap.parse_args()

    trials = 0
    total_ops = 0
    for seed in range(args.seeds):
        if seed == 0:
            n, s, ops = 4, 4, EDGE_OPS
        else:
            rng = random.Random(1000 + seed)
            n, s, ops = gen_ops(rng)
        for mode, path in [("contig", args.contig), ("paged", args.paged)]:
            expected = Model(n, s, mode).run(ops)
            got = run_binary(path, n, s, ops)
            if got != expected:
                print(f"MISMATCH seed={seed} mode={mode} N={n} S={s}")
                for j, (a, b) in enumerate(zip(expected, got)):
                    if a != b:
                        print("op", j, ops[j], "expected", a, "got", b)
                        break
                print("input:")
                print(f"{n} {s} {len(ops)}")
                print("\n".join(ops))
                sys.exit(1)
            trials += 1
            total_ops += len(ops)
    print(f"ORACLE_PASS trials={trials} total_ops={total_ops}")


if __name__ == "__main__":
    main()
