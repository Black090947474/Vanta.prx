# vanta_log.prx (opt-in log bridge) - needs OO_PS4_TOOLCHAIN and a built GoldHEN_Plugins_SDK (GOLDHEN_SDK)
#   make
ifndef OO_PS4_TOOLCHAIN
$(error OO_PS4_TOOLCHAIN is not set)
endif
ifndef GOLDHEN_SDK
$(error GOLDHEN_SDK is not set)
endif

CC      := clang
LD      := ld.lld
FSELF   := $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself
BUILD   := build
OBJS    := $(patsubst source/%.c,$(BUILD)/%.o,$(wildcard source/*.c))
LIBS    := -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lSceNet -lSceSsl -lSceHttp

CFLAGS  := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra \
           -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include \
           -isystem $(GOLDHEN_SDK)/include -Iinclude
LDFLAGS := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x -e _init \
           --eh-frame-hdr -L$(OO_PS4_TOOLCHAIN)/lib -L$(GOLDHEN_SDK)

all: vanta_log.prx

vanta_log.prx: $(OBJS)
	$(LD) $(GOLDHEN_SDK)/build/crtprx.o $(OBJS) -o $(BUILD)/vanta_log.elf $(LDFLAGS) $(LIBS)
	$(FSELF) -in=$(BUILD)/vanta_log.elf -out=$(BUILD)/vanta_log.oelf --lib=$@ --paid 0x3800000000000011

$(BUILD)/%.o: source/%.c $(wildcard include/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $@

clean:
	rm -rf $(BUILD) vanta_log.prx

.PHONY: all clean
