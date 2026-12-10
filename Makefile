# 内衬釜热工排程项目构建文件
# 产物全部在 build/ 下；核心库同时产出静态/动态版本，CLI 与 server 直链静态核心。
CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -Iinclude
PIC      := -fPIC
BUILD    := build
CORE_SRC := src/reactor.cpp src/reactor_c_api.cpp
CORE_OBJ := $(BUILD)/reactor.o $(BUILD)/reactor_c_api.o
LIB_A    := $(BUILD)/libreactor_core.a
LIB_SO   := $(BUILD)/libreactor_core.so
CLI      := $(BUILD)/reactor-cli
SERVER   := $(BUILD)/reactor-server
BENCH    := $(BUILD)/bench_link

.PHONY: all lib cli server bench clean test

all: lib cli server

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/reactor.o: src/reactor.cpp include/reactor/engine.hpp include/reactor/reactor.h | $(BUILD)
	$(CXX) $(CXXFLAGS) $(PIC) -c $< -o $@

$(BUILD)/reactor_c_api.o: src/reactor_c_api.cpp include/reactor/reactor.h include/reactor/engine.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) $(PIC) -c $< -o $@

$(LIB_A): $(CORE_OBJ)
	ar rcs $@ $^

$(LIB_SO): $(CORE_OBJ)
	$(CXX) -shared -Wl,-soname,libreactor_core.so.1 -o $@ $^

lib: $(LIB_A) $(LIB_SO)

$(CLI): src/cli.cpp src/json.hpp src/api_json.hpp $(CORE_OBJ)
	$(CXX) $(CXXFLAGS) src/cli.cpp $(CORE_OBJ) $(LDFLAGS) -o $@

$(SERVER): src/server.cpp src/json.hpp src/api_json.hpp $(CORE_OBJ)
	$(CXX) $(CXXFLAGS) -pthread src/server.cpp $(CORE_OBJ) $(LDFLAGS) -o $@

cli: $(CLI)
server: $(SERVER)

$(BENCH): tests/bench_link.cpp include/reactor/reactor.h $(LIB_A)
	$(CXX) $(CXXFLAGS) tests/bench_link.cpp $(LIB_A) $(LDFLAGS) -o $@

bench: $(BENCH)

# 快速数值自检（人类可读）
test: $(CLI)
	./$(CLI) demo

clean:
	rm -rf $(BUILD)

install: $(LIB_A) $(LIB_SO) $(CLI) $(SERVER)
	install -d $(DESTDIR)/usr/local/lib $(DESTDIR)/usr/local/include/reactor \
	           $(DESTDIR)/usr/local/bin
	install -m644 $(LIB_A) $(LIB_SO) $(DESTDIR)/usr/local/lib/
	install -m644 include/reactor/reactor.h include/reactor/engine.hpp \
	           $(DESTDIR)/usr/local/include/reactor/
	install -m755 $(CLI) $(SERVER) $(DESTDIR)/usr/local/bin/
