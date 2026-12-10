#!/usr/bin/env python3
"""check_reference.py — 校验 reactor 项目自测产物是否满足题给 G=75 参考算例与硬指标。

用法:
  python3 -I scripts/check_reference.py \
    --sample samples/narrative-g75.json \
    --demo /tmp/.../cases/demo.json \
    --seq-dir /tmp/.../cases \
    --report reports/selfcheck-report.md \
    --out-json /tmp/.../check.json

仅用标准库；所有数值容差来自 samples/narrative-g75.json（温度 ±0.5，时间 ±0.03）。
"""
import argparse
import json
import os
import sys
from datetime import datetime


def load(path):
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


class Report:
    def __init__(self):
        self.lines = []
        self.checks = []  # (name, ok, detail)

    def check(self, name, ok, detail=""):
        self.checks.append((name, bool(ok), detail))
        mark = "PASS" if ok else "FAIL"
        self.lines.append(f"- [{mark}] {name}" + (f" — {detail}" if detail else ""))
        print(f"[{mark}] {name} {detail}")

    def table(self, headers, rows):
        self.lines.append("")
        self.lines.append("| " + " | ".join(headers) + " |")
        self.lines.append("| " + " | ".join(["---"] * len(headers)) + " |")
        for r in rows:
            self.lines.append("| " + " | ".join(str(x) for x in r) + " |")
        self.lines.append("")

    @property
    def ok(self):
        return all(c[1] for c in self.checks)


def near(a, b, tol):
    return isinstance(a, (int, float)) and abs(a - b) <= tol


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sample", required=True)
    ap.add_argument("--demo", required=True)
    ap.add_argument("--seq-dir", default=None)
    ap.add_argument("--report", required=True)
    ap.add_argument("--out-json", default=None)
    args = ap.parse_args()

    sample = load(args.sample)
    g = sample["global"]
    t_tol = g["temperature_tolerance"]
    tme_tol = g["time_tolerance"]
    e_max = g["energy_residual_max"]
    rss_max = g["rss_limit_kib"]
    rep = Report()

    demo = load(args.demo)
    rep.check("demo 叙事 JSON 可解析且 G=75", near(demo.get("G"), 75.0, 1e-9),
              f"G={demo.get('G')}")

    case_map = {c["key"]: c for c in sample["cases"]}
    demo_map = {"cold_big": demo.get("cold_big", {}),
                "mild": demo.get("mild", {}),
                "warm_big": demo.get("warm_big", {})}
    table_rows = []
    for key, sc in case_map.items():
        dc = demo_map.get(key, {})
        fine = dc.get("fine", {})
        coarse = dc.get("coarse", {})
        pk = fine.get("peak_abs")
        exp_pk = sc["expected_peak_abs"]
        rep.check(f"{key} 64格峰值 {pk:.3f} ≈ 参考 {exp_pk} (±{t_tol})" if pk is not None else f"{key} 缺 fine 报告",
                  near(pk, exp_pk, t_tol), f"实测 {pk}")
        rep.check(f"{key} 判定={sc['expected_decision']}",
                  (dc.get("accepted") is True and sc["expected_decision"] == "accepted") or
                  (dc.get("accepted") is False and sc["expected_decision"] == "locked"),
                  f"accepted={dc.get('accepted')}")
        for grid, rpt in ((32, coarse), (64, fine)):
            res = rpt.get("energy_residual", 1e9)
            rep.check(f"{key} {grid}格 能量残差 {res:.2e} ≤ {e_max:g}", res <= e_max,
                      f"residual={res}")
        if "expected_t_max" in sc:
            rep.check(f"warm_big 末温 max {fine.get('t_max'):.2f} ≈ {sc['expected_t_max']}",
                      near(fine.get("t_max"), sc["expected_t_max"], t_tol),
                      f"实测 {fine.get('t_max')}")
            rep.check(f"warm_big 末温 min {fine.get('t_min'):.2f} ≈ {sc['expected_t_min']}",
                      near(fine.get("t_min"), sc["expected_t_min"], t_tol),
                      f"实测 {fine.get('t_min')}")
        table_rows.append([
            key, f"{fine.get('peak_abs'):.3f}", f"{coarse.get('peak_abs'):.3f}",
            f"{fine.get('t_max'):.2f}", f"{fine.get('t_min'):.2f}",
            f"{fine.get('energy_residual'):.2e}",
            "accepted" if dc.get("accepted") else "locked",
        ])
    rep.table(["工步", "64峰值", "32峰值", "末温max(64)", "末温min(64)", "能量残差", "判定"], table_rows)

    cool = demo.get("cool", {})
    cc = sample["cooling"]
    rep.check("demo 缓冷可行", cool.get("feasible") is True, f"feasible={cool.get('feasible')}")
    rep.check(f"demo 最小 s={cool.get('s'):.4f} ≈ {cc['expected_s']} (±{tme_tol})",
              near(cool.get("s"), cc["expected_s"], tme_tol), f"实测 s={cool.get('s')}")
    rep.check(f"demo 总长={cool.get('total'):.4f} ≈ {cc['expected_total']} (±{tme_tol})",
              near(cool.get("total"), cc["expected_total"], tme_tol), f"实测 total={cool.get('total')}")
    rep.check("demo 所得峰值约束激活 (≤G+0.05)", cool.get("peak_at_s", 1e9) <= cc["G"] + 0.05,
              f"peak={cool.get('peak_at_s')}")
    rep.check(f"demo 进程峰值 RSS {demo.get('max_rss_kb'):.0f} KiB ≤ {rss_max}",
              (demo.get("max_rss_kb") or 1e9) <= rss_max, f"RSS={demo.get('max_rss_kb')}")

    # ---- 跨进程持久化序列（CLI 子命令，独立进程 + 状态文件）----
    if args.seq_dir and os.path.isdir(args.seq_dir):
        def seq(name):
            p = os.path.join(args.seq_dir, name)
            return load(p) if os.path.exists(p) else None

        a = seq("a-cold-big.json")
        if a:
            rep.check("跨进程 A 冷釜直推 rc=2(闭锁) 且 peak≈107.1",
                      a.get("rc") == 2 and near(a["report"]["peak_abs"], 107.1, t_tol),
                      f"rc={a.get('rc')} peak={a['report']['peak_abs']:.3f} saved={a.get('saved')}")
        mild = seq("mild.json")
        if mild:
            rep.check("跨进程 B 预热 rc=0 且已保存",
                      mild.get("rc") == 0 and mild.get("saved") is True and
                      near(mild["report"]["peak_abs"], 63.8, t_tol),
                      f"rc={mild.get('rc')} peak={mild['report']['peak_abs']:.3f}")
        big = seq("big.json")
        if big:
            r = big["report"]
            rep.check("跨进程 C 强推 rc=0，数值复现 71.0/206.6/160.4",
                      big.get("rc") == 0 and
                      near(r["peak_abs"], 71.0, t_tol) and
                      near(r["t_max"], 206.6, t_tol) and
                      near(r["t_min"], 160.4, t_tol),
                      f"peak={r['peak_abs']:.3f} tmax={r['t_max']:.2f} tmin={r['t_min']:.2f}")
        coolf = seq("cool.json")
        if coolf:
            rep.check("重启保留：新进程加载状态后缓冷 s/total 与 demo 一致且贴参考",
                      coolf.get("rc") == 0 and coolf.get("feasible") == 1 and
                      near(coolf.get("s"), cc["expected_s"], tme_tol) and
                      near(coolf.get("total"), cc["expected_total"], tme_tol),
                      f"s={coolf.get('s'):.4f} total={coolf.get('total'):.4f}")
        # 坏参逐个拒绝
        bad_files = sorted(f for f in os.listdir(args.seq_dir) if f.startswith("bad-") and f.endswith(".json"))
        for bf in bad_files:
            bj = load(os.path.join(args.seq_dir, bf))
            rep.check(f"坏参拒绝 {bf} rc=3", bj.get("rc") == 3 and bj.get("decision") == "bad_param",
                      bj.get("report", {}).get("error", ""))
        lock2 = seq("lock2.json")
        if lock2:
            rep.check("超限 (300,300,10) rc=2 闭锁且未保存",
                      lock2.get("rc") == 2 and lock2.get("decision") == "locked" and
                      lock2.get("saved") is False,
                      f"peak={lock2['report']['peak_abs']:.2f}")
        integ = os.path.join(args.seq_dir, "state-integrity.txt")
        if os.path.exists(integ):
            txt = open(integ, encoding="utf-8").read()
            ok_lines = [ln for ln in txt.splitlines() if "OK" in ln]
            bad_lines = [ln for ln in txt.splitlines() if "FAILED" in ln or "No such" in ln]
            rep.check("坏参/超限后状态文件校验和不变（保原态）",
                      bool(ok_lines) and not bad_lines, txt.replace("\n", " | ")[:200])
        bench_log = os.path.join(args.seq_dir, "bench-link.log")
        if os.path.exists(bench_log):
            log = open(bench_log, encoding="utf-8", errors="replace").read()
            rss_line = [ln for ln in log.splitlines() if "RSS_KB" in ln]
            if rss_line:
                try:
                    rss = float(rss_line[-1].split("RSS_KB=")[1].split()[0])
                    rep.check(f"台架直链 C++ 测试进程 RSS {rss:.0f} KiB ≤ {rss_max}", rss <= rss_max, rss_line[-1])
                except Exception:
                    pass
            rep.check("台架直链 bench_link 全部断言通过", "BENCH_LINK_PASS" in log,
                      log.strip().splitlines()[-1] if log.strip() else "empty")
        # 服务端冒烟
        idx = os.path.join(args.seq_dir, "index.html")
        if os.path.exists(idx):
            html = open(idx, encoding="utf-8", errors="replace").read()
            rep.check("排程页静态资源可由 server 提供（含标题）", "内衬釜" in html and "app.js" in html)
        sm = seq("srv-mild.json")
        if sm:
            rep.check("HTTP /api/step 预热被接受", sm.get("accepted") is True and
                       near(sm["fine"]["peak_abs"], 63.8, t_tol),
                       f"peak={sm['fine']['peak_abs']:.3f}")
        sb = seq("srv-big.json")
        if sb:
            rep.check("HTTP /api/step 接续强推复现 71.0/206.6/160.4",
                      sb.get("accepted") is True and
                      near(sb["fine"]["peak_abs"], 71.0, t_tol) and
                      near(sb["fine"]["t_max"], 206.6, t_tol) and
                      near(sb["fine"]["t_min"], 160.4, t_tol),
                      f"peak={sb['fine']['peak_abs']:.3f} tmax={sb['fine']['t_max']:.2f} tmin={sb['fine']['t_min']:.2f}")
        sc = seq("srv-cool.json")
        if sc:
            c2 = sc.get("cool", {})
            rep.check("HTTP /api/cool（快速迭代）返回可行方案且数值合理",
                       c2.get("feasible") is True and 0 < c2.get("s", -1) <= 10 and
                       c2.get("total", 0) > 0 and c2.get("peak_at_s", 1e9) <= 75 + 1.0,
                       f"s={c2.get('s'):.3f} total={c2.get('total'):.3f} peak={c2.get('peak_at_s'):.2f}")
        ss = seq("srv-state.json")
        if ss:
            rep.check("HTTP /api/state 显示会话已存 2 工步（重启卷持久化接口就绪）",
                      ss.get("fine", {}).get("steps") == 2, f"steps={ss.get('fine',{}).get('steps')}")

    # ---- 写报告 ----
    os.makedirs(os.path.dirname(os.path.abspath(args.report)), exist_ok=True)
    now = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    passed = sum(1 for _, ok, _ in rep.checks if ok)
    total = len(rep.checks)
    md = []
    md.append("# 内衬釜排程项目 · 自测验证报告")
    md.append("")
    md.append(f"- 生成时间：{now}")
    md.append(f"- 结论：**{'全部通过 ✅' if rep.ok else '存在失败 ❌'}**（{passed}/{total} 项检查）")
    md.append(f"- 参考算例：G=75；温度容差 ±{t_tol}℃，时间容差 ±{tme_tol}；能量残差阈值 {e_max:g}；RSS 限 {rss_max} KiB")
    md.append("")
    md.append("## 检查明细")
    md.extend(rep.lines)
    md.append("")
    md.append("## 复现命令")
    md.append("")
    md.append("```bash")
    md.append("make -j2")
    md.append("./build/reactor-cli demo            # 人类可读全链条")
    md.append("./build/reactor-cli demo --json    # 机器可读")
    md.append("scripts/selfcheck.sh --out /tmp/solo-check.XXXXXX")
    md.append("docker compose up --build          # 排程页 http://localhost:8080")
    md.append("```")
    with open(args.report, "w", encoding="utf-8") as f:
        f.write("\n".join(md) + "\n")
    if args.out_json:
        with open(args.out_json, "w", encoding="utf-8") as f:
            json.dump({"ok": rep.ok, "passed": passed, "total": total,
                       "checks": [{"name": n, "ok": o, "detail": d} for n, o, d in rep.checks]},
                      f, ensure_ascii=False, indent=2)
    print(f"\n报告已写入 {args.report}")
    print(f"结果: {passed}/{total} passed, overall={rep.ok}")
    return 0 if rep.ok else 1


if __name__ == "__main__":
    sys.exit(main())
