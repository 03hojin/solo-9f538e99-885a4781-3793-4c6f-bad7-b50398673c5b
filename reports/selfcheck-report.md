# 内衬釜排程项目 · 自测验证报告

- 生成时间：2026-12-10 09:39:38
- 结论：**全部通过 ✅**（38/38 项检查）
- 参考算例：G=75；温度容差 ±0.5℃，时间容差 ±0.03；能量残差阈值 1e-07；RSS 限 32768 KiB

## 检查明细
- [PASS] demo 叙事 JSON 可解析且 G=75 — G=75
- [PASS] cold_big 64格峰值 107.097 ≈ 参考 107.1 (±0.5) — 实测 107.0966721
- [PASS] cold_big 判定=locked — accepted=False
- [PASS] cold_big 32格 能量残差 1.74e-13 ≤ 1e-07 — residual=1.740829703e-13
- [PASS] cold_big 64格 能量残差 2.20e-13 ≤ 1e-07 — residual=2.202682481e-13
- [PASS] mild 64格峰值 63.748 ≈ 参考 63.8 (±0.5) — 实测 63.74794681
- [PASS] mild 判定=accepted — accepted=True
- [PASS] mild 32格 能量残差 2.84e-14 ≤ 1e-07 — residual=2.842170943e-14
- [PASS] mild 64格 能量残差 1.42e-14 ≤ 1e-07 — residual=1.421085472e-14
- [PASS] warm_big 64格峰值 70.993 ≈ 参考 71.0 (±0.5) — 实测 70.99332598
- [PASS] warm_big 判定=accepted — accepted=True
- [PASS] warm_big 32格 能量残差 3.55e-14 ≤ 1e-07 — residual=3.552713679e-14
- [PASS] warm_big 64格 能量残差 1.07e-14 ≤ 1e-07 — residual=1.065814104e-14
- [PASS] warm_big 末温 max 206.62 ≈ 206.6 — 实测 206.6223121
- [PASS] warm_big 末温 min 160.42 ≈ 160.4 — 实测 160.4216029

| 工步 | 64峰值 | 32峰值 | 末温max(64) | 末温min(64) | 能量残差 | 判定 |
| --- | --- | --- | --- | --- | --- | --- |
| cold_big | 107.097 | 107.102 | 196.79 | 138.64 | 2.20e-13 | locked |
| mild | 63.748 | 63.751 | 120.71 | 80.75 | 1.42e-14 | accepted |
| warm_big | 70.993 | 71.003 | 206.62 | 160.42 | 1.07e-14 | accepted |

- [PASS] demo 缓冷可行 — feasible=True
- [PASS] demo 最小 s=0.8148 ≈ 0.815 (±0.03) — 实测 s=0.8148193359
- [PASS] demo 总长=2.5635 ≈ 2.563 (±0.03) — 实测 total=2.563463935
- [PASS] demo 所得峰值约束激活 (≤G+0.05) — peak=74.9957903
- [PASS] demo 进程峰值 RSS 3140 KiB ≤ 32768 — RSS=3140
- [PASS] 跨进程 A 冷釜直推 rc=2(闭锁) 且 peak≈107.1 — rc=2 peak=107.097 saved=False
- [PASS] 跨进程 B 预热 rc=0 且已保存 — rc=0 peak=63.748
- [PASS] 跨进程 C 强推 rc=0，数值复现 71.0/206.6/160.4 — peak=70.993 tmax=206.62 tmin=160.42
- [PASS] 重启保留：新进程加载状态后缓冷 s/total 与 demo 一致且贴参考 — s=0.8148 total=2.5635
- [PASS] 坏参拒绝 bad-tau0.json rc=3 — 工步时长 τ 必须 ∈ (0,10]
- [PASS] 坏参拒绝 bad-tau11.json rc=3 — 工步时长 τ 必须 ∈ (0,10]
- [PASS] 坏参拒绝 bad-u-high.json rc=3 — z≥0.5 段釜温 uHigh 必须 ∈ [20,300]
- [PASS] 坏参拒绝 bad-u-low.json rc=3 — z<0.5 段釜温 uLow 必须 ∈ [20,300]
- [PASS] 坏参拒绝 bad-u19.json rc=3 — z<0.5 段釜温 uLow 必须 ∈ [20,300]
- [PASS] 超限 (300,300,10) rc=2 闭锁且未保存 — peak=110.52
- [PASS] 坏参/超限后状态文件校验和不变（保原态） — /tmp/solo-check.fuuAv3E3/data/vessel-64.bin: OK | state64.bin: OK (checksum unchanged after bad/locked attempts) | 
- [PASS] 台架直链 C++ 测试进程 RSS 2860 KiB ≤ 32768 — RSS_KB=2860 (limit 32768)
- [PASS] 台架直链 bench_link 全部断言通过 — BENCH_LINK_PASS
- [PASS] 排程页静态资源可由 server 提供（含标题）
- [PASS] HTTP /api/step 预热被接受 — peak=63.748
- [PASS] HTTP /api/step 接续强推复现 71.0/206.6/160.4 — peak=70.993 tmax=206.62 tmin=160.42
- [PASS] HTTP /api/cool（快速迭代）返回可行方案且数值合理 — s=0.938 total=2.640 peak=73.53
- [PASS] HTTP /api/state 显示会话已存 2 工步（重启卷持久化接口就绪） — steps=2

## 复现命令

```bash
make -j2
./build/reactor-cli demo            # 人类可读全链条
./build/reactor-cli demo --json    # 机器可读
scripts/selfcheck.sh --out /tmp/solo-check.XXXXXX
docker compose up --build          # 排程页 http://localhost:8080
```
