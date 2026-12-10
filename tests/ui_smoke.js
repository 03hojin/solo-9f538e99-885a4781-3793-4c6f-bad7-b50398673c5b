/* ui_smoke.js — 用 jsdom 加载真实排程页并点击完整流程，验证前端无运行时错误、
 * 各面板渲染出与参考算例一致的数值。对接本机 reactor-server（端口由 BASE 给定）。 */
const { JSDOM, VirtualConsole } = require("jsdom");

const BASE = process.env.UI_BASE || "http://127.0.0.1:18080";
// 可选 DOM 冒烟：需在某个私有目录 `npm install jsdom@24` 后，用
// NODE_PATH=<that-dir>/node_modules node tests/ui_smoke.js 运行；
// 它会驱动真实页面点击 预热->强推->缓冷->一键复现 并断言数值与无 JS 错误。
const failures = [];
function assert(name, cond, detail) {
  console.log(`[${cond ? "PASS" : "FAIL"}] ${name}${detail ? " — " + detail : ""}`);
  if (!cond) failures.push(name);
}
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function waitFor(fn, timeoutMs, label) {
  const t0 = Date.now();
  while (Date.now() - t0 < timeoutMs) {
    try { if (fn()) return true; } catch (e) { /* ignore */ }
    await sleep(200);
  }
  throw new Error("waitFor timeout: " + label);
}

function makeCanvasCtx() {
  return new Proxy({}, {
    get(t, p) { if (p in t) return t[p]; return () => {}; },
    set(t, p, v) { t[p] = v; return true; },
  });
}

const vc = new VirtualConsole();
const consoleErrors = [];
vc.on("jsdomError", (e) => consoleErrors.push("jsdomError: " + (e && e.message ? e.message : e)));
vc.on("error", (...a) => consoleErrors.push("console.error: " + a.join(" ")));

(async () => {
  const dom = await JSDOM.fromURL(BASE + "/", {
    runScripts: "dangerously",
    resources: "usable",
    virtualConsole: vc,
    beforeParse(window) {
      window.fetch = (url, opts) => globalThis.fetch(new URL(url, BASE).toString(), opts);
      window.confirm = () => true;
      window.requestAnimationFrame = (cb) => setTimeout(() => cb(Date.now()), 0);
      window.HTMLCanvasElement.prototype.getContext = function () { return makeCanvasCtx(); };
    },
  });
  const { window } = dom;
  const doc = window.document;

  await waitFor(() => doc.getElementById("pillApi").textContent.includes("在线"), 15000, "API pill online");
  assert("页面加载且 /api/state 连通", doc.getElementById("pillApi").textContent.includes("在线"),
    doc.getElementById("pillApi").textContent);

  // 1) 预热工步（全新服务端会话：冷釜 -> 63.75）
  doc.getElementById("btnFillMild").click();
  doc.getElementById("btnStep").click();
  await waitFor(() => {
    const b = doc.getElementById("stepBanner");
    return b && /banner (accept|lock|err)/.test(b.className) && !b.classList.contains("hidden");
  }, 20000, "mild step banner");
  await sleep(300);
  const row64 = doc.getElementById("row64").textContent;
  assert("预热后 64 格表渲染峰值 ~63.75", row64.includes("63.75"), row64.replace(/\s+/g, " ").slice(0, 160));
  assert("预热判定横幅为接受", doc.getElementById("stepBanner").className.includes("accept"));
  assert("流水表出现 1 条记录", doc.getElementById("historyBody").textContent.includes("(145,115,2.0)"));

  // 2) 接续强推（等待主表 64 行刷新为 70.99，避免读到上一条横幅）
  doc.getElementById("btnFillBig").click();
  doc.getElementById("btnStep").click();
  await waitFor(() => doc.getElementById("row64").textContent.includes("70.99"), 20000, "big row64 refresh");
  await sleep(300);
  const row64b = doc.getElementById("row64").textContent;
  assert("强推后 64 格峰值 ~70.99", row64b.includes("70.99"), row64b.replace(/\s+/g, " ").slice(0, 200));
  assert("强推后末温 max 206.62", row64b.includes("206.62"));
  assert("强推后末温 min 160.42", row64b.includes("160.42"));
  assert("能量残差显示为科学计数法且 ≤1e-7", /1\.07e-14|1\.06e-14|1\.1e-14/.test(row64b));

  // 3) 缓冷（真实 14 次二分，约 10s）
  doc.getElementById("btnCool").click();
  await waitFor(() => /0\.815|无解|缓冷计算失败/.test(doc.getElementById("coolResult").textContent),
    60000, "cool result");
  await sleep(800);
  const coolTxt = doc.getElementById("coolResult").textContent.replace(/\s+/g, " ");
  assert("缓冷面板显示 s≈0.815", coolTxt.includes("0.815"), coolTxt.slice(0, 220));
  assert("缓冷面板显示总长≈2.563", coolTxt.includes("2.563"));
  assert("缓冷面板显示峰值≈75.00", coolTxt.includes("75.00"));

  // 4) 一键参考叙事
  doc.getElementById("btnDemo").click();
  await waitFor(() => doc.getElementById("demoOut").textContent.includes("0.815") &&
    doc.getElementById("demoOut").textContent.includes("2.563"), 60000, "demo chain");
  const demoTxt = doc.getElementById("demoOut").textContent.replace(/\s+/g, " ");
  assert("参考链条含 A 峰值 107.1 闭锁", demoTxt.includes("107.1") && demoTxt.includes("闭锁"));
  assert("参考链条含 B 峰值 63.8", demoTxt.includes("63.8"));
  assert("参考链条含 C 71.0 / 206.6 / 160.4",
    demoTxt.includes("71.0") && demoTxt.includes("206.6") && demoTxt.includes("160.4"));
  assert("参考链条缓冷实测 s=0.815 total=2.563",
    demoTxt.includes("s=0.815") && demoTxt.includes("总长=2.563"));

  await sleep(500);
  assert("页面无未捕获 JS 错误", consoleErrors.length === 0, consoleErrors.slice(0, 5).join(" || "));

  dom.window.close();
  console.log(failures.length === 0 ? "\nUI_SMOKE_PASS" : `\nUI_SMOKE_FAIL: ${failures.join("; ")}`);
  process.exit(failures.length === 0 ? 0 : 1);
})().catch((e) => { console.error("UI_SMOKE_ERROR", e); process.exit(2); });
