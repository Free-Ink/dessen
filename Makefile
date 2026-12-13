# Any RV32 GCC works. PlatformIO keeps its copy under tools/ permanently; the
# packages/ link comes and goes depending on which board was built last.
RISCV ?= $(HOME)/.platformio/tools/toolchain-riscv32-esp/bin/riscv32-esp-elf-
# ponytail: no libgcc/libc linked, so 64-bit division and memcpy-style builtins
# will fail to link. Add a small runtime to sdk/ when an app first needs one.
# MARCH is the instruction set the apps are built for: rv32imc (compressed
# instructions, about a quarter smaller) by default, or rv32im, which a VM built
# with DVM_RVC=0 runs too. The VM here runs both. OUT is where the apps go:
# `make test` builds and runs them once for each instruction set (see `test`).
MARCH ?= rv32imc
RUST_TARGET = riscv32$(subst rv32,,$(MARCH))-unknown-none-elf
OUT ?= build
APPFLAGS = -march=$(MARCH) -mabi=ilp32 -Os -ffreestanding -nostdlib -mno-relax \
           -fno-tree-loop-distribute-patterns -Wall -Isdk -T sdk/app.ld -Wl,--no-warn-rwx-segments
APPS = hello selftest oob bench drawtest lightsout dice sudoku captest imagedraw nettest downloadtest asynctest home minimal
SD_APPS = hello lightsout dice sudoku home minimal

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
HOSTFLAGS = -std=c++17 -O2 -Wall -Wextra -Ivm -Isdk -Ifreeink -Ihost $(OPENSSL_CFLAGS) -I$(FREEINK_SDK)/libs/ui/FreeInkUI/include
# The desktop runner's snapshots (host/Snapshot.h) draw with FreeInk's
# framebuffer target and its gallery fonts, and write PNGs with zlib.
SNAPFLAGS = -I$(FREEINK_SDK)/libs/ui/FreeInkUI/tools
BINDING = sdk/dessen_abi.h freeink/DessenFreeInk.cpp freeink/DessenFreeInk.h freeink/DessenServices.h host/DesktopServices.cpp host/DesktopServices.h host/Input.h host/TraceTarget.h host/Manifest.h vm/dessen_vm.h $(GEN)
# The runner: one app run (host/Session.cpp), from stdin. The Dessen CLI's
# dsn compiles the same sources into itself to run the screen tests. PNGs go
# through host/Png.cpp.
RUNNER_SRC = host/Session.cpp host/Png.cpp
RUNNER_DEPS = $(RUNNER_SRC) host/Session.h host/Png.h host/Snapshot.h host/Describe.h host/Version.h

all: build/dessen build/test_freeink build/test_download build/test_rvc build/test_norvc $(APPS:%=$(OUT)/%.bin)

# The whole call list, both sides, comes from one description file.
sdk/dessen_calls.h: abi/freeink.api tools/gen_api.py
	python3 tools/gen_api.py
ifneq ($(filter-out $(wildcard $(GEN)),$(GEN)),)
.PHONY: missing-generated
sdk/dessen_calls.h: missing-generated
endif
sdk/dessen_sysnums.h freeink/dessen_dispatch.inc: sdk/dessen_calls.h

build/dessen_vm.o: vm/dessen_vm.c vm/dessen_vm.h sdk/dessen_abi.h $(GEN)
	@mkdir -p build
	cc -O2 -Wall -Wextra -Ivm -Isdk -c vm/dessen_vm.c -o $@

# The RV32C decoder against GNU as, and the VM without it (DVM_RVC=0), which
# must refuse a compressed image and run an RV32IM one exactly as before.
build/test_rvc: vm/test_rvc.c vm/dessen_vm.c vm/dessen_vm.h sdk/dessen_abi.h $(GEN)
	@mkdir -p build
	cc -O2 -Wall -Wextra -Ivm -Isdk vm/test_rvc.c -o $@

build/test_norvc: vm/test_rvc.c vm/dessen_vm.c vm/dessen_vm.h sdk/dessen_abi.h $(GEN)
	@mkdir -p build
	cc -O2 -Wall -Wextra -Ivm -Isdk -DDVM_RVC=0 vm/test_rvc.c -o $@

# dsn_image_draw's desktop decoder, with stb_image (host/stb_image.h) in it.
build/image.o: host/Image.cpp host/Image.h host/stb_image.h sdk/dessen_abi.h
	@mkdir -p build
	c++ $(HOSTFLAGS) -c host/Image.cpp -o $@

build/dessen: host/main.cpp $(RUNNER_DEPS) build/dessen_vm.o build/image.o $(BINDING)
	c++ $(HOSTFLAGS) $(SNAPFLAGS) host/main.cpp $(RUNNER_SRC) freeink/DessenFreeInk.cpp host/DesktopServices.cpp \
	    $(FREEINK_SDK)/libs/ui/FreeInkUI/src/FreeInkUI.cpp build/dessen_vm.o build/image.o $(OPENSSL_LIBS) $(ZLIB_LIBS) -o $@

# runDownload, the device's download (freeink/DessenDownload.cpp), over the
# FreeInk SDK's own scripted transport for SecureNet (its host test stubs: no
# sockets, no TLS). The stubs reach only those two files, never the binding.
NETFLAGS = -I$(FREEINK_SDK)/libs/network/SecureNet/test/host/stubs -I$(FREEINK_SDK)/libs/network/SecureNet/include
build/test_download: freeink/test_download.cpp freeink/DessenDownload.cpp freeink/DessenDownload.h build/dessen_vm.o $(BINDING)
	@mkdir -p build
	c++ $(HOSTFLAGS) $(NETFLAGS) -c freeink/test_download.cpp -o build/test_download.o
	c++ $(HOSTFLAGS) $(NETFLAGS) -c freeink/DessenDownload.cpp -o build/download.o
	c++ $(HOSTFLAGS) build/test_download.o build/download.o freeink/DessenFreeInk.cpp \
	    $(FREEINK_SDK)/libs/ui/FreeInkUI/src/FreeInkUI.cpp build/dessen_vm.o -o $@

build/test_freeink: freeink/test_host.cpp host/Snapshot.h host/Png.cpp host/Png.h build/dessen_vm.o build/image.o $(BINDING)
	c++ $(HOSTFLAGS) $(SNAPFLAGS) freeink/test_host.cpp host/Png.cpp freeink/DessenFreeInk.cpp host/DesktopServices.cpp \
	    $(FREEINK_SDK)/libs/ui/FreeInkUI/src/FreeInkUI.cpp build/dessen_vm.o build/image.o $(OPENSSL_LIBS) -lz -o $@

$(OUT)/home.bin: apps/home_icons.h

$(OUT)/%.bin: apps/%.c sdk/crt0.S sdk/rt.c sdk/app.ld sdk/dessen.h sdk/dessen_abi.h $(GEN)
	@mkdir -p $(OUT)
	$(RISCV)gcc $(APPFLAGS) sdk/crt0.S sdk/rt.c $< -o $(OUT)/$*.elf
	$(RISCV)objcopy -O binary $(OUT)/$*.elf $@

# The suite runs twice: apps built for MARCH (rv32imc by default) into OUT,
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
	build/test_download
	build/dessen $(OUT)/selftest.bin
	printf c | build/dessen $(OUT)/hello.bin; test $$? -eq 1
	build/dessen $(OUT)/oob.bin; test $$? -eq 101
	build/dessen $(OUT)/bench.bin
	printf ncb | build/dessen $(OUT)/lightsout.bin | grep -q 'Moves 1'
	printf cb | build/dessen $(OUT)/dice.bin | grep -q 'Last:  d20='
	printf b | build/dessen $(OUT)/sudoku.bin | grep -q 'cells left'
	printf c | build/dessen $(OUT)/home.bin | grep -q 'launch reader /books/dune.epub'
	printf nc | build/dessen $(OUT)/home.bin | grep -q 'launch reader /books/hyperion.epub'
	printf nnc | build/dessen $(OUT)/home.bin | grep -q 'launch reader /books/neuromancer.epub'
	build/dessen $(OUT)/home.bin </dev/null | grep -q '37%'
	@# The shelf from the storage root's .dessen/shelf.tsv: none, one opened book, a bad line.
	@tmp=$$(mktemp -d); mkdir $$tmp/.dessen; : > $$tmp/.dessen/shelf.tsv; \
	  DESSEN_FS_ROOT=$$tmp build/dessen $(OUT)/home.bin </dev/null | grep -q 'No recent books'; a=$$?; \
	  printf '/books/a.epub\tA Fixture Book\tAn Author\t42\n' > $$tmp/.dessen/shelf.tsv; \
	  DESSEN_FS_ROOT=$$tmp build/dessen $(OUT)/home.bin </dev/null | grep -q 'A Fixture Book'; b=$$?; \
	  printf '/books/a.epub A Fixture Book\n' > $$tmp/.dessen/shelf.tsv; \
	  DESSEN_FS_ROOT=$$tmp build/dessen $(OUT)/home.bin </dev/null 2>&1 | grep -q 'shelf.tsv:1: a book is'; c=$$?; \
	  rm -rf $$tmp; test $$a -eq 0 -a $$b -eq 0 -a $$c -eq 0 && echo 'shelf file: PASS'
	printf nnnc | build/dessen $(OUT)/minimal.bin | grep -q 'launch app /plugins/dice/app.bin'
	@for m in apps/*.json; do python3 -c 'import json,sys; r=json.load(open(sys.argv[1])).get("requires",[]); \
	  sys.exit(0 if isinstance(r,list) and set(r)<={"touch","buttons","psram"} else sys.argv[1]+": requires is a list of touch/buttons/psram")' $$m || exit 1; done
	@tmp=$$(mktemp -d); printf '{"title":"T","requires":["touch"]}' > $$tmp/m.json; \
	  DESSEN_MANIFEST=$$tmp/m.json build/dessen $(OUT)/hello.bin </dev/null 2>/dev/null; a=$$?; \
	  printf c | DESSEN_BOARD=both DESSEN_MANIFEST=$$tmp/m.json build/dessen $(OUT)/hello.bin >/dev/null 2>&1; b=$$?; \
	  mkdir $$tmp/sd && cp $(OUT)/hello.bin $$tmp/sd/app.bin && printf '{"requires":["buttons"]}' > $$tmp/sd/manifest.json; \
	  DESSEN_BOARD=touch build/dessen $$tmp/sd/app.bin </dev/null 2>/dev/null; c=$$?; \
	  printf '{"requires":["psram"]}' > $$tmp/p.json; \
	  DESSEN_MANIFEST=$$tmp/p.json build/dessen $(OUT)/hello.bin </dev/null 2>/dev/null; d=$$?; \
	  printf c | DESSEN_PSRAM=1 DESSEN_MANIFEST=$$tmp/p.json build/dessen $(OUT)/hello.bin >/dev/null 2>&1; e=$$?; \
	  rm -rf $$tmp; \
	  test $$a -eq 103 -a $$b -eq 1 -a $$c -eq 103 -a $$d -eq 103 -a $$e -eq 1 && echo 'manifest requires: PASS'
	@tmp=$$(mktemp -d); DESSEN_FS_ROOT=$$tmp build/dessen $(OUT)/captest.bin; rc=$$?; rm -rf $$tmp; test $$rc -eq 0 && echo 'captest: PASS'
	@# image_draw on a copy of the fixtures (it writes /swap.img); test_freeink checks its pixels.
	@tmp=$$(mktemp -d); cp apps/imagetest/* $$tmp/; DESSEN_FS_ROOT=$$tmp build/dessen $(OUT)/imagedraw.bin </dev/null >/dev/null; \
	  rc=$$?; rm -rf $$tmp; test $$rc -eq 0 && echo 'imagedraw: PASS' || { echo "imagedraw: check $$rc failed"; exit 1; }
	@nr=$$(mktemp -d); fs=$$(mktemp -d); mkdir -p $$nr/example.test; \
	  printf 'hello world' > $$nr/example.test/hello; \
	  printf 'nope' > $$nr/example.test/missing; printf '404' > $$nr/example.test/missing.status; \
	  printf 'the book bytes here' > $$nr/example.test/book.bin; \
	  printf 'locked' > $$nr/example.test/locked.bin; \
	  printf 'Authorization: Basic dTpw\n' > $$nr/example.test/locked.bin.require; \
	  printf 'WWW-Authenticate: Basic realm="test"\n' > $$nr/example.test/locked.bin.headers; \
	  DESSEN_NET_ROOT=$$nr DESSEN_FS_ROOT=$$fs build/dessen $(OUT)/nettest.bin; rc=$$?; \
	  rm -rf $$nr $$fs; test $$rc -eq 0 && echo 'nettest: PASS'
	@# A background download, stalled at 40 of 100 bytes and stopped by the CONFIRM, then whole; then a
	@# blocking one gone silent: with no more input the runner stops on the app's own last frame, Back stops it.
	@nr=$$(mktemp -d); fs=$$(mktemp -d); mkdir -p $$nr/example.test; \
	  head -c 100 /dev/zero > $$nr/example.test/slow.bin; printf '40' > $$nr/example.test/slow.bin.stall; \
	  printf 'the book bytes here' > $$nr/example.test/book.bin; \
	  printf 'locked' > $$nr/example.test/locked.bin; \
	  printf 'Authorization: Basic dTpw\n' > $$nr/example.test/locked.bin.require; \
	  stalled=$$(printf c | DESSEN_NET_ROOT=$$nr DESSEN_FS_ROOT=$$fs build/dessen $(OUT)/downloadtest.bin 2>/dev/null | tail -2 | tr '\n' ' '); \
	  printf cb | DESSEN_NET_ROOT=$$nr DESSEN_FS_ROOT=$$fs build/dessen $(OUT)/downloadtest.bin >/dev/null 2>&1; rc=$$?; \
	  rm -rf $$nr $$fs; \
	  case "$$stalled" in *Loading*refresh*) ;; *) echo "downloadtest: the stalled frame is not the app's: $$stalled"; exit 1;; esac; \
	  test $$rc -eq 0 && echo 'downloadtest: PASS' || { echo "downloadtest: check $$rc failed"; exit 1; }
	@# The header says compressed code exactly when the apps are rv32imc (C, the
	@# gcc-linked Rust, the cargo-linked Rust SDK), and the runner names what it refuses.
	@want=$$(printf %08x $$(( $$(sed -n 's/^#define DSN_API_VERSION //p' sdk/dessen_abi.h) \
	  $(if $(filter rv32imc,$(MARCH)),| 0x80000000) ))); \
	  for b in $(OUT)/hello.bin $(if $(WITH_RUST),$(OUT)/hello_rs.bin $(OUT)/selftest_rs.bin); do \
	    test "$$(od -An -tx4 -j12 -N4 $$b | tr -d ' ')" = $$want || { echo "$$b: api_version is not $$want"; exit 1; }; done
	@tmp=$$(mktemp -d); cp $(OUT)/hello.bin $$tmp/app.bin; printf '\177' | dd of=$$tmp/app.bin bs=1 seek=13 conv=notrunc 2>/dev/null; \
	  build/dessen $$tmp/app.bin </dev/null 2>&1 | grep -q 'another dessen API version'; rc=$$?; rm -rf $$tmp; \
	  test $$rc -eq 0 && echo 'image header: PASS'
	build/test_freeink $(OUT)/hello.bin $(OUT)/oob.bin $(OUT)/lightsout.bin $(OUT)/dice.bin $(OUT)/sudoku.bin $(OUT)/drawtest.bin $(OUT)/asynctest.bin $(OUT)/home.bin $(OUT)/imagedraw.bin
	@echo "$(MARCH): PASS"

# Fails early, with the fix, when `test`/`sd` would need Rust that is not here.
rust-check:
	@test -n "$(HAVE_RUST)" || { echo "Rust with the riscv32imc and riscv32im targets is needed (or pass RUST=no):"; \
	  echo "  rustup target add $(RUST_TARGETS)"; exit 1; }

# Plugin folders ready to copy into /plugins on the SD card.
sd: $(if $(WITH_RUST),rust-check) all $(SD_LANG_APPS:%=$(OUT)/%.bin)
	@for a in $(SD_APPS) $(SD_LANG_APPS); do mkdir -p $(OUT)/sd/plugins/$$a && cp $(OUT)/$$a.bin $(OUT)/sd/plugins/$$a/app.bin \
	  && cp apps/$$a.json $(OUT)/sd/plugins/$$a/manifest.json; done; ls $(OUT)/sd/plugins

# Report FreeInk SDK surface that dessen does not yet expose, and SDK pin drift.
# Does not change code — exposing a method is a judgment call (see AGENTS.md).
sync:
	python3 tools/sync_check.py --freeink-sdk $(FREEINK_SDK)

# Record the current SDK commit as reviewed, after looking at `make sync`.
sync-accept:
	git -C $(FREEINK_SDK) rev-parse HEAD > abi/.freeink-sync
	@echo "pinned $(FREEINK_SDK) @ $$(cat abi/.freeink-sync | cut -c1-10)"

# Flash cost of the interpreter on an ESP32-C3, per crosspoint's size rule: the
# default VM, the VM without compressed instructions (DVM_RVC=0), the binding.
size: $(GEN)
	@mkdir -p build
	$(RISCV)gcc -march=rv32imc_zicsr_zifencei -mabi=ilp32 -Os -Ivm -Isdk -c vm/dessen_vm.c -o build/dessen_vm.c3.o
	$(RISCV)gcc -march=rv32imc_zicsr_zifencei -mabi=ilp32 -Os -Ivm -Isdk -DDVM_RVC=0 -c vm/dessen_vm.c -o build/dessen_vm_norvc.c3.o
	$(RISCV)g++ -std=gnu++2a -march=rv32imc_zicsr_zifencei -mabi=ilp32 -Os -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
	    -Ivm -Isdk -Ifreeink -I$(FREEINK_SDK)/libs/ui/FreeInkUI/include -c freeink/DessenFreeInk.cpp -o build/binding.c3.o
	$(RISCV)size build/dessen_vm.c3.o build/dessen_vm_norvc.c3.o build/binding.c3.o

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

# Any other Rust app: apps/<name>.rs -> $(OUT)/<name>.bin (same recipe as above).
$(OUT)/readstats.bin: apps/readstats_icons.rs

$(OUT)/%.bin: apps/%.rs sdk/crt0.S sdk/app.ld sdk/dessen_abi.h $(GEN)
	@mkdir -p $(OUT)
	rustc --target $(RUST_TARGET) --crate-type staticlib \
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
panic_check = printf '$(2)' | build/dessen $(1) >/dev/null 2>$(OUT)/panic.err; \
	status=$$?; grep -qxF '$(3)' $(OUT)/panic.err && test $$status -eq 112 || \
	{ echo "$(1) ($(2)): exit $$status, not 112 with \"$(3)\":"; cat $(OUT)/panic.err; exit 1; }

rust-sdk: $(OUT)/selftest_rs.bin $(OUT)/memtest_rs.bin $(OUT)/panic_rs.bin $(OUT)/panic_message_rs.bin build/dessen
	cd sdk/rust && $(RUST_SDK) test --features heap --lib --target-dir ../../build/rust
	build/dessen $(OUT)/selftest_rs.bin
	build/dessen $(OUT)/memtest_rs.bin
	@$(call panic_check,$(OUT)/panic_rs.bin,c,app panicked: out of memory: 8192 bytes)
	@$(call panic_check,$(OUT)/panic_rs.bin,b,app panicked: no message)
	@$(call panic_check,$(OUT)/panic_message_rs.bin,c,app panicked: out of memory: 8192 bytes)
	@$(call panic_check,$(OUT)/panic_message_rs.bin,b,app panicked: index out of bounds: the len is 3 but the index is 7 at examples/panic_rs.rs:24:16)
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
	    --features heap --lib --example selftest_rs --example memtest_rs --example panic_rs \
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
	  out=$$(printf nnnnnnnnnnbb | DESSEN_FS_ROOT=$$fs build/dessen $(1)); rc=$$?; rm -rf $$fs; \
	  test $$rc -eq 0 || { echo "$(1): exit $$rc"; exit 1; }; \
	  for want in ' 30m$$' ' 45m$$' ' 2 days$$' ' 5h 45m$$' ' 32$$' ' 5h 30m$$' ' Dune$$' ' The "Left" Hand$$' ' 1\.6$$' ' Continue reading$$' ' Settings$$'; do \
	    echo "$$out" | grep -q -- "$$want" || { echo "$(1): missing '$$want'"; echo "$$out"; exit 1; }; done; \
	  empty=$$(mktemp -d); printf b | DESSEN_FS_ROOT=$$empty build/dessen $(1) | grep -q 'No reading sessions yet'; rc=$$?; \
	  rm -rf $$empty; test $$rc -eq 0 || { echo "$(1): no empty state"; exit 1; }
	@# Import: an empty reader with a sync account downloads its history (fixture server: sync.test).
	@fs=$$(mktemp -d); net=$$(mktemp -d); api=$$net/sync.test/api/v1/stats/sessions; \
	  mkdir -p $$fs/.crosspoint $$api; \
	  printf '{"username":"reader","password_obf":"","serverUrl":"https://sync.test/"}' > $$fs/.crosspoint/koreader.json; \
	  tz=$$(python3 -c 'import time; print(-time.localtime().tm_gmtoff // 60)'); \
	  printf '{"path":"/api/v1/stats/sessions/export?export_token=t","sessions":32}' > "$$api/export-link%3Ftz=$$tz"; \
	  python3 tools/readstats_fixture.py $$net; mv $$net/.crosspoint/reading_sessions.jsonl "$$api/export%3Fexport_token=t"; \
	  out=$$(printf 'csecret\nb' | DESSEN_FS_ROOT=$$fs DESSEN_NET_ROOT=$$net build/dessen $(1)); \
	  test -s $$fs/.crosspoint/reading_sessions.jsonl; rc=$$?; rm -rf $$fs $$net; \
	  echo "$$out" | grep -q 'Import from CrossPoint Sync' && echo "$$out" | grep -q -- ' 5h 45m$$' && test $$rc -eq 0 \
	    || { echo "$(1): import failed"; echo "$$out"; exit 1; }
	printf c | build/dessen $(1) | grep -q 'launch reader /books/dune.epub'
	printf nnc | build/dessen $(1) | grep -q 'launch home 0'
endef

# readstats is checked against a generated session log (tools/readstats_fixture.py),
# then staged next to the `make sd` plugins.
rust: rust-sdk $(OUT)/hello_rs.bin $(OUT)/readstats.bin build/dessen
	printf 'c' | build/dessen $(OUT)/hello_rs.bin | grep -q 'Hello from Rust on dessen'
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

zig: $(OUT)/hello_zig.bin build/dessen
	printf 'n' | build/dessen $(OUT)/hello_zig.bin | grep -q 'Hello from Zig on dessen'
	@echo "zig app: PASS"

clean:
	rm -rf build

.PHONY: all test suite sd sync sync-accept size rust rust-check rust-sdk fmt lint zig clean
