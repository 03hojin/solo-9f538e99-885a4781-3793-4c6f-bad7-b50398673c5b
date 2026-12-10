/* 排程页前端：原生 JS，无外部依赖；调用 reactor-server 的 JSON API。 */
"use strict";

const $ = (id) => document.getElementById(id);
const fmt = (x, d = 2) => (typeof x === "number" && isFinite(x)) ? x.toFixed(d) : "—";
const fmtE = (x) => (typeof x === "number" && isFinite(x)) ? x.toExponential(2) : "—";

let currentG = 75;
let lastCool = null;

async function api(path, opts = {}) {
  const res = await fetch(path, {
    method: opts.method || "GET",
    headers: { "Content-Type": "application/json" },
    body: opts.body ? JSON.stringify(opts.body) : undefined,
  });
  let data = null;
  try { data = await res.json(); } catch (e) { data = null; }
  if (!res.ok || (data && data.ok === false)) {
    const msg = (data && data.error) ? data.error : (`HTTP ${res.status}`);
    throw new Error(msg);
  }
  return data;
}

function setPill(id, text, cls) {
  const el = $(id);
  el.textContent = text;
  el.className = "pill" + (cls ? " " + cls : "");
}

function renderState(st) {
  if (!st) return;
  currentG = st.G;
  $("inpG").value = st.G;
  setPill("pillG", `G=${fmt(st.G, 1)}`);
  const f = st.fine || {};
  const steps = f.steps || 0;
  setPill("pillSteps", `已存工步 ${steps}（64 格）`);
  if (steps > 0) {
    setPill("pillState",
      `釜体：已存温 · 末温 ${fmt(f.t_min, 1)}~${fmt(f.t_max, 1)}℃ · 内壁峰 ${fmt(f.inner_max, 1)}`, "warn");
  } else {
    setPill("pillState", "釜体：冷釜 20℃（无存温）");
  }
  renderHistory(st.history || []);
}

function renderHistory(hist) {
  const tb = $("historyBody");
  if (!hist.length) {
    tb.innerHTML = '<tr><td colspan="6" class="muted">暂无记录</td></tr>';
    return;
  }
  tb.innerHTML = hist.map((h, i) => {
    const cls = h.decision === "accepted" ? "accept" : "lock";
    const txt = h.decision === "accepted" ? "接受存温" : "闭锁保原态";
    return `<tr>
      <td>${i + 1}</td>
      <td style="text-align:left;font-family:var(--mono)">(${fmt(h.uLow,0)},${fmt(h.uHigh,0)},${fmt(h.tau,1)})</td>
      <td>${fmt(h.G,1)}</td>
      <td class="${h.peak32 <= h.G ? "val-good" : "val-bad"}">${fmt(h.peak32,1)}</td>
      <td class="${h.peak64 <= h.G ? "val-good" : "val-bad"}">${fmt(h.peak64,1)}</td>
      <td><span class="tag ${cls}">${txt}</span></td>
    </tr>`;
  }).reverse().join("");
}

function reportRow(r, G) {
  const pkCls = r.peak_abs <= G ? "val-good" : "val-bad";
  const tmaxCls = r.t_max > 300 ? "val-bad" : "";
  return `<td><b>${r.grid}×${r.grid}</b>${r.grid === 64 ? ' <span class="tag accept">准据</span>' : ""}</td>
    <td class="${pkCls}">${fmt(r.peak_abs, 2)}</td>
    <td>${fmt(r.t_peak, 3)}</td>
    <td class="${tmaxCls}">${fmt(r.t_max, 2)}</td>
    <td>${fmt(r.t_min, 2)}</td>
    <td>${fmt(r.inner_max, 2)}</td>
    <td>${fmtE(r.energy_residual)}</td>
    <td>${r.substeps}<br><span class="muted">${fmt(r.elapsed_ms, 0)} ms · RSS ${fmt(r.max_rss_kb, 0)} KiB</span></td>`;
}

function renderReports(fine, coarse, G) {
  $("row32").innerHTML = reportRow(coarse, G);
  $("row64").innerHTML = reportRow(fine, G);
  const e32 = coarse.energy_residual, e64 = fine.energy_residual;
  const okE = e32 <= 1e-7 && e64 <= 1e-7;
  $("energyNote").innerHTML =
    `能量守恒审计：32 格残差 <b class="${e32<=1e-7?'val-good':'val-bad'}">${fmtE(e32)}</b>，` +
    `64 格残差 <b class="${e64<=1e-7?'val-good':'val-bad'}">${fmtE(e64)}</b>（阈值 1e-7）——` +
    (okE ? "逐子步同通量望远镜，满足 ≤1e-7。" : "未达标，请检查求解器！");
}

function showBanner(kind, text) {
  const b = $("stepBanner");
  b.className = "banner " + kind;
  b.textContent = text;
}
function hideBanner() { $("stepBanner").className = "banner hidden"; }

function validateInputs() {
  const G = parseFloat($("inpG").value);
  const uLow = parseFloat($("inpULow").value);
  const uHigh = parseFloat($("inpUHigh").value);
  const tau = parseFloat($("inpTau").value);
  if (!(G > 0 && G <= 200)) throw new Error("G 必须 ∈ (0, 200]");
  if (!(uLow >= 20 && uLow <= 300)) throw new Error("z<0.5 段 uLow 必须 ∈ [20,300]");
  if (!(uHigh >= 20 && uHigh <= 300)) throw new Error("z≥0.5 段 uHigh 必须 ∈ [20,300]");
  if (!(tau > 0 && tau <= 10)) throw new Error("τ 必须 ∈ (0,10]");
  return { G, uLow, uHigh, tau };
}

async function refreshState() {
  try {
    const st = await api("/api/state");
    renderState(st);
    setPill("pillApi", "API 在线", "ok");
  } catch (e) {
    setPill("pillApi", "API 离线", "bad");
  }
}

async function submitStep() {
  let p;
  try { p = validateInputs(); } catch (e) { showBanner("err", "坏参：" + e.message); return; }
  const btn = $("btnStep");
  btn.disabled = true; btn.innerHTML = '<span class="spinner"></span>双格计算中…';
  try {
    const d = await api("/api/step", { method: "POST", body: p });
    currentG = d.G;
    renderReports(d.fine, d.coarse, d.G);
    if (d.accepted) {
      showBanner("accept", "✅ " + d.reason);
    } else {
      showBanner("lock", "🔒 " + d.reason);
    }
    if (d.state) renderState(d.state); else await refreshState();
  } catch (e) {
    showBanner("err", "请求被拒绝：" + e.message);
  } finally {
    btn.disabled = false; btn.textContent = "提交工步并双格校核";
  }
}

async function resetVessel() {
  if (!confirm("确认复位？将清除当前温场与持久化新温，恢复冷釜 20℃。")) return;
  const btn = $("btnReset");
  btn.disabled = true;
  try {
    const d = await api("/api/reset", { method: "POST" });
    renderState(d);
    hideBanner();
    $("coolResult").className = "cool-result hidden";
    $("row32").innerHTML = '<td>32×32</td><td colspan="7" class="muted">尚未提交</td>';
    $("row64").innerHTML = '<td><b>64×64（准据）</b></td><td colspan="7" class="muted">尚未提交</td>';
    setPill("pillApi", "API 在线", "ok");
  } catch (e) {
    alert("复位失败：" + e.message);
  } finally { btn.disabled = false; }
}

/* ---------------- 图表 ---------------- */
function fitCanvas(cv, ratio) {
  const dpr = window.devicePixelRatio || 1;
  const w = cv.clientWidth || 560;
  const h = Math.round(w * ratio);
  cv.width = Math.round(w * dpr);
  cv.height = Math.round(h * dpr);
  const ctx = cv.getContext("2d");
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, w, h };
}

function drawCurve(cv, points, G, sStar) {
  const { ctx, w, h } = fitCanvas(cv, 260 / 560);
  ctx.clearRect(0, 0, w, h);
  const ml = 46, mr = 14, mt = 14, mb = 34;
  const pw = w - ml - mr, ph = h - mt - mb;
  const xs = points.map(p => p.s), ys = points.map(p => p.peak).concat([G]);
  const xmax = 10;
  const ymax = Math.max(...ys) * 1.12, ymin = 0;
  const X = x => ml + (x / xmax) * pw;
  const Y = y => mt + ph - ((y - ymin) / (ymax - ymin)) * ph;
  // 网格 + 坐标
  ctx.strokeStyle = "#2c3d52"; ctx.fillStyle = "#93a6bb"; ctx.lineWidth = 1;
  ctx.font = "11px monospace"; ctx.textAlign = "right"; ctx.textBaseline = "middle";
  for (let i = 0; i <= 5; ++i) {
    const yv = ymin + (ymax - ymin) * i / 5, y = Y(yv);
    ctx.beginPath(); ctx.moveTo(ml, y); ctx.lineTo(w - mr, y); ctx.stroke();
    ctx.fillText(yv.toFixed(0), ml - 6, y);
  }
  ctx.textAlign = "center"; ctx.textBaseline = "top";
  for (let x = 0; x <= 10; x += 2) ctx.fillText(String(x), X(x), h - mb + 8);
  // 轴标题
  ctx.fillStyle = "#93a6bb"; ctx.font = "12px sans-serif";
  ctx.fillText("s（缓冷斜率时长）", ml + pw / 2, h - 14);
  ctx.save(); ctx.translate(13, mt + ph / 2); ctx.rotate(-Math.PI / 2);
  ctx.textBaseline = "middle"; ctx.fillText("全程温差峰值 ℃", 0, 0); ctx.restore();
  // G 红线
  ctx.strokeStyle = "#ff5d5d"; ctx.setLineDash([6, 4]); ctx.lineWidth = 1.6;
  ctx.beginPath(); ctx.moveTo(ml, Y(G)); ctx.lineTo(w - mr, Y(G)); ctx.stroke();
  ctx.setLineDash([]);
  ctx.fillStyle = "#ff8a8a"; ctx.textAlign = "left"; ctx.textBaseline = "bottom";
  ctx.fillText("G=" + G.toFixed(1), w - mr - 58, Y(G) - 3);
  // 曲线（按 s 排序）
  const pts = points.slice().sort((a, b) => a.s - b.s);
  ctx.strokeStyle = "#4cc9f0"; ctx.lineWidth = 2.2; ctx.beginPath();
  pts.forEach((p, i) => { const x = X(p.s), y = Y(p.peak); i ? ctx.lineTo(x, y) : ctx.moveTo(x, y); });
  ctx.stroke();
  pts.forEach(p => { ctx.fillStyle = "#4cc9f0"; ctx.beginPath(); ctx.arc(X(p.s), Y(p.peak), 2.6, 0, 7); ctx.fill(); });
  // 最优点
  if (sStar != null) {
    const sp = pts.reduce((best, p) => Math.abs(p.s - sStar) < Math.abs(best.s - sStar) ? p : best, pts[0]);
    ctx.fillStyle = "#ffd166";
    ctx.beginPath(); ctx.arc(X(sStar), Y(sp ? sp.peak : G), 5, 0, 7); ctx.fill();
    ctx.strokeStyle = "#ffd166"; ctx.lineWidth = 1.5;
    ctx.beginPath(); ctx.arc(X(sStar), Y(sp ? sp.peak : G), 8, 0, 7); ctx.stroke();
    ctx.fillStyle = "#ffd166"; ctx.textAlign = "center"; ctx.textBaseline = "bottom";
    ctx.font = "bold 12px monospace";
    ctx.fillText("s*=" + sStar.toFixed(3), X(sStar), Y(sp ? sp.peak : G) - 12);
  }
}

function drawTraj(cv, traj) {
  const { ctx, w, h } = fitCanvas(cv, 260 / 560);
  ctx.clearRect(0, 0, w, h);
  const ml = 46, mr = 14, mt = 14, mb = 34;
  const pw = w - ml - mr, ph = h - mt - mb;
  if (!traj || !traj.length) return;
  const tmax = traj[traj.length - 1].t || 1;
  const ymax = 220, ymin = 0;
  const X = t => ml + (t / tmax) * pw;
  const Y = y => mt + ph - ((y - ymin) / (ymax - ymin)) * ph;
  ctx.strokeStyle = "#2c3d52"; ctx.fillStyle = "#93a6bb"; ctx.lineWidth = 1;
  ctx.font = "11px monospace"; ctx.textAlign = "right"; ctx.textBaseline = "middle";
  for (let yv = 0; yv <= 200; yv += 50) {
    const y = Y(yv); ctx.beginPath(); ctx.moveTo(ml, y); ctx.lineTo(w - mr, y); ctx.stroke();
    ctx.fillText(String(yv), ml - 6, y);
  }
  ctx.textAlign = "center"; ctx.textBaseline = "top";
  for (let i = 0; i <= 5; ++i) { const tv = tmax * i / 5; ctx.fillText(tv.toFixed(1), X(tv), h - mb + 8); }
  ctx.fillStyle = "#93a6bb"; ctx.font = "12px sans-serif";
  ctx.fillText("时间（总长 " + tmax.toFixed(3) + "）", ml + pw / 2, h - 14);
  // 80℃ 保持目标线
  ctx.strokeStyle = "#35d07f"; ctx.setLineDash([6, 4]); ctx.lineWidth = 1.5;
  ctx.beginPath(); ctx.moveTo(ml, Y(80)); ctx.lineTo(w - mr, Y(80)); ctx.stroke(); ctx.setLineDash([]);
  ctx.fillStyle = "#7be3b0"; ctx.textAlign = "left"; ctx.textBaseline = "bottom";
  ctx.fillText("全壁≤80", ml + 6, Y(80) - 3);
  // u(t)
  ctx.strokeStyle = "#4cc9f0"; ctx.lineWidth = 2.2; ctx.beginPath();
  traj.forEach((p, i) => { const x = X(p.t), y = Y(p.u); i ? ctx.lineTo(x, y) : ctx.moveTo(x, y); });
  ctx.stroke();
  // wallMax
  ctx.strokeStyle = "#ff7a45"; ctx.lineWidth = 2.2; ctx.beginPath();
  traj.forEach((p, i) => { const x = X(p.t), y = Y(p.wall_max); i ? ctx.lineTo(x, y) : ctx.moveTo(x, y); });
  ctx.stroke();
  // 图例
  ctx.font = "12px sans-serif"; ctx.textAlign = "left"; ctx.textBaseline = "middle";
  ctx.fillStyle = "#4cc9f0"; ctx.fillRect(ml + 8, mt + 4, 16, 3); ctx.fillStyle = "#cfe3ff"; ctx.fillText("u(t) 釜温设定", ml + 28, mt + 6);
  ctx.fillStyle = "#ff7a45"; ctx.fillRect(ml + 130, mt + 4, 16, 3); ctx.fillStyle = "#cfe3ff"; ctx.fillText("全壁最高温", ml + 150, mt + 6);
}

function renderCool(c) {
  const box = $("coolResult");
  box.classList.remove("hidden");
  if (!c.feasible) {
    box.innerHTML = `<div class="metric"><div class="k">结论</div><div class="v bad">无解</div><div class="u">s∈[0,10]</div></div>
      <div class="metric"><div class="k">G</div><div class="v">${fmt(c.G,1)}</div></div>
      <div class="metric"><div class="k">起点 u0</div><div class="v">${fmt(c.u0,1)}</div><div class="u">内壁最高温</div></div>
      <div class="cool-msg no">${c.message || "最长缓冷仍无法把温差压到 G 以内。"}</div>`;
    return;
  }
  box.innerHTML = `
    <div class="metric"><div class="k">最小缓冷 s</div><div class="v s">${fmt(c.s,3)}</div><div class="u">参考 0.815 ± 0.03</div></div>
    <div class="metric"><div class="k">总长 s+保持</div><div class="v">${fmt(c.total,3)}</div><div class="u">参考 2.563 ± 0.03</div></div>
    <div class="metric"><div class="k">方案峰值温差</div><div class="v">${fmt(c.peak_at_s,2)}</div><div class="u">G=${fmt(c.G,1)}（约束激活）</div></div>
    <div class="metric"><div class="k">起点 u0</div><div class="v">${fmt(c.u0,1)}</div><div class="u">内壁最高温℃ · ${c.iterations} 次评估 · ${fmt(c.elapsed_ms,0)}ms</div></div>
    <div class="cool-msg ok">✅ 存在可行缓冷：s*=${fmt(c.s,4)}，线性降温后保持 u=20 至全壁 ≤80，总长 ${fmt(c.total,4)}。</div>`;
  lastCool = c;
  requestAnimationFrame(() => {
    drawCurve($("chartCurve"), c.search || [], c.G, c.s);
    drawTraj($("chartTraj"), c.trajectory || []);
  });
}

async function computeCool() {
  let G = parseFloat($("inpG").value);
  if (!(G > 0 && G <= 200)) { alert("G 必须 ∈ (0,200]"); return; }
  const btn = $("btnCool");
  btn.disabled = true; btn.innerHTML = '<span class="spinner"></span>二分搜索最小 s（约 10 秒）…';
  try {
    const d = await api("/api/cool", { method: "POST", body: { G, iters: 14 } });
    renderCool(d.cool);
    if (d.state) renderState(d.state);
  } catch (e) {
    $("coolResult").className = "cool-result";
    $("coolResult").innerHTML = `<div class="cool-msg no">缓冷计算失败：${e.message}</div>`;
  } finally {
    btn.disabled = false; btn.textContent = "计算最小缓冷 s 与总长";
  }
}

function demoItem(title, c, extra) {
  const f = c.fine, co = c.coarse;
  const lockCls = c.accepted ? "accept" : "lock";
  const tagTxt = c.accepted ? "接受·存新温" : "超限·闭锁保原态";
  return `<div class="demo-item">
    <div class="dh"><b>${title}</b><span class="tag ${lockCls}">${tagTxt}</span></div>
    <div class="nums">u=(${fmt(c.uLow,0)}, ${fmt(c.uHigh,0)}) τ=${fmt(c.tau,1)} ｜
      64格 峰值 ${fmt(f.peak_abs,1)}（末温 ${fmt(f.t_max,1)}/${fmt(f.t_min,1)}，残差 ${fmtE(f.energy_residual)}）｜
      32格 峰值 ${fmt(co.peak_abs,1)}</div>
    ${extra || ""}
  </div>`;
}

async function runDemo() {
  const btn = $("btnDemo");
  btn.disabled = true; btn.innerHTML = '<span class="spinner"></span>正在独立冷釜复现全链条（约 12 秒）…';
  $("demoOut").innerHTML = '<div class="demo-item"><span class="spinner"></span>双网格演算 + 缓冷二分搜索中…</div>';
  try {
    const d = await api("/api/demo", { method: "POST" });
    const c = d.cool;
    $("demoOut").innerHTML = `<div class="demo-chain">
      ${demoItem("A · 冷釜直推 (230,180,2.5) → 参考峰值 107.1，闭锁", d.cold_big)}
      ${demoItem("B · 先预热 (145,115,2) → 参考峰值 63.8，通过", d.mild)}
      ${demoItem("C · 再强推 (230,180,2.5) → 参考 71.0，末温 206.6/160.4", d.warm_big)}
      <div class="demo-item demo-cool">
        <div class="dh"><b>④ 缓冷 G=75 → 参考 s=0.815 / 总长 2.563</b>
        <span class="tag ${c.feasible ? "accept" : "lock"}">${c.feasible ? "有解" : "无解"}</span></div>
        <div class="nums">实测 s=${fmt(c.s,3)}（差 ${fmt(Math.abs(c.s-0.815),3)}，容差 0.03）｜
          总长=${fmt(c.total,3)}（差 ${fmt(Math.abs(c.total-2.563),3)}）｜
          峰值=${fmt(c.peak_at_s,2)}｜u0=${fmt(c.u0,1)}｜耗时 ${fmt(d.elapsed_ms,0)} ms</div>
      </div>
    </div>`;
    // 用参考链条 C 的双格报告填充主表，便于对照
    renderReports(d.warm_big.fine, d.warm_big.coarse, d.G);
    renderCool(c);
  } catch (e) {
    $("demoOut").innerHTML = `<div class="demo-item" style="border-color:rgba(255,93,93,.5)">复现失败：${e.message}</div>`;
  } finally {
    btn.disabled = false; btn.textContent = "▶ 一键复现题给 G=75 全链条";
  }
}

/* ---------------- 事件绑定 ---------------- */
$("btnApplyG").addEventListener("click", () => {
  try { const p = validateInputs(); currentG = p.G; setPill("pillG", `G=${fmt(p.G,1)}`); }
  catch (e) { alert(e.message); }
});
$("btnReset").addEventListener("click", resetVessel);
$("btnStep").addEventListener("click", submitStep);
$("btnCool").addEventListener("click", computeCool);
$("btnDemo").addEventListener("click", runDemo);
$("btnFillMild").addEventListener("click", () => { $("inpULow").value = 145; $("inpUHigh").value = 115; $("inpTau").value = 2; });
$("btnFillBig").addEventListener("click", () => { $("inpULow").value = 230; $("inpUHigh").value = 180; $("inpTau").value = 2.5; });
window.addEventListener("resize", () => {
  if (lastCool) { drawCurve($("chartCurve"), lastCool.search || [], lastCool.G, lastCool.s); drawTraj($("chartTraj"), lastCool.trajectory || []); }
});

refreshState();
