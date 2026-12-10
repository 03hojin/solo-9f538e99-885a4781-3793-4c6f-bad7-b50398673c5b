#!/usr/bin/env bash
# selfcheck.sh — 内衬釜排程项目端到端自测
#
# 用法:
#   scripts/selfcheck.sh [--out DIR] [--port PORT] [--no-build] [--keep]
#
# --out DIR   逐例 JSON / 日志 / 临时状态的输出目录；
#             缺省用 mktemp -d /tmp/solo-check.XXXXXXXX 建立私有临时目录，用完清理
# --keep      保留默认临时目录（便于排障）
# --no-build  跳过 make（使用 build/ 已有产物）
# --port      本地 HTTP 冒烟端口（默认 18080）
#
# 最终验证报告始终写入工作区 reports/selfcheck-report.md。
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT=""; KEEP=0; PORT=18080; NO_BUILD=0
while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT="${2:?--out 需要目录参数}"; shift 2 ;;
    --keep) KEEP=1; shift ;;
    --port) PORT="${2:?--port 需要端口}"; shift 2 ;;
    --no-build) NO_BUILD=1; shift ;;
    -h|--help)
      grep '^#' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "selfcheck: 未知参数 $1" >&2; exit 2 ;;
  esac
done

if [ -z "$OUT" ]; then
  OUT="$(mktemp -d /tmp/solo-check.XXXXXXXX)"
  CLEAN_OUT=1
else
  mkdir -p "$OUT"
  CLEAN_OUT=0
fi
CASES="$OUT/cases"
DATA="$OUT/data"
SRV_DATA="$OUT/server-data"
mkdir -p "$CASES" "$DATA" "$SRV_DATA"
SRV_PID=""

cleanup() {
  if [ -n "$SRV_PID" ]; then kill "$SRV_PID" 2>/dev/null || true; wait "$SRV_PID" 2>/dev/null || true; fi
  if [ "$CLEAN_OUT" = 1 ] && [ "$KEEP" != 1 ]; then rm -rf "$OUT"; fi
}
trap cleanup EXIT

cd "$ROOT"
echo "== selfcheck 输出目录: $OUT"

echo "[1/7] 构建核心库 / CLI / server / 台架直链测试"
if [ "$NO_BUILD" != 1 ]; then
  make -j2 all bench
else
  make bench
fi
CLI="$ROOT/build/reactor-cli"
SRV="$ROOT/build/reactor-server"
BENCH="$ROOT/build/bench_link"

echo "[2/7] 台架直链 C++ 库测试（tests/bench_link.cpp 链接 libreactor_core.a）"
"$BENCH" 2>&1 | tee "$CASES/bench-link.log"

echo "[3/7] CLI 全链条 demo（32/64 双格 + 缓冷二分）-> demo.json"
"$CLI" demo --json > "$CASES/demo.json"

echo "[4/7] 跨进程持久化序列（每步独立 CLI 进程 + 状态文件，验证重启保留）"
STATE="$DATA/vessel-64.bin"
run_cli() { # name rc-expected... always capture
  local name="$1"; shift
  set +e
  "$CLI" "$@" --json > "$CASES/$name.json" 2> "$CASES/$name.err"
  local rc=$?
  set -e
  echo "  $name rc=$rc"
  return 0
}
run_cli a-cold-big step --state "$STATE" --grid 64 --ulo 230 --uhi 180 --tau 2.5 --G 75
run_cli mild        step --state "$STATE" --grid 64 --ulo 145 --uhi 115 --tau 2.0 --G 75
sha256sum "$STATE" > "$CASES/state-before-bad.sha"
i=0
for bad in \
  "bad-u-high|step --state $STATE --grid 64 --ulo 145 --uhi 5 --tau 2 --G 75" \
  "bad-u-low|step --state $STATE --grid 64 --ulo 400 --uhi 115 --tau 2 --G 75" \
  "bad-tau0|step --state $STATE --grid 64 --ulo 145 --uhi 115 --tau 0 --G 75" \
  "bad-tau11|step --state $STATE --grid 64 --ulo 145 --uhi 115 --tau 11 --G 75" \
  "bad-u19|step --state $STATE --grid 64 --ulo 19 --uhi 115 --tau 2 --G 75" ; do
  name="${bad%%|*}"; args="${bad#*|}"
  # shellcheck disable=SC2086
  run_cli "$name" $args
  i=$((i+1))
done
run_cli lock2 step --state "$STATE" --grid 64 --ulo 300 --uhi 300 --tau 10 --G 75
{
  sha256sum -c "$CASES/state-before-bad.sha" || true
  sha256sum "$STATE" | awk '{print $1}' > "$CASES/state-after.hash"
  awk '{print $1}' "$CASES/state-before-bad.sha" > "$CASES/state-before.hash"
  if cmp -s "$CASES/state-before.hash" "$CASES/state-after.hash"; then
    echo "state64.bin: OK (checksum unchanged after bad/locked attempts)"
  else
    echo "state64.bin: FAILED (state changed!)"
  fi
} > "$CASES/state-integrity.txt" 2>&1
cat "$CASES/state-integrity.txt"
run_cli big step --state "$STATE" --grid 64 --ulo 230 --uhi 180 --tau 2.5 --G 75
run_cli cool cool --state "$STATE" --G 75
run_cli info info --state "$STATE"

echo "[5/7] 启动排程页 server（端口 $PORT）并做 HTTP 冒烟"
"$SRV" --port "$PORT" --web "$ROOT/web" --data "$SRV_DATA" > "$CASES/server.log" 2>&1 &
SRV_PID=$!
HEALTH_OK=0
for _ in $(seq 1 60); do
  if curl -fsS "http://127.0.0.1:$PORT/api/health" > "$CASES/health.json" 2>/dev/null; then
    HEALTH_OK=1; break
  fi
  if ! kill -0 "$SRV_PID" 2>/dev/null; then echo "server 提前退出，见 $CASES/server.log" >&2; cat "$CASES/server.log" >&2; exit 1; fi
  sleep 0.25
done
[ "$HEALTH_OK" = 1 ] || { echo "server 健康检查超时" >&2; cat "$CASES/server.log" >&2; exit 1; }
echo "  health: $(cat "$CASES/health.json" | tr -d '\n ' | head -c 200)"
curl -fsS "http://127.0.0.1:$PORT/" -o "$CASES/index.html"
curl -fsS "http://127.0.0.1:$PORT/app.js" -o "$CASES/app.js"
curl -fsS "http://127.0.0.1:$PORT/styles.css" -o "$CASES/styles.css"
curl -fsS -X POST "http://127.0.0.1:$PORT/api/reset" -H 'Content-Type: application/json' -d '{}' -o "$CASES/srv-reset.json"
curl -fsS -X POST "http://127.0.0.1:$PORT/api/step" -H 'Content-Type: application/json' \
  -d '{"G":75,"uLow":145,"uHigh":115,"tau":2}' -o "$CASES/srv-mild.json"
curl -fsS -X POST "http://127.0.0.1:$PORT/api/step" -H 'Content-Type: application/json' \
  -d '{"G":75,"uLow":230,"uHigh":180,"tau":2.5}' -o "$CASES/srv-big.json"
curl -fsS -X POST "http://127.0.0.1:$PORT/api/cool" -H 'Content-Type: application/json' \
  -d '{"G":75,"iters":6}' -o "$CASES/srv-cool.json"
curl -fsS "http://127.0.0.1:$PORT/api/state" -o "$CASES/srv-state.json"
# 持久化文件应已落盘
ls -la "$SRV_DATA" | tee "$CASES/server-data-ls.txt"
kill "$SRV_PID" 2>/dev/null || true
wait "$SRV_PID" 2>/dev/null || true
SRV_PID=""

echo "[6/7] 校验参考数值 / 容差 / 能量 / 内存 / HTTP 冒烟"
python3 -I "$ROOT/scripts/check_reference.py" \
  --sample "$ROOT/samples/narrative-g75.json" \
  --demo "$CASES/demo.json" \
  --seq-dir "$CASES" \
  --report "$ROOT/reports/selfcheck-report.md" \
  --out-json "$OUT/check.json"

echo "[7/7] 完成。报告: $ROOT/reports/selfcheck-report.md"
if [ "$CLEAN_OUT" = 1 ] && [ "$KEEP" != 1 ]; then
  echo "临时目录将清理: $OUT（加 --keep 保留）"
else
  echo "逐例产物保留在: $OUT"
fi
