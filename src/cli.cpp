// cli.cpp — reactor-cli: 命令行入口（自测脚本/台架复现使用，直链核心库）
#include "reactor/reactor.h"
#include "reactor/engine.hpp"
#include "json.hpp"
#include "api_json.hpp"

#include <cstdio>
#include <iostream>
#include <string>

using rjson::Value;

namespace {

std::string getArg(int argc, char** argv, const std::string& key, const std::string& def = "") {
    std::string flag = "--" + key;
    for (int i = 1; i < argc; ++i)
        if (flag == argv[i] && i + 1 < argc) return argv[i + 1];
    return def;
}
bool hasFlag(int argc, char** argv, const std::string& key) {
    std::string flag = "--" + key;
    for (int i = 1; i < argc; ++i) if (flag == argv[i]) return true;
    return false;
}
double argDouble(int argc, char** argv, const std::string& key, double def) {
    std::string s = getArg(argc, argv, key);
    if (s.empty()) return def;
    try { return std::stod(s); } catch (...) { return def; }
}
int argInt(int argc, char** argv, const std::string& key, int def) {
    std::string s = getArg(argc, argv, key);
    if (s.empty()) return def;
    try { return std::stoi(s); } catch (...) { return def; }
}

int cmdDemo(bool asJson) {
    auto R = reactor::runReferenceNarrative();
    if (asJson) {
        std::cout << reactor_api::narrativeJson(R).dump(2) << "\n";
        return R.cool.feasible ? 0 : 4;
    }
    std::printf("== 内衬釜 G=%.0f 参考叙事复现（核心库 %s）==\n", R.G, reactor_version());
    auto show = [](const char* tag, const reactor::NarrativeCase& c) {
        std::printf("[%s] %s  u=(%.0f,%.0f) tau=%.1f\n", tag, c.name.c_str(),
                    c.uLow, c.uHigh, c.tau);
        for (const reactor::StepReport* r : {&c.fine, &c.coarse}) {
            std::printf("   %2dx%-2d 峰值|ΔT|=%7.3f (tPeak=%.3f) 末温 max=%7.3f min=%7.3f"
                        " 内壁max=%7.3f 能量残差=%.2e 子步=%lld %.0fms RSS=%.0fKB\n",
                        r->grid, r->grid, r->peakAbs, r->tPeak, r->tMax, r->tMin,
                        r->innerMax, r->energyResidual, r->substeps, r->elapsedMs, r->maxRssKb);
        }
        std::printf("   判定: %s（细格峰值 %.2f %s G=%.0f）\n",
                    c.accepted ? "接受并存新温" : "超限闭锁·保原态",
                    c.fine.peakAbs, c.accepted ? "<=" : ">", c.G);
    };
    show("A 冷釜直推", R.coldBig);
    show("B 预热", R.mild);
    show("C 接续强推", R.warmBig);
    std::printf("[缓冷] u0(内壁最高温)=%.2f  最小 s=%.4f (参考 0.815±0.03)\n", R.cool.u0, R.cool.s);
    std::printf("       总长=%.4f (参考 2.563±0.03)  所得峰值=%.3f (G=%.0f)  可行=%d  耗时%.0fms\n",
                R.cool.total, R.cool.peakAtS, R.G, R.cool.feasible ? 1 : 0, R.cool.elapsedMs);
    std::printf("       全程叙事耗时 %.0f ms, 进程峰值 RSS %lld KiB (限 32768 KiB)\n",
                R.elapsedMs, (long long)reactor::processMaxRssKb());
    return R.cool.feasible ? 0 : 4;
}

Value cReportJson(const reactor_step_report& rep) {
    Value rj;
    rj.set("grid", rep.grid);
    rj.set("params_valid", rep.params_valid ? 1 : 0);
    rj.set("error", rep.error);
    rj.set("peak_abs", rep.peak_abs);
    rj.set("peak_signed", rep.peak_signed);
    rj.set("t_peak", rep.t_peak);
    rj.set("t_max", rep.t_max);
    rj.set("t_min", rep.t_min);
    rj.set("inner_max", rep.inner_max);
    rj.set("inner_min", rep.inner_min);
    rj.set("outer_min", rep.outer_min);
    rj.set("energy_residual", rep.energy_residual);
    rj.set("energy_stored", rep.energy_stored);
    rj.set("energy_input", rep.energy_input);
    rj.set("dt", rep.dt);
    rj.set("substeps", (long long)rep.substeps);
    rj.set("elapsed_ms", rep.elapsed_ms);
    rj.set("max_rss_kb", rep.max_rss_kb);
    return rj;
}

int cmdStep(int argc, char** argv, bool asJson) {
    std::string statePath = getArg(argc, argv, "state");
    int grid = argInt(argc, argv, "grid", 64);
    double ulo = argDouble(argc, argv, "ulo", 145.0);
    double uhi = argDouble(argc, argv, "uhi", 115.0);
    double tau = argDouble(argc, argv, "tau", 2.0);
    double G = argDouble(argc, argv, "G", 75.0);

    reactor_engine* eng = nullptr;
    bool loaded = false;
    if (!statePath.empty()) {
        eng = reactor_load(statePath.c_str());
        if (eng) loaded = true;
    }
    if (!eng) eng = reactor_engine_create(grid);
    if (!eng) { std::cerr << "engine create failed (grid must be 32 or 64)\n"; return 4; }

    reactor_step_report rep;
    int rc = reactor_submit_step(eng, G, ulo, uhi, tau, &rep);

    if (asJson) {
        Value root;
        root.set("command", "step");
        root.set("state", statePath);
        root.set("loaded", loaded);
        root.set("requested_grid", grid);
        root.set("engine_grid", reactor_engine_grid(eng));
        root.set("G", G);
        root.set("ulo", ulo); root.set("uhi", uhi); root.set("tau", tau);
        root.set("rc", rc);
        root.set("decision", rc == REACTOR_OK ? "accepted" : rc == REACTOR_LOCKED ? "locked"
                                              : rc == REACTOR_BAD_PARAM ? "bad_param" : "error");
        root.set("report", cReportJson(rep));
        bool saved = false;
        if (rc == REACTOR_OK && !statePath.empty())
            saved = reactor_save(eng, statePath.c_str()) != 0;
        root.set("saved", saved);
        reactor_state_info si;
        if (reactor_engine_info(eng, &si) == REACTOR_OK)
            root.set("state_info", reactor_api::stateInfoJson(reactor::StateInfo{
                si.grid, si.steps, si.sim_time, si.last_u_low, si.last_u_high,
                si.t_max, si.t_min, si.inner_max}));
        root.set("max_rss_kb", (double)reactor_max_rss_kb());
        std::cout << root.dump(2) << "\n";
    } else {
        std::printf("step u=(%.1f,%.1f) tau=%.2f G=%.1f grid=%d -> rc=%d (%s)\n",
                    ulo, uhi, tau, G, rep.grid, rc,
                    rc == REACTOR_OK ? "接受并存新温"
                    : rc == REACTOR_LOCKED ? "超限闭锁保原态"
                    : rc == REACTOR_BAD_PARAM ? ("坏参闭锁: " + std::string(rep.error)).c_str()
                    : "错误");
        std::printf("  峰值|ΔT|=%.3f 末温 max=%.3f min=%.3f 内壁max=%.3f 能量残差=%.2e\n",
                    rep.peak_abs, rep.t_max, rep.t_min, rep.inner_max, rep.energy_residual);
        if (rc == REACTOR_OK && !statePath.empty())
            std::printf("  状态已保存: %s\n", statePath.c_str());
    }
    reactor_engine_destroy(eng);
    if (rc == REACTOR_OK) return 0;
    if (rc == REACTOR_LOCKED) return 2;
    if (rc == REACTOR_BAD_PARAM) return 3;
    return 4;
}

int cmdCool(int argc, char** argv, bool asJson) {
    std::string statePath = getArg(argc, argv, "state");
    double G = argDouble(argc, argv, "G", 75.0);
    reactor_engine* eng = nullptr;
    if (!statePath.empty()) eng = reactor_load(statePath.c_str());
    if (!eng) eng = reactor_engine_create(64);
    reactor_cool_report c;
    int rc = reactor_cool(eng, G, &c);
    if (asJson) {
        Value root;
        root.set("command", "cool"); root.set("state", statePath);
        root.set("G", G); root.set("rc", rc);
        root.set("feasible", c.feasible ? 1 : 0);
        root.set("s", c.s); root.set("total", c.total);
        root.set("peak_at_s", c.peak_at_s); root.set("u0", c.u0);
        root.set("iterations", c.iterations); root.set("elapsed_ms", c.elapsed_ms);
        root.set("message", c.message);
        root.set("max_rss_kb", (double)reactor_max_rss_kb());
        std::cout << root.dump(2) << "\n";
    } else {
        if (c.feasible)
            std::printf("缓冷 G=%.1f: u0=%.2f 最小 s=%.4f 总长=%.4f 峰值=%.3f (%.0fms)\n",
                        G, c.u0, c.s, c.total, c.peak_at_s, c.elapsed_ms);
        else
            std::printf("缓冷 G=%.1f: 无解 — %s\n", G, c.message);
    }
    reactor_engine_destroy(eng);
    return c.feasible ? 0 : 4;
}

int cmdInfo(int argc, char** argv, bool asJson) {
    std::string statePath = getArg(argc, argv, "state");
    reactor_engine* eng = reactor_load(statePath.c_str());
    if (!eng) { std::cerr << "cannot load state: " << statePath << "\n"; return 4; }
    reactor_state_info s;
    reactor_engine_info(eng, &s);
    if (asJson) {
        Value o;
        o.set("grid", s.grid); o.set("steps", (long long)s.steps);
        o.set("sim_time", s.sim_time); o.set("last_u_low", s.last_u_low);
        o.set("last_u_high", s.last_u_high); o.set("t_max", s.t_max);
        o.set("t_min", s.t_min); o.set("inner_max", s.inner_max);
        std::cout << o.dump(2) << "\n";
    } else {
        std::printf("state %s: grid=%d steps=%lld simTime=%.3f 末温 max=%.3f min=%.3f 内壁max=%.3f u=(%.1f,%.1f)\n",
                    statePath.c_str(), s.grid, (long long)s.steps, s.sim_time,
                    s.t_max, s.t_min, s.inner_max, s.last_u_low, s.last_u_high);
    }
    reactor_engine_destroy(eng);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr <<
            "usage:\n"
            "  reactor-cli demo [--json]\n"
            "  reactor-cli version\n"
            "  reactor-cli step --state PATH --grid 32|64 --ulo U --uhi U --tau T --G G [--json]\n"
            "  reactor-cli cool --state PATH --G G [--json]\n"
            "  reactor-cli info --state PATH [--json]\n";
        return 4;
    }
    std::string cmd = argv[1];
    bool json = hasFlag(argc, argv, "json");
    if (cmd == "version") { std::cout << reactor_version() << "\n"; return 0; }
    if (cmd == "demo") return cmdDemo(json);
    if (cmd == "step") return cmdStep(argc, argv, json);
    if (cmd == "cool") return cmdCool(argc, argv, json);
    if (cmd == "info") return cmdInfo(argc, argv, json);
    std::cerr << "unknown command: " << cmd << "\n";
    return 4;
}
