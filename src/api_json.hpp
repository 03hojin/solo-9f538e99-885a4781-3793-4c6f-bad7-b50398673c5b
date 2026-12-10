// api_json.hpp — 核心报告 -> rjson::Value 的序列化（CLI 与 HTTP 服务共用）
#ifndef REACTOR_API_JSON_HPP
#define REACTOR_API_JSON_HPP

#include "reactor/engine.hpp"
#include "json.hpp"

namespace reactor_api {

inline rjson::Value stepJson(const reactor::StepReport& r) {
    rjson::Value o;
    o.set("grid", r.grid);
    o.set("params_valid", r.paramsValid);
    o.set("error", r.error);
    o.set("peak_abs", r.peakAbs);
    o.set("peak_signed", r.peakSigned);
    o.set("t_peak", r.tPeak);
    o.set("t_max", r.tMax);
    o.set("t_min", r.tMin);
    o.set("inner_max", r.innerMax);
    o.set("inner_min", r.innerMin);
    o.set("outer_min", r.outerMin);
    o.set("energy_residual", r.energyResidual);
    o.set("energy_stored", r.energyStored);
    o.set("energy_input", r.energyInput);
    o.set("dt", r.dt);
    o.set("substeps", (long long)r.substeps);
    o.set("elapsed_ms", r.elapsedMs);
    o.set("max_rss_kb", r.maxRssKb);
    return o;
}

inline rjson::Value coolJson(const reactor::CoolReport& c, bool includeCurve = true) {
    rjson::Value o;
    o.set("feasible", c.feasible);
    o.set("s", c.s);
    o.set("total", c.total);
    o.set("peak_at_s", c.peakAtS);
    o.set("u0", c.u0);
    o.set("G", c.G);
    o.set("iterations", c.iterations);
    o.set("elapsed_ms", c.elapsedMs);
    o.set("message", c.message);
    if (includeCurve) {
        rjson::Value arr;
        for (const auto& p : c.search) {
            rjson::Value q;
            q.set("s", p.s); q.set("peak", p.peak); q.set("total", p.total);
            arr.push(q);
        }
        o.set("search", arr);
        rjson::Value traj;
        for (const auto& p : c.trajectory) {
            rjson::Value q;
            q.set("t", p.t); q.set("u", p.u); q.set("peak_delta", p.peakDelta);
            q.set("wall_max", p.wallMax); q.set("phase", p.phase);
            traj.push(q);
        }
        o.set("trajectory", traj);
    }
    return o;
}

inline rjson::Value stateInfoJson(const reactor::StateInfo& s) {
    rjson::Value o;
    o.set("grid", s.grid);
    o.set("steps", (long long)s.steps);
    o.set("sim_time", s.simTime);
    o.set("last_u_low", s.lastULow);
    o.set("last_u_high", s.lastUHigh);
    o.set("t_max", s.tMax);
    o.set("t_min", s.tMin);
    o.set("inner_max", s.innerMax);
    return o;
}

inline rjson::Value narrativeCaseJson(const reactor::NarrativeCase& c) {
    rjson::Value o;
    o.set("name", c.name);
    o.set("u_low", c.uLow); o.set("u_high", c.uHigh); o.set("tau", c.tau);
    o.set("G", c.G); o.set("accepted", c.accepted);
    o.set("fine", stepJson(c.fine));
    o.set("coarse", stepJson(c.coarse));
    return o;
}

inline rjson::Value narrativeJson(const reactor::NarrativeResult& R) {
    rjson::Value root;
    root.set("command", "demo");
    root.set("G", R.G);
    root.set("elapsed_ms", R.elapsedMs);
    root.set("cold_big", narrativeCaseJson(R.coldBig));
    root.set("mild", narrativeCaseJson(R.mild));
    root.set("warm_big", narrativeCaseJson(R.warmBig));
    root.set("cool", coolJson(R.cool));
    root.set("max_rss_kb", (double)reactor::processMaxRssKb());
    return root;
}

} // namespace reactor_api

#endif
