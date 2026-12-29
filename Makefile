BASE=.upstream/fm1-base
PY=.venv/bin/python
BUILD=$(PY) $(BASE)/tools/build.py prisme
OUT=prisme/build
EMU=.upstream/fm1-emu/target/release/fm1-emu
export FM1B_OPEN_TC=$(CURDIR)/.upstream/llvm/bin
.PHONY: host web test serve chip strict bank dsp filter play bench-filter
host:
	$(BUILD) --host
web:
	$(BUILD) --web
	$(PY) tools/standalone.py
serve: web
	$(PY) -m http.server 8765 --bind 127.0.0.1 --directory $(OUT)/emu
chip:
	$(BUILD)
test: host dsp filter play bank
	$(OUT)/host/prisme_host tests/panel.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/ui.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/data.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/splash.txt $(OUT)/host
	$(PY) tests/check_splash.py $(OUT)/host
strict: chip
	$(PY) tools/bench.py
bench-filter:
	$(PY) tools/bench_filters.py

.PHONY: dsp wasm
dsp:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/dsp.c -lm -o $(OUT)/host/dsp
	$(OUT)/host/dsp
filter:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/filter.c -lm -o $(OUT)/host/filter
	$(OUT)/host/filter
bank:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/bank.c -lm -o $(OUT)/host/bank
	$(OUT)/host/bank $(OUT)/host
play:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -DFM1B_CPU2=1 -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/play.c -lm -o $(OUT)/host/play
	$(OUT)/host/play
wasm: web
	node tests/wasm.mjs 44100
	node tests/wasm.mjs 48000
