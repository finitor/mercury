# Solo Chameleon plugin bundle for Mercury (ABI v1)
#
# Builds shared modules without touching the main Mercury build tree:
#   libmercury_phy.so       (Solo DataPhy plugin,      solo_phy_register)
#   libmercury_protocol.so  (Solo Chameleon protocol,  solo_protocol_register)
# On Windows the modules are mercury_phy.dll and mercury_protocol.dll.
#
# They are built in build/mercury/ (build-w64/mercury/ for Windows) and copied to
# PLUGIN_DIR/mercury/. PLUGIN_DIR defaults to the user's plugin folder that Solo
# searches when it starts, so the next start of Solo finds them:
#   macOS    ~/Library/Application Support/solo/plugins
#   Linux    $XDG_DATA_HOME/solo/plugins, or ~/.local/share/solo/plugins
#   Windows  %LOCALAPPDATA%\solo\plugins   (stop Solo first: Windows locks a loaded DLL)
#
# Usage:
#   make -C solo_plugin [PLUGIN_DIR=<dir>] [SOLO_DIR=<Solo checkout>]
#   make -C solo_plugin bundle  (build only, copy nothing)
#   make -C solo_plugin check   (build, then test_events.c, and load, init/destroy twice, unload: test_unload.c)
#   make -C solo_plugin tests   (build check's programs, run nothing)
#   make -C solo_plugin web SOLO_DIR=<Solo checkout>
#                               (build-web/mercury.solomodem, for Solo on an iPhone: README.md, "Build for Solo on an iPhone")
#   make -C solo_plugin clean   (add OS=Windows_NT for build-w64)
#
# Windows (x64) uses MinGW-w64, as Mercury itself does: its threads are POSIX ones,
# which MSVC lacks. An MSVC-built Solo loads the result, since the plugin interface
# is plain C. On Windows, from a shell with make and gcc, the commands above do.
# From another system:
#   make -C solo_plugin OS=Windows_NT CC=x86_64-w64-mingw32-gcc
# which copies nothing unless PLUGIN_DIR is given; copy build-w64/mercury over.

ROOT       := ..

# The plugin's own version, which names its releases (make-bundle.sh and the Solo
# plugin workflow read it). Solo shows Mercury's version instead.
PLUGIN_VERSION := 0.2.0

# The upstream commit the fork is merged up to: change it with every merge from
# upstream (`make check` compares it with git and with the pages that name it).
# The plugin gives it to Solo, with "+" after it because the fork changes some of
# upstream's files. The "+" goes only if git shows they are all as upstream has them.
UPSTREAM_COMMIT  := 43e752c6ff27018eda6687984cc3424a59e442b1
UPSTREAM_CHANGED := $(shell git -C $(ROOT) diff --quiet $(UPSTREAM_COMMIT) -- . ':!solo_plugin' ':!.github' 2>/dev/null || echo +)

# Solo's ABI headers: the copies in solo_abi/, or those of a Solo checkout.
SOLO_DIR   ?=
SOLO_INC   := $(if $(strip $(SOLO_DIR)),$(SOLO_DIR)/engine,solo_abi)

# Where Solo looks for the user's plugins (Solo's app/options.cpp, default_plugin_dirs).
ifeq ($(OS),Windows_NT)
  BUILD_DIR  := build-w64
  PLUGIN_DIR ?= $(if $(LOCALAPPDATA),$(subst \,/,$(LOCALAPPDATA))/solo/plugins)
else ifeq ($(shell uname -s),Darwin)
  BUILD_DIR  := build
  PLUGIN_DIR ?= $(HOME)/Library/Application Support/solo/plugins
else
  BUILD_DIR  := build
  PLUGIN_DIR ?= $(or $(XDG_DATA_HOME),$(HOME)/.local/share)/solo/plugins
endif
BUNDLE_DIR := $(BUILD_DIR)/mercury
OBJ_DIR    := $(BUILD_DIR)/obj

CC        ?= cc
UNAME_S   := $(shell uname -s)

GIT_HASH  := $(shell git -C $(ROOT) rev-parse --short=8 HEAD 2>/dev/null || echo unknown000)

BASE_CFLAGS = -Wall -O2 -std=gnu11 -pthread -D_GNU_SOURCE $(PIC_CFLAGS) -fvisibility=hidden \
               -DGIT_HASH=\"$(GIT_HASH)\" \
               $(WEB_CFLAGS) \
               -DMERCURY_UPSTREAM_COMMIT=\"$(UPSTREAM_COMMIT)$(UPSTREAM_CHANGED)\" \
               -I$(SOLO_INC) \
               -I$(ROOT) \
               -I$(ROOT)/modem/freedv \
               -I$(ROOT)/modem/mfsk \
               -I$(ROOT)/modem/psk \
               -I$(ROOT)/modem \
               -I$(ROOT)/datalink_broadcast \
               -I$(ROOT)/data_interfaces \
               -I$(ROOT)/datalink_arq \
               -I$(ROOT)/audioio \
               -I$(ROOT)/common \
               -I$(ROOT)/common/iniparser \
               -I$(ROOT)/gui_interface \
               -I$(ROOT)/radio_io \
               -I$(ROOT)/host

ifeq ($(OS),Windows_NT)
  # GCC's and winpthread's runtimes go inside the module, so it needs no DLL of MinGW's.
  PIC_CFLAGS    :=
  SHLIB_LDFLAGS := -shared
  SYS_LIBS      := -lm -lws2_32 -static-libgcc -l:libwinpthread.a
  DL_LIBS       :=
else ifeq ($(UNAME_S),Darwin)
  PIC_CFLAGS    := -fPIC
  SHLIB_LDFLAGS := -dynamiclib
  SYS_LIBS      := -lm -lpthread
  DL_LIBS       :=
else
  PIC_CFLAGS    := -fPIC
  SHLIB_LDFLAGS := -shared
  SYS_LIBS      := -lm -lpthread -lrt
  DL_LIBS       := -ldl
endif

# --- FreeDV / codec2 data-mode sources (compiled -fPIC for shared modules) ---
# Exact object set from modem/freedv/Makefile (excludes CLI main() sources).
FREEDV_FILES := \
	freedv_api.c ofdm.c freedv_fsk.c cohpsk.c fsk.c kiss_fft.c freedv_1600.c fdmdv.c \
	codec2_fft.c codec2.c pack.c kiss_fftr.c newamp1.c quantise.c lsp.c lpc.c mbest.c \
	phase.c sine.c varicode.c freedv_700.c freedv_vhf_framing.c fmfsk.c filter.c \
	freedv_data_channel.c ldpc_codes.c mpdecode_core.c interldpc.c golay23.c linreg.c \
	nlp.c codebooknewamp1.c codebooknewamp1_energy.c codebooknewamp2.c codebooknewamp2_energy.c \
	postfilter.c interp.c codebook.c codebookd.c codebookge.c codebookjmv.c ofdm_mode.c \
	HRA_112_112.c HRA_56_56.c HRAb_396_504.c H_256_768_22.c H_256_512_4.c HRAa_1536_512.c \
	H_128_256_5.c H_2064_516_sparse.c H_4096_8192_3d.c H_16200_9720.c H_IRA_3072_2304.c \
	H_IRA_3072_2048.c H_IRA_3072_1536.c H_IRA_2048_1024.c H_16200_6480.c H_16200_7200.c \
	H_16200_10800.c H_16200_11880.c H_16200_12600.c H_1024_2048_4f.c \
	H_IRA_2172_1080.c H_IRA_648_128.c H_IRA_4164_2072.c H_IRA_5520_2752.c \
	H_212_158.c phi0.c gp_interleaver.c modem_stats.c \
	ldpc_flat.c ldpc_phi0_lut.c ldpc_simd_layout.c ldpc_simd_sse2.c ldpc_simd_avx2.c \
	ldpc_simd_avx512.c ldpc_simd_neon.c

FREEDV_SRCS := $(addprefix $(ROOT)/modem/freedv/,$(FREEDV_FILES))
FREEDV_OBJS := $(patsubst $(ROOT)/%.c,$(OBJ_DIR)/%.o,$(FREEDV_SRCS))

# --- DataPhy plugin objects ---
PHY_CORE_SRCS := \
	$(ROOT)/modem/modem_freedv.c \
	$(FREEDV_SRCS)

PHY_OBJS := \
	$(OBJ_DIR)/solo_plugin/mercury_phy.o \
	$(patsubst $(ROOT)/%.c,$(OBJ_DIR)/%.o,$(PHY_CORE_SRCS))

# --- Protocol plugin objects (MERCURY_HOST=daemon in-process engine) ---
RAPTORQ_SRCS := $(wildcard $(ROOT)/datalink_broadcast/raptorq/lib/*.c) \
                $(wildcard $(ROOT)/datalink_broadcast/raptorq/deps/obl/*.c)

PROTO_CORE_SRCS := \
	$(ROOT)/common/cfg_utils.c \
	$(ROOT)/common/iniparser/iniparser.c \
	$(ROOT)/common/iniparser/dictionary.c \
	$(ROOT)/common/os_interop.c \
	$(ROOT)/common/ring_buffer_posix.c \
	$(ROOT)/common/shm_posix.c \
	$(ROOT)/common/crc6.c \
	$(ROOT)/common/hermes_log.c \
	$(ROOT)/common/virtual_clock.c \
	$(ROOT)/common/audio_rt.c \
	$(ROOT)/common/chan.c \
	$(ROOT)/common/queue.c \
	$(ROOT)/common/mercury_engine.c \
	$(ROOT)/common/mercury_cli.c \
	$(ROOT)/common/mercury_modes.c \
	$(ROOT)/common/message_store.c \
	$(ROOT)/common/noise_kk.c \
	$(ROOT)/datalink_arq/arq.c \
	$(ROOT)/datalink_arq/arq_trace.c \
	$(ROOT)/datalink_arq/arq_tnc.c \
	$(ROOT)/datalink_arq/arith.c \
	$(ROOT)/datalink_arq/arq_channels.c \
	$(ROOT)/datalink_arq/arq_fsm.c \
	$(ROOT)/datalink_arq/arq_protocol.c \
	$(ROOT)/datalink_arq/arq_timing.c \
	$(ROOT)/datalink_arq/arq_modem.c \
	$(ROOT)/datalink_arq/arq_crypto.c \
	$(ROOT)/datalink_arq/carousel.c \
	$(ROOT)/datalink_arq/rs_erasure.c \
	$(ROOT)/datalink_arq/car_comp.c \
	$(ROOT)/datalink_arq/ppmd7/Ppmd7.c \
	$(ROOT)/datalink_arq/ppmd7/Ppmd7Enc.c \
	$(ROOT)/datalink_arq/ppmd7/Ppmd7Dec.c \
	$(ROOT)/audioio/audio_fallback.c \
	$(ROOT)/datalink_broadcast/broadcast.c \
	$(ROOT)/datalink_broadcast/kiss.c \
	$(ROOT)/datalink_broadcast/bcast_file.c \
	$(ROOT)/datalink_broadcast/bcast_carousel.c \
	$(ROOT)/datalink_broadcast/bcast_rx_host.c \
	$(ROOT)/datalink_broadcast/bcast_aead.c \
	$(RAPTORQ_SRCS) \
	$(ROOT)/modem/modem.c \
	$(ROOT)/modem/modem_freedv.c \
	$(ROOT)/modem/modem_mfsk.c \
	$(ROOT)/modem/modem_psk.c \
	$(ROOT)/modem/modem_ctl.c \
	$(ROOT)/modem/psk/mpsk.c \
	$(ROOT)/modem/mfsk/mfsk.c \
	$(ROOT)/modem/mfsk/mfsk_ofdm.c \
	$(ROOT)/modem/mfsk/mfsk_sync.c \
	$(ROOT)/modem/mfsk/mfsk_ldpc.c \
	$(ROOT)/modem/mfsk/mfsk_ldpc_1_16.c \
	$(ROOT)/modem/mfsk/mfsk_ldpc_2_16.c \
	$(ROOT)/modem/mfsk/mfsk_ldpc_3_16.c \
	$(ROOT)/modem/mfsk/mfsk_ldpc_5_16.c \
	$(ROOT)/modem/mfsk/mfsk_ldpc_8_16.c \
	$(ROOT)/modem/framer.c \
	$(ROOT)/modem/channel_busy.c \
	$(ROOT)/modem/monitor_frame.c \
	$(ROOT)/modem/rx_notch.c \
	$(ROOT)/modem/rx_blanker.c \
	$(ROOT)/modem/rx_diversity.c \
	$(ROOT)/modem/gw_beacon.c \
	$(ROOT)/modem/station_id.c \
	$(FREEDV_SRCS) \
	$(ROOT)/data_interfaces/tcp_interfaces.c \
	$(ROOT)/data_interfaces/net.c \
	$(ROOT)/gui_interface/ui_communication.c \
	$(ROOT)/gui_interface/ui_status.c \
	$(ROOT)/gui_interface/ui_devices.c \
	$(ROOT)/gui_interface/ui_history.c \
	$(ROOT)/gui_interface/websocket/ws_json.c \
	$(ROOT)/host/audio_host.c \
	$(ROOT)/host/radio_host.c \
	$(ROOT)/host/ui_host.c \
	$(ROOT)/host/api_host.c \
	$(ROOT)/gui_interface/fyne-ui/engine/mercury_bridge.c

PROTO_OBJS := \
	$(OBJ_DIR)/solo_plugin/mercury_protocol.o \
	$(patsubst $(ROOT)/%.c,$(OBJ_DIR)/%.o,$(PROTO_CORE_SRCS))

RAPTORQ_INC := -I$(ROOT)/datalink_broadcast/raptorq/include -I$(ROOT)/datalink_broadcast/raptorq/deps

# The names CMake gives Solo's own plugins on each system.
ifeq ($(OS),Windows_NT)
  EXE       := .exe
  PHY_LIB   := $(BUNDLE_DIR)/mercury_phy.dll
  PROTO_LIB := $(BUNDLE_DIR)/mercury_protocol.dll
else
  EXE       :=
  PHY_LIB   := $(BUNDLE_DIR)/libmercury_phy.so
  PROTO_LIB := $(BUNDLE_DIR)/libmercury_protocol.so
endif

.PHONY: all bundle install web web-objects clean check tests check-solo-headers check-upstream print-version

all: install

bundle: check-solo-headers $(PHY_LIB) $(PROTO_LIB)

# Each file is copied beside its final name and renamed, so a running Solo keeps the
# copy it has loaded.
install: bundle
ifeq ($(strip $(PLUGIN_DIR)),)
	@echo "Not copied to a Solo plugin folder: no LOCALAPPDATA or PLUGIN_DIR. The bundle is $(BUNDLE_DIR)"
else
	@mkdir -p "$(PLUGIN_DIR)/mercury"
	@for f in $(PHY_LIB) $(PROTO_LIB); do \
		n=$$(basename $$f); \
		cp $$f "$(PLUGIN_DIR)/mercury/.$$n.new" && \
		mv -f "$(PLUGIN_DIR)/mercury/.$$n.new" "$(PLUGIN_DIR)/mercury/$$n" || exit 1; \
	done
	@rm -f "$(PLUGIN_DIR)/mercury/mercury_mdl.json"  # the manifest older bundles had; Solo no longer reads one
	@echo "  -> $(PLUGIN_DIR)/mercury"
endif

# Mercury as WebAssembly, with Emscripten on the PATH. What these are for: README.md, "Build for Solo on an iPhone".
WEB_THREADS   := 16
WEB_MEMORY_MB := 384
# Who gives the package out, which Solo shows the operator.
WEB_AUTHOR    ?= finitor (Mercury by Rhizomatica)
WEB_MUTEX     := '-DPTHREAD_RECURSIVE_MUTEX_INITIALIZER={{{PTHREAD_MUTEX_RECURSIVE}}}'

web-objects: check-solo-headers $(sort $(PHY_OBJS) $(PROTO_OBJS))

web:
	@test -f "$(SOLO_DIR)/tools/web-modem/build.py" || { \
		echo "ERROR: make web needs SOLO_DIR, a Solo checkout with tools/web-modem/"; exit 1; }
	$(MAKE) web-objects CC=emcc BUILD_DIR=build-web "WEB_CFLAGS=$(WEB_MUTEX)"
	cat $(ROOT)/LICENSE $(ROOT)/LICENSE-freedv > build-web/LICENSE
	python3 "$(SOLO_DIR)/tools/web-modem/build.py" --out build-web/mercury.solomodem \
		--license build-web/LICENSE --author "$(WEB_AUTHOR)" \
		--source https://github.com/finitor/mercury/tree/$(GIT_HASH) \
		--threads $(WEB_THREADS) --memory-mb $(WEB_MEMORY_MB) -- \
		$(patsubst $(OBJ_DIR)/%,build-web/obj/%,$(sort $(PHY_OBJS) $(PROTO_OBJS)))

check-solo-headers:
	@test -f "$(SOLO_INC)/solo/phy_plugin.h" || { \
		echo "ERROR: no Solo headers in $(SOLO_INC)"; \
		echo "SOLO_DIR must be a Solo checkout, or left out to use solo_abi/"; \
		exit 1; \
	}

print-version:
	@echo $(PLUGIN_VERSION)

$(OBJ_DIR)/solo_plugin/%.o: %.c mercury_ids.h
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) -c $< -o $@

$(OBJ_DIR)/datalink_broadcast/raptorq/%.o: $(ROOT)/datalink_broadcast/raptorq/%.c
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(RAPTORQ_INC) -c $< -o $@

$(OBJ_DIR)/datalink_broadcast/bcast_file.o: $(ROOT)/datalink_broadcast/bcast_file.c
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(RAPTORQ_INC) -c $< -o $@

$(OBJ_DIR)/gui_interface/fyne-ui/engine/mercury_bridge.o: $(ROOT)/gui_interface/fyne-ui/engine/mercury_bridge.c
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(RAPTORQ_INC) -c $< -o $@

# The LDPC decoder's SIMD kernels, one object per instruction set, flagged as in
# modem/freedv/Makefile: ldpc_flat.c picks among them at run time, a kernel not
# meant for this machine compiles empty, and no multiply-add may be fused (the
# results must match the plain decoder's).
$(OBJ_DIR)/modem/freedv/ldpc_simd_%.o: EXTRA_CFLAGS = -ffp-contract=off
TARGET_MACHINE := $(shell $(CC) -dumpmachine)
ifneq ($(and $(filter x86_64% i386% i486% i586% i686%,$(TARGET_MACHINE)),$(if $(findstring apple,$(TARGET_MACHINE)),,1)),)
$(OBJ_DIR)/modem/freedv/ldpc_simd_sse2.o: EXTRA_CFLAGS = -ffp-contract=off -msse2
$(OBJ_DIR)/modem/freedv/ldpc_simd_avx2.o: EXTRA_CFLAGS = -ffp-contract=off -mavx2
$(OBJ_DIR)/modem/freedv/ldpc_simd_avx512.o: EXTRA_CFLAGS = -ffp-contract=off -mavx512f
endif

$(OBJ_DIR)/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(EXTRA_CFLAGS) -c $< -o $@

$(PHY_LIB): $(PHY_OBJS)
	@mkdir -p $(BUNDLE_DIR)
	$(CC) $(SHLIB_LDFLAGS) -o $@ $(PHY_OBJS) $(SYS_LIBS)
	@echo "  -> $@"

$(PROTO_LIB): $(PROTO_OBJS)
	@mkdir -p $(BUNDLE_DIR)
	$(CC) $(SHLIB_LDFLAGS) -o $@ $(PROTO_OBJS) $(SYS_LIBS)
	@echo "  -> $@"

# Load the protocol module as Solo does, init and destroy it twice and unload
# it: no thread of Mercury's may outlive destroy (test_unload.c).
TEST_UNLOAD := $(BUILD_DIR)/test_unload$(EXE)

$(TEST_UNLOAD): test_unload.c
	@mkdir -p $(BUILD_DIR)
	$(CC) -Wall -O1 -std=gnu11 -I$(SOLO_INC) -o $@ $< $(DL_LIBS)

# The plugin's events, as Solo reads them (test_events.c).
TEST_EVENTS := $(BUILD_DIR)/test_events$(EXE)

$(TEST_EVENTS): test_events.c mercury_protocol.c mercury_ids.h $(PROTO_OBJS)
	$(CC) $(BASE_CFLAGS) -o $@ $< $(filter-out $(OBJ_DIR)/solo_plugin/mercury_protocol.o,$(PROTO_OBJS)) $(SYS_LIBS)

tests: bundle $(TEST_UNLOAD) $(TEST_EVENTS)

check: check-upstream tests
	./$(TEST_EVENTS)
	./$(TEST_UNLOAD) $(PROTO_LIB)

# UPSTREAM_COMMIT is the commit the front page and CHANGELOG.md name and, where the
# clone has upstream's branch as the remote `upstream`, the one the fork is merged up to.
check-upstream:
	@short=$$(echo $(UPSTREAM_COMMIT) | cut -c1-8); \
	for f in $(ROOT)/.github/README.md CHANGELOG.md; do \
		grep -m1 'uilt from upstream' $$f | grep -q "$$short" || { \
			echo "ERROR: $$f doesn't name UPSTREAM_COMMIT, $$short"; exit 1; }; \
	done; \
	base=$$(git -C $(ROOT) merge-base HEAD upstream/mercuryv2 2>/dev/null); \
	[ -z "$$base" ] || [ "$$base" = $(UPSTREAM_COMMIT) ] || { \
		echo "ERROR: UPSTREAM_COMMIT is $$short, but the fork is merged up to $$base"; exit 1; }

clean:
	rm -rf $(BUILD_DIR) build-web
