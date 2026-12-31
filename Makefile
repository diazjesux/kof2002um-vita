# KOF 2002 UM - PS Vita port
#   make EXE=path/to/KingOfFighters2002UM.exe     (GOG, 2018 build, DRM-free)
# Needs VitaSDK ($VITASDK) with vitaGL, vitaShaRK, SceShaccCgExt, libmathneon and taihen,
# plus python3 and an x86-capable objdump (binutils) on the host.
EXE     ?= in/KingOfFighters2002UM.exe
MD5_GOOD := 8f07db4701a6d3954d084e530059c213
EXE_MD5 := $(firstword $(shell md5sum "$(EXE)" 2>/dev/null))
ifneq ($(MAKECMDGOALS),clean)
ifneq ($(EXE_MD5),$(MD5_GOOD))
$(error Wrong or missing game .exe ($(EXE)): see 'Which game version do I need?' in the README)
endif
endif
TITLE   := KOF200201

ifndef VITASDK
$(error Set the VITASDK environment variable first)
endif
CC     := $(VITASDK)/bin/arm-vita-eabi-gcc
ARCH   := -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard
CFLAGS := -O2 -w -std=gnu11 -fno-strict-aliasing $(ARCH) -DKOF_GL \
          -Wno-error=implicit-function-declaration -Wno-error=int-conversion -Wno-error=incompatible-pointer-types
RT     := main rt win32 win32b d3d9 gl_vita threads steam galaxy d3dx shader shader_cg plat_vita compat_vitagl prof gdifont xact fast outline pages movie_vita pak
RTO    := $(addprefix build/rt/,$(addsuffix .o,$(RT)))
LIBS   := -lvitaGL -lvitashark -lSceShaccCgExt -lmathneon -ltaihen_stub -lSceShaccCg_stub -lSceKernelDmacMgr_stub \
          -lSceGxm_stub -lSceDisplay_stub -lSceCommonDialog_stub -lSceAppUtil_stub -lSceAppMgr_stub -lSceSysmodule_stub \
          -lSceIme_stub -lSceCtrl_stub -lSceTouch_stub -lSceRtc_stub -lSceAudio_stub -lSceAvPlayer_stub -lScePower_stub \
          -lpthread -lstdc++ -lm -lc

all: kof2002um.vpk

# 1. translate YOUR copy of the game to C (never redistribute what this generates)
gen/.stamp: $(EXE) recomp.py sse_ext.py extra_seeds.txt native_fn.txt rt/rt.h rt/sse.h rt/sse_impl.h
	python3 recomp.py "$(EXE)" gen
	cp rt/rt.h rt/sse.h rt/sse_impl.h gen/
	touch $@

# 2. the generated files are only known after step 1, so the rest runs in a second make
kof2002um.vpk: gen/.stamp
	$(MAKE) package EXE="$(EXE)"

GENO := $(patsubst gen/%.c,build/gen/%.o,$(wildcard gen/code_*.c)) build/gen/functable.o
package: eboot.bin param.sfo
	$(VITASDK)/bin/vita-pack-vpk -s param.sfo -b eboot.bin -a kof_glyphs.bin=kof_glyphs.bin kof2002um.vpk
build/gen/%.o: gen/%.c gen/rt.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -mthumb -ffunction-sections -Igen -c $< -o $@
build/rt/plat_vita.o: rt/plat_vita.c $(wildcard rt/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -marm -Irt -fno-optimize-sibling-calls -c $< -o $@
build/rt/%.o: rt/%.c $(wildcard rt/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -mthumb -Irt -fno-optimize-sibling-calls -c $< -o $@
kof.elf: $(RTO) $(GENO)
	$(CC) -Wl,-q $^ -o $@ $(LIBS)
kof.velf: kof.elf
	$(VITASDK)/bin/vita-elf-create $< $@
eboot.bin: kof.velf
	$(VITASDK)/bin/vita-make-fself -s $< $@
param.sfo:
	$(VITASDK)/bin/vita-mksfoex -s TITLE_ID=$(TITLE) -d ATTRIBUTE2=12 "KOF 2002 UM" $@
clean:
	rm -rf build gen kof.elf kof.velf eboot.bin param.sfo kof2002um.vpk
.PHONY: all package clean
