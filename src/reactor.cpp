// reactor.cpp — 筒壁热工核心库实现（见 engine.hpp 的方法与离散说明）
#include "reactor/engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <numeric>
#include <sys/resource.h>
#include <chrono>

namespace reactor {

using clock_ = std::chrono::steady_clock;
static double msSince(clock_::time_point t0) {
    return std::chrono::duration<double, std::milli>(clock_::now() - t0).count();
}

long long processMaxRssKb() {
    struct rusage ru {};
    if (getrusage(RUSAGE_SELF, &ru) == 0) return (long long)ru.ru_maxrss; // Linux: KiB
    return -1;
}

Vessel::Vessel(int n) : n_(n) {
    if (n_ < 4) n_ = 4;
    buildGeometry();
    reset(kT0);
}

void Vessel::buildGeometry() {
    dr_ = (kROut - kRIn) / n_;
    dz_ = kZLen / n_;
    rC_.resize(n_);
    zC_.resize(n_);
    for (int i = 0; i < n_; ++i) rC_[i] = kRIn + (i + 0.5) * dr_;
    for (int j = 0; j < n_; ++j) zC_[j] = (j + 0.5) * dz_;
    T_.assign((size_t)n_ * n_, kT0);
    dT_.assign((size_t)n_ * n_, 0.0);
    cRp_.assign(n_, 0.0);
    cRm_.assign(n_, 0.0);
    cZp_.assign(n_, kAlpha / (dz_ * dz_));
    cZm_.assign(n_, kAlpha / (dz_ * dz_));
    for (int i = 0; i < n_; ++i) {
        double rp = rC_[i] + 0.5 * dr_;
        double rm = rC_[i] - 0.5 * dr_;
        cRp_[i] = kAlpha * rp / (rC_[i] * dr_ * dr_);
        cRm_[i] = kAlpha * rm / (rC_[i] * dr_ * dr_);
    }
    beta_ = 0.5 * kH * dr_;
    double kRobin = kH / (1.0 + beta_);            // 对消后的内壁面梯度系数
    cIn_ = kAlpha * kRIn * kRobin / (rC_[0] * dr_);
    // 边界零通量面：对应方向系数在 kernel 中按 i/j 边界跳过（等价系数置 0）
    cRp_[n_ - 1] = 0.0; // r=kROut 外壁绝热
    cRm_[0] = 0.0;     // r=kRIn 内侧面改走 Robin cIn_
    cZp_[n_ - 1] = 0.0; // z=1 顶绝热
    cZm_[0] = 0.0;      // z=0 底绝热
}

void Vessel::reset(double T0) {
    std::fill(T_.begin(), T_.end(), T0);
    std::fill(dT_.begin(), dT_.end(), 0.0);
    steps_ = 0;
    simTime_ = 0.0;
    lastULow_ = lastUHigh_ = kT0;
}

StateInfo Vessel::info() const {
    StateInfo s;
    s.grid = n_;
    s.steps = steps_;
    s.simTime = simTime_;
    s.lastULow = lastULow_;
    s.lastUHigh = lastUHigh_;
    s.tMax = s.tMin = T_.empty() ? kT0 : T_[0];
    for (double x : T_) { s.tMax = std::max(s.tMax, x); s.tMin = std::min(s.tMin, x); }
    s.innerMax = innerWallMax();
    return s;
}

bool Vessel::validateStep(double uLow, double uHigh, double tau, std::string* err) {
    auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
    if (!std::isfinite(uLow) || !std::isfinite(uHigh) || !std::isfinite(tau))
        return fail("参数必须为有限数值");
    if (uLow < kUMin || uLow > kUMax)
        return fail("z<0.5 段釜温 uLow 必须 ∈ [20,300]");
    if (uHigh < kUMin || uHigh > kUMax)
        return fail("z≥0.5 段釜温 uHigh 必须 ∈ [20,300]");
    if (!(tau > kTauMin && tau <= kTauMax))
        return fail("工步时长 τ 必须 ∈ (0,10]");
    return true;
}

double Vessel::lambdaMax() const {
    // 内部单元（四邻面均为中心差分）的最大显式 Euler 衰减率
    return 2.0 * kAlpha * (1.0 / (dr_ * dr_) + 1.0 / (dz_ * dz_));
}

double Vessel::chooseDt(double horizon, double cfl) const {
    double dt = cfl / lambdaMax();
    if (dt > horizon) dt = horizon;
    return dt;
}

double Vessel::innerSurfaceT(int j, double u) const {
    // 由 Robin 边界条件与首控制体中心 (距面 dr/2) 对消得到的壁面温度
    double t0 = T_[(size_t)0 * n_ + j];
    return (t0 + beta_ * u) / (1.0 + beta_);
}

double Vessel::wallMax() const {
    double m = -1e300;
    for (double x : T_) m = std::max(m, x);
    for (int j = 0; j < n_; ++j) {
        // 内壁面（用最近一次施加的 u 重构；冷却保持段 u=20 时由调用方保证 T_ 已推进）
        // 这里保守地把首行中心与末行中心纳入即可覆盖；壁面重构值见 trackDelta。
        m = std::max(m, T_[(size_t)0 * n_ + j]);
        m = std::max(m, T_[(size_t)(n_ - 1) * n_ + j]);
    }
    return m;
}

double Vessel::innerWallMax() const {
    double m = -1e300;
    for (int j = 0; j < n_; ++j) {
        double u = (zC_[j] < 0.5) ? lastULow_ : lastUHigh_;
        m = std::max(m, innerSurfaceT(j, u));
    }
    return m;
}

void Vessel::trackDelta(double& peakAbs, double& peakSigned, const double* uCol) const {
    for (int j = 0; j < n_; ++j) {
        double tin = innerSurfaceT(j, uCol[j]);
        double tout = T_[(size_t)(n_ - 1) * n_ + j]; // 外壁绝热面 ≈ 末控制体中心
        double d = tin - tout;
        peakAbs = std::max(peakAbs, std::fabs(d));
        peakSigned = std::max(peakSigned, d);
    }
}

void Vessel::substep(double dt, const double* uCol, double& qIn) {
    const int n = n_;
    // 保守通量内核：dT/dt 为有限体积散度；同面通量在相邻单元间严格抵消。
    for (int i = 0; i < n; ++i) {
        const size_t base = (size_t)i * n;
        for (int j = 0; j < n; ++j) {
            const size_t k = base + j;
            const double v = T_[k];
            double d = 0.0;
            if (i == 0) {
                d += cIn_ * (uCol[j] - v);          // 内壁 Robin 入流
            } else {
                d += cRm_[i] * (T_[k - n] - v);    // r 负向面
            }
            if (i < n - 1) d += cRp_[i] * (T_[k + n] - v); // r 正向面（最外为 0 系数?）
            // 注意 cRp_[n-1]=0 但 i<n-1 时使用；i=n-1 已跳过外壁面
            if (j > 0) d += cZm_[j] * (T_[k - 1] - v);
            if (j < n - 1) d += cZp_[j] * (T_[k + 1] - v);
            dT_[k] = dt * d;
        }
    }
    // 与更新同口径的边界入热累计（望远镜后的内壁通量）:
    // Q += dt * dz * Σ_j α a * h/(1+β) * (u_j - T_{0,j})
    double q = 0.0;
    const double kRobin = kH / (1.0 + beta_);
    for (int j = 0; j < n; ++j)
        q += kAlpha * kRIn * kRobin * dz_ * (uCol[j] - T_[j]);
    qIn += dt * q;
    for (size_t k = 0; k < T_.size(); ++k) T_[k] += dT_[k];
}

void Vessel::finalExtrema(StepReport& r, double uLow, double uHigh) const {
    r.tMax = r.tMin = T_[0];
    for (double x : T_) { r.tMax = std::max(r.tMax, x); r.tMin = std::min(r.tMin, x); }
    r.innerMax = -1e300; r.innerMin = 1e300; r.outerMin = 1e300;
    for (int j = 0; j < n_; ++j) {
        double u = (zC_[j] < 0.5) ? uLow : uHigh;
        double ts = innerSurfaceT(j, u);
        r.innerMax = std::max(r.innerMax, ts);
        r.innerMin = std::min(r.innerMin, ts);
        r.tMax = std::max(r.tMax, ts);
        r.tMin = std::min(r.tMin, ts);
        double tb = T_[(size_t)(n_ - 1) * n_ + j];
        r.outerMin = std::min(r.outerMin, tb);
        r.tMin = std::min(r.tMin, tb);
    }
}

StepReport Vessel::simulateStep(double uLow, double uHigh, double tau, double cfl) {
    StepReport r;
    r.grid = n_;
    auto t0 = clock_::now();
    std::string err;
    if (!validateStep(uLow, uHigh, tau, &err)) {
        r.paramsValid = false;
        r.error = err;
        r.elapsedMs = msSince(t0);
        r.maxRssKb = (double)processMaxRssKb();
        return r;
    }
    std::vector<double> uCol(n_);
    for (int j = 0; j < n_; ++j) uCol[j] = (zC_[j] < 0.5) ? uLow : uHigh;

    double dtTarget = chooseDt(tau, cfl);
    long long ns = (long long)std::ceil(tau / dtTarget - 1e-12);
    if (ns < 1) ns = 1;
    double dt = tau / (double)ns;
    r.dt = dt;
    r.substeps = ns;

    double E0 = 0.0;
    for (int i = 0; i < n_; ++i)
        for (int j = 0; j < n_; ++j)
            E0 += T_[(size_t)i * n_ + j] * rC_[i] * dr_ * dz_;

    double peakAbs = 0.0, peakSigned = 0.0, tPeak = 0.0;
    trackDelta(peakAbs, peakSigned, uCol.data()); // t=0 初刻
    double qIn = 0.0;
    double t = 0.0;
    for (long long s = 0; s < ns; ++s) {
        substep(dt, uCol.data(), qIn);
        t += dt;
        double pa = 0.0, ps = 0.0;
        trackDelta(pa, ps, uCol.data());
        if (pa > peakAbs) { peakAbs = pa; tPeak = t; }
        peakSigned = std::max(peakSigned, ps);
    }

    double E1 = 0.0;
    for (int i = 0; i < n_; ++i)
        for (int j = 0; j < n_; ++j)
            E1 += T_[(size_t)i * n_ + j] * rC_[i] * dr_ * dz_;

    r.peakAbs = peakAbs;
    r.peakSigned = peakSigned;
    r.tPeak = tPeak;
    r.energyStored = E1 - E0;
    r.energyInput = qIn;
    r.energyResidual = std::fabs((E1 - E0) - qIn);
    finalExtrema(r, uLow, uHigh);

    steps_ += 1;
    simTime_ += tau;
    lastULow_ = uLow;
    lastUHigh_ = uHigh;
    r.elapsedMs = msSince(t0);
    r.maxRssKb = (double)processMaxRssKb();
    return r;
}

CoolReport Vessel::cooling(double G, double sMax, int binaryIters, double cfl,
                           bool keepTrajectory) const {
    CoolReport rep;
    rep.G = G;
    auto t0 = clock_::now();
    if (!(G > kGMin && G <= kGMax)) {
        rep.message = "G 必须 ∈ (0,200]";
        rep.elapsedMs = msSince(t0);
        return rep;
    }
    const double u0 = innerWallMax();
    rep.u0 = u0;
    const double coolDt = cfl / lambdaMax();

    std::vector<double> uCol(n_, u0);

    struct Trial { double peak; double total; };
    auto runTrial = [&](double s, bool sample) -> Trial {
        Vessel c = *this; // 复制当前壁温状态
        std::fill(uCol.begin(), uCol.end(), u0);
        double peak = 0.0;
        double total = s;
        double pa0 = 0, ps0 = 0;
        c.trackDelta(pa0, ps0, uCol.data());
        peak = std::max(peak, pa0);

        std::vector<CoolTrajPoint> traj;
        auto sampleAt = [&](double t, double u) {
            double pa = 0, ps = 0;
            c.trackDelta(pa, ps, uCol.data());
            CoolTrajPoint p; p.t = t; p.u = u; p.peakDelta = pa; p.wallMax = c.wallMax();
            p.phase = (t < s - 1e-12) ? 0 : 1;
            traj.push_back(p);
        };
        long long sampleEvery = 1;
        long long estSteps = (long long)std::ceil(s / coolDt) +
                             (long long)std::ceil(6.0 / coolDt);
        if (sample) sampleEvery = std::max(1LL, estSteps / 140);

        if (s > 0.0) {
            long long nR = (long long)std::ceil(s / coolDt - 1e-12);
            if (nR < 1) nR = 1;
            double dtr = s / (double)nR;
            for (long long k = 0; k < nR; ++k) {
                double tm = (k + 0.5) * dtr;
                double frac = std::min(1.0, tm / s);
                double u = u0 + (kT0 - u0) * frac; // 线性降至 20
                std::fill(uCol.begin(), uCol.end(), u);
                double q = 0.0;
                c.substep(dtr, uCol.data(), q);
                double pa = 0, ps = 0;
                c.trackDelta(pa, ps, uCol.data());
                peak = std::max(peak, pa);
                if (sample && (k % sampleEvery == 0)) sampleAt(tm, u);
            }
        }
        // 保持段 u=20，直到全壁最高温 <= 80
        std::fill(uCol.begin(), uCol.end(), kT0);
        long long guard = 0;
        long long holdSteps = 0;
        while (c.wallMax() > kWallLimit) {
            double q = 0.0;
            c.substep(coolDt, uCol.data(), q);
            total += coolDt;
            ++holdSteps;
            double pa = 0, ps = 0;
            c.trackDelta(pa, ps, uCol.data());
            peak = std::max(peak, pa);
            if (sample && (holdSteps % sampleEvery == 0)) sampleAt(total, kT0);
            if (++guard > 5000000) { total = -1.0; break; } // 保护：不应发生
        }
        if (sample) {
            CoolTrajPoint end; end.t = total; end.u = kT0;
            double pa = 0, ps = 0; c.trackDelta(pa, ps, uCol.data());
            end.peakDelta = pa; end.wallMax = c.wallMax(); end.phase = 1;
            traj.push_back(end);
            rep.trajectory = std::move(traj);
        }
        return {peak, total};
    };

    // 可行性端点 s=sMax
    Trial hi = runTrial(sMax, false);
    CoolPoint cpHi; cpHi.s = sMax; cpHi.peak = hi.peak; cpHi.total = hi.total;
    rep.search.push_back(cpHi);
    if (hi.total < 0 || hi.peak > G + 1e-9) {
        rep.feasible = false;
        rep.message = "在 s∈[0,10] 内，即使以最长 10 时间单位缓冷，同 z 内外温差峰值仍 > G（或未在保护步数内降到 80），无解。";
        rep.elapsedMs = msSince(t0);
        return rep;
    }

    double lo = 0.0, hiS = sMax;
    for (int it = 0; it < binaryIters; ++it) {
        double mid = 0.5 * (lo + hiS);
        Trial m = runTrial(mid, false);
        CoolPoint cp; cp.s = mid; cp.peak = m.peak; cp.total = m.total;
        rep.search.push_back(cp);
        if (m.peak <= G) hiS = mid;
        else lo = mid;
    }
    rep.iterations = binaryIters + 1;

    Trial star = runTrial(hiS, keepTrajectory);
    rep.feasible = true;
    rep.s = hiS;
    rep.total = star.total;
    rep.peakAtS = star.peak;
    rep.message = "ok";

    std::sort(rep.search.begin(), rep.search.end(),
              [](const CoolPoint& a, const CoolPoint& b) { return a.s < b.s; });
    rep.elapsedMs = msSince(t0);
    return rep;
}

// ---------------- 持久化 ----------------
namespace {
#pragma pack(push, 1)
struct StateFileHeader {
    char magic[4] = {'R', 'C', 'T', 'R'};
    int32_t version = 1;
    int32_t n = 0;
    double alpha = kAlpha, rIn = kRIn, rOut = kROut, zLen = kZLen, h = kH, t0 = kT0;
    double lastULow = kT0, lastUHigh = kT0;
    double simTime = 0.0;
    int64_t steps = 0;
};
#pragma pack(pop)
} // namespace

bool Vessel::save(const std::string& path) const {
    StateFileHeader h;
    h.n = n_;
    h.lastULow = lastULow_;
    h.lastUHigh = lastUHigh_;
    h.simTime = simTime_;
    h.steps = (int64_t)steps_;
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(&h), sizeof(h));
        f.write(reinterpret_cast<const char*>(T_.data()),
                (std::streamsize)(T_.size() * sizeof(double)));
        if (!f) return false;
    }
    // 原子替换
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

Vessel Vessel::load(const std::string& path, bool* ok) {
    Vessel v(64); // 先构造，下面覆盖
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (ok) *ok = false; return v; }
    StateFileHeader h;
    f.read(reinterpret_cast<char*>(&h), sizeof(h));
    if (!f || std::string(h.magic, 4) != "RCTR" || h.version != 1 ||
        (h.n != 32 && h.n != 64)) {
        if (ok) *ok = false;
        return v;
    }
    v = Vessel(h.n);
    f.read(reinterpret_cast<char*>(v.T_.data()),
           (std::streamsize)(v.T_.size() * sizeof(double)));
    if (!f) { if (ok) *ok = false; return v; }
    v.lastULow_ = h.lastULow;
    v.lastUHigh_ = h.lastUHigh;
    v.simTime_ = h.simTime;
    v.steps_ = (long long)h.steps;
    if (ok) *ok = true;
    return v;
}

// ---------------- 参考叙事 ----------------
NarrativeResult runReferenceNarrative() {
    NarrativeResult R;
    auto t0 = clock_::now();
    const double G = 75.0;
    R.G = G;

    Vessel f64(64), c32(32);

    auto runPair = [&](NarrativeCase& nc, Vessel& f, Vessel& c,
                       double ulo, double uhi, double tau) {
        nc.name = ""; nc.uLow = ulo; nc.uHigh = uhi; nc.tau = tau; nc.G = G;
        // 事务性：在副本上计算，细格达标才提交
        Vessel ft = f.clone();
        nc.fine = ft.simulateStep(ulo, uhi, tau);
        Vessel ct = c.clone();
        nc.coarse = ct.simulateStep(ulo, uhi, tau);
        nc.accepted = nc.fine.paramsValid && nc.fine.peakAbs <= G;
        if (nc.accepted) {
            f = std::move(ft);
            c = std::move(ct);
        }
    };

    R.coldBig.name = "冷釜直推 (230,180,2.5)";
    runPair(R.coldBig, f64, c32, 230, 180, 2.5);
    R.mild.name = "预热工步 (145,115,2)";
    runPair(R.mild, f64, c32, 145, 115, 2.0);
    R.warmBig.name = "接续强推 (230,180,2.5)";
    runPair(R.warmBig, f64, c32, 230, 180, 2.5);

    R.cool = f64.cooling(G);
    R.elapsedMs = msSince(t0);
    return R;
}

} // namespace reactor
