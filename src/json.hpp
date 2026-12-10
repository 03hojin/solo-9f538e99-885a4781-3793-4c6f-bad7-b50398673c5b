// json.hpp — 极简 JSON 值/解析/序列化（无第三方依赖，仅供本项目 CLI/HTTP 服务）
#ifndef REACTOR_JSON_HPP
#define REACTOR_JSON_HPP

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace rjson {

class Value {
public:
    enum Type { Null, Bool, Number, String, Array, Object };
    Type type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Value> arr;
    std::map<std::string, Value> obj;

    Value() = default;
    Value(std::nullptr_t) : type(Null) {}
    Value(bool x) : type(Bool), b(x) {}
    Value(int x) : type(Number), num((double)x) {}
    Value(long long x) : type(Number), num((double)x) {}
    Value(double x) : type(Number), num(x) {}
    Value(const char* x) : type(String), str(x) {}
    Value(const std::string& x) : type(String), str(x) {}

    bool isObj() const { return type == Object; }
    bool isArr() const { return type == Array; }
    bool has(const std::string& k) const { return type == Object && obj.count(k); }
    const Value& at(const std::string& k) const {
        static Value nullv;
        if (type != Object) return nullv;
        auto it = obj.find(k);
        return it == obj.end() ? nullv : it->second;
    }
    double numOr(const std::string& k, double def) const {
        const Value& v = at(k);
        return v.type == Number ? v.num : def;
    }
    std::string strOr(const std::string& k, const std::string& def) const {
        const Value& v = at(k);
        return v.type == String ? v.str : def;
    }
    Value& set(const std::string& k, Value v) { type = Object; obj[k] = std::move(v); return obj[k]; }
    Value& push(Value v) { type = Array; arr.push_back(std::move(v)); return arr.back(); }

    static std::string escape(const std::string& s) {
        std::string o;
        o.reserve(s.size() + 8);
        for (unsigned char c : s) {
            switch (c) {
                case '"': o += "\\\""; break;
                case '\\': o += "\\\\"; break;
                case '\b': o += "\\b"; break;
                case '\f': o += "\\f"; break;
                case '\n': o += "\\n"; break;
                case '\r': o += "\\r"; break;
                case '\t': o += "\\t"; break;
                default:
                    if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", c); o += buf; }
                    else o += (char)c;
            }
        }
        return o;
    }

    std::string dump(int indent = 0) const {
        std::ostringstream o;
        dumpTo(o, indent, 0);
        return o.str();
    }

private:
    static std::string fmtNum(double x) {
        if (std::isfinite(x) && x == (double)(long long)x && std::fabs(x) < 1e15) {
            return std::to_string((long long)x);
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.10g", x);
        return buf;
    }
    void dumpTo(std::ostream& o, int indent, int depth) const {
        std::string pad(depth * indent, ' ');
        std::string pad1((depth + 1) * indent, ' ');
        switch (type) {
            case Null: o << "null"; break;
            case Bool: o << (b ? "true" : "false"); break;
            case Number: o << fmtNum(num); break;
            case String: o << '"' << escape(str) << '"'; break;
            case Array:
                if (arr.empty()) { o << "[]"; break; }
                o << '[';
                if (indent) o << '\n';
                for (size_t i = 0; i < arr.size(); ++i) {
                    if (indent) o << pad1;
                    arr[i].dumpTo(o, indent, depth + 1);
                    if (i + 1 < arr.size()) o << ',';
                    if (indent) o << '\n';
                }
                if (indent) o << pad;
                o << ']';
                break;
            case Object:
                if (obj.empty()) { o << "{}"; break; }
                o << '{';
                if (indent) o << '\n';
                {
                    size_t i = 0;
                    for (const auto& kv : obj) {
                        if (indent) o << pad1;
                        o << '"' << escape(kv.first) << "\":";
                        if (indent) o << ' ';
                        kv.second.dumpTo(o, indent, depth + 1);
                        if (++i < obj.size()) o << ',';
                        if (indent) o << '\n';
                    }
                }
                if (indent) o << pad;
                o << '}';
                break;
        }
    }
};

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}
    bool parse(Value& out) {
        skipWs();
        if (!parseValue(out)) return false;
        skipWs();
        return pos_ == s_.size();
    }
    std::string error() const { return err_; }

private:
    const std::string& s_;
    size_t pos_ = 0;
    std::string err_;
    void fail(const std::string& m) { if (err_.empty()) err_ = m + " @pos " + std::to_string(pos_); }
    char peek() { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    char get() { return pos_ < s_.size() ? s_[pos_++] : '\0'; }
    void skipWs() { while (pos_ < s_.size() && (s_[pos_]==' '||s_[pos_]=='\t'||s_[pos_]=='\n'||s_[pos_]=='\r')) ++pos_; }
    bool lit(const char* w) { size_t L=std::char_traits<char>::length(w); if (s_.compare(pos_,L,w)==0){pos_+=L;return true;} return false; }

    bool parseValue(Value& v) {
        skipWs();
        char c = peek();
        if (c == '{') return parseObj(v);
        if (c == '[') return parseArr(v);
        if (c == '"') { std::string t; if (!parseStr(t)) return false; v = Value(t); return true; }
        if (c == 't') { if (lit("true")) { v = Value(true); return true; } fail("bad true"); return false; }
        if (c == 'f') { if (lit("false")) { v = Value(false); return true; } fail("bad false"); return false; }
        if (c == 'n') { if (lit("null")) { v = Value(nullptr); return true; } fail("bad null"); return false; }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNum(v);
        fail("unexpected char"); return false;
    }
    bool parseStr(std::string& out) {
        if (get() != '"') { fail("expected string"); return false; }
        while (pos_ < s_.size()) {
            char c = get();
            if (c == '"') return true;
            if (c == '\\') {
                char e = get();
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        if (pos_ + 4 > s_.size()) { fail("bad \\u"); return false; }
                        unsigned code = 0;
                        for (int k=0;k<4;++k){ char h=get(); code<<=4; int d=hex(h); if(d<0){fail("bad hex");return false;} code|=d; }
                        if (code < 0x80) out += (char)code;
                        else if (code < 0x800) { out += (char)(0xC0 | (code>>6)); out += (char)(0x80 | (code&0x3F)); }
                        else { out += (char)(0xE0 | (code>>12)); out += (char)(0x80 | ((code>>6)&0x3F)); out += (char)(0x80 | (code&0x3F)); }
                        break;
                    }
                    default: out += e; break;
                }
            } else out += c;
        }
        fail("unterminated string"); return false;
    }
    static int hex(char c) { if(c>='0'&&c<='9')return c-'0'; if(c>='a'&&c<='f')return c-'a'+10; if(c>='A'&&c<='F')return c-'A'+10; return -1; }
    bool parseNum(Value& v) {
        size_t start = pos_;
        if (peek() == '-') get();
        while (pos_ < s_.size() && ((s_[pos_]>='0'&&s_[pos_]<='9') || s_[pos_]=='.' || s_[pos_]=='e' || s_[pos_]=='E' || s_[pos_]=='+' || s_[pos_]=='-')) ++pos_;
        std::string tok = s_.substr(start, pos_-start);
        try { v = Value(std::stod(tok)); } catch (...) { fail("bad number "+tok); return false; }
        return true;
    }
    bool parseObj(Value& v) {
        get(); v.type = Value::Object;
        skipWs();
        if (peek() == '}') { get(); return true; }
        while (true) {
            skipWs();
            if (peek() != '"') { fail("expected key"); return false; }
            std::string key; if (!parseStr(key)) return false;
            skipWs();
            if (get() != ':') { fail("expected :"); return false; }
            Value val; if (!parseValue(val)) return false;
            v.obj[key] = std::move(val);
            skipWs();
            char c = get();
            if (c == ',') continue;
            if (c == '}') return true;
            fail("expected , or }"); return false;
        }
    }
    bool parseArr(Value& v) {
        get(); v.type = Value::Array;
        skipWs();
        if (peek() == ']') { get(); return true; }
        while (true) {
            Value val; if (!parseValue(val)) return false;
            v.arr.push_back(std::move(val));
            skipWs();
            char c = get();
            if (c == ',') continue;
            if (c == ']') return true;
            fail("expected , or ]"); return false;
        }
    }
};

inline bool parse(const std::string& s, Value& out, std::string* err = nullptr) {
    Parser p(s);
    bool ok = p.parse(out);
    if (!ok && err) *err = p.error();
    return ok;
}

} // namespace rjson

#endif
