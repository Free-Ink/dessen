# Any RV32 GCC works. PlatformIO keeps its copy under tools/ permanently; the
# packages/ link comes and goes depending on which board was built last.
RISCV ?= $(HOME)/.platformio/tools/toolchain-riscv32-esp/bin/riscv32-esp-elf-
# ponytail: no libgcc/libc linked, so 64-bit division and memcpy-style builtins
# will fail to link. Add a small runtime to sdk/ when an app first needs one.
# MARCH is the instruction set the apps are built for: rv32im by default, which
# every VM runs, or rv32imc (compressed instructions, about a quarter smaller),
# which only a VM built with DVM_RVC=1 runs. The desktop runner and the host
# test are built for MARCH: with RVC for rv32imc (build/dessen-rvc), without it
# for rv32im (build/dessen, the VM a device has by default). OUT is where the
# apps go: `make test` builds and runs them once for each instruction set.
MARCH ?= rv32im
RVC = $(if $(filter rv32imc,$(MARCH)),1,0)
VARIANT = $(if $(filter 1,$(RVC)),-rvc)
DESSEN = build/dessen$(VARIANT)
RUST_TARGET = riscv32$(subst rv32,,$(MARCH))-unknown-none-elf
OUT ?= build
APPFLAGS = -march=$(MARCH) -mabi=ilp32 -Os -ffreestanding -nostdlib -mno-relax \
           -fno-tree-loop-distribute-patterns -Wall -Isdk -T sdk/app.ld -Wl,--no-warn-rwx-segments
APPS = hello selftest oob bench drawtest lightsout dice sudoku captest nettest imagetest picture asynctest home minimal
SD_APPS = hello lightsout dice sudoku home minimal picture

# Rust is part of `make test` and `make sd`: the Rust SDK and the hand-linked
# Rust apps (hello_rs, readstats) are built, checked and staged alongside the C
# ones. It needs the riscv32imc and riscv32im targets (`make rust-check` says
# how to add them).
# RUST=no leaves Rust out. The xpui apps live in the dessen-apps repository.
# Zig joins `make sd` when its toolchain is installed.
RUST ?= yes
RUST_TARGETS = riscv32imc-unknown-none-elf riscv32im-unknown-none-elf
HAVE_RUST := $(shell t=$$(rustup target list --installed 2>/dev/null); \
  for r in $(RUST_TARGETS); do echo "$$t" | grep -qx $$r || exit 0; done; echo y)
HAVE_ZIG := $(shell command -v zig >/dev/null 2>&1 && echo y)
WITH_RUST := $(filter yes,$(RUST))
SD_LANG_APPS ?= $(if $(WITH_RUST),hello_rs readstats) $(if $(HAVE_ZIG),hello_zig)

# FreeInk SDK checkout, used read-only for its UI headers.
FREEINK_SDK ?= ../freeink-sdk

# OpenSSL (libcrypto) backs the DESKTOP crypto service only — it is a test tool,
# not firmware. Found via Homebrew or pkg-config.
OPENSSL_PREFIX ?= $(shell brew --prefix openssl@3 2>/dev/null)
ifneq ($(OPENSSL_PREFIX),)
  OPENSSL_CFLAGS := -I$(OPENSSL_PREFIX)/include
  OPENSSL_LIBS := -L$(OPENSSL_PREFIX)/lib -lcrypto
else
  OPENSSL_CFLAGS := $(shell pkg-config --cflags libcrypto 2>/dev/null)
  OPENSSL_LIBS := $(shell pkg-config --libs libcrypto 2>/dev/null || echo -lcrypto)
endif
# zlib, for PNGs (host/Png.cpp).
ZLIB_LIBS ?= -lz

GEN = sdk/dessen_sysnums.h sdk/dessen_calls.h freeink/dessen_dispatch.inc
# DESSEN_DESKTOP: the desktop calls (describe, panic), which a firmware leaves out.
HOSTFLAGS = -std=c++17 -O2 -Wall -Wextra -DDESSEN_DESKTOP -Ivm -Isdk -Ifreeink -Ihost $(OPENSSL_CFLAGS) -I$(FREEINK_SDK)/libs/ui/FreeInkUI/include
# The desktop runner's snapshots (host/Snapshot.h) draw with FreeInk's
# framebuffer target and its gallery fonts, and write PNGs with zlib.
SNAPFLAGS = -I$(FREEINK_SDK)/libs/ui/FreeInkUI/tools
BINDING = sdk/dessen_abi.h freeink/DessenFreeInk.cpp freeink/DessenFreeInk.h freeink/DessenServices.h host/DesktopServices.cpp host/DesktopServices.h host/Image.h host/Input.h host/TraceTarget.h host/Manifest.h vm/dessen_vm.h $(GEN)
# The runner: one app run (host/Session.cpp), from stdin. The Dessen CLI's
# dsn compiles the same sources into itself to run the screen tests. PNGs go
# through host/Png.cpp.
RUNNER_SRC = host/Session.cpp host/Png.cpp
RUNNER_DEPS = $(RUNNER_SRC) host/Session.h host/Png.h host/Snapshot.h host/Describe.h host/Version.h

all: $(DESSEN) build/test_freeink$(VARIANT) build/test_rvc build/test_norvc $(APPS:%=$(OUT)/%.bin)

# The whole call list, both sides, comes from one description file.
sdk/dessen_calls.h: abi/freeink.api tools/gen_api.py
	python3 tools/gen_api.py
ifneq ($(filter-out $(wildcard $(GEN)),$(GEN)),)
.PHONY: missing-generated
sdk/dessen_calls.h: missing-generated
endif
sdk/dessen_sysnums.h freeink/dessen_dispatch.inc: sdk/dessen_calls.h

# The VM as a device has it (DVM_RVC=0, the default) and with the compressed
# instructions (DVM_RVC=1), for the runner and the host test of each MARCH.
build/dessen_vm.o build/dessen_vm-rvc.o: build/dessen_vm%.o: vm/dessen_vm.c vm/dessen_vm.h sdk/dessen_abi.h $(GEN)
	@mkdir -p build
	cc -O2 -Wall -Wextra -Ivm -Isdk $(if $*,-DDVM_RVC=1) -c vm/dessen_vm.c -o $@

# The RV32C expander against GNU as and against the switch it replaced, over
# every halfword (DVM_RVC=1); then the VM without it (the default), which
# must refuse a compressed image and run an RV32IM one.
build/test_rvc: vm/test_rvc.c vm/dessen_vm.c vm/dessen_vm.h sdk/dessen_abi.h $(GEN)
	@mkdir -p build
	cc -O2 -Wall -Wextra -Ivm -Isdk -DDVM_RVC=1 vm/test_rvc.c -o $@

build/test_norvc: vm/test_rvc.c vm/dessen_vm.c vm/dessen_vm.h sdk/dessen_abi.h $(GEN)
	@mkdir -p build
	cc -O2 -Wall -Wextra -Ivm -Isdk vm/test_rvc.c -o $@

# image_convert's desktop converter, with stb_image (host/stb_image.h) in it:
# compiled once, as it is large.
build/image.o: host/Image.cpp host/Image.h host/stb_image.h sdk/dessen_abi.h
	@mkdir -p build
	c++ $(HOSTFLAGS) -c host/Image.cpp -o $@

build/dessen build/dessen-rvc: build/dessen%: host/main.cpp $(RUNNER_DEPS) build/dessen_vm%.o build/image.o $(BINDING)
	c++ $(HOSTFLAGS) $(SNAPFLAGS) host/main.cpp $(RUNNER_SRC) freeink/DessenFreeInk.cpp host/DesktopServices.cpp \
	    $(FREEINK_SDK)/libs/ui/FreeInkUI/src/FreeInkUI.cpp build/dessen_vm$*.o build/image.o $(OPENSSL_LIBS) $(ZLIB_LIBS) -o $@

build/test_freeink build/test_freeink-rvc: build/test_freeink%: freeink/test_host.cpp host/Snapshot.h host/Png.cpp host/Png.h build/dessen_vm%.o build/image.o $(BINDING)
	c++ $(HOSTFLAGS) $(SNAPFLAGS) freeink/test_host.cpp host/Png.cpp freeink/DessenFreeInk.cpp host/DesktopServices.cpp \
	    $(FREEINK_SDK)/libs/ui/FreeInkUI/src/FreeInkUI.cpp build/dessen_vm$*.o build/image.o $(OPENSSL_LIBS) -lz -o $@

$(OUT)/home.bin: apps/home_icons.h

$(OUT)/%.bin: apps/%.c sdk/crt0.S sdk/rt.c sdk/app.ld sdk/dessen.h sdk/dessen_abi.h $(GEN)
	@mkdir -p $(OUT)
	$(RISCV)gcc $(APPFLAGS) sdk/crt0.S sdk/rt.c $< -o $(OUT)/$*.elf
	$(RISCV)objcopy -O binary $(OUT)/$*.elf $@

# net_fixtures DIR: the requests nettest and layer_rs make, as the desktop
# runner's network (DESSEN_NET_ROOT): an answer, a 404, a download, one with
# no body, one that wants an Authorization, a 403 and one gone silent.
net_fixtures = mkdir -p $(1)/example.test; \
	  printf 'hello world' > $(1)/example.test/hello; \
	  printf 'nope' > $(1)/example.test/missing; printf '404' > $(1)/example.test/missing.status; \
	  printf 'the book bytes here' > $(1)/example.test/book.bin; : > $(1)/example.test/empty.bin; \
	  printf 'locked' > $(1)/example.test/locked.bin; \
	  printf 'Authorization: Basic dTpw\n' > $(1)/example.test/locked.bin.require; \
	  printf 'no' > $(1)/example.test/forbidden.bin; printf '403' > $(1)/example.test/forbidden.bin.status; \
	  printf 'slow' > $(1)/example.test/slow.bin; : > $(1)/example.test/slow.bin.stall

# The suite runs twice: apps built for MARCH (rv32im by default) into OUT,
# then for the other instruction set into build/<it>, so neither can break.
OTHER_MARCH = $(if $(filter rv32im,$(MARCH)),rv32imc,rv32im)
test: suite
	@$(MAKE) --no-print-directory suite MARCH=$(OTHER_MARCH) OUT=build/$(OTHER_MARCH)
	@echo "PASS ($(MARCH) and $(OTHER_MARCH))"

# Exit codes: selftest 0 = all checks pass; hello returns the event it got
# (c = confirm = 1); oob must fault (101 = memory fault).
suite: $(if $(WITH_RUST),rust-check) all $(if $(WITH_RUST),rust)
	build/test_rvc
	build/test_norvc
	$(DESSEN) $(OUT)/selftest.bin
	printf c | $(DESSEN) $(OUT)/hello.bin; test $$? -eq 1
	$(DESSEN) $(OUT)/oob.bin; test $$? -eq 101
	$(DESSEN) $(OUT)/bench.bin
	printf ncb | $(DESSEN) $(OUT)/lightsout.bin | grep -q 'Moves 1'
	printf cb | $(DESSEN) $(OUT)/dice.bin | grep -q 'Last:  d20='
	printf b | $(DESSEN) $(OUT)/sudoku.bin | grep -q 'cells left'
	printf c | $(DESSEN) $(OUT)/home.bin | grep -q 'launch reader /books/dune.epub'
	printf nc | $(DESSEN) $(OUT)/home.bin | grep -q 'launch reader /books/hyperion.epub'
	printf nnc | $(DESSEN) $(OUT)/home.bin | grep -q 'launch reader /books/neuromancer.epub'
	$(DESSEN) $(OUT)/home.bin </dev/null | grep -q '37%'
	@# The shelf from the storage root's .dessen/shelf.tsv: none, one opened book, a bad line.
	@tmp=$$(mktemp -d); mkdir $$tmp/.dessen; : > $$tmp/.dessen/shelf.tsv; \
	  DESSEN_FS_ROOT=$$tmp $(DESSEN) $(OUT)/home.bin </dev/null | grep -q 'No recent books'; a=$$?; \
	  printf '/books/a.epub\tA Fixture Book\tAn Author\t42\n' > $$tmp/.dessen/shelf.tsv; \
	  DESSEN_FS_ROOT=$$tmp $(DESSEN) $(OUT)/home.bin </dev/null | grep -q 'A Fixture Book'; b=$$?; \
	  printf '/books/a.epub A Fixture Book\n' > $$tmp/.dessen/shelf.tsv; \
	  DESSEN_FS_ROOT=$$tmp $(DESSEN) $(OUT)/home.bin </dev/null 2>&1 | grep -q 'shelf.tsv:1: a book is'; c=$$?; \
	  rm -rf $$tmp; test $$a -eq 0 -a $$b -eq 0 -a $$c -eq 0 && echo 'shelf file: PASS'
	printf nnnc | $(DESSEN) $(OUT)/minimal.bin | grep -q 'launch app /plugins/dice/app.bin'
	@for m in apps/*.json; do python3 -c 'import json,sys; r=json.load(open(sys.argv[1])).get("requires",[]); \
	  sys.exit(0 if isinstance(r,list) and set(r)<={"touch","buttons","psram"} else sys.argv[1]+": requires is a list of touch/buttons/psram")' $$m || exit 1; done
	@tmp=$$(mktemp -d); printf '{"title":"T","requires":["touch"]}' > $$tmp/m.json; \
	  DESSEN_MANIFEST=$$tmp/m.json $(DESSEN) $(OUT)/hello.bin </dev/null 2>/dev/null; a=$$?; \
	  printf c | DESSEN_BOARD=both DESSEN_MANIFEST=$$tmp/m.json $(DESSEN) $(OUT)/hello.bin >/dev/null 2>&1; b=$$?; \
	  mkdir $$tmp/sd && cp $(OUT)/hello.bin $$tmp/sd/app.bin && printf '{"requires":["buttons"]}' > $$tmp/sd/manifest.json; \
	  DESSEN_BOARD=touch $(DESSEN) $$tmp/sd/app.bin </dev/null 2>/dev/null; c=$$?; \
	  printf '{"requires":["psram"]}' > $$tmp/p.json; \
	  DESSEN_MANIFEST=$$tmp/p.json $(DESSEN) $(OUT)/hello.bin </dev/null 2>/dev/null; d=$$?; \
	  printf c | DESSEN_PSRAM=1 DESSEN_MANIFEST=$$tmp/p.json $(DESSEN) $(OUT)/hello.bin >/dev/null 2>&1; e=$$?; \
	  rm -rf $$tmp; \
	  test $$a -eq 103 -a $$b -eq 1 -a $$c -eq 103 -a $$d -eq 103 -a $$e -eq 1 && echo 'manifest requires: PASS'
	@# captest, on a board with keys and PSRAM; without PSRAM, dsn_require says so and ends with 103;
	@# a Back after the checks: dsn_panic, 112, the runner says why and the app's folder (made by
	@# the runner) keeps it as crash_report.txt.
	@tmp=$$(mktemp -d); DESSEN_PSRAM=1 DESSEN_FS_ROOT=$$tmp $(DESSEN) $(OUT)/captest.bin </dev/null; a=$$?; \
	  out=$$(printf c | DESSEN_FS_ROOT=$$tmp $(DESSEN) $(OUT)/captest.bin 2>/dev/null); b=$$?; \
	  echo "$$out" | grep -q 'This app needs more memory than this reader has.'; c=$$?; \
	  printf b | DESSEN_PSRAM=1 DESSEN_FS_ROOT=$$tmp $(DESSEN) $(OUT)/captest.bin >/dev/null 2>$$tmp/err; d=$$?; \
	  grep -qxF 'app panicked: captest stopped' $$tmp/err && printf 'captest stopped' | cmp -s - $$tmp/app/crash_report.txt; e=$$?; \
	  rm -rf $$tmp; test $$a -eq 0 -a $$b -eq 103 -a $$c -eq 0 -a $$d -eq 112 -a $$e -eq 0 && echo 'captest: PASS' \
	    || { echo "captest: exit $$a, without PSRAM $$b (message $$c), panic $$d (text $$e)"; exit 1; }
	@# fetch_to_sd and net_request, raw and through dsn_request_*: request heads, a 401 and a 403
	@# (DSN_ERR_DENIED), downloads gone silent that Back stops (DSN_ERR_CANCELLED), refused requests;
	@# back_button: a tap on it is Back, for a stalled download too, until it is cleared.
	@# fetch_progress: a download fills its bar, a stalled one half of it, a failed one none.
	@# It passes on the trace's [exit 0]: a runner whose input ran out on a parked app ends with 0 too.
	@nr=$$(mktemp -d); fs=$$(mktemp -d); $(call net_fixtures,$$nr); \
	  out=$$(printf 'bbt10,10;t39,39;t40,40;t10,10;t5,5;t5,5;b' | DESSEN_TRACE=detail DESSEN_NET_ROOT=$$nr DESSEN_FS_ROOT=$$fs $(DESSEN) $(OUT)/nettest.bin); rc=$$?; \
	  rm -rf $$nr $$fs; echo "$$out" | grep -qx '\[exit 0\]' \
	    && test "$$(echo "$$out" | grep '^fill 10,' | tr '\n' ' ')" = 'fill 10,100 200x8 c4 fill 10,300 100x8 c4 ' && echo 'nettest: PASS' \
	    || { echo "nettest: exit $$rc (the failed check), not [exit 0], or a download's bar is wrong"; exit 1; }
	@# image_convert on apps/imagetest (a JPEG, a PNG, a progressive JPEG; what it refuses) and
	@# dsn_image_draw, in strips; test_freeink checks the pixels.
	@fs=$$(mktemp -d); cp apps/imagetest/* $$fs/; \
	  out=$$(DESSEN_FS_ROOT=$$fs $(DESSEN) $(OUT)/imagetest.bin </dev/null); rc=$$?; rm -rf $$fs; \
	  test $$rc -eq 0 && echo "$$out" | grep -qx 'bitmap 10,84 60x26 src 60x26' && echo 'imagetest: PASS' \
	    || { echo "imagetest: exit $$rc (the failed check)"; exit 1; }
	@# picture: the cover JPEG converted and drawn, then (Confirm) the PNG, then Back leaves.
	@fs=$$(mktemp -d); mkdir $$fs/app; cp apps/picture/* $$fs/app/; \
	  out=$$(printf 'cb' | DESSEN_FS_ROOT=$$fs $(DESSEN) $(OUT)/picture.bin); rc=$$?; rm -rf $$fs; \
	  test $$rc -eq 0 && test $$(echo "$$out" | grep -c '^bitmap ') -ge 2 && echo 'picture: PASS' \
	    || { echo "picture: exit $$rc, or fewer than two pictures drawn"; exit 1; }
	@# The header says compressed code exactly when the apps are rv32imc (C, the
	@# gcc-linked Rust, the cargo-linked Rust SDK), and the runner names what it refuses.
	@want=$$(printf %08x $$(( $$(sed -n 's/^#define DSN_API_VERSION //p' sdk/dessen_abi.h) \
	  $(if $(filter rv32imc,$(MARCH)),| 0x80000000) ))); \
	  for b in $(OUT)/hello.bin $(if $(WITH_RUST),$(OUT)/hello_rs.bin $(OUT)/selftest_rs.bin); do \
	    test "$$(od -An -tx4 -j12 -N4 $$b | tr -d ' ')" = $$want || { echo "$$b: api_version is not $$want"; exit 1; }; done
	@tmp=$$(mktemp -d); cp $(OUT)/hello.bin $$tmp/app.bin; printf '\177' | dd of=$$tmp/app.bin bs=1 seek=13 conv=notrunc 2>/dev/null; \
	  $(DESSEN) $$tmp/app.bin </dev/null 2>&1 | grep -q 'another dessen API version'; rc=$$?; rm -rf $$tmp; \
	  test $$rc -eq 0 && echo 'image header: PASS'
	$(if $(filter 1,$(RVC)),build/dessen $(OUT)/hello.bin </dev/null 2>&1 | grep -q 'compressed instructions')
	build/test_freeink$(VARIANT) $(OUT)/hello.bin $(OUT)/oob.bin $(OUT)/lightsout.bin $(OUT)/dice.bin $(OUT)/sudoku.bin $(OUT)/drawtest.bin $(OUT)/asynctest.bin $(OUT)/home.bin $(OUT)/imagetest.bin
	@echo "$(MARCH): PASS"

# Fails early, with the fix, when `test`/`sd` would need Rust that is not here.
rust-check:
	@test -n "$(HAVE_RUST)" || { echo "Rust with the riscv32imc and riscv32im targets is needed (or pass RUST=no):"; \
	  echo "  rustup target add $(RUST_TARGETS)"; exit 1; }

# Plugin folders ready to copy into /plugins on the SD card.
sd: $(if $(WITH_RUST),rust-check) all $(SD_LANG_APPS:%=$(OUT)/%.bin)
	@# An app's own files (apps/<name>/, when it has them) go into its folder too.
	@for a in $(SD_APPS) $(SD_LANG_APPS); do mkdir -p $(OUT)/sd/plugins/$$a && cp $(OUT)/$$a.bin $(OUT)/sd/plugins/$$a/app.bin \
	  && cp apps/$$a.json $(OUT)/sd/plugins/$$a/manifest.json \
	  && { test ! -d apps/$$a || cp apps/$$a/* $(OUT)/sd/plugins/$$a/; }; done; ls $(OUT)/sd/plugins

# Report FreeInk SDK surface that dessen does not yet expose, and SDK pin drift.
# Does not change code — exposing a method is a judgment call (see AGENTS.md).
sync:
	python3 tools/sync_check.py --freeink-sdk $(FREEINK_SDK)

# Record the current SDK commit as reviewed, after looking at `make sync`.
sync-accept:
	git -C $(FREEINK_SDK) rev-parse HEAD > abi/.freeink-sync
	@echo "pinned $(FREEINK_SDK) @ $$(cat abi/.freeink-sync | cut -c1-10)"

# Flash cost of the interpreter on an ESP32-C3, per crosspoint's size rule: the
# default VM (RV32IM), the VM with compressed instructions (DVM_RVC=1), the binding.
# C3_FLAGS are the firmware's own (PlatformIO's ESP32-C3 build), so the figures
# match what the firmware links; plain -Os would allow jump tables and differ.
C3_FLAGS = -march=rv32imc_zicsr_zifencei -mabi=ilp32 -Os -fno-jump-tables -fno-tree-switch-conversion \
	-ffunction-sections -fdata-sections -freorder-blocks -fstrict-volatile-bitfields
size: $(GEN)
	@mkdir -p build
	$(RISCV)gcc $(C3_FLAGS) -Ivm -Isdk -c vm/dessen_vm.c -o build/dessen_vm.c3.o
	$(RISCV)gcc $(C3_FLAGS) -Ivm -Isdk -DDVM_RVC=1 -c vm/dessen_vm.c -o build/dessen_vm_rvc.c3.o
	$(RISCV)g++ -std=gnu++2a $(C3_FLAGS) -fno-exceptions -fno-rtti \
	    -Ivm -Isdk -Ifreeink -I$(FREEINK_SDK)/libs/ui/FreeInkUI/include -c freeink/DessenFreeInk.cpp -o build/binding.c3.o
	$(RISCV)size build/dessen_vm.c3.o build/dessen_vm_rvc.c3.o build/binding.c3.o

# A dessen app written in Rust, to show the runtime is language-agnostic: it
# links against the same crt0.S + app.ld as the C apps, nothing else changes.
# Part of `test` (see RUST above); on its own: make rust
#   rustup target add riscv32imc-unknown-none-elf riscv32im-unknown-none-elf   # one-time
$(OUT)/hello_rs.bin: apps/hello.rs sdk/dessen.rs sdk/crt0.S sdk/app.ld sdk/dessen_abi.h
	@mkdir -p $(OUT)
	rustc --target $(RUST_TARGET) --crate-type staticlib \
	    -C panic=abort -C opt-level=s -o $(OUT)/libhello_rs.a $<
	$(RISCV)gcc -march=$(MARCH) -mabi=ilp32 -nostdlib -mno-relax -Isdk -ffunction-sections \
	    -T sdk/app.ld sdk/crt0.S $(OUT)/libhello_rs.a -o $(OUT)/hello_rs.elf \
	    -Wl,--gc-sections,--no-warn-rwx-segments
	$(RISCV)objcopy -O binary $(OUT)/hello_rs.elf $@

# Any other Rust app: apps/<name>.rs -> $(OUT)/<name>.bin (same recipe as
# above), with the dessen crate (sdk/rust) to `extern crate`, for its app-side
# layer: built as a plain library, without `rt`, since crt0.S and the app's
# own panic handler stand in, and at the apps' opt-level.
RUST_LIB = build/rust-lib/$(RUST_TARGET)/release/libdessen.rlib
$(RUST_LIB): sdk/rust/Cargo.toml sdk/rust/build.rs $(wildcard sdk/rust/src/*.rs) sdk/dessen_abi.h sdk/app.ld $(GEN)
	cd sdk/rust && $(RUST_SDK) build --release --target $(RUST_TARGET) --no-default-features --lib \
	    --target-dir ../../build/rust-lib --config 'profile.release.opt-level="s"'

$(OUT)/readstats.bin: apps/readstats_icons.rs

$(OUT)/%.bin: apps/%.rs sdk/crt0.S sdk/app.ld sdk/dessen_abi.h $(GEN) $(RUST_LIB)
	@mkdir -p $(OUT)
	rustc --target $(RUST_TARGET) --crate-type staticlib --extern dessen=$(RUST_LIB) \
	    -C panic=abort -C opt-level=s -o $(OUT)/lib$*.a $<
	$(RISCV)gcc -march=$(MARCH) -mabi=ilp32 -nostdlib -mno-relax -Isdk -ffunction-sections \
	    -T sdk/app.ld sdk/crt0.S $(OUT)/lib$*.a -o $(OUT)/$*.elf \
	    -Wl,--gc-sections,--no-warn-rwx-segments
	$(RISCV)objcopy -O binary $(OUT)/$*.elf $@

# The Rust SDK crate (sdk/rust): its heap's unit tests on the host, then its
# self-checking example on the VM. Pure cargo: rust-lld links with sdk/app.ld,
# so no crt0.S or gcc step; only objcopy is borrowed from the RISC-V toolchain.
RUST_SDK = cargo --quiet --color never
RUST_SDK_OUT = build/rust/$(RUST_TARGET)/release/examples
$(OUT)/selftest_rs.bin: sdk/rust/Cargo.toml sdk/rust/build.rs $(wildcard sdk/rust/src/*.rs) \
                       sdk/rust/examples/selftest_rs.rs sdk/app.ld sdk/dessen_abi.h $(GEN)
	cd sdk/rust && $(RUST_SDK) build --release --target $(RUST_TARGET) \
	    --features heap --example selftest_rs --target-dir ../../build/rust
	$(RISCV)objcopy -O binary $(RUST_SDK_OUT)/selftest_rs $@

$(OUT)/memtest_rs.bin: sdk/rust/Cargo.toml sdk/rust/build.rs $(wildcard sdk/rust/src/*.rs) \
                      sdk/rust/examples/memtest_rs.rs sdk/app.ld sdk/dessen_abi.h $(GEN)
	cd sdk/rust && $(RUST_SDK) build --release --target $(RUST_TARGET) \
	    --example memtest_rs --target-dir ../../build/rust
	$(RISCV)objcopy -O binary $(RUST_SDK_OUT)/memtest_rs $@

# The app-side layer (src/http.rs, files.rs, app.rs) on the VM.
$(OUT)/layer_rs.bin: sdk/rust/Cargo.toml sdk/rust/build.rs $(wildcard sdk/rust/src/*.rs) \
                    sdk/rust/examples/layer_rs.rs sdk/app.ld sdk/dessen_abi.h $(GEN)
	cd sdk/rust && $(RUST_SDK) build --release --target $(RUST_TARGET) \
	    --example layer_rs --target-dir ../../build/rust
	$(RISCV)objcopy -O binary $(RUST_SDK_OUT)/layer_rs $@

# What a panic tells the runner (src/rt.rs): built as it is, the size of a
# failed allocation; with --cfg dessen_panic_message (its own target folder,
# as the flags differ), the message and where.
$(OUT)/panic_rs.bin: sdk/rust/Cargo.toml sdk/rust/build.rs $(wildcard sdk/rust/src/*.rs) \
                    sdk/rust/examples/panic_rs.rs sdk/app.ld sdk/dessen_abi.h $(GEN)
	cd sdk/rust && $(RUST_SDK) build --release --target $(RUST_TARGET) \
	    --features heap --example panic_rs --target-dir ../../build/rust
	$(RISCV)objcopy -O binary $(RUST_SDK_OUT)/panic_rs $@

$(OUT)/panic_message_rs.bin: sdk/rust/Cargo.toml sdk/rust/build.rs $(wildcard sdk/rust/src/*.rs) \
                            sdk/rust/examples/panic_rs.rs sdk/app.ld sdk/dessen_abi.h $(GEN)
	cd sdk/rust && $(RUST_SDK) build --release --target $(RUST_TARGET) \
	    --features heap --example panic_rs --target-dir ../../build/rust-panic \
	    --config 'target.$(RUST_TARGET).rustflags = ["--cfg", "dessen_panic_message"]'
	$(RISCV)objcopy -O binary build/rust-panic/$(RUST_TARGET)/release/examples/panic_rs $@

# panic_check IMAGE EVENTS TEXT: the app exits 112 and the runner says TEXT.
panic_check = printf '$(2)' | $(DESSEN) $(1) >/dev/null 2>$(OUT)/panic.err; \
	status=$$?; grep -qxF '$(3)' $(OUT)/panic.err && test $$status -eq 112 || \
	{ echo "$(1) ($(2)): exit $$status, not 112 with \"$(3)\":"; cat $(OUT)/panic.err; exit 1; }

rust-sdk: $(OUT)/selftest_rs.bin $(OUT)/memtest_rs.bin $(OUT)/layer_rs.bin $(OUT)/panic_rs.bin $(OUT)/panic_message_rs.bin $(DESSEN)
	cd sdk/rust && $(RUST_SDK) test --features heap --lib --target-dir ../../build/rust
	$(DESSEN) $(OUT)/selftest_rs.bin
	$(DESSEN) $(OUT)/memtest_rs.bin
	@# The layer: on a board with touch it passes ([exit 0] in the trace, as nettest's, and
	@# image::draw's second strip); on one without (the runner's default, keys only)
	@# app::require(Need::Touch) says so and ends with 103.
	@nr=$$(mktemp -d); fs=$$(mktemp -d); $(call net_fixtures,$$nr); cp apps/imagetest/cover.png $$fs/; \
	  out=$$(printf b | DESSEN_TRACE=detail DESSEN_BOARD=both DESSEN_NET_ROOT=$$nr DESSEN_FS_ROOT=$$fs $(DESSEN) $(OUT)/layer_rs.bin); a=$$?; \
	  echo "$$out" | grep -qx '\[exit 0\]' && echo "$$out" | grep -q 'bitmap 10,84 60x26 src 60x26'; passed=$$?; \
	  out=$$(printf bc | DESSEN_NET_ROOT=$$nr DESSEN_FS_ROOT=$$fs $(DESSEN) $(OUT)/layer_rs.bin 2>/dev/null); b=$$?; \
	  echo "$$out" | grep -q 'This app needs a touch screen.'; c=$$?; rm -rf $$nr $$fs; \
	  test $$passed -eq 0 -a $$b -eq 103 -a $$c -eq 0 || { echo "layer_rs: exit $$a, without touch $$b (message $$c)"; exit 1; }
	@$(call panic_check,$(OUT)/panic_rs.bin,c,app panicked: out of memory: 8192 bytes)
	@$(call panic_check,$(OUT)/panic_rs.bin,b,app panicked: no message)
	@$(call panic_check,$(OUT)/panic_message_rs.bin,c,app panicked: out of memory: 8192 bytes)
	@$(call panic_check,$(OUT)/panic_message_rs.bin,b,app panicked: index out of bounds: the len is 3 but the index is 7 at examples/panic_rs.rs:24:16)
	@# A device keeps the text in the app's folder (here /app), as crash_report.txt.
	@fs=$$(mktemp -d); printf b | DESSEN_FS_ROOT=$$fs $(DESSEN) $(OUT)/panic_message_rs.bin >/dev/null 2>&1; \
	  printf 'index out of bounds: the len is 3 but the index is 7 at examples/panic_rs.rs:24:16' | cmp -s - $$fs/app/crash_report.txt; \
	  rc=$$?; rm -rf $$fs; test $$rc -eq 0 || { echo "panic_message_rs: no crash_report.txt"; exit 1; }
	@echo "rust sdk: PASS"

# Rust style and lints (rustfmt.toml): `make fmt` formats, `make lint` checks
# (CI runs it). The SDK crate through cargo; the loose files apps include!
# through rustfmt. apps/readstats_icons.rs comes from its generator
# (tools/readstats_icons.py), which writes it formatted, so it is checked and
# never formatted here. sdk/dessen.rs is neither: tools/gen_api.py writes one
# line per call. apps/readstats.rs is left out of both until it is formatted.
RUST_FMT = $(filter-out apps/readstats.rs apps/readstats_icons.rs,$(wildcard apps/*.rs))
RUST_FMT_CHECK = $(RUST_FMT) apps/readstats_icons.rs
fmt:
	cd sdk/rust && cargo fmt
	rustfmt --edition 2024 $(RUST_FMT)

lint: rust-check
	cd sdk/rust && cargo fmt --check
	rustfmt --check --edition 2024 $(RUST_FMT_CHECK)
	for t in $(RUST_TARGETS); do (cd sdk/rust && cargo clippy --quiet --color never --release --target $$t \
	    --features heap --lib --example selftest_rs --example memtest_rs --example panic_rs --example layer_rs \
	    --target-dir ../../build/rust -- -D warnings) || exit 1; done
	@# The panic handler's other builds: no heap, and the whole message.
	cd sdk/rust && cargo clippy --quiet --color never --release --target $(RUST_TARGET) --lib \
	    --target-dir ../../build/rust -- -D warnings
	cd sdk/rust && cargo clippy --quiet --color never --release --target $(RUST_TARGET) --features heap \
	    --lib --example panic_rs --target-dir ../../build/rust-panic \
	    --config 'target.$(RUST_TARGET).rustflags = ["--cfg", "dessen_panic_message"]' -- -D warnings
	cd sdk/rust && cargo clippy --quiet --color never --features heap --lib --tests --target-dir ../../build/rust -- -D warnings
	@echo "lint: PASS"

# The reading-stats checks, for a build of it ($(1)): the cards from a generated
# session log (tools/readstats_fixture.py), the empty state, an import from
# CrossPoint Sync, and launching from the book card and an app icon.
define readstats_check
	@fs=$$(mktemp -d); python3 tools/readstats_fixture.py $$fs; \
	  out=$$(printf nnnnnnnnnnbb | DESSEN_FS_ROOT=$$fs $(DESSEN) $(1)); rc=$$?; rm -rf $$fs; \
	  test $$rc -eq 0 || { echo "$(1): exit $$rc"; exit 1; }; \
	  for want in ' 30m$$' ' 45m$$' ' 2 days$$' ' 5h 45m$$' ' 32$$' ' 5h 30m$$' ' Dune$$' ' The "Left" Hand$$' ' 1\.6$$' ' Continue reading$$' ' Settings$$'; do \
	    echo "$$out" | grep -q -- "$$want" || { echo "$(1): missing '$$want'"; echo "$$out"; exit 1; }; done; \
	  empty=$$(mktemp -d); printf b | DESSEN_FS_ROOT=$$empty $(DESSEN) $(1) | grep -q 'No reading sessions yet'; rc=$$?; \
	  rm -rf $$empty; test $$rc -eq 0 || { echo "$(1): no empty state"; exit 1; }
	@# Import: an empty reader with a sync account downloads its history (fixture server: sync.test).
	@fs=$$(mktemp -d); net=$$(mktemp -d); api=$$net/sync.test/api/v1/stats/sessions; \
	  mkdir -p $$fs/.crosspoint $$api; \
	  printf '{"username":"reader","password_obf":"","serverUrl":"https://sync.test/"}' > $$fs/.crosspoint/koreader.json; \
	  tz=$$(python3 -c 'import time; print(-time.localtime().tm_gmtoff // 60)'); \
	  printf '{"path":"/api/v1/stats/sessions/export?export_token=t","sessions":32}' > "$$api/export-link%3Ftz=$$tz"; \
	  python3 tools/readstats_fixture.py $$net; mv $$net/.crosspoint/reading_sessions.jsonl "$$api/export%3Fexport_token=t"; \
	  out=$$(printf 'csecret\nb' | DESSEN_FS_ROOT=$$fs DESSEN_NET_ROOT=$$net $(DESSEN) $(1)); \
	  test -s $$fs/.crosspoint/reading_sessions.jsonl; rc=$$?; rm -rf $$fs $$net; \
	  echo "$$out" | grep -q 'Import from CrossPoint Sync' && echo "$$out" | grep -q -- ' 5h 45m$$' && test $$rc -eq 0 \
	    || { echo "$(1): import failed"; echo "$$out"; exit 1; }
	printf c | $(DESSEN) $(1) | grep -q 'launch reader /books/dune.epub'
	printf nnc | $(DESSEN) $(1) | grep -q 'launch home 0'
endef

# readstats is checked against a generated session log (tools/readstats_fixture.py),
# then staged next to the `make sd` plugins.
rust: rust-sdk $(OUT)/hello_rs.bin $(OUT)/readstats.bin $(DESSEN)
	printf 'c' | $(DESSEN) $(OUT)/hello_rs.bin | grep -q 'Hello from Rust on dessen'
	$(call readstats_check,$(OUT)/readstats.bin)
	@mkdir -p $(OUT)/sd/plugins/readstats && cp $(OUT)/readstats.bin $(OUT)/sd/plugins/readstats/app.bin \
	  && cp apps/readstats.json $(OUT)/sd/plugins/readstats/manifest.json
	@echo "rust apps: PASS"

# Same proof in Zig. Not part of `test` (needs the Zig toolchain). Run: make zig
ZIG_CPU = generic_rv32+m$(if $(filter rv32imc,$(MARCH)),+c)
$(OUT)/hello_zig.bin: apps/hello.zig sdk/dessen.zig sdk/crt0.S sdk/app.ld sdk/dessen_abi.h
	@mkdir -p $(OUT)
	zig build-obj -target riscv32-freestanding-none -mcpu=$(ZIG_CPU) -OReleaseSmall \
	    -femit-bin=$(OUT)/hello_zig.o --dep dsn -Mroot=$< -Mdsn=sdk/dessen.zig
	$(RISCV)gcc -march=$(MARCH) -mabi=ilp32 -nostdlib -mno-relax -Isdk -ffunction-sections \
	    -T sdk/app.ld sdk/crt0.S $(OUT)/hello_zig.o -o $(OUT)/hello_zig.elf \
	    -Wl,--gc-sections,--no-warn-rwx-segments
	$(RISCV)objcopy -O binary $(OUT)/hello_zig.elf $@

zig: $(OUT)/hello_zig.bin $(DESSEN)
	printf 'n' | $(DESSEN) $(OUT)/hello_zig.bin | grep -q 'Hello from Zig on dessen'
	@echo "zig app: PASS"

clean:
	rm -rf build

.PHONY: all test suite sd sync sync-accept size rust rust-check rust-sdk fmt lint zig clean
