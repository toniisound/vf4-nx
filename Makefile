#---------------------------------------------------------------------------------
# vf4-nx — Virtua Fighter 4 Final Tuned (Ver. B) recomp for Nintendo Switch
# devkitA64 + libnx + deko3d. Non-recursive: every object goes under build/obj.
#
#   python3 -I tools/prepare.py --set <tu set>   (once: build/gen, build/tables, build/data)
#   make -j$(nproc)                               (vf4-nx.nro)
#   make dist                                     (dist/switch/vf4-nx/ ready for the SD)
#---------------------------------------------------------------------------------
ifeq ($(strip $(DEVKITPRO)),)
$(error "Set DEVKITPRO in your environment: export DEVKITPRO=/opt/devkitpro")
endif

include $(DEVKITPRO)/devkitA64/base_tools

APP_TITLE   := VF4 Final Tuned NX
APP_AUTHOR  := Toniisound
APP_VERSION := 0.4.0
TARGET      := vf4-nx

UP     := upstream/runtime
BUILD  := build
OBJDIR := $(BUILD)/obj
GEN    := $(BUILD)/gen
TABLES := $(BUILD)/tables

LIBNX   := $(DEVKITPRO)/libnx
PORTLIBS := $(DEVKITPRO)/portlibs/switch
# The shader compiler: uam with renut's Maxwell scheduling fixes (tools/build_uam.sh builds it into
# build/uam/b/uam; UAM=... names another). devkitPro's own pairs instructions for dual issue, and the
# console's GPU then reads stale registers (scene_fsh: a channel error at the first scene drawn)
UAM     ?= $(firstword $(wildcard $(BUILD)/uam/b/uam) $(DEVKITPRO)/tools/bin/uam)
ifeq ($(UAM),$(DEVKITPRO)/tools/bin/uam)
$(warning devkitPro's uam: its shaders fail on the console; run tools/build_uam.sh or give UAM=)
endif
ELF2NRO := $(DEVKITPRO)/tools/bin/elf2nro
NACPTOOL := $(DEVKITPRO)/tools/bin/nacptool

ARCH    := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
# -ffp-contract=off: no fused multiply-add, the SH-4's float results as upstream
COMMON  := -O3 -DNDEBUG -std=gnu11 -Wall -Wextra -ffunction-sections \
           -ffp-contract=off -fno-strict-aliasing -fno-math-errno -fomit-frame-pointer $(ARCH) -D__SWITCH__ \
           -Isource/compat -I$(LIBNX)/include -I$(PORTLIBS)/include \
           -include source/compat/vf4nx_hidden.h
MACHINE_INC := -I$(UP)/machine -I$(UP)/native -I$(UP)/sound -I$(UP)/cpu
LDFLAGS := -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,--gc-sections -Wl,-Map,$(BUILD)/$(TARGET).map
LIBS    := -L$(LIBNX)/lib -L$(PORTLIBS)/lib -ldeko3d -lnx -lm

#--- the upstream runtime (patched: patches/*.patch) -----------------------------
CPU_SRC     := $(UP)/cpu/rt_core.c $(UP)/cpu/sh4rt_fpu.c
MACHINE_SRC := $(wildcard $(UP)/machine/*.c) $(UP)/native/rt_native.c $(UP)/sound/arm7.c $(UP)/sound/aica.c
HOSTUP_SRC  := $(UP)/host/game_machine.c $(UP)/host/dimm_image.c
GEN_SRC     := $(wildcard $(GEN)/main/*.c) $(wildcard $(GEN)/test/*.c)
TABLE_SRC   := $(TABLES)/tables.c $(TABLES)/tables_test.c
NX_SRC      := $(wildcard source/*.c) source/compat/sse_compat.c

obj = $(addprefix $(OBJDIR)/,$(subst /,_,$(1:.c=.o)))
CPU_OBJ     := $(call obj,$(CPU_SRC))
MACHINE_OBJ := $(call obj,$(MACHINE_SRC) $(HOSTUP_SRC))
GEN_OBJ     := $(call obj,$(GEN_SRC))
TABLE_OBJ   := $(call obj,$(TABLE_SRC))
NX_OBJ      := $(call obj,$(NX_SRC))
ALL_OBJ     := $(CPU_OBJ) $(MACHINE_OBJ) $(GEN_OBJ) $(TABLE_OBJ) $(NX_OBJ)

#--- shaders: shaders/*_vsh.glsl, *_fsh.glsl -> romfs/shaders/*.dksh -----------
SHADERS := $(patsubst shaders/%.glsl,romfs/shaders/%.dksh,$(wildcard shaders/*.glsl))

.PHONY: all clean dist check debug
all: check $(TARGET).nro

check:
	@test -d upstream/runtime || { echo "upstream/ missing: README.md, step 2"; exit 1; }
	@test -f $(TABLES)/tables.c || { echo "no translated code: run python3 -I tools/prepare.py --set <tu set>"; exit 1; }
	@for p in patches/*.patch; do grep -qx "$$(basename $$p)" upstream/.vf4nx-patched 2>/dev/null || \
	    { echo "upstream lacks $$p: sh tools/apply_patches.sh"; exit 1; }; done

# one rule per kind of source, with upstream's flags (tools/vf4build/build.py)
define compile
$(call obj,$(1)): $(1)
	@mkdir -p $(OBJDIR)
	@echo CC $(1)
	@$(CC) $(2) -MMD -MP -c $(1) -o $$@
endef
$(foreach s,$(CPU_SRC),$(eval $(call compile,$(s),$(COMMON) -I$(UP)/cpu)))
$(foreach s,$(GEN_SRC),$(eval $(call compile,$(s),$(COMMON) -I$(dir $(s)) -I$(UP)/cpu)))
$(foreach s,$(MACHINE_SRC) $(HOSTUP_SRC),$(eval $(call compile,$(s),$(COMMON) $(MACHINE_INC) -I$(UP)/host -Wno-unused-parameter)))
$(foreach s,$(TABLE_SRC),$(eval $(call compile,$(s),$(COMMON) $(MACHINE_INC) -Wno-unused-parameter -O0 -g0)))
$(foreach s,$(NX_SRC),$(eval $(call compile,$(s),$(COMMON) $(MACHINE_INC) -I$(UP)/host -Isource)))

romfs/shaders/%_vsh.dksh: shaders/%_vsh.glsl $(UAM)
	@mkdir -p romfs/shaders
	@echo UAM $<
	@$(UAM) -s vert -o $@ $<
romfs/shaders/%_fsh.dksh: shaders/%_fsh.glsl $(UAM)
	@mkdir -p romfs/shaders
	@echo UAM $<
	@$(UAM) -s frag -o $@ $<

$(BUILD)/$(TARGET).elf: $(ALL_OBJ)
	@echo LD $@
	@$(CC) $(LDFLAGS) $(ALL_OBJ) $(LIBS) -o $@

# the same objects with deko3d's debug library: it checks every command and says what is wrong in the log
$(BUILD)/$(TARGET)-debug.elf: $(ALL_OBJ)
	@echo LD $@
	@$(CC) $(LDFLAGS) $(ALL_OBJ) $(subst -ldeko3d,-ldeko3dd,$(LIBS)) -o $@

$(TARGET)-debug.nro: $(BUILD)/$(TARGET)-debug.elf $(BUILD)/$(TARGET).nacp $(SHADERS) icon.jpg
	@$(ELF2NRO) $< $@ --icon=icon.jpg --nacp=$(BUILD)/$(TARGET).nacp --romfsdir=romfs
	@echo built ... $@

debug: check $(TARGET)-debug.nro

$(BUILD)/$(TARGET).nacp: Makefile
	@$(NACPTOOL) --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp $(SHADERS) icon.jpg
	@$(ELF2NRO) $< $@ --icon=icon.jpg --nacp=$(BUILD)/$(TARGET).nacp --romfsdir=romfs
	@echo built ... $@

dist: all debug
	@mkdir -p dist/switch/vf4-nx/data dist/switch/vf4-nx/user
	cp $(TARGET).nro $(TARGET)-debug.nro dist/switch/vf4-nx/
	cp $(BUILD)/data/VF41_S.BIN $(BUILD)/data/dimm.key dist/switch/vf4-nx/data/
	@echo "copy dist/switch to the root of the SD card"

clean:
	rm -rf $(OBJDIR) $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET)-debug.elf $(TARGET)-debug.nro $(BUILD)/$(TARGET).nacp $(BUILD)/$(TARGET).map $(TARGET).nro romfs/shaders dist

-include $(ALL_OBJ:.o=.d)
