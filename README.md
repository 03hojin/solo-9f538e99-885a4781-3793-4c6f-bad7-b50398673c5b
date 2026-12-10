# 内衬釜升降温排程台 · 工步把关与缓冷求解（GSB solo-baseline）

面向「内衬釜筒壁升降温过猛易裂壁」的工艺排程交付物：

- **直链 C++17 热工核心库**（有限体积法，32×32 / 64×64 双网格，含 C ABI 与静态库，台架可直接链接；进程峰值 RSS ≈ 3 MiB，远低于 32 MiB 限）；
- **排程页**（原生 HTML/JS + 零依赖 C++ HTTP 服务，直接链接核心库），支持工步录入、双格峰值/末温报告、超限与坏参事务性闭锁、细格新温持久化（重启保留）、最小缓冷 s 与总长求解、图表与题给 G=75 算例一键复现；
- **Docker Compose** 一键启动；
- **端到端自测脚本** `scripts/selfcheck.sh`（支持 `--out DIR`，默认私有 `mktemp -d /tmp/solo-check.XXXXXXXX`，用完清理）与 38 项参考数值/守恒/内存/HTTP/UI 校验。

题给 G=75 链条的实测复现（64×64，默认参数）：

| 环节 | 题给参考 | 本项目实测 | 容差 |
|---|---:|---:|---:|
| 冷釜直推 (230,180,2.5) 同 z 内外温差峰值 | 107.1 → 闭锁 | **107.097** → rc=2 闭锁保原态 | ±0.5 ℃ |
| 预热 (145,115,2) 峰值 | 63.8 通过 | **63.748** 接受存温 | ±0.5 ℃ |
| 接续强推 (230,180,2.5) 峰值 | 71.0 | **70.993** | ±0.5 ℃ |
| 接续后末温极值 max / min | 206.6 / 160.4 | **206.622 / 160.422** | ±0.5 ℃ |
| 缓冷最小 s | 0.815 | **0.8148** | ±0.03 |
| 缓冷总长（s+保持至全壁≤80） | 2.563 | **2.5635** | ±0.03 |
| 蓄热−入热能量差 | ≤ 1e-7 | **1e-13 ~ 1e-14**（双格各工步） | 1e-7 |
| 核心/台架进程峰值 RSS | ≤ 32 MiB | **≈ 2.9–3.9 MiB** | — |

---

## 1. 数学模型与数值口径

筒壁区域 `(r,z) ∈ [0.2,0.6] × [0,1]`，初温 `T(r,z,0)=20`：

```
T_t = 0.1 · ( r⁻¹ (r T_r)_r + T_zz )
```

边界：

- 顶 `z=0`、底 `z=1`、外壁 `r=0.6` 绝热：`T_z=0`、`T_r(r=0.6)=0`；
- 内壁 `r=0.2` 对流：`−T_r = 8·(u(z,t) − T)`；
- 工步内 `u` 按 `z=0.5` 分段常数：`uLow`（z<0.5）、`uHigh`（z≥0.5），区间 `u∈[20,300]`，时长 `τ∈(0,10]`；
- 缓冷时 `u(t)` 对全壁统一：自**当前内壁最高温** `u0` 起，在 `s∈[0,10]` 内线性降至 20，随后保持 `u=20` 直到全壁最高温 ≤ 80。

离散：

- 均匀 **cell-centered 有限体积**，`n×n` 控制体（n=32 或 64），体积权 `V_ij = r_i·dr·dz`；
- 内部面中心差分；内壁 Robin 用首控制体中心（距面 `dr/2`）与壁面温度对消：
  `T_s = (T_0 + (h·dr/2)·u)/(1 + h·dr/2)`，面梯度 `T_r|r=a = h·(T_0−u)/(1+h·dr/2)`；外壁/顶底零通量；
- 时间显式 Euler，`dt = cfl / λ_max`，`λ_max = 2α(1/dr²+1/dz²)`，工步 cfl=0.20、缓冷搜索 cfl=0.35（稳定且时间误差可忽略），子步数按 τ 精确整除；
- **能量守恒严格望远镜**：更新采用同一套保守面通量，离散恒等式
  `Σ r_i dr dz ΔT = Σ dt·dz·α·a·h/(1+h dr/2)·(u−T_{0,j})`，
  报告的 `energy_residual = |ΔE − Q_in|` 仅余浮点舍入（实测 ≤ 2.2e-13），满足题设 `≤1e-7`；
- 指标口径：
  - 「全程同 z 内外温差峰值」= 所有子步、所有 z 列上 `|T_inner_surface(z,t) − T_outer(z,t)|` 的最大值（缓冷冷却冲击为内壁偏冷，故取绝对值；加热段正峰与之同口径）；
  - 「末温极值」= 末刻全场（控制体中心 + 重构内壁面 + 外壁面）`T_max/T_min`；参考链条的 206.6 对应内壁面最大值、160.4 对应外-顶角控制体最小值，与参考实现一致；
- 缓冷最小 s：以 `G` 为约束对 `s∈[0,10]` 二分（默认 14 次，区间分辨率 ~6e-4），先验证 `s=10` 可行，否则报「无解」；返回最靠近阈值的可行上界 `s*` 及其总长（到 `wallMax≤80` 的时刻），并记录搜索曲线与时间轨迹供页面绘图。

## 2. 目录结构

```
/workspace
├── Makefile                 # 构建 libreactor_core.a/.so、reactor-cli、reactor-server、bench_link
├── Dockerfile               # 多阶段：gcc:12 构建 -> debian:bookworm-slim 运行（静态 libstdc++）
├── docker-compose.yml       # 一键起排程页 :8080，命名卷 reactor-data 持久化温场
├── include/reactor/
│   ├── engine.hpp           # C++17 核心 API（reactor::Vessel / 报告 / 叙事）
│   └── reactor.h            # C ABI（台架直接链接用）
├── src/
│   ├── reactor.cpp          # FV 求解器、事务工步、缓冷二分、持久化、参考叙事
│   ├── reactor_c_api.cpp    # C ABI 包装
│   ├── json.hpp             # 极简 JSON 解析/序列化（无第三方依赖）
│   ├── api_json.hpp         # 报告 JSON 序列化（CLI/服务共用）
│   ├── cli.cpp              # reactor-cli：demo/step/cool/info/version
│   └── server.cpp           # 零依赖 POSIX HTTP 服务 + 静态排程页 + JSON API
├── web/                     # index.html / app.js / styles.css（原生，无 CDN）
├── tests/bench_link.cpp     # 台架直链静态库的 21 项断言（G=75 全链条 + 内存）
├── scripts/
│   ├── selfcheck.sh         # 端到端自测（--out/--port/--no-build/--keep）
│   └── check_reference.py   # 容差/守恒/持久化/HTTP/UI 校验并出 Markdown 报告
├── samples/narrative-g75.json  # 题给参考算例与容差（校验唯一事实源）
└── reports/selfcheck-report.md # 最近一次自测报告（38/38 通过）
```

## 3. 构建与台架直链

```bash
make -j2 all bench          # 产出 build/libreactor_core.a(.so)、reactor-cli、reactor-server、bench_link
```

外部 C/C++ 台架直接链接静态库并包含 C 头即可（无需 Python/Node）：

```bash
g++ -std=c++17 -O2 -Iinclude your_bench.cpp build/libreactor_core.a -pthread -o your_bench
```

C ABI 关键调用：`reactor_engine_create(64)` → `reactor_submit_step(eng, G, uLow, uHigh, tau, &rep)`
（返回 `0` 接受存温 / `2` 超限闭锁 / `3` 坏参 / `-1` 参数错误；引擎状态事务性保持）→
`reactor_cool(eng, G, &cool)` → `reactor_save/load`。完整可运行示例见 `tests/bench_link.cpp`：

```bash
make bench && ./build/bench_link     # 21 项断言，末尾打印 BENCH_LINK_PASS 与 RSS_KB
```

内存：64×64 状态与工作数组各约 32 KiB；`bench_link` 跑完含两次缓冷搜索的全链条，`getrusage` 峰值 RSS ≈ 3.0 MiB（`/proc/<pid>/status VmHWM` 同量级），满足 32 MiB 限。

## 4. 启动排程页

### Docker Compose（推荐，题设方式）

```bash
docker compose up --build        # 浏览器打开 http://localhost:8080
# 自定义宿主端口：REACTOR_PORT=18080 docker compose up --build
```

- 服务容器内 `reactor-server` 直接链接核心静态库，托管 `web/` 并提供 API；
- 温场与 G 设置写入命名卷 `reactor-data`（容器重启/重建后 `vessel-64.bin`/`vessel-32.bin` 保留，即「重启保留」）；
- 镜像运行阶段为 `debian:bookworm-slim`，核心库与 `libstdc++/libgcc` 静态链接，仅依赖 libc/libm。

### 本机直接运行（无 Docker 时）

```bash
make -j2 all
./build/reactor-server --port 8080 --web ./web --data ./data
# 或环境变量 PORT / WEB_DIR / DATA_DIR
```

页面功能：

1. 顶部状态条显示当前 G、釜体状态（冷釜/已存温与末温范围）、已存工步数、API 状态；
2. 「① G 与复位」：G∈(0,200] 可改可应用；复位按钮清空双格温场与持久化文件；
3. 「② 录入工步」：两段 u 与 τ 前端+后端双重区间校验；提交后结果表列出 **32×32 与 64×64** 的峰值/峰值时刻/末温 max/min/内壁最高/能量残差/子步耗时与 RSS；绿色=达标、红色=超限；横幅给出接受或闭锁原因；
4. 「③ 缓冷」：基于当前已存 64 格温场计算 `s*`、总长、峰值、u0，并绘制「峰值–s 曲线（含 G 线与最优点）」和「u(t)/全壁最高温轨迹（含 80℃ 线）」；无解时给出明确报告；
5. 「参考算例一键复现」：在独立冷釜上跑题给 G=75 全链条（不污染当前会话），逐项对照参考值；
6. 工步流水表记录本会话每次提交的参数、双格峰值与判定。

## 5. HTTP API

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/`、`/app.js`、`/styles.css` | 排程页静态资源（白名单，防路径穿越） |
| GET | `/api/health` | 健康检查与库版本 |
| GET | `/api/state` | 双格状态、G、历史、进程 RSS |
| POST | `/api/reset` | 复位冷釜并删除持久化状态 |
| POST | `/api/step` | `{G,uLow,uHigh,tau}`；双格副本演算，细格达标才提交落盘，否则闭锁保原态 |
| POST | `/api/cool` | `{G, iters?}`；返回 `{feasible,s,total,peak_at_s,u0,search,trajectory}` |
| POST/GET | `/api/demo` | 独立冷釜复现 G=75 参考叙事（约 12 s） |

示例：

```bash
curl -s localhost:8080/api/step -H 'Content-Type: application/json' \
  -d '{"G":75,"uLow":145,"uHigh":115,"tau":2}' | python3 -m json.tool
curl -s localhost:8080/api/cool -H 'Content-Type: application/json' -d '{"G":75}'
```

## 6. 命令行

```bash
./build/reactor-cli demo --json                       # 全链条人类可读 / JSON
./build/reactor-cli step --state /tmp/v64.bin --grid 64 \
     --ulo 145 --uhi 115 --tau 2 --G 75 --json        # 事务工步（rc: 0/2/3）
./build/reactor-cli cool --state /tmp/v64.bin --G 75 --json
./build/reactor-cli info --state /tmp/v64.bin --json
```

`step` 仅在接受时写状态文件；跨进程用同一 `--state` 即可验证重启保留（自测已覆盖：新进程缓冷结果与单进程完全一致 `s=0.8148 / total=2.5635`）。

## 7. 自测与验证结果

```bash
scripts/selfcheck.sh                      # 默认 mktemp -d /tmp/solo-check.XXXXXXXX，结束清理
scripts/selfcheck.sh --out ./check-out    # 保留逐例 JSON/日志到指定目录
scripts/selfcheck.sh --port 18080 --keep  # 指定端口并保留临时目录
```

自测依次：干净增量构建 → `bench_link` 21 项直链断言 → `demo --json` 参考数值 →
跨进程五步序列 + 5 个坏参 + 1 个超限 + 状态文件校验和不变 → 启动 server 做静态/API 冒烟 →
`scripts/check_reference.py` 按 `samples/narrative-g75.json` 的容差逐项判定并写
`reports/selfcheck-report.md` 与 `check.json`。

最近一次结果：**38/38 PASS**（报告见 `reports/selfcheck-report.md`）。
此外用 jsdom 24 加载真实页面并点击完整流程（预热→强推→缓冷→一键复现），
`UI_SMOKE_PASS`，无未捕获 JS 错误，面板数值与参考一致；脚本保存在
`tests/ui_smoke.js`（可选：在私有目录 `npm i jsdom@24` 后
`NODE_PATH=<dir>/node_modules node tests/ui_smoke.js`，默认对接 127.0.0.1:18080，可用 `UI_BASE` 覆盖）。

> 说明：本开发容器未安装 Docker 守护进程，因此未在本机实际执行 `docker compose up`；
> 已验证 Makefile 全量构建、Dockerfile 所用的 `-static-libstdc++ -static-libgcc` 链接产物
> 仅依赖 libc/libm 并可直接运行、server 全 API 与页面 DOM 流程。Dockerfile/compose 为标准写法，
> 在带 Docker 的评测环境中可直接构建启动。

## 8. 行为约定与边界

- **参数坏**（u 越界、τ≤0 或 >10、非有限数、G∉(0,200]）：返回 400/rc=3 或 C ABI 错误，不推进任何状态；
- **超限**（细格 64 峰值 > G）：工步在副本上演算后丢弃，引擎/状态文件保持原态（自测用 sha256 校验）；
  32 格报告同时给出供对照；
- **无解**：`s=10` 时峰值仍 > G（或无法在保护步数内降到 80），`cool.feasible=false` 并附中文原因；
- **复位**：页面/API 复位恢复全 20℃ 并删除卷内状态；G 为独立设置，随接受的工步持久化；
- 数值确定性：无随机数；相同网格/参数/版本结果可复现（二分固定迭代、固定 CFL）。
