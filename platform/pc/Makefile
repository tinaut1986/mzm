# PC reference build of the Metroid: Zero Mission port (32-bit), for Linux
# and Windows on x86, and headless big-endian PowerPC. See README.md.
#
#   make                         Linux build  -> mzm-linux
#   make OS_TARGET=windows       Windows build (MinGW cross-compiler, from
#                                Linux/WSL)   -> mzm-windows.exe + SDL2.dll
#   make OS_TARGET=linux-ppc     PowerPC build, run with qemu-ppc -> mzm-linux-ppc
#   make OS_TARGET=wiiu          Wii U build (devkitPPC + wut + SDL2 for Wii U, from
#                                devkitPro's MSYS2 shell) -> mzm-wiiu.rpx, mzm-wiiu.wuhb
#   make OS_TARGET=vita          PS Vita build (VitaSDK in ~/vitasdk, from Linux/WSL)
#                                -> mzm-vita.vpk (docs/gpu-renderer-common.md, step 5)
#
# Deliberately 32-bit: several structs (e.g. struct SoundEntry in
# include/structs/audio.h) are overlaid directly on raw GBA ROM bytes and
# contain pointer-typed fields sized for a 32-bit target (GBA/3DS ARM are
# both 32-bit). On a 64-bit build those fields double in size and desync
# the whole struct layout from the ROM. Building 32-bit keeps pointer width
# consistent with the ROM layout, matching the 3DS (ARM32) build.

OS_TARGET ?= linux
ROOT ?= $(abspath $(CURDIR)/../..)

ifeq ($(OS_TARGET),windows)
  # The -posix variant: src/sram/sram.c saves from a pthread.
  CC := i686-w64-mingw32-gcc-posix
  TARGET := mzm-windows.exe
  BUILD := $(CURDIR)/build/windows
  # SDL2's MinGW development package (fetch_sdl2_mingw.sh downloads it).
  SDL2_VERSION ?= 2.30.12
  SDL2_MINGW ?= $(HOME)/.cache/mzm/SDL2-$(SDL2_VERSION)/i686-w64-mingw32
  SDL_CFLAGS := -I$(SDL2_MINGW)/include/SDL2
  SDL_LIBS := -L$(SDL2_MINGW)/lib -lSDL2
  # -mno-ms-bitfields: MinGW defaults to the Microsoft bitfield layout, which
  # packs the OAM attribute structs (include/oam.h) differently from GCC on
  # Linux, the 3DS and the GBA (sprite priorities came out wrong).
  ARCH_FLAGS := -mno-ms-bitfields
  # i686 Windows C symbols carry a leading underscore.
  SYM_PREFIX := _
  # The image base must stay out of the GBA address ranges, as on Linux.
  # -mconsole keeps stdout/stderr working.
  # winpthreads is linked statically, so SDL2.dll is the only DLL to ship.
  # --allow-multiple-definition: see the port/generated rule below.
  # --disable-dynamicbase: with ASLR (MinGW's default) Windows relocated the
  # image below 0x20000000 and the heap moved around between runs.
  OS_LDFLAGS := -mconsole -Wl,--image-base=0x20000000 -Wl,--disable-dynamicbase -static-libgcc \
                -Wl,-Bstatic -lpthread -Wl,-Bdynamic -Wl,--allow-multiple-definition
else ifeq ($(OS_TARGET),linux)
  CC ?= gcc
  TARGET := mzm-linux
  BUILD := $(CURDIR)/build/linux
  # The i386 SDL2 (libsdl2-dev:i386); its sdl2-config is the 64-bit one, so
  # the flags are spelled out.
  SDL_CFLAGS := -I/usr/include/SDL2 -I/usr/include/i386-linux-gnu/SDL2 -D_REENTRANT
  SDL_LIBS := -L/usr/lib/i386-linux-gnu -lSDL2
  ARCH_FLAGS := -m32
  SYM_PREFIX :=
  # -Ttext-segment: the default i386 image base, 0x08048000, sits inside the
  # GBA ROM range (0x08000000-0x09FFFFFF), so port_resolve_addr() took the
  # program's own data pointers (e.g. the scroll tables built by
  # Init_sScrollTables) for GBA ROM addresses and translated them into
  # garbage. 0x20000000 is above every GBA region.
  OS_LDFLAGS := -no-pie -Wl,-Ttext-segment=0x20000000 -lrt -lpthread
else ifeq ($(OS_TARGET),linux-ppc)
  # 32-bit big-endian PowerPC, the Wii U's byte order, run under qemu-ppc
  # (qemu-user). Headless only: no SDL, frontend_none.c. Static, so qemu needs
  # no PowerPC libraries.
  CC := powerpc-linux-gnu-gcc
  TARGET := mzm-linux-ppc
  BUILD := $(CURDIR)/build/linux-ppc
  NO_SDL := 1
  ARCH_FLAGS :=
  SYM_PREFIX :=
  # -latomic: 64-bit __atomic operations (port/ui/port_bottom_ui.c) are library
  # calls on 32-bit PowerPC.
  OS_LDFLAGS := -static -Wl,-Ttext-segment=0x20000000 -lrt -lpthread -latomic
else ifeq ($(OS_TARGET),wiiu)
  # The Wii U's Espresso: 32-bit big-endian PowerPC, as linux-ppc, with
  # devkitPPC, wut and devkitPro's SDL2 for Wii U (the packages wut, wut-tools,
  # wiiu-sdl2). wut's linker script puts the code at 0x02000000, inside the
  # GBA ranges, but only the code: data, .rodata, the stacks and the heap are
  # at 0x10000000 and above, so no data pointer looks like a GBA address.
  DEVKITPRO ?= /opt/devkitpro
  DEVKITPPC ?= $(DEVKITPRO)/devkitPPC
  WUT_ROOT ?= $(DEVKITPRO)/wut
  export DEVKITPRO
  CC := $(DEVKITPPC)/bin/powerpc-eabi-gcc
  ELF := mzm-wiiu.elf
  TARGET := mzm-wiiu.rpx
  WUHB := mzm-wiiu.wuhb
  BUILD := $(CURDIR)/build/wiiu
  ARCH_FLAGS := -DESPRESSO -mcpu=750 -meabi -mhard-float -D__WIIU__ -D__WUT__ -I$(WUT_ROOT)/include
  OPT_FLAGS := -O2
  SDL_CFLAGS := -I$(DEVKITPRO)/portlibs/wiiu/include/SDL2 -I$(DEVKITPRO)/portlibs/wiiu/include -I$(WUT_ROOT)/include
  # libcurl + mbedtls (wiiu-curl, wiiu-mbedtls; zlib from the ppc portlibs): the updater.
  SDL_LIBS := -L$(DEVKITPRO)/portlibs/wiiu/lib -L$(DEVKITPRO)/portlibs/ppc/lib -lSDL2 \
	-lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lbrotlidec -lbrotlicommon -lz -L$(WUT_ROOT)/lib -lwut
  SYM_PREFIX :=
  # wut's specs and linker script with the save states' brackets added, made from the installed
  # wut's (the rules before $(ELF)'s). Relative paths: the native gcc reads no MSYS ones there.
  WIIU_LD := build/wiiu/mzm-wiiu.ld
  WIIU_SPECS := build/wiiu/mzm-wiiu.specs
  OS_LDFLAGS := -specs=$(WIIU_SPECS)
  OS_SRCS := $(CURDIR)/source/wiiu_support.c $(CURDIR)/source/port_updater_console.c
  OS_UI_SRCS := $(ROOT)/platform/3ds/source/port_updater_parse.c
else ifeq ($(OS_TARGET),vita)
  # The PS Vita: 32-bit little-endian ARM (Cortex-A9), as the 3DS. An app's
  # memory starts at 0x81000000, above every GBA range. The screen is drawn
  # with SceGxm (frontend_vita.c, port_gpu_vita.c); SDL2 plays the sound.
  VITASDK ?= $(HOME)/vitasdk
  CC := $(VITASDK)/bin/arm-vita-eabi-gcc
  ELF := mzm-vita.elf
  TARGET := mzm-vita.vpk
  BUILD := $(CURDIR)/build/vita
  ARCH_FLAGS := -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard
  OPT_FLAGS := -O2
  SDL_CFLAGS := -I$(VITASDK)/arm-vita-eabi/include/SDL2
  # Newer VitaSDK builds of SDL2 (the CI's vitasdk image) carry a vitaGL video backend: its
  # libraries follow SDL2. Only the audio subsystem is started, so none of it runs; an SDL2
  # without that backend leaves them unlinked.
  SDL_LIBS := -lSDL2 -lvitaGL -lvitashark -lSceShaccCgExt -lmathneon -ltaihen_stub -lSceIme_stub -lstdc++ -lSceGxm_stub -lSceDisplay_stub -lSceCtrl_stub -lSceAppMgr_stub -lSceAppUtil_stub \
	-lSceAudio_stub -lSceAudioIn_stub -lSceSysmodule_stub -lSceIofilemgr_stub -lSceCommonDialog_stub \
	-lSceTouch_stub -lSceHid_stub -lSceMotion_stub -lScePower_stub -lSceProcessmgr_stub \
	-lSceKernelDmacMgr_stub -lSceShaccCg_stub_weak \
	-lcurl -lssl -lcrypto -lz -lzstd -lSceNet_stub -lSceNetCtl_stub -lSceRtc_stub -lSceSysmem_stub \
	-lSceKernelModulemgr_stub -lSceLibKernel_stub -lScePromoterUtil_stub -lpthread
  SYM_PREFIX :=
  # -q keeps the relocations vita-elf-create needs.
  # mzm-vita.ld: VitaSDK's script with the save states' brackets around the decomp's globals.
  OS_LDFLAGS := -Wl,-q -Wl,-T,$(CURDIR)/vita/mzm-vita.ld
  OS_SRCS := $(CURDIR)/source/vita_support.c $(CURDIR)/source/port_state_thumb_soft.c \
	$(CURDIR)/source/port_updater_console.c $(CURDIR)/vita/pkg/pkg.c $(CURDIR)/vita/pkg/sha1.c
  OS_UI_SRCS := $(ROOT)/platform/3ds/source/port_updater_parse.c
  VITA_TITLE_ID := MZMV00001
  VITA_TITLE := Metroid: Zero Mission
else
  $(error OS_TARGET must be linux, windows, linux-ppc, wiiu or vita)
endif

# The GPU renderer's backend: the Vita (port_gpu_vita.c, through SceGxm), the Wii U
# (port_gpu_wiiu.c, through GX2) and the PC with a window (port_gpu_gl.c, through OpenGL) have
# one, the rest link the null one and draw every frame with the software PPU.
GPU_BACKEND_SRCS := $(CURDIR)/source/port_gpu_null.c

ifeq ($(NO_SDL),1)
  SDL_CFLAGS := -DPC_NO_SDL
  SDL_LIBS :=
  FRONTEND_SRCS := $(CURDIR)/source/frontend_none.c
else ifeq ($(OS_TARGET),vita)
  # The screen through SceGxm and the buttons through sceCtrl; SDL only plays the sound.
  FRONTEND_SRCS := $(CURDIR)/source/frontend_vita.c $(CURDIR)/source/vita_gxm.c
  GPU_BACKEND_SRCS := $(CURDIR)/source/port_gpu_vita.c
else
  FRONTEND_SRCS := $(CURDIR)/source/frontend_sdl.c $(CURDIR)/source/screens_pc.c
  ifeq ($(OS_TARGET),wiiu)
    # The game through GX2 (docs/gpu-renderer-common.md, step 7), beside SDL's screens.
    GPU_BACKEND_SRCS := $(CURDIR)/source/port_gpu_wiiu.c $(CURDIR)/source/wiiu_gx2.c
  endif
  ifneq ($(filter linux windows,$(OS_TARGET)),)
    # The game through OpenGL 3.3 (docs/gpu-renderer-common.md, step 8), beside SDL's screens;
    # --ppu keeps the software PPU. The GL entry points come through SDL: nothing more to link.
    GPU_BACKEND_SRCS := $(CURDIR)/source/port_gpu_gl.c $(CURDIR)/source/gl_support.c
    GPU_DEFS := -DPORT_PC_GL
  endif
endif

# No -std: the compiler's default dialect, as in the 3DS build (the port
# sources use C99+ features). Warning suppressions mirror the 3DS ones.
# -O1 on the reference builds (the traces were made with it); the Wii U, which
# has to keep up with the screen, sets OPT_FLAGS.
OPT_FLAGS ?= -O1
CFLAGS := $(ARCH_FLAGS) $(OPT_FLAGS) -g -fcommon -fno-omit-frame-pointer \
	-Wno-return-mismatch -Wno-int-conversion -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast \
	-Wno-maybe-uninitialized -Wno-misleading-indentation -Wno-pointer-sign -Wno-parentheses \
	-Wall -Wno-unused-variable -Wno-unused-but-set-variable -Wno-unused-function \
	-Wno-format-overflow -Wno-array-bounds -Wno-address-of-packed-member \
	-Wno-comment -Wno-strict-aliasing -Wno-implicit-function-declaration \
	-Wno-implicit-int -Wno-builtin-declaration-mismatch -Wno-discarded-qualifiers $(GPU_DEFS)

# Shown by the bottom-screen UI (Options footer); the 3DS derives it from the
# release branch, here the git description is enough.
PC_VERSION := $(shell git -C $(ROOT) rev-parse --short HEAD 2>/dev/null || echo unknown)
PORT_VERSION := PC-$(PC_VERSION)

ifneq ($(filter wiiu vita linux,$(OS_TARGET)),)
# The Wii U, the Vita and Linux (the Steam Deck package) update themselves (port_updater_console.c), so they carry a release
# version as the 3DS does (platform/3ds/Makefile): its release tag, vX.Y.Z (every platform)
# or <console>-vX.Y.Z (wiiu-vX.Y.Z, vita-vX.Y.Z, linux-vX.Y.Z; one version counter for all,
# docs/release-notes/README.md), else <release branch>-dev+<hash>. CHANNEL=beta marks a
# beta (the CI).
WIIU_TAG := $(patsubst $(OS_TARGET)-%,%,$(firstword $(filter v% $(OS_TARGET)-v%,$(shell git -C $(ROOT) tag --points-at HEAD 2>/dev/null))))
ifneq ($(strip $(WIIU_TAG)),)
  PORT_VERSION := $(WIIU_TAG)
else
  WIIU_BRANCH := $(shell git -C $(ROOT) rev-parse --abbrev-ref HEAD 2>/dev/null)
  WIIU_REL := $(if $(filter release/%,$(WIIU_BRANCH)),$(WIIU_BRANCH),$(subst origin/,,$(shell git -C $(ROOT) for-each-ref --format='%(refname:short)' --merged HEAD refs/heads/'release/*' refs/remotes/'origin/release/*' 2>/dev/null | sort -V | tail -1)))
  ifneq ($(filter release/%,$(WIIU_REL)),)
    PORT_VERSION := $(patsubst release/%,%,$(WIIU_REL))-dev+$(PC_VERSION)
  endif
endif
CHANNEL ?=
WIIU_DEFS := -DUPDATER_PLATFORM=\"$(OS_TARGET)\" \
	-DUPDATER_ASSET_SUFFIX=\".$(if $(filter vita,$(OS_TARGET)),vpk,$(if $(filter linux,$(OS_TARGET)),tar.gz,wuhb))\" \
	$(if $(filter beta,$(CHANNEL)),-DMZM_PORT_BETA=1) $(if $(VITA_TITLE_ID),-DVITA_TITLE_ID=\"$(VITA_TITLE_ID)\")
endif

# The debug build, as on the 3DS: make OS_TARGET=wiiu DEBUG_TOOLS=1. It means the offline debug
# session (main_pc.c: the player's input and a trace recorded to the SD card, ZL+ZR snapshots;
# PORT_WIIU_DEBUG). It never connects to anything by itself. Published builds never set it.
DEBUG_TOOLS ?= 0
ifeq ($(DEBUG_TOOLS),1)
  DEBUG_DEFS := -DPORT_WIIU_DEBUG
  # The Vita: the 3DS's DEBUG tab and its tools (port_debug_tools.h). Like the 3DS, it does
  # not invalidate objects: rm -rf build/vita when changing it.
  ifeq ($(OS_TARGET),vita)
    DEBUG_DEFS += -DPORT_DEBUG_TOOLS
  endif
else ifneq ($(DEBUG_TOOLS),0)
  $(error Unknown DEBUG_TOOLS '$(DEBUG_TOOLS)' -- expected '0' or '1')
endif

CPPFLAGS := \
	-DMZM_PORT_VERSION=\"$(PORT_VERSION)\" \
	$(WIIU_DEFS) \
	$(DEBUG_DEFS) \
	-DPORT_NATIVE \
	-DNON_MATCHING=1 \
	-DPLATFORM_PC \
	-DPORT_ROM_SWAP \
	-DMZM_3DS \
	-I$(ROOT) \
	-I$(ROOT)/port \
	-I$(ROOT)/port/generated/shadow \
	-I$(ROOT)/port/generated \
	-I$(ROOT)/include \
	-I$(ROOT)/port/ppu/include \
	-I$(ROOT)/port/ui \
	-I$(ROOT)/port/gpu \
	-I$(CURDIR)/source

# Extra EWRAM-offset symbols (see ewram_symbols.ld) injected additively via
# --defsym instead of -T, since a bare -T script (no SECTIONS/INSERT) replaces
# the default linker script wholesale.
ifneq ($(filter wiiu vita,$(OS_TARGET)),)
# An offset --defsym (gTilemap = gEwram + 0x4000) comes out as an absolute
# symbol, and an RPX's absolute symbols are not relocated: the console loads
# the data elsewhere than the link address, so every access through those
# symbols hit other memory (Cemu loads it at the link address, so it worked
# there; the Vita's loader relocates the same way). On the Wii U and the Vita port_gba_mem.c defines them with .set next to gEwram
# and gPaletteRam, from this header, so they stay relative to .bss.
EWRAM_DEFSYMS :=
EWRAM_SYMBOLS_H := $(BUILD)/ewram_symbols_wiiu.h
.DEFAULT_GOAL := all
$(EWRAM_SYMBOLS_H): $(CURDIR)/ewram_symbols.ld
	@mkdir -p $(dir $@)
	@sed -n 's/^\([A-Za-z0-9_]*\) = \([A-Za-z0-9_]*\)\(.*\);$$/PORT_LINKER_SYMBOL(\1, \2\3)/p' $< > $@
$(BUILD)/root/port/port_gba_mem.o: $(EWRAM_SYMBOLS_H)
$(BUILD)/root/port/port_gba_mem.o: CPPFLAGS += -DPORT_EWRAM_SYMBOLS_H=\"ewram_symbols_wiiu.h\" -I$(BUILD)
# gEwram and gPaletteRam in .bss, not common symbols, which .set cannot add an offset to.
$(BUILD)/root/port/port_gba_mem.o: CFLAGS += -fno-common
else
EWRAM_DEFSYMS := $(shell sed -n 's/^\([A-Za-z0-9_]*\) = \([A-Za-z0-9_]*\)\(.*\);$$/-Wl,--defsym,$(SYM_PREFIX)\1=$(SYM_PREFIX)\2\3/p' $(CURDIR)/ewram_symbols.ld | tr -d ' ')
endif

LDFLAGS := $(OS_LDFLAGS) $(EWRAM_DEFSYMS) $(SDL_LIBS) -lm

# C sources
SRCS_ROOT := \
	$(wildcard $(ROOT)/src/*.c) \
	$(wildcard $(ROOT)/src/cutscenes/*.c) \
	$(wildcard $(ROOT)/src/menus/*.c) \
	$(wildcard $(ROOT)/src/sprites_ai/*.c) \
	$(wildcard $(ROOT)/src/sram/*.c) \
	$(ROOT)/src/data/shortcut_pointers.c \
	$(ROOT)/src/data/music_track_data.c \
	$(ROOT)/src/data/audio.c \
	$(ROOT)/src/data/color_fading_data.c \
	$(ROOT)/src/data/cutscenes/cutscenes_data.c \
	$(ROOT)/src/data/in_game_cutscene_data.c \
	$(ROOT)/src/data/empty_datatypes.c \
	$(ROOT)/port/port_gba_symbols.c \
	$(ROOT)/port/port_rom.c \
	$(ROOT)/port/port_gba_mem.c \
	$(ROOT)/port/port_sram_legacy.c \
	$(ROOT)/port/port_bios.c \
	$(ROOT)/port/port_rom_swap.c \
	$(ROOT)/port/port_rom_info.c \
	$(ROOT)/port/port_sram_swap.c \
	$(wildcard $(ROOT)/port/generated/byteswap/*.c) \
	$(ROOT)/port/port_mzm_audio_glue.c \
	$(ROOT)/port/port_psg_synth.c \
	$(ROOT)/port/audio/port_audio_engine.c \
	$(ROOT)/port/audio/port_audio_bind.c \
	$(ROOT)/port/port_debug_log.c \
	$(ROOT)/port/port_debug_files.c \
	$(ROOT)/port/port_debug_cheats.c \
	$(ROOT)/port/port_constructor_init.c \
	$(ROOT)/port/port_lang.c \
	$(ROOT)/port/port_lang_gfx.c \
	$(ROOT)/port/port_lang_ending.c \
	$(ROOT)/port/port_lang_select.c \
	$(ROOT)/port/ppu/src/virtuappu.c \
	$(ROOT)/port/ppu/src/mode1.c \
	$(filter-out %_selftest.c %_test.c, $(wildcard $(ROOT)/port/generated/*.c))

# The bottom-screen UI shared with the 3DS (port/ui). It declares the 3DS
# services it uses through platform/3ds/source headers (plain C); the PC
# versions are in source/port_services_pc.c.
SRCS_UI := \
	$(ROOT)/port/ui/port_bottom_ui.c \
	$(ROOT)/port/ui/port_ui_battery.c \
	$(ROOT)/port/ui/port_ui_classic.c \
	$(ROOT)/port/ui/port_ui_game.c \
	$(ROOT)/port/ui/port_draw2d_soft.c \
	$(OS_UI_SRCS)

# GBA memory as RetroAchievements reads it: in every build, for --dump (ra_N.bin).
SRCS_UI += $(addprefix $(ROOT)/platform/3ds/source/, port_ra_memory.c port_ra_iwram_map.c)

# The GPU renderer's common half (port/gpu, docs/gpu-renderer-common.md). No
# backend draws it yet: source/port_gpu_null.c answers for one so it links, and
# the frames still come from the software PPU.
SRCS_UI += $(addprefix $(ROOT)/port/gpu/, port_gpu_collect.c port_stereo_depth.c \
	port_cutscene_depth.c port_layer_fixes.c port_sprite_depth_oam.c port_haze.c port_wide_view.c \
	port_scene_pictures.c port_scene_pictures_data.c port_scene_game_art.c port_scene_sprites.c \
	port_scene_sprites_data.c port_gpu_game.c port_hud_oam.c port_overlay_text_oam.c)

# The remappable buttons and the gameplay assists (port/port_input.c), shared with the 3DS. Only
# the PS Vita applies the mapping; the other builds link them for the UI's settings.
SRCS_UI += $(addprefix $(ROOT)/port/, port_input.c port_auto_bomb.c port_auto_space_jump.c port_charge_pull.c)

# Save states on the Vita, the Wii U and Linux: the 3DS's code (docs/3ds-save-states.md); the table of
# the decomp's globals is filled in after the link (tools/gen_state_vars.py, the $(ELF) /
# $(TARGET) rule). Linux brackets the globals with linux/save-state-brackets.ld, added to ld's
# own script; the Wii U adds them to wut's script (wiiu/state-brackets.sed). The screenshot is
# the software PPU's (port_state_thumb_soft.c).
ifneq ($(filter vita wiiu linux,$(OS_TARGET)),)
SRCS_UI += $(addprefix $(ROOT)/platform/3ds/source/, port_save_state.c port_state_vars.c \
	port_state_ptrs.c port_state_blob.c)
CPPFLAGS += -DPORT_PC_STATES
endif
ifeq ($(OS_TARGET),wiiu)
OS_SRCS += $(CURDIR)/source/port_state_thumb_soft.c
endif
ifeq ($(OS_TARGET),linux)
OS_SRCS += $(CURDIR)/source/port_state_thumb_soft.c
LDFLAGS += -Wl,-T,$(CURDIR)/linux/save-state-brackets.ld
endif

# Linux's network (PORT_PC_NET): RetroAchievements and the updater (port_updater_console.c, the
# Steam Deck package's .tar.gz) over libcurl, opened at run time (source/pc_net.c), so nothing
# more is linked: only its headers are needed to build. No 32-bit libcurl-dev sits beside the
# 64-bit one, and curl's headers are the same for both, so they are copied out of wherever the
# system has them, away from the 64-bit include folder.
ifeq ($(OS_TARGET),linux)
CURL_HEADERS ?= $(firstword $(wildcard /usr/include/curl /usr/include/x86_64-linux-gnu/curl /usr/include/i386-linux-gnu/curl))
ifeq ($(CURL_HEADERS),)
$(error No curl headers (libcurl4-openssl-dev); set CURL_HEADERS to the folder of curl/curl.h)
endif
$(shell mkdir -p $(BUILD)/curl-include && cp -r $(CURL_HEADERS) $(BUILD)/curl-include/)
CPPFLAGS += -DPORT_PC_NET -I$(BUILD)/curl-include
OS_SRCS += $(CURDIR)/source/pc_net.c $(CURDIR)/source/port_updater_console.c
SRCS_UI += $(ROOT)/platform/3ds/source/port_updater_parse.c
LDFLAGS += -ldl
endif

# RetroAchievements on the Vita, the Wii U and Linux (PORT_PC_RA): the 3DS's module (its network, keyboard and toast
# have a Vita, a Wii U and a PC side in the same file) over the vendored rcheevos
# (third_party/rcheevos/VERSION.txt).
ifneq ($(filter vita wiiu linux,$(OS_TARGET)),)
RCHEEVOS := $(ROOT)/third_party/rcheevos
SRCS_UI += $(addprefix $(ROOT)/platform/3ds/source/, port_retroachievements_3ds.c \
	port_ra_badges_data.c port_ra_unlock_sound_data.c) \
	$(wildcard $(RCHEEVOS)/src/*.c) $(wildcard $(RCHEEVOS)/src/rapi/*.c) \
	$(wildcard $(RCHEEVOS)/src/rcheevos/*.c) $(RCHEEVOS)/src/rhash/md5.c
# SDL_CFLAGS: where the Wii U's curl.h is.
$(BUILD)/ui/platform/3ds/source/port_retroachievements_3ds.o: CPPFLAGS += $(SDL_CFLAGS)
CPPFLAGS += -DPORT_PC_RA -I$(RCHEEVOS)/include -I$(RCHEEVOS)/src/rhash -I$(ROOT)/third_party/stb
endif

# The web guide (docs/web-guide.md) on the PS Vita and the Wii U. The page's files go in the binary.
ifneq ($(filter vita wiiu,$(OS_TARGET)),)
SRCS_UI += $(ROOT)/port/web/port_web_guide_game.c $(ROOT)/port/web/port_web_guide_server.c
OS_SRCS += $(CURDIR)/source/web_guide_pc.c
CPPFLAGS += -I$(ROOT)/port/web
WEB_GUIDE_FILES := $(addprefix $(ROOT)/platform/3ds/romfs/web/,index.html game.js rooms.js rooms.json places.json)
WEB_GUIDE_PAGES := $(BUILD)/web_guide_pages.c
endif

SRCS_PC := \
	$(CURDIR)/source/main_pc.c \
	$(CURDIR)/source/platform_pc.c \
	$(CURDIR)/source/port_hooks_pc.c \
	$(CURDIR)/source/port_services_pc.c \
	$(FRONTEND_SRCS) \
	$(CURDIR)/source/audio_pc.c \
	$(CURDIR)/source/port_trace_pc.c \
	$(GPU_BACKEND_SRCS) \
	$(OS_SRCS)

OBJS_ROOT := $(patsubst $(ROOT)/%.c, $(BUILD)/root/%.o, $(SRCS_ROOT))
OBJS_UI   := $(patsubst $(ROOT)/%.c, $(BUILD)/ui/%.o, $(SRCS_UI))
OBJS_PC   := $(patsubst $(CURDIR)/%.c, $(BUILD)/pc/%.o, $(SRCS_PC))
OBJS := $(OBJS_ROOT) $(OBJS_UI) $(OBJS_PC) $(WEB_GUIDE_PAGES:.c=.o)

UNIT_TEST_TARGET := port_gba_mem_test

.PHONY: all clean test test-unit test-psg replay-check print-version

ifeq ($(OS_TARGET),wiiu)
all: $(TARGET) $(WUHB)

# The ELF, then the RPX the console loads, then a WUHB (the RPX bundled with
# its name, for the Aroma menu). Cemu runs either.
# The object list passes Windows' command-line limit: a response file, with
# paths relative to this directory (the native gcc reads no MSYS paths there).
$(WIIU_LD): $(WUT_ROOT)/share/wut.ld $(CURDIR)/wiiu/state-brackets.sed
	@mkdir -p $(dir $@)
	@sed -f $(CURDIR)/wiiu/state-brackets.sed $< > $@

$(WIIU_SPECS): $(WUT_ROOT)/share/wut.specs
	@mkdir -p $(dir $@)
	@sed 's|-T %:getenv(DEVKITPRO /wut/share/wut.ld)|-T $(WIIU_LD)|' $< > $@

$(ELF): $(OBJS) $(WIIU_LD) $(WIIU_SPECS)
	@grep -q '$(WIIU_LD)' $(WIIU_SPECS) || { echo "wut.specs has changed: its -T was not replaced"; exit 1; }
	@echo "Linking $(OS_TARGET): $@"
	$(file >$(BUILD)/objects.rsp,$(patsubst $(CURDIR)/%,%,$(OBJS)))
	@$(CC) $(CFLAGS) -o $@ @$(patsubst $(CURDIR)/%,%,$(BUILD))/objects.rsp $(LDFLAGS)
	@python3 $(ROOT)/tools/gen_state_vars.py $@ --nm $(DEVKITPPC)/bin/powerpc-eabi-nm \
		--readelf $(DEVKITPPC)/bin/powerpc-eabi-readelf

$(TARGET): $(ELF)
	@abs=$$($(DEVKITPPC)/bin/powerpc-eabi-readelf -sW $< | awk '$$4=="OBJECT" && $$7=="ABS" {print $$8}'); \
	  if [ -n "$$abs" ]; then echo "Absolute data symbols, not relocated on the console:" $$abs; exit 1; fi
	@$(DEVKITPRO)/tools/bin/elf2rpl $< $@
	@echo "Build successful: $(CURDIR)/$@"

$(WUHB): $(TARGET)
	@$(DEVKITPRO)/tools/bin/wuhbtool $< $@ --name "Metroid: Zero Mission" --short-name "MZM" --author "Tinaut1986 (based on metroidret's decomp)"
	@echo "Build successful: $(CURDIR)/$@"
else ifeq ($(OS_TARGET),vita)
all: $(TARGET)

# The ELF, then the SELF the console runs (eboot.bin), its param.sfo, and the
# VPK that VSA (or VitaShell) installs. platform/pc/vita holds the icon and
# the LiveArea.
$(ELF): $(OBJS) $(CURDIR)/vita/mzm-vita.ld
	@echo "Linking $(OS_TARGET): $@"
	@$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)
	@python3 $(ROOT)/tools/gen_state_vars.py $@ --nm $(VITASDK)/bin/arm-vita-eabi-nm \
		--readelf $(VITASDK)/bin/arm-vita-eabi-readelf

$(BUILD)/eboot.bin: $(ELF)
	@abs=$$($(VITASDK)/bin/arm-vita-eabi-readelf -sW $< | awk '$$4=="OBJECT" && $$7=="ABS" {print $$8}'); \
	  if [ -n "$$abs" ]; then echo "Absolute data symbols, not relocated on the console:" $$abs; exit 1; fi
	@$(VITASDK)/bin/vita-elf-create $< $(BUILD)/mzm-vita.velf >/dev/null
	# -s: an unsafe homebrew (HENkaku's "enable unsafe homebrew"), so the updater can use the
	# system installer for its helper (port_updater_console.c).
	@$(VITASDK)/bin/vita-make-fself -s -c $(BUILD)/mzm-vita.velf $@ >/dev/null

$(BUILD)/param.sfo: FORCE
	@$(VITASDK)/bin/vita-mksfoex -s TITLE_ID=$(VITA_TITLE_ID) -d PARENTAL_LEVEL=1 -d ATTRIBUTE2=12 \
	  "$(VITA_TITLE)" $@

# The updater's helper (Metroid Zero Mission Updater, MZMU00001; vita/helper/main.c): the game
# cannot replace its own eboot.bin while it runs, so it installs this small app, which installs
# the new version from scratch once the game is closed (port_updater_console.c). Shipped in the
# VPK as app0:helper/; the game installs it when needed and removes it afterwards.
HELPER_ID := MZMU00001
HELPER_SRCS := $(CURDIR)/vita/helper/main.c $(CURDIR)/vita/pkg/pkg.c $(CURDIR)/vita/pkg/sha1.c
$(BUILD)/helper/helper.elf: $(HELPER_SRCS) $(wildcard $(CURDIR)/vita/pkg/*.h)
	@mkdir -p $(dir $@)
	@echo "Linking the updater's helper"
	@$(CC) $(ARCH_FLAGS) -O2 -Wall -Wl,-q -I$(CURDIR)/vita/pkg -o $@ $(HELPER_SRCS) \
	  -lvita2d -lSceDisplay_stub -lSceGxm_stub -lScePgf_stub -lScePvf_stub -lSceCommonDialog_stub \
	  -lSceLibKernel_stub -lSceKernelThreadMgr_stub -lSceProcessmgr_stub -lSceIofilemgr_stub \
	  -lSceSysmodule_stub -lSceAppMgr_stub -lScePromoterUtil_stub -lSceAppUtil_stub \
	  -lfreetype -lpng -lbz2 -lz -lm -lc

$(BUILD)/helper/eboot.bin: $(BUILD)/helper/helper.elf
	@$(VITASDK)/bin/vita-elf-create $< $(BUILD)/helper/helper.velf >/dev/null
	# -s: unsafe, for the system installer (ScePromoterUtil).
	@$(VITASDK)/bin/vita-make-fself -s -c $(BUILD)/helper/helper.velf $@ >/dev/null

$(BUILD)/helper/param.sfo:
	@mkdir -p $(dir $@)
	@$(VITASDK)/bin/vita-mksfoex -s TITLE_ID=$(HELPER_ID) -s APP_VER=01.00 "Metroid Zero Mission Updater" $@

# vita/shaders: the shader programs, compiled on a Vita (vita_gxm.c loads app0:shaders/<hash>.gxp
# first; a player's console may not have the compiler). See vita/shaders/README.md.
VITA_ASSETS := $(wildcard $(CURDIR)/vita/sce_sys/*.png $(CURDIR)/vita/sce_sys/livearea/contents/*) \
	$(wildcard $(CURDIR)/vita/shaders/*.gxp)
$(TARGET): $(BUILD)/eboot.bin $(BUILD)/param.sfo $(VITA_ASSETS) $(BUILD)/helper/eboot.bin $(BUILD)/helper/param.sfo
	@$(VITASDK)/bin/vita-pack-vpk -s $(BUILD)/param.sfo -b $(BUILD)/eboot.bin \
	  $(foreach f,$(VITA_ASSETS),-a $(f)=$(patsubst $(CURDIR)/vita/%,%,$(f))) \
	  -a $(BUILD)/helper/eboot.bin=helper/eboot.bin -a $(BUILD)/helper/param.sfo=helper/param.sfo $@ >/dev/null
	@echo "Build successful: $(CURDIR)/$@"
else
all: $(TARGET)

$(TARGET): $(OBJS) $(if $(filter linux,$(OS_TARGET)),$(CURDIR)/linux/save-state-brackets.ld)
	@echo "Linking $(OS_TARGET): $@"
	@$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(OBJS) $(LDFLAGS)
ifeq ($(OS_TARGET),linux)
	@python3 $(ROOT)/tools/gen_state_vars.py $@ --nm nm --readelf readelf
endif
ifeq ($(OS_TARGET),windows)
	@cp $(SDL2_MINGW)/bin/SDL2.dll $(CURDIR)/SDL2.dll
endif
	@echo "Build successful: $(CURDIR)/$@"
endif

ifeq ($(OS_TARGET),windows)
# port/generated defines its ROM pointers as uninitialised weak globals.
# COFF turns a weak definition into a "weak external" that the MinGW linker
# does not resolve references from other objects against, so every one of
# them came out undefined. On Windows they are compiled as ordinary globals
# ("weak" expands to nothing in __attribute__((weak))). Three of them are
# defined twice (p_sDoorTransitionTilemap; p_sDma1ControlPointer/Value, also
# in src/data/audio.c), which ELF settles by weak symbol rules; the linker's
# --allow-multiple-definition does the same here (first definition wins, and
# src/ links before port/generated). The Linux build still rejects any real
# duplicate.
$(BUILD)/root/port/generated/%.o: CFLAGS += -fno-common -Dweak=
endif

ifneq ($(filter wiiu vita,$(OS_TARGET)),)
# port/generated is start-up code that binds ROM pointers, one long function
# per file. At -O2 devkitPPC's gcc spent over 50 minutes and 5.7 GB on
# samus_samus_graphics_rom.c alone; -O1 (the last -O wins) is enough for code
# that runs once.
$(BUILD)/root/port/generated/%.o: CFLAGS += -O1
endif

$(BUILD)/root/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	@echo "CC $<"
	@$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(BUILD)/ui/%.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	@echo "CC $<"
	@$(CC) $(CFLAGS) $(CPPFLAGS) -I$(ROOT)/platform/3ds/source -c -o $@ $<

ifneq ($(filter wiiu vita,$(OS_TARGET)),)
# port/generated/*_rom.c are one function each that points thousands of tables at the ROM,
# run once at boot. At -O2 devkitPPC's GCC 16 spends about an hour and 7.5 GB on the biggest
# (samus_samus_graphics_rom.c, a 41 MB object); at -O1 it is 26 seconds and 0.9 MB. The later
# -O1 wins over OPT_FLAGS's -O2.
$(BUILD)/root/port/generated/%.o: CFLAGS += -O1
endif

ifneq ($(WEB_GUIDE_PAGES),)
$(WEB_GUIDE_PAGES): $(WEB_GUIDE_FILES) $(ROOT)/tools/web-guide/embed_pages.py
	@mkdir -p $(dir $@)
	@python3 $(ROOT)/tools/web-guide/embed_pages.py $@ $(WEB_GUIDE_FILES)
$(WEB_GUIDE_PAGES:.c=.o): $(WEB_GUIDE_PAGES)
	@$(CC) $(CFLAGS) -c -o $@ $<
endif

# The UI prints PC_VERSION: a stamp named after it rebuilds the UI when HEAD
# moves, so a binary never shows an older commit's hash.
VERSION_STAMP := $(BUILD)/version-$(subst +,_,$(PORT_VERSION))$(CHANNEL).stamp
$(VERSION_STAMP):
	@mkdir -p $(dir $@)
	@rm -f $(BUILD)/version-*.stamp
	@touch $@
$(BUILD)/ui/port/ui/port_bottom_ui.o $(BUILD)/ui/port/web/port_web_guide_game.o: $(VERSION_STAMP)
# This build tracks no headers, and the two halves of the web guide share a structure.
$(BUILD)/ui/port/web/port_web_guide_game.o $(BUILD)/ui/port/web/port_web_guide_server.o: $(wildcard $(ROOT)/port/web/*.h)
# The updater compares MZM_PORT_VERSION with the releases' and main_pc.c logs it: they follow it too.
$(BUILD)/pc/source/port_updater_console.o $(BUILD)/pc/source/main_pc.o: $(VERSION_STAMP)
ifeq ($(OS_TARGET),vita)
# The system installer's code (vita/pkg, shared with the helper).
$(BUILD)/pc/source/port_updater_console.o: CPPFLAGS += -I$(CURDIR)/vita/pkg
endif

# Rewritten only when DEBUG_TOOLS changes, so the files that look at it rebuild then.
$(BUILD)/debug-flag: FORCE
	@mkdir -p $(dir $@)
	@echo "$(DEBUG_TOOLS)" | cmp -s - $@ || echo "$(DEBUG_TOOLS)" > $@
$(BUILD)/pc/source/main_pc.o $(BUILD)/pc/source/platform_pc.o $(BUILD)/pc/source/port_updater_console.o $(BUILD)/pc/source/frontend_sdl.o $(BUILD)/pc/source/wiiu_support.o: $(BUILD)/debug-flag
.PHONY: FORCE
FORCE:

$(BUILD)/pc/%.o: $(CURDIR)/%.c
	@mkdir -p $(dir $@)
	@echo "CC $<"
	@$(CC) $(CFLAGS) $(CPPFLAGS) $(SDL_CFLAGS) -I$(ROOT)/platform/3ds/source -c -o $@ $<

test: $(TARGET)
	@echo "Running headless automated test..."
	./$(TARGET) --test 300

# Runs a replay twice and checks both traces match (the build is
# deterministic). See README.md for comparing two different builds.
ROM ?= $(ROOT)/mzm_eu_baserom.gba
REPLAY ?= $(CURDIR)/replays/eu_new_game_walk.txt
replay-check: $(TARGET)
	@./$(TARGET) --rom $(ROM) --replay $(REPLAY) --trace $(BUILD)/trace-a.txt --quiet
	@./$(TARGET) --rom $(ROM) --replay $(REPLAY) --trace $(BUILD)/trace-b.txt --quiet
	@python3 $(CURDIR)/compare_traces.py $(BUILD)/trace-a.txt $(BUILD)/trace-b.txt

# Fast unit tests for the port translation layer (address resolvers, etc.),
# independent of the game engine -- no ROM needed. See
# port/port_gba_mem_test.c for what this covers and why.
$(BUILD)/$(UNIT_TEST_TARGET): $(ROOT)/port/port_gba_mem_test.c $(ROOT)/port/port_gba_mem.c
	@mkdir -p $(BUILD)
	@echo "CC (unit test) $@"
	@$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ $(EWRAM_DEFSYMS) -lm

test-unit: $(BUILD)/$(UNIT_TEST_TARGET)
	@echo "Running port translation layer unit tests..."
	@$(BUILD)/$(UNIT_TEST_TARGET)

# Unit tests for the software PSG synthesiser. Also ROM-free and hardware-free;
# see port/port_psg_synth_test.c for why testing this in isolation matters
# (every bug in it sounds identical from the outside: silence).
$(BUILD)/psg-synth-test: $(ROOT)/port/port_psg_synth_test.c $(ROOT)/port/port_psg_synth.c
	@mkdir -p $(BUILD)
	@echo "CC (psg test) $@"
	@$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $^ -lm

test-psg: $(BUILD)/psg-synth-test
	@echo "Running PSG synthesiser unit tests..."
	@$(BUILD)/psg-synth-test

clean:
	@rm -rf $(BUILD) $(TARGET) $(ELF) $(WUHB) $(if $(filter windows,$(OS_TARGET)),$(CURDIR)/SDL2.dll)

print-version:
	@echo $(PORT_VERSION)

# The updater's unpacking on the host (tests/inflate_test.c; needs zlib's headers).
.PHONY: test-inflate
test-inflate:
	@mkdir -p $(BUILD)
	@cc -O2 -Wall -Wextra -Werror -I$(CURDIR)/source $(CURDIR)/tests/inflate_test.c -lz -o $(BUILD)/inflate_test
	@$(BUILD)/inflate_test
