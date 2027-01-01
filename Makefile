PS5_PAYLOAD_SDK ?= $(HOME)/opt/ps5-payload-sdk
include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
ifeq ($(shell uname -s),Darwin)
export LLVM_CONFIG ?= /opt/homebrew/opt/llvm/bin/llvm-config
endif
PS5_HOST ?= 192.168.0.190
PS5_PORT ?= 9021
CFLAGS := -Wall -Wextra -Werror -Wno-unreachable-code-generic-assoc -Os -ffunction-sections -fdata-sections
# Single-threaded, read-only use: leave out what the payload never calls.
SQLITE_FLAGS := -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_SHARED_CACHE \
  -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_PROGRESS_CALLBACK -DSQLITE_OMIT_UTF16 \
  -DSQLITE_DEFAULT_MEMSTATUS=0
# Drop unused code, debug info and static symbols from the final payload.
SLIM_LDFLAGS := -Wl,--gc-sections -Wl,-s
.PHONY: all probe deploy-probe clean deploy test install-tile inject-probe inject-trace remove-trace \
  inject-native remove-native retry-native replace-native enable-native disable-native \
  inspect-layout inject-render-probe remove-render-probe
all: build/questlamp.elf build/hltb-query.elf build/install-tile.elf
probe: build/probe.elf
build/probe.elf: tools/probe.c
	mkdir -p build
	$(CC) $(CFLAGS) -o $@ $<
deploy-probe: build/probe.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<
clean:
	rm -rf build

build/hltb-query.elf: src/main.c src/hltb.c src/http_ps5.c src/cache.c third_party/cJSON/cJSON.c src/hltb.h src/root_ca.h src/cache.h
	mkdir -p build
	$(CC) $(CFLAGS) -Isrc -Ithird_party/cJSON -o $@ $(filter %.c,$^) -lSceNet -lSceSsl -lSceHttp2
build/tile_files.h: tile/param.json tile/icon0.png | build
	python3 -c 'from pathlib import Path; Path("$@").write_text("".join("static const unsigned char %s[]={%s};\n" % (n, ",".join(map(str, Path(p).read_bytes()))) for n, p in (("tile_param", "tile/param.json"), ("tile_icon", "tile/icon0.png"))))'
build/install-tile.elf: tools/install_tile.c build/tile_files.h
	$(CC) -Wall -Wextra -Werror -Os -Ibuild -Wl,-s -o $@ $< -lSceIpmi -lSceAppInstUtil -lSceUserService -lSceSystemService
install-tile: build/install-tile.elf
deploy: build/questlamp.elf
	python3 tools/deploy.py $< --host $(PS5_HOST) --port $(PS5_PORT)
	python3 tools/snapshot_symbols.py

HOST_CC ?= cc
HOST_CXX ?= c++
test: build/test-rest build/test-hltb build/test-storage build/test-dashboard build/test-runtime build/test-http build/test-injector-state
	./build/test-rest
	./build/test-hltb
	./build/test-storage
	./build/test-dashboard
	./build/test-runtime
	./build/test-http
	./build/test-injector-state

build/test-injector-state: tests/test_injector_state.cpp third_party/overlay-loader/stable_shellui_injector.hpp | build
	$(HOST_CXX) -std=c++20 -Wall -Wextra -Werror -o $@ $<
build/test-hltb: tests/test_hltb.c src/hltb.c third_party/cJSON/cJSON.c src/hltb.h
	mkdir -p build
	$(HOST_CC) -Wno-deprecated-declarations -Wall -Wextra -Werror -g -fsanitize=address,undefined -Isrc -Ithird_party/cJSON -o $@ $(filter %.c,$^)
build/test-dashboard: tests/test_dashboard.c src/dashboard.c src/dashboard.h | build
	$(HOST_CC) -Wall -Wextra -Werror -g -fsanitize=address,undefined -Isrc -o $@ tests/test_dashboard.c src/dashboard.c

LOADER := third_party/overlay-loader
SHSRV := third_party/shsrv
build/shell_probe.elf: src/shell_probe.c
	$(CC) -shared -Wl,--unresolved-symbols=ignore-all -nostartfiles -nodefaultlibs -fPIC -fno-stack-protector -O2 -Wl,-e,elf_main -Wl,-Bsymbolic -Wl,--hash-style=sysv -Wl,-z,now -o $@ $< -lkernel_sys -lSceLibcInternal
build/shell_probe_blob.h: build/shell_probe.elf
	python3 -c 'from pathlib import Path; b=Path("$<").read_bytes(); Path("$@").write_text("static const unsigned char shell_probe_blob[]={"+",".join(map(str,b))+"};\n")'
build/loader-bridge.o: $(LOADER)/stable_elfldr_bridge.c
	$(CC) -O2 -I$(SHSRV) -c -o $@ $<
build/loader-pt.o: $(SHSRV)/pt.c
	$(CC) -O2 -I$(SHSRV) -c -o $@ $<
build/inject-probe.elf: tools/inject_probe.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/shell_probe_blob.h
	$(CXX) -std=c++20 -O2 -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
inject-probe: build/inject-probe.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

build/catalog-probe.elf: tools/catalog_probe.c src/catalog.c src/catalog_appdb.c third_party/cJSON/cJSON.c src/catalog.h
	$(CC) $(CFLAGS) -Isrc -Ithird_party/cJSON -o $@ $(filter %.c,$^)

build/shell_trace.elf: src/shell_trace.c src/trace_protocol.h
	$(CC) -shared -Wl,--unresolved-symbols=ignore-all -nostartfiles -nodefaultlibs -fPIC -fno-stack-protector -O2 -Wl,-e,elf_main -Wl,-Bsymbolic -Wl,--hash-style=sysv -Wl,-z,now -o $@ $< -lkernel_sys -lSceLibcInternal
build/shell_trace_blob.h: build/shell_trace.elf
	python3 -c 'from pathlib import Path; b=Path("$<").read_bytes(); Path("$@").write_text("static const unsigned char shell_trace_blob[]={"+",".join(map(str,b))+"};\n")'
build/inject-trace.elf: tools/inject_trace.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/shell_trace_blob.h src/trace_protocol.h
	$(CXX) -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
inject-trace: build/inject-trace.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

build/remove-trace.elf: tools/inject_trace.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/shell_trace_blob.h src/trace_protocol.h
	$(CXX) -DHLTB_TRACE_REMOVE -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
remove-trace: build/remove-trace.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

# Every direct build target works after make clean.
build:
	mkdir -p build
build/shell_probe.elf build/shell_trace.elf build/loader-bridge.o build/loader-pt.o build/catalog-probe.elf: | build

NATIVE_SOURCES := src/dashboard.c src/cache.c src/playtime_native.c src/rest.c src/rest_sys.c src/catalog.c src/catalog_appdb.c src/catalog_snapshot.c src/hltb.c src/http_ps5.c third_party/cJSON/cJSON.c
build/shell_native.elf: $(NATIVE_SOURCES) src/native_protocol.h src/root_ca.h src/cache.h src/hltb.h src/catalog.h src/dashboard.h | build
	$(CC) -shared -Wl,--unresolved-symbols=ignore-all -nostartfiles -nodefaultlibs -fPIC -fno-stack-protector -O2 -Wno-unreachable-code-generic-assoc -Isrc -Ithird_party/cJSON -Wl,-e,elf_main -Wl,-Bsymbolic -Wl,--hash-style=sysv -Wl,-z,now -o $@ $(NATIVE_SOURCES) -lkernel_sys -lSceLibcInternal -lSceNet -lSceSsl -lSceHttp2
build/shell_native_blob.h: build/shell_native.elf
	python3 -c 'from pathlib import Path; b=Path("$<").read_bytes(); Path("$@").write_text("static const unsigned char shell_native_blob[]={"+",".join(map(str,b))+"};\n")'
build/inject-native.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/catalog-export.o build/catalog-native.o build/catalog-appdb.o build/catalog-snapshot.o build/cjson-native.o build/shell_native_blob.h src/native_protocol.h
	$(CXX) -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
build/remove-native.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/catalog-export.o build/catalog-native.o build/catalog-appdb.o build/catalog-snapshot.o build/cjson-native.o build/shell_native_blob.h src/native_protocol.h
	$(CXX) -DHLTB_NATIVE_REMOVE -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
inject-native: build/inject-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<
	python3 tools/snapshot_symbols.py
remove-native: build/remove-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

build/retry-native.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/catalog-export.o build/catalog-native.o build/catalog-appdb.o build/catalog-snapshot.o build/cjson-native.o build/shell_native_blob.h src/native_protocol.h
	$(CXX) -DHLTB_NATIVE_RETRY -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
retry-native: build/retry-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

build/catalog-export.o: tools/export_catalog.c src/catalog.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/sqlite3.o: src/sqlite3.c src/sqlite3.h | build
	$(CC) -Os -ffunction-sections -fdata-sections $(SQLITE_FLAGS) -c -o $@ $<
build/mystats.o: src/mystats.c src/mystats.h src/sqlite3.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/mytrophies.o: src/mytrophies.cpp src/data.cpp src/data.hpp src/mystats.h | build
	$(CXX) -std=c++17 -Os -ffunction-sections -fdata-sections -Isrc -c -o $@ $<
build/rest.o: src/rest.c src/rest.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/rest-sys.o: src/rest_sys.c src/rest.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/rest-sys-stub.o: tools/rest_sys_stub.c src/rest.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/watcher.o: tools/watcher.c src/rest.h src/mystats.h src/catalog.h src/cache.h src/hltb.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/hltb-native.o: src/hltb.c src/hltb.h | build
	$(CC) $(CFLAGS) -Isrc -Ithird_party/cJSON -c -o $@ $<
build/http-native.o: src/http_ps5.c src/hltb.h src/root_ca.h | build
	$(CC) $(CFLAGS) -Isrc -Ithird_party/cJSON -c -o $@ $<
build/cache-native.o: src/cache.c src/cache.h src/hltb.h | build
	$(CC) $(CFLAGS) -Isrc -Ithird_party/cJSON -c -o $@ $<
build/catalog-native.o: src/catalog.c src/catalog.h | build
	$(CC) $(CFLAGS) -Isrc -Ithird_party/cJSON -c -o $@ $<
build/catalog-appdb.o: src/catalog_appdb.c src/catalog.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/catalog-snapshot.o: src/catalog_snapshot.c src/catalog.h | build
	$(CC) $(CFLAGS) -Isrc -c -o $@ $<
build/cjson-native.o: third_party/cJSON/cJSON.c third_party/cJSON/cJSON.h | build
	$(CC) $(CFLAGS) -Ithird_party/cJSON -c -o $@ $<

build/replace-native.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/catalog-export.o build/watcher.o build/rest.o build/rest-sys-stub.o build/mystats.o build/mytrophies.o build/sqlite3.o build/catalog-native.o build/catalog-appdb.o build/catalog-snapshot.o build/cjson-native.o build/hltb-native.o build/http-native.o build/cache-native.o build/shell_native_blob.h src/native_protocol.h
	$(CXX) -DHLTB_NATIVE_REPLACE -DHLTB_NATIVE_AUTOSTART -DHLTB_NATIVE_WATCHER -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^) -lSceNet -lSceSsl -lSceHttp2
replace-native: build/remove-native.elf build/replace-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) build/remove-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) build/replace-native.elf
	python3 tools/snapshot_symbols.py
build/enable-native.elf: tools/control_native.c | build
	$(CC) $(CFLAGS) -Isrc -o $@ $<
build/disable-native.elf: tools/control_native.c | build
	$(CC) $(CFLAGS) -Isrc -DHLTB_NATIVE_DISABLE -o $@ $<
enable-native: build/enable-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<
disable-native: build/disable-native.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<


# Main deliverable: one ELF injects the renderer, enables annotations, and keeps cache/catalog fresh.
build/questlamp.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/catalog-export.o build/watcher.o build/rest.o build/rest-sys-stub.o build/mystats.o build/mytrophies.o build/sqlite3.o build/catalog-native.o build/catalog-appdb.o build/catalog-snapshot.o build/cjson-native.o build/hltb-native.o build/http-native.o build/cache-native.o build/shell_native_blob.h src/native_protocol.h
	$(CXX) -DHLTB_NATIVE_AUTOSTART -DHLTB_NATIVE_WATCHER -DHLTB_NATIVE_SUPERVISOR -std=c++20 -Os $(SLIM_LDFLAGS) -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^) -lSceNet -lSceSsl -lSceHttp2

build/test-storage: tests/test_storage.c src/cache.c src/hltb.c src/catalog.c src/catalog_appdb.c src/catalog_snapshot.c third_party/cJSON/cJSON.c src/cache.h src/catalog.h src/hltb.h | build
	$(HOST_CC) -Wno-deprecated-declarations -Wall -Wextra -Werror -g -fsanitize=address,undefined -DHLTB_CACHE_PATH='"cache.json"' -DHLTB_CACHE_LOCK_PATH='"cache.lock"' -DHLTB_CACHE_LEGACY_PATH='"legacy-cache.json"' -Isrc -Ithird_party/cJSON -o $@ $(filter %.c,$^)

build/reset-native-marker.elf: tools/control_native.c src/native_protocol.h | build
	$(CC) $(CFLAGS) -Isrc -DHLTB_NATIVE_CLEAR_MARKER -o $@ $<

# One-shot native layout metadata inspection; no widget modifications.
build/layout_probe.elf: src/layout_probe.c | build
	$(CC) -shared -Wl,--unresolved-symbols=ignore-all -nostartfiles -nodefaultlibs -fPIC -fno-stack-protector -O2 -Wl,-e,elf_main -Wl,-Bsymbolic -Wl,--hash-style=sysv -Wl,-z,now -o $@ $< -lkernel_sys -lSceLibcInternal
build/layout_probe_blob.h: build/layout_probe.elf
	python3 -c 'from pathlib import Path; b=Path("$<").read_bytes(); Path("$@").write_text("static const unsigned char layout_probe_blob[]={"+",".join(map(str,b))+"};\n")'
build/inspect-layout.elf: tools/inject_probe.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/layout_probe_blob.h
	$(CXX) -DHLTB_LAYOUT_PROBE -std=c++20 -O2 -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
inspect-layout: build/inspect-layout.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

build/render_probe.elf: src/render_probe.c src/native_protocol.h | build
	$(CC) -DHLTB_RENDER_PROBE -shared -Wl,--unresolved-symbols=ignore-all -nostartfiles -nodefaultlibs -fPIC -fno-stack-protector -O2 -Isrc -Wl,-e,elf_main -Wl,-Bsymbolic -Wl,--hash-style=sysv -Wl,-z,now -o $@ $< -lkernel_sys -lSceLibcInternal
build/render_probe_blob.h: build/render_probe.elf
	python3 -c 'from pathlib import Path; b=Path("$<").read_bytes(); Path("$@").write_text("static const unsigned char render_probe_blob[]={"+",".join(map(str,b))+"};\n")'
build/inject-render-probe.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/render_probe_blob.h src/native_protocol.h
	$(CXX) -DHLTB_RENDER_PROBE -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
build/remove-render-probe.elf: tools/inject_native.cpp $(LOADER)/stable_shellui_injector.cpp $(LOADER)/remote_call.cpp build/loader-bridge.o build/loader-pt.o build/render_probe_blob.h src/native_protocol.h
	$(CXX) -DHLTB_RENDER_PROBE -DHLTB_NATIVE_REMOVE -std=c++20 -O2 -Isrc -Ibuild -I$(LOADER) -I$(SHSRV) -o $@ $(filter %.cpp %.o,$^)
inject-render-probe: build/inject-render-probe.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<
remove-render-probe: build/remove-render-probe.elf
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $<

build/test-runtime: tests/test_runtime.c src/playtime_native.c src/dashboard.c src/dashboard.h src/hltb.c src/cache.c third_party/cJSON/cJSON.c src/cache.h src/native_protocol.h | build
	$(HOST_CC) -Wno-deprecated-declarations -O1 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-variable -g -fsanitize=address,undefined -DHLTB_CACHE_PATH='"build/runtime-cache.json"' -DHLTB_CACHE_LOCK_PATH='"build/runtime-cache.lock"' -DHLTB_CACHE_LEGACY_PATH='"build/runtime-legacy-cache.json"' -Isrc -Ithird_party/cJSON -o $@ tests/test_runtime.c src/dashboard.c src/hltb.c src/cache.c third_party/cJSON/cJSON.c -lpthread

build/test-http: tests/test_http.c src/http_ps5.c src/hltb.c src/hltb.h third_party/cJSON/cJSON.c | build
	$(HOST_CC) -Wno-deprecated-declarations -Wall -Wextra -Werror -g -fsanitize=address,undefined -Isrc -Ithird_party/cJSON -o $@ tests/test_http.c src/hltb.c third_party/cJSON/cJSON.c

build/test-rest: tests/test_rest.c src/rest.c src/rest.h | build
	$(HOST_CC) -Wall -Wextra -Werror -g -fsanitize=address,undefined -Isrc -o $@ $(filter %.c,$^)
