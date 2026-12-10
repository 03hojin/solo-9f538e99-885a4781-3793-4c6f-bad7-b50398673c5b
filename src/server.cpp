// server.cpp — 排程页 HTTP 服务：直链 reactor 核心库，提供静态页面与 JSON API。
// 仅用 POSIX socket + 标准库，无第三方依赖；每连接一线程，会话加锁串行化计算。
#include "reactor/engine.hpp"
#include "reactor/reactor.h"
#include "json.hpp"
#include "api_json.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using rjson::Value;

namespace {

struct Session {
    std::mutex mtx;
    reactor::Vessel fine{64};
    reactor::Vessel coarse{32};
    double G = 75.0;
    std::string dataDir;
    std::string webDir;
    std::vector<Value> history; // 最近工步记录（JSON）
};

std::string envOr(const char* k, const std::string& def) {
    const char* v = std::getenv(k);
    return v && *v ? std::string(v) : def;
}
int argOr(int argc, char** argv, const std::string& key, int def) {
    std::string flag = "--" + key;
    for (int i = 1; i < argc; ++i)
        if (flag == argv[i] && i + 1 < argc) return std::atoi(argv[i + 1]);
    const char* e = std::getenv("PORT");
    if (key == "port" && e) return std::atoi(e);
    return def;
}
std::string argStr(int argc, char** argv, const std::string& key, const std::string& def) {
    std::string flag = "--" + key;
    for (int i = 1; i < argc; ++i)
        if (flag == argv[i] && i + 1 < argc) return argv[i + 1];
    return def;
}

std::string statusText(int code) {
    switch (code) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 500: return "Internal Server Error";
        default: return "OK";
    }
}

void sendAll(int fd, const std::string& bytes) {
    size_t off = 0;
    while (off < bytes.size()) {
        ssize_t n = ::send(fd, bytes.data() + off, bytes.size() - off, MSG_NOSIGNAL);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

void sendResponse(int fd, int code, const std::string& contentType, const std::string& body) {
    std::ostringstream h;
    h << "HTTP/1.1 " << code << " " << statusText(code) << "\r\n"
      << "Content-Type: " << contentType << "; charset=utf-8\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Connection: close\r\n"
      << "Cache-Control: no-store\r\n"
      << "Access-Control-Allow-Origin: *\r\n\r\n";
    sendAll(fd, h.str());
    sendAll(fd, body);
}

void sendJson(int fd, int code, const Value& v) {
    sendResponse(fd, code, "application/json", v.dump(2));
}

std::string readFile(const std::string& path, bool* ok = nullptr) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { if (ok) *ok = false; return {}; }
    std::ostringstream ss;
    ss << f.rdbuf();
    if (ok) *ok = true;
    return ss.str();
}

std::string mimeFor(const std::string& path) {
    if (path.size() >= 5 && path.compare(path.size()-5,5,".html")==0) return "text/html";
    if (path.size() >= 3 && path.compare(path.size()-3,3,".js")==0) return "application/javascript";
    if (path.size() >= 4 && path.compare(path.size()-4,4,".css")==0) return "text/css";
    if (path.size() >= 5 && path.compare(path.size()-5,5,".json")==0) return "application/json";
    if (path.size() >= 4 && path.compare(path.size()-4,4,".svg")==0) return "image/svg+xml";
    if (path.size() >= 4 && path.compare(path.size()-4,4,".ico")==0) return "image/x-icon";
    return "application/octet-stream";
}

// 读取一个完整 HTTP 请求（头部 + Content-Length 体）
struct Request {
    std::string method, target, path, body;
    std::map<std::string,std::string> headers;
};

bool readRequest(int fd, Request& req) {
    std::string buf;
    char tmp[8192];
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos && buf.size() < 65536) {
        ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) return false;
        buf.append(tmp, (size_t)n);
        headerEnd = buf.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) return false;
    std::string head = buf.substr(0, headerEnd);
    std::string rest = buf.substr(headerEnd + 4);
    std::istringstream hs(head);
    std::string line;
    if (!std::getline(hs, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    {
        std::istringstream rl(line);
        rl >> req.method >> req.target;
    }
    while (std::getline(hs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string k = line.substr(0, colon);
        std::string v = line.substr(colon + 1);
        while (!v.empty() && (v[0]==' '||v[0]=='\t')) v.erase(v.begin());
        for (auto& c : k) c = (char)std::tolower((unsigned char)c);
        req.headers[k] = v;
    }
    req.path = req.target;
    if (auto q = req.path.find('?'); q != std::string::npos) req.path.erase(q);
    long long contentLength = 0;
    if (auto it = req.headers.find("content-length"); it != req.headers.end())
        contentLength = std::atoll(it->second.c_str());
    req.body = rest;
    while ((long long)req.body.size() < contentLength) {
        ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        req.body.append(tmp, (size_t)n);
    }
    if ((long long)req.body.size() > contentLength) req.body.resize((size_t)contentLength);
    return true;
}

Value stateJson(Session& s) {
    Value o;
    o.set("ok", true);
    o.set("G", s.G);
    o.set("data_dir", s.dataDir);
    Value f = reactor_api::stateInfoJson(s.fine.info());
    Value c = reactor_api::stateInfoJson(s.coarse.info());
    f.set("role", "fine-64-authoritative");
    c.set("role", "coarse-32-report");
    o.set("fine", f);
    o.set("coarse", c);
    Value hist;
    for (const auto& h : s.history) hist.push(h);
    o.set("history", hist);
    o.set("rss_kb", (double)reactor::processMaxRssKb());
    return o;
}

void persistSession(Session& s) {
    fs::create_directories(s.dataDir);
    s.fine.save(s.dataDir + "/vessel-64.bin");
    s.coarse.save(s.dataDir + "/vessel-32.bin");
    std::ofstream gf(s.dataDir + "/settings.json", std::ios::trunc);
    if (gf) gf << "{\"G\":" << s.G << "}\n";
}

void loadSession(Session& s) {
    fs::create_directories(s.dataDir);
    bool ok64 = false, ok32 = false;
    reactor::Vessel f64 = reactor::Vessel::load(s.dataDir + "/vessel-64.bin", &ok64);
    reactor::Vessel c32 = reactor::Vessel::load(s.dataDir + "/vessel-32.bin", &ok32);
    if (ok64) s.fine = std::move(f64);
    if (ok32) s.coarse = std::move(c32);
    std::ifstream gf(s.dataDir + "/settings.json");
    if (gf) {
        std::string txt((std::istreambuf_iterator<char>(gf)), std::istreambuf_iterator<char>());
        Value j; std::string err;
        if (rjson::parse(txt, j, &err) && j.has("G")) {
            double G = j.at("G").num;
            if (G > 0 && G <= 200) s.G = G;
        }
    }
    std::cout << "[server] session loaded: fine=" << (ok64 ? "persisted" : "cold")
              << " coarse=" << (ok32 ? "persisted" : "cold")
              << " G=" << s.G << "\n";
}

void handleStatic(int fd, const Request& req, Session& s) {
    std::string p = req.path;
    if (p == "/" || p == "/index.html") p = "/index.html";
    // 白名单静态资源，杜绝路径穿越
    static const std::map<std::string, std::string> allowed = {
        {"/index.html", "index.html"}, {"/app.js", "app.js"},
        {"/styles.css", "styles.css"}, {"/favicon.ico", "favicon.ico"}
    };
    auto it = allowed.find(p);
    if (it == allowed.end()) { sendResponse(fd, 404, "text/plain", "not found"); return; }
    std::string full = s.webDir + "/" + it->second;
    bool ok = false;
    std::string body = readFile(full, &ok);
    if (!ok) { sendResponse(fd, 404, "text/plain", "missing " + it->second); return; }
    sendResponse(fd, 200, mimeFor(full), body);
}

void handleApi(int fd, const Request& req, Session& s) {
    if (req.path == "/api/health" && req.method == "GET") {
        Value o; o.set("ok", true); o.set("service", "reactor-scheduler");
        o.set("version", reactor_version());
        o.set("time", (long long)std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
        sendJson(fd, 200, o);
        return;
    }
    if (req.path == "/api/state" && req.method == "GET") {
        std::lock_guard<std::mutex> lk(s.mtx);
        sendJson(fd, 200, stateJson(s));
        return;
    }
    if (req.path == "/api/reset" && req.method == "POST") {
        std::lock_guard<std::mutex> lk(s.mtx);
        s.fine.reset(20.0);
        s.coarse.reset(20.0);
        s.history.clear();
        std::error_code ec;
        fs::remove(s.dataDir + "/vessel-64.bin", ec);
        fs::remove(s.dataDir + "/vessel-32.bin", ec);
        fs::remove(s.dataDir + "/settings.json", ec);
        Value o = stateJson(s);
        o.set("reset", true);
        o.set("message", "釜体已复位为初温 20，已清除持久化新温与工步记录。");
        sendJson(fd, 200, o);
        return;
    }
    if (req.path == "/api/step" && req.method == "POST") {
        Value body; std::string perr;
        if (!rjson::parse(req.body, body, &perr)) {
            Value e; e.set("ok", false); e.set("error", "请求体不是合法 JSON: " + perr);
            sendJson(fd, 400, e); return;
        }
        double G = body.numOr("G", s.G);
        double ulo = body.numOr("uLow", 145.0);
        double uhi = body.numOr("uHigh", 115.0);
        double tau = body.numOr("tau", 2.0);
        if (!(G > 0 && G <= 200)) {
            Value e; e.set("ok", false); e.set("error", "G 必须 ∈ (0,200]");
            sendJson(fd, 400, e); return;
        }
        std::string verr;
        if (!reactor::Vessel::validateStep(ulo, uhi, tau, &verr)) {
            Value e; e.set("ok", false); e.set("error", verr);
            sendJson(fd, 400, e); return;
        }
        std::lock_guard<std::mutex> lk(s.mtx);
        // 双网格均在副本上演算；细格（64）达标才整体提交并落盘，否则全部丢弃保原态。
        reactor::Vessel ft = s.fine.clone();
        reactor::StepReport rf = ft.simulateStep(ulo, uhi, tau);
        reactor::Vessel ct = s.coarse.clone();
        reactor::StepReport rc = ct.simulateStep(ulo, uhi, tau);
        bool accepted = rf.peakAbs <= G;
        Value resp;
        resp.set("ok", true);
        resp.set("G", G);
        resp.set("uLow", ulo); resp.set("uHigh", uhi); resp.set("tau", tau);
        resp.set("fine", reactor_api::stepJson(rf));
        resp.set("coarse", reactor_api::stepJson(rc));
        resp.set("accepted", accepted);
        resp.set("locked", !accepted);
        resp.set("decision", accepted ? "accepted" : "locked");
        if (accepted) {
            s.fine = std::move(ft);
            s.coarse = std::move(ct);
            s.G = G;
            persistSession(s);
            resp.set("reason", "细格 64×64 全程峰值 " + std::to_string(rf.peakAbs) +
                               " ≤ G=" + std::to_string(G) + "，新温已保存（重启保留）。");
            Value h;
            h.set("kind", "step"); h.set("uLow", ulo); h.set("uHigh", uhi); h.set("tau", tau);
            h.set("G", G); h.set("decision", "accepted");
            h.set("peak64", rf.peakAbs); h.set("peak32", rc.peakAbs);
            h.set("tMax64", rf.tMax); h.set("tMin64", rf.tMin);
            h.set("energyResidual", rf.energyResidual);
            s.history.push_back(std::move(h));
            if (s.history.size() > 60) s.history.erase(s.history.begin());
        } else {
            resp.set("reason", "超限闭锁：细格 64×64 全程同 z 内外温差峰值 " +
                               std::to_string(rf.peakAbs) + " > G=" + std::to_string(G) +
                               "；工步未提交，釜体保持原态。");
            Value h;
            h.set("kind", "step"); h.set("uLow", ulo); h.set("uHigh", uhi); h.set("tau", tau);
            h.set("G", G); h.set("decision", "locked");
            h.set("peak64", rf.peakAbs); h.set("peak32", rc.peakAbs);
            s.history.push_back(std::move(h));
            if (s.history.size() > 60) s.history.erase(s.history.begin());
        }
        resp.set("state", stateJson(s));
        sendJson(fd, accepted ? 200 : 200, resp);
        return;
    }
    if (req.path == "/api/cool" && req.method == "POST") {
        Value body; std::string perr;
        if (!rjson::parse(req.body, body, &perr)) {
            Value e; e.set("ok", false); e.set("error", "请求体不是合法 JSON: " + perr);
            sendJson(fd, 400, e); return;
        }
        double G = body.numOr("G", s.G);
        int iters = (int)body.numOr("iters", 14);
        if (iters < 4) iters = 4;
        if (iters > 20) iters = 20;
        if (!(G > 0 && G <= 200)) {
            Value e; e.set("ok", false); e.set("error", "G 必须 ∈ (0,200]");
            sendJson(fd, 400, e); return;
        }
        std::lock_guard<std::mutex> lk(s.mtx);
        reactor::CoolReport c = s.fine.cooling(G, 10.0, iters, 0.35, true);
        Value resp;
        resp.set("ok", true);
        resp.set("cool", reactor_api::coolJson(c));
        resp.set("state", stateJson(s));
        sendJson(fd, 200, resp);
        return;
    }
    if (req.path == "/api/demo" && (req.method == "POST" || req.method == "GET")) {
        // 参考叙事在独立冷釜上复现，不触碰当前会话状态。
        auto R = reactor::runReferenceNarrative();
        sendJson(fd, 200, reactor_api::narrativeJson(R));
        return;
    }
    if (req.path.rfind("/api/", 0) == 0) {
        Value e; e.set("ok", false); e.set("error", "unknown api path: " + req.path);
        sendJson(fd, 404, e); return;
    }
    handleStatic(fd, req, s);
}

void handleConnection(int fd, Session& s) {
    struct timeval tv{30, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    Request req;
    if (!readRequest(fd, req)) { sendResponse(fd, 400, "text/plain", "bad request"); return; }
    try {
        if (req.path.rfind("/api/", 0) == 0) handleApi(fd, req, s);
        else if (req.method == "GET") handleStatic(fd, req, s);
        else sendResponse(fd, 405, "text/plain", "method not allowed");
    } catch (const std::exception& e) {
        Value err; err.set("ok", false); err.set("error", std::string("server error: ") + e.what());
        sendJson(fd, 500, err);
    }
}

} // namespace

int main(int argc, char** argv) {
    int port = argOr(argc, argv, "port", 8080);
    std::string webDir = argStr(argc, argv, "web", envOr("WEB_DIR", "web"));
    std::string dataDir = argStr(argc, argv, "data", envOr("DATA_DIR", "data"));

    Session session;
    session.webDir = webDir;
    session.dataDir = dataDir;
    loadSession(session);

    int srv = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { std::perror("socket"); return 1; }
    int one = 1;
    ::setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (::bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::perror("bind"); return 1;
    }
    if (::listen(srv, 16) != 0) { std::perror("listen"); return 1; }
    std::cout << "[reactor-server] 排程页 http://0.0.0.0:" << port
              << "  web=" << webDir << "  data=" << dataDir << "\n";
    std::cout << "[reactor-server] 核心库: " << reactor_version()
              << "  RSS≈" << reactor::processMaxRssKb() << " KiB\n";

    std::atomic<bool> running{true};
    while (running) {
        sockaddr_in cli{};
        socklen_t cl = sizeof(cli);
        int fd = ::accept(srv, reinterpret_cast<sockaddr*>(&cli), &cl);
        if (fd < 0) { if (errno == EINTR) continue; std::perror("accept"); continue; }
        std::thread([fd, &session]() {
            handleConnection(fd, session);
            ::close(fd);
        }).detach();
    }
    ::close(srv);
    return 0;
}
