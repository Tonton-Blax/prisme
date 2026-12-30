BASE=.upstream/fm1-base
PY=.venv/bin/python
BUILD=$(PY) $(BASE)/tools/build.py prisme
OUT=prisme/build
# Standalone output defaults inside gitignored $(OUT), so make web/wasm never
# overwrite the published PRISME.html at the repository root. Pass
# PRISME_OUTPUT=PRISME.html explicitly to replace it.
PRISME_OUTPUT ?= $(OUT)/PRISME.html
EMU=.upstream/fm1-emu/target/release/fm1-emu
export FM1B_OPEN_TC=$(CURDIR)/.upstream/llvm/bin
.PHONY: host web test serve chip strict bank bank3 dsp filter play response lfo-rate routes chorus plate cascade cascade-init bench-filter
host:
	$(BUILD) --host
web:
	$(BUILD) --web
	PRISME_OUTPUT="$(PRISME_OUTPUT)" $(PY) tools/standalone.py
serve: web
	$(PY) -m http.server 8765 --bind 127.0.0.1 --directory $(OUT)/emu
chip:
	$(BUILD)
test: host dsp filter play response lfo-rate bank bank3 routes chorus plate cascade
	$(OUT)/host/prisme_host tests/panel.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/ui.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/env.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/response.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/lfo_rate_ui.txt $(OUT)/host
	$(PY) tests/check_env_lcd.py $(OUT)/host
	$(OUT)/host/prisme_host tests/data.txt $(OUT)/host
	$(OUT)/host/prisme_host tests/presets.txt $(OUT)/host
	$(PY) tests/check_lcd_presets.py $(OUT)/host
	$(OUT)/host/prisme_host tests/splash.txt $(OUT)/host
	$(PY) tests/check_splash.py $(OUT)/host
	$(OUT)/host/prisme_host tests/modui.txt $(OUT)/host
	$(PY) tests/check_lot12_lcd.py $(OUT)/host
	$(OUT)/host/prisme_host tests/p31_sel.txt $(OUT)/host
	$(PY) tests/check_sel_lcd.py $(OUT)/host
	$(OUT)/host/prisme_host tests/p32_init.txt $(OUT)/host
	$(PY) tests/check_init_lcd.py $(OUT)/host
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
bank3:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include -I$(BASE)/device tests/bank3.c -lm -o $(OUT)/host/bank3
	$(OUT)/host/bank3
play:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -DFM1B_CPU2=1 -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/play.c -lm -o $(OUT)/host/play
	$(OUT)/host/play
response:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -DFM1B_CPU2=1 -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/response.c -lm -o $(OUT)/host/response_c2
	$(OUT)/host/response_c2
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/response.c -lm -o $(OUT)/host/response_1
	$(OUT)/host/response_1
lfo-rate:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -DFM1B_CPU2=1 -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/lfo_rate.c -lm -o $(OUT)/host/lfo_rate_c2
	$(OUT)/host/lfo_rate_c2
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/lfo_rate.c -lm -o $(OUT)/host/lfo_rate_1
	$(OUT)/host/lfo_rate_1
routes:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -DFM1B_CPU2=1 -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/routes.c -lm -o $(OUT)/host/routes_c2
	$(OUT)/host/routes_c2
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/routes.c -lm -o $(OUT)/host/routes_1
	$(OUT)/host/routes_1
chorus:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/chorus.c -lm -o $(OUT)/host/chorus
	$(OUT)/host/chorus
plate:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/plate.c -lm -o $(OUT)/host/plate
	$(OUT)/host/plate
cascade:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/cascade.c -lm -o $(OUT)/host/cascade
	$(OUT)/host/cascade
cascade-init:
	mkdir -p $(OUT)/host
	$(CC) -std=c99 -DPLAT_HOST -DPRISME_BENCH_FILTER=2 -DPRISME_BENCH_CASCADE=1 -O2 -ffp-contract=off -Wall -Wextra -Werror -Iprisme -I$(BASE)/include tests/cascade_init.c -lm -o $(OUT)/host/cascade_init
	$(OUT)/host/cascade_init
wasm: web
	node tests/wasm.mjs 44100
	node tests/wasm.mjs 48000
