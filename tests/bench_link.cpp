// bench_link.cpp — 台架直链测试：外部 C++ 台架仅依赖 include/reactor/reactor.h，
// 直接链接 libreactor_core.a，按题给 G=75 链条调用并断言参考数值与 32MiB 内存限。
// 构建见 Makefile 的 bench 目标或 scripts/selfcheck.sh。
#include "reactor/reactor.h"

#include <cmath>
#include <cstdio>
#include <string>

static int g_fail = 0;
static void check(const char* name, bool ok, const std::string& detail = "") {
    std::printf("[%s] %s %s\n", ok ? "PASS" : "FAIL", name, detail.c_str());
    if (!ok) ++g_fail;
}
static bool nearV(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

int main() {
    std::printf("library: %s\n", reactor_version());
    reactor_engine* eng = reactor_engine_create(64);
    check("create 64 engine", eng != nullptr);
    if (!eng) return 2;

    reactor_step_report r;
    // A: 冷釜直推 (230,180,2.5) G=75 -> 107.1 闭锁
    int rc = reactor_submit_step(eng, 75.0, 230, 180, 2.5, &r);
    check("A cold-big locked (rc=2)", rc == REACTOR_LOCKED,
          std::string("rc=") + std::to_string(rc) + " peak=" + std::to_string(r.peak_abs));
    check("A peak ~107.1 (+-0.5)", nearV(r.peak_abs, 107.1, 0.5),
          "peak=" + std::to_string(r.peak_abs));
    reactor_state_info si;
    reactor_engine_info(eng, &si);
    check("A 闭锁后状态仍为冷釜 (steps=0)", si.steps == 0, "steps=" + std::to_string(si.steps));

    // B: 预热 (145,115,2) -> 63.8 通过
    rc = reactor_submit_step(eng, 75.0, 145, 115, 2.0, &r);
    check("B mild accepted (rc=0)", rc == REACTOR_OK, "rc=" + std::to_string(rc));
    check("B peak ~63.8 (+-0.5)", nearV(r.peak_abs, 63.8, 0.5),
          "peak=" + std::to_string(r.peak_abs));
    check("B energy residual <= 1e-7", r.energy_residual <= 1e-7,
          "res=" + std::to_string(r.energy_residual));

    // 坏参：状态不变
    rc = reactor_submit_step(eng, 75.0, 400, 115, 2.0, &r);
    check("bad u=400 rejected (rc=3)", rc == REACTOR_BAD_PARAM,
          std::string("rc=") + std::to_string(rc) + " err=" + r.error);
    reactor_engine_info(eng, &si);
    check("坏参后仍只有 1 个已存工步", si.steps == 1, "steps=" + std::to_string(si.steps));

    // C: 接续强推 (230,180,2.5) -> 71.0 / 206.6 / 160.4
    rc = reactor_submit_step(eng, 75.0, 230, 180, 2.5, &r);
    check("C warm-big accepted (rc=0)", rc == REACTOR_OK, "rc=" + std::to_string(rc));
    check("C peak ~71.0 (+-0.5)", nearV(r.peak_abs, 71.0, 0.5),
          "peak=" + std::to_string(r.peak_abs));
    check("C tMax ~206.6 (+-0.5)", nearV(r.t_max, 206.6, 0.5),
          "tMax=" + std::to_string(r.t_max));
    check("C tMin ~160.4 (+-0.5)", nearV(r.t_min, 160.4, 0.5),
          "tMin=" + std::to_string(r.t_min));
    check("C energy residual <= 1e-7", r.energy_residual <= 1e-7,
          "res=" + std::to_string(r.energy_residual));

    // 缓冷 -> s=0.815, total=2.563 (+-0.03)
    reactor_cool_report c;
    int crc = reactor_cool(eng, 75.0, &c);
    check("cool feasible (rc=0)", crc == REACTOR_OK && c.feasible, c.message);
    check("cool s ~0.815 (+-0.03)", nearV(c.s, 0.815, 0.03), "s=" + std::to_string(c.s));
    check("cool total ~2.563 (+-0.03)", nearV(c.total, 2.563, 0.03),
          "total=" + std::to_string(c.total));
    check("cool peak at s <= G+0.05", c.peak_at_s <= 75.05,
          "peak=" + std::to_string(c.peak_at_s));

    // G 边界
    reactor_cool_report c2;
    int crc2 = reactor_cool(eng, 200.0, &c2);
    check("G=200 合法可算", crc2 == REACTOR_OK && c2.feasible, "");
    int badG = reactor_submit_step(eng, 0.0, 145, 115, 2, &r);
    check("G=0 被拒 (rc=-1)", badG == REACTOR_ERROR, "rc=" + std::to_string(badG));

    long long rss = reactor_max_rss_kb();
    std::printf("RSS_KB=%lld (limit 32768)\n", rss);
    check("peak RSS <= 32 MiB", rss > 0 && rss <= 32768, "rss_kb=" + std::to_string(rss));

    reactor_engine_destroy(eng);
    if (g_fail == 0) { std::printf("BENCH_LINK_PASS\n"); return 0; }
    std::printf("BENCH_LINK_FAIL (%d failures)\n", g_fail);
    return 1;
}
