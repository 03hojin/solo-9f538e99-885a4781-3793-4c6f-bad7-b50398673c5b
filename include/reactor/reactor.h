/* reactor/reactor.h — 内衬釜热工库 C ABI（台架可直接链接 libreactor_core）
 *
 * 纯 C 接口，便于 C/C++ 台架、脚本或其它语言 FFI 直接链接。
 * 所有报告数值口径与 include/reactor/engine.hpp 一致。
 * 线程安全：每个 reactor_engine* 实例独立；多线程使用请各建实例或加锁。
 */
#ifndef REACTOR_C_H
#define REACTOR_C_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REACTOR_API_VERSION 1

/* 返回码 */
enum {
    REACTOR_OK = 0,            /* 工步合法且细格达标，新温已提交（保存） */
    REACTOR_LOCKED = 2,        /* 超限闭锁：状态保持原态 */
    REACTOR_BAD_PARAM = 3,     /* 坏参：状态保持原态 */
    REACTOR_ERROR = -1         /* 其它错误（如 G 非法、IO 失败） */
};

typedef struct reactor_engine reactor_engine;

typedef struct {
    int grid;
    int params_valid;
    char error[256];

    double peak_abs;
    double peak_signed;
    double t_peak;

    double t_max;
    double t_min;
    double inner_max;
    double inner_min;
    double outer_min;

    double energy_residual;
    double energy_stored;
    double energy_input;

    double dt;
    long long substeps;
    double elapsed_ms;
    double max_rss_kb;
} reactor_step_report;

typedef struct {
    int feasible;
    double s;
    double total;
    double peak_at_s;
    double u0;
    double G;
    int iterations;
    double elapsed_ms;
    char message[256];
} reactor_cool_report;

typedef struct {
    int grid;
    long long steps;
    double sim_time;
    double last_u_low;
    double last_u_high;
    double t_max;
    double t_min;
    double inner_max;
} reactor_state_info;

/* 库版本字符串 */
const char* reactor_version(void);

/* 创建指定分辨率（32 或 64）的冷釜引擎，初温 20。失败返回 NULL。 */
reactor_engine* reactor_engine_create(int grid);
void reactor_engine_destroy(reactor_engine* eng);

/* 复位为初温 20（清空工步计数与最近 u）。 */
void reactor_engine_reset(reactor_engine* eng);

int reactor_engine_grid(const reactor_engine* eng);
int reactor_engine_info(const reactor_engine* eng, reactor_state_info* out);

/* 无条件推进一个工步并提交（模拟口径，供双网格镜像/台架精细使用）。
 * 参数非法时返回 REACTOR_BAD_PARAM 且状态不变。 */
int reactor_simulate_step(reactor_engine* eng,
                          double u_low, double u_high, double tau,
                          reactor_step_report* rep);

/* 事务性提交：在副本上跑细格(本引擎)工步，仅当 peak_abs <= G 且参数合法
 * 时才把新温写回引擎；否则引擎保持原态（闭锁保原态）。
 * 返回 REACTOR_OK / REACTOR_LOCKED / REACTOR_BAD_PARAM。 */
int reactor_submit_step(reactor_engine* eng, double G,
                        double u_low, double u_high, double tau,
                        reactor_step_report* rep);

/* 缓冷求解（不改引擎状态）。G∈(0,200]。 */
int reactor_cool(const reactor_engine* eng, double G,
                 reactor_cool_report* out);

/* 状态持久化（二进制原子写）。成功返回 1。 */
int reactor_save(const reactor_engine* eng, const char* path);
reactor_engine* reactor_load(const char* path);

/* 进程峰值 RSS（KiB），用于 32 MiB 内存核验。 */
long long reactor_max_rss_kb(void);

#ifdef __cplusplus
}
#endif

#endif /* REACTOR_C_H */
