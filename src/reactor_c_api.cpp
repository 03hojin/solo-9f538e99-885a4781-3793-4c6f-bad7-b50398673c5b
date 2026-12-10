// reactor_c_api.cpp — reactor.h 的 C ABI 实现（包装 reactor::Vessel）
#include "reactor/reactor.h"
#include "reactor/engine.hpp"

#include <cstring>
#include <utility>

struct reactor_engine {
    reactor::Vessel vessel;
    explicit reactor_engine(int grid) : vessel(grid) {}
    explicit reactor_engine(reactor::Vessel v) : vessel(std::move(v)) {}
};

extern "C" {

const char* reactor_version(void) { return "reactor-core 1.0.0 (C++17, FV 32/64)"; }

reactor_engine* reactor_engine_create(int grid) {
    if (grid != 32 && grid != 64) return nullptr;
    try { return new reactor_engine(grid); }
    catch (...) { return nullptr; }
}

void reactor_engine_destroy(reactor_engine* eng) { delete eng; }

void reactor_engine_reset(reactor_engine* eng) { if (eng) eng->vessel.reset(); }

int reactor_engine_grid(const reactor_engine* eng) { return eng ? eng->vessel.grid() : -1; }

int reactor_engine_info(const reactor_engine* eng, reactor_state_info* out) {
    if (!eng || !out) return REACTOR_ERROR;
    reactor::StateInfo s = eng->vessel.info();
    std::memset(out, 0, sizeof(*out));
    out->grid = s.grid;
    out->steps = s.steps;
    out->sim_time = s.simTime;
    out->last_u_low = s.lastULow;
    out->last_u_high = s.lastUHigh;
    out->t_max = s.tMax;
    out->t_min = s.tMin;
    out->inner_max = s.innerMax;
    return REACTOR_OK;
}

static void fillReport(const reactor::StepReport& r, reactor_step_report* out) {
    std::memset(out, 0, sizeof(*out));
    out->grid = r.grid;
    out->params_valid = r.paramsValid ? 1 : 0;
    std::snprintf(out->error, sizeof(out->error), "%s", r.error.c_str());
    out->peak_abs = r.peakAbs;
    out->peak_signed = r.peakSigned;
    out->t_peak = r.tPeak;
    out->t_max = r.tMax;
    out->t_min = r.tMin;
    out->inner_max = r.innerMax;
    out->inner_min = r.innerMin;
    out->outer_min = r.outerMin;
    out->energy_residual = r.energyResidual;
    out->energy_stored = r.energyStored;
    out->energy_input = r.energyInput;
    out->dt = r.dt;
    out->substeps = r.substeps;
    out->elapsed_ms = r.elapsedMs;
    out->max_rss_kb = r.maxRssKb;
}

int reactor_simulate_step(reactor_engine* eng,
                          double u_low, double u_high, double tau,
                          reactor_step_report* rep) {
    if (!eng || !rep) return REACTOR_ERROR;
    reactor::StepReport r = eng->vessel.simulateStep(u_low, u_high, tau);
    fillReport(r, rep);
    return r.paramsValid ? REACTOR_OK : REACTOR_BAD_PARAM;
}

int reactor_submit_step(reactor_engine* eng, double G,
                        double u_low, double u_high, double tau,
                        reactor_step_report* rep) {
    if (!eng || !rep) return REACTOR_ERROR;
    if (!(G > reactor::kGMin && G <= reactor::kGMax)) return REACTOR_ERROR;
    // 事务性：在副本上演算，达标才提交，超限/坏参保原态。
    reactor::Vessel trial = eng->vessel.clone();
    reactor::StepReport r = trial.simulateStep(u_low, u_high, tau);
    fillReport(r, rep);
    if (!r.paramsValid) return REACTOR_BAD_PARAM;
    if (r.peakAbs > G) return REACTOR_LOCKED;
    eng->vessel = std::move(trial);
    return REACTOR_OK;
}

int reactor_cool(const reactor_engine* eng, double G, reactor_cool_report* out) {
    if (!eng || !out) return REACTOR_ERROR;
    std::memset(out, 0, sizeof(*out));
    reactor::CoolReport r = eng->vessel.cooling(G);
    out->feasible = r.feasible ? 1 : 0;
    out->s = r.s;
    out->total = r.total;
    out->peak_at_s = r.peakAtS;
    out->u0 = r.u0;
    out->G = r.G;
    out->iterations = r.iterations;
    out->elapsed_ms = r.elapsedMs;
    std::snprintf(out->message, sizeof(out->message), "%s", r.message.c_str());
    return r.feasible ? REACTOR_OK : REACTOR_ERROR;
}

int reactor_save(const reactor_engine* eng, const char* path) {
    if (!eng || !path) return 0;
    return eng->vessel.save(path) ? 1 : 0;
}

reactor_engine* reactor_load(const char* path) {
    if (!path) return nullptr;
    bool ok = false;
    reactor::Vessel v = reactor::Vessel::load(path, &ok);
    if (!ok) return nullptr;
    try { return new reactor_engine(std::move(v)); }
    catch (...) { return nullptr; }
}

long long reactor_max_rss_kb(void) { return reactor::processMaxRssKb(); }

} // extern "C"
