// reactor/engine.hpp — 内衬釜筒壁热工核心库（直链 C++17）
//
// 物理模型（题设）:
//   筒壁 (r,z) ∈ [0.2,0.6] × [0,1], 初温 20
//   T_t = 0.1 * ( r^{-1} (r T_r)_r + T_zz )
//   顶/底/外壁绝热: T_z(z=0)=T_z(z=1)=0, T_r(r=0.6)=0
//   内壁对流:      -T_r(r=0.2,z,t) = 8 * ( u(z,t) - T(r=0.2,z,t) )
//   u 在 z<0.5 / z>=0.5 两段可取不同常数; 缓冷时为单条随时间线性变化的 u(t)
//
// 数值方法:
//   均匀 cell-centered 有限体积 (n×n 个控制体, n=32/64),
//   径向几何权重 r_i dr dz, 内部面中心差分, 内壁 Robin 用边界面对消
//   (T_s = (T_0 + (h dr/2) u)/(1 + h dr/2)), 外壁/顶底零通量;
//   时间显式 Euler, dt 取 CFL 安全值。离散能量守恒严格望远镜:
//   Σ r_i dr dz ΔT = ∫ α a h (u-T_s) dz dt (至浮点舍入)。
//
// 本库只依赖标准 C++17, 无第三方依赖; 64×64 状态与工作数组 < 64 KiB,
// 整进程峰值 RSS 远小于 32 MiB。

#ifndef REACTOR_ENGINE_HPP
#define REACTOR_ENGINE_HPP

#include <cstddef>
#include <string>
#include <vector>

namespace reactor {

constexpr double kAlpha = 0.1;   // 扩散系数
constexpr double kRIn   = 0.2;   // 内壁半径
constexpr double kROut  = 0.6;   // 外壁半径
constexpr double kZLen  = 1.0;   // z 向长度
constexpr double kH     = 8.0;    // 内壁对流系数
constexpr double kT0    = 20.0;  // 初温 / 缓冷下限
constexpr double kWallLimit = 80.0; // 缓冷结束: 全壁 <= 80

// 参数合法区间（题设）
constexpr double kUMin = 20.0, kUMax = 300.0;
constexpr double kTauMin = 0.0, kTauMax = 10.0;   // τ ∈ (0,10]
constexpr double kGMin = 0.0, kGMax = 200.0;      // G ∈ (0,200]

struct StepReport {
    int grid = 0;                 // 每向格数 (32 或 64)
    bool paramsValid = true;
    std::string error;            // 坏参原因

    double peakAbs = 0.0;         // 全程 max_{t,z} |T_inner(z,t)-T_outer(z,t)|
    double peakSigned = 0.0;      // 全程 max_{t,z} (T_inner - T_outer)
    double tPeak = 0.0;           // 峰值出现时刻（相对本工步起点）

    double tMax = 0.0;            // 末温全场最大值（含重构边界面）
    double tMin = 0.0;            // 末温全场最小值（含重构边界面）
    double innerMax = 0.0;        // 末刻内壁面温度沿 z 最大值
    double innerMin = 0.0;        // 末刻内壁面温度沿 z 最小值
    double outerMin = 0.0;        // 末刻外壁（绝热面）最低温度

    double energyResidual = 0.0;  // |蓄热增量 - 边界入热|（rdrdz 积分口径）
    double energyStored = 0.0;    // ΔE = E_end - E_start
    double energyInput = 0.0;     // Q_in（与更新同通量口径）

    double dt = 0.0;              // 实际子步长
    long long substeps = 0;       // 子步数
    double elapsedMs = 0.0;       // 本步计算耗时
    double maxRssKb = 0.0;        // 进程峰值 RSS（KB，getrusage）
};

struct CoolPoint {
    double s = 0.0;       // 该候选缓冷斜率时长
    double peak = 0.0;    // 该 s 下全程温差峰值
    double total = 0.0;   // 该 s 下总长（到全壁<=80）
};

struct CoolTrajPoint {
    double t = 0.0;       // 冷却开始后的时间
    double u = 0.0;       // 当前釜温设定
    double peakDelta = 0.0; // 截至该时刻的同 z 内外温差峰值
    double wallMax = 0.0; // 当前全壁最高温
    int phase = 0;        // 0=线性降温段 1=20 保持段
};

struct CoolReport {
    bool feasible = false;       // s∈[0,10] 内是否存在满足 ΔT峰值≤G 的解
    double s = -1.0;             // 最小 s
    double total = -1.0;         // 对应总长 = s + 保持至全壁≤80 的时间
    double peakAtS = 0.0;        // 所得 s 处的实际峰值
    double u0 = 0.0;             // 缓冷起点 u = 内壁最高温
    double G = 0.0;
    int iterations = 0;
    double elapsedMs = 0.0;
    std::vector<CoolPoint> search;      // 二分/可行性评估点（供页面画曲线）
    std::vector<CoolTrajPoint> trajectory; // 所得方案的采样轨迹
    std::string message;
};

struct StateInfo {
    int grid = 0;
    long long steps = 0;          // 已成功推进的工步数
    double simTime = 0.0;         // 累计模拟时间
    double lastULow = kT0;       // 最近工步 z<0.5 的 u（持久化，供缓冷取 u0）
    double lastUHigh = kT0;
    double tMax = kT0;
    double tMin = kT0;
    double innerMax = kT0;
};

// 单网格筒壁求解器。一个 Vessel 对应一种分辨率的一具釜壁状态。
class Vessel {
public:
    explicit Vessel(int n = 64);

    int grid() const { return n_; }
    const std::vector<double>& field() const { return T_; }
    StateInfo info() const;

    // 复位为初温 20（同时清空工步计数与最近 u）。
    void reset(double T0 = kT0);

    // 校验工步参数；非法时返回 false 并填 err，且不改变状态。
    static bool validateStep(double uLow, double uHigh, double tau, std::string* err);

    // 推进一个恒 u 工步（z<0.5=uLow, z>=0.5=uHigh），始终提交新状态。
    // 事务性的“达标才存”由上层用 clone() + 本函数 + 赋值实现。
    StepReport simulateStep(double uLow, double uHigh, double tau,
                            double cfl = 0.20);

    // 从当前状态计算缓冷方案（不修改当前状态；内部复制试验）。
    // G: 温差上限；sMax: 搜索上界（题设 10）；binaryIters: 二分次数。
    CoolReport cooling(double G, double sMax = 10.0,
                       int binaryIters = 14, double cfl = 0.35,
                       bool keepTrajectory = true) const;

    // 持久化（二进制，含魔数/版本/网格/状态/最近 u）。返回是否成功。
    bool save(const std::string& path) const;
    static Vessel load(const std::string& path, bool* ok = nullptr);

    Vessel clone() const { return *this; }

private:
    void buildGeometry();
    double lambdaMax() const;                 // 显式 Euler 稳定衰减率上界
    double chooseDt(double horizon, double cfl) const;
    void substep(double dt, const double* uCol, double& qIn);
    double innerSurfaceT(int j, double u) const;
    double wallMax() const;
    double innerWallMax() const;
    void finalExtrema(StepReport& r, double uLow, double uHigh) const;
    void trackDelta(double& peakAbs, double& peakSigned, const double* uCol) const;

    int n_;
    double dr_, dz_;
    std::vector<double> rC_, zC_;   // 控制体中心坐标
    std::vector<double> T_;        // n*n, 索引 i*n+j（i=r, j=z）
    std::vector<double> dT_;        // 工作数组
    std::vector<double> cRp_, cRm_;// 径向面系数（按 i）
    std::vector<double> cZp_, cZm_; // z 面系数（按 j）
    double beta_ = 0.0;             // h*dr/2
    double cIn_ = 0.0;             // 内壁 Robin 耦合系数 α a h/(r0 dr (1+β))
    long long steps_ = 0;
    double simTime_ = 0.0;
    double lastULow_ = kT0, lastUHigh_ = kT0;
};

// 进程峰值 RSS（KB），用于 32 MiB 内存核验。
long long processMaxRssKb();

// 参考叙事（题给 G=75 算例）的结构化结果，CLI 与 HTTP 服务共用。
struct NarrativeCase {
    std::string name;
    double uLow = 0, uHigh = 0, tau = 0, G = 75;
    bool accepted = false;        // 细格是否达标并保存
    StepReport fine, coarse;
};

struct NarrativeResult {
    double G = 75;
    NarrativeCase coldBig;        // 冷釜 (230,180,2.5) -> 107.1 闭锁
    NarrativeCase mild;           // (145,115,2) -> 63.8 通过
    NarrativeCase warmBig;        // 接续 (230,180,2.5) -> 71.0 / 206.6 / 160.4
    CoolReport cool;              // 0.815 / 2.563
    double elapsedMs = 0;
};

// 在全新（冷釜）64/32 两套引擎上顺序复现题给叙事；不触碰调用方状态。
NarrativeResult runReferenceNarrative();

} // namespace reactor

#endif // REACTOR_ENGINE_HPP
