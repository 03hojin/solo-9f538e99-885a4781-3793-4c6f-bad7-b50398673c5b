# 内衬釜热工排程页镜像：多阶段构建，运行时只含静态链接 libstdc++ 的 server 与页面。
# 构建上下文为项目根目录：docker compose build 或 docker build -t reactor-scheduler .
FROM gcc:12-bookworm AS builder
WORKDIR /build
COPY Makefile ./
COPY include ./include
COPY src ./src
COPY tests ./tests
# 核心库与 server/cli 全部在此编译；LDFLAGS 静态化 libstdc++/libgcc，
# 运行阶段只需 debian-slim 的 libc，无需 apt 安装任何运行依赖。
RUN make -j2 all bench LDFLAGS="-static-libstdc++ -static-libgcc"

FROM debian:bookworm-slim AS runtime
WORKDIR /app
RUN groupadd -r reactor && useradd -r -g reactor -u 10001 reactor \
    && mkdir -p /data && chown -R reactor:reactor /data
COPY --from=builder /build/build/reactor-server /app/reactor-server
COPY --from=builder /build/build/reactor-cli     /app/reactor-cli
COPY web /app/web
COPY samples /app/samples
ENV WEB_DIR=/app/web \
    DATA_DIR=/data \
    PORT=8080
EXPOSE 8080
VOLUME ["/data"]
USER reactor
ENTRYPOINT ["/app/reactor-server"]
CMD ["--port", "8080", "--web", "/app/web", "--data", "/data"]
