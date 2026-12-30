# Kyas MC - needs clang, lld, OO_PS4_TOOLCHAIN and a built GoldHEN_Plugins_SDK (GOLDHEN_SDK)
ifeq ($(filter clean test,$(MAKECMDGOALS)),)
ifndef OO_PS4_TOOLCHAIN
$(error OO_PS4_TOOLCHAIN is not set)
endif
ifndef GOLDHEN_SDK
$(error GOLDHEN_SDK is not set)
endif
endif

OUT    := kyas_mc.sprx
BUILD  := build
FSELF  := $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself
OBJS   := $(patsubst src/%,$(BUILD)/%.o,$(wildcard src/*.c src/*.cpp))
LIBS   := -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lScePad -lSceUserService

FLAGS  := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra -Wno-unused-parameter -fno-builtin-bcmp \
          -isysroot $(OO_PS4_TOOLCHAIN) -Iinclude -D_GNU_SOURCE -I$(BUILD)
CINC   := -isystem $(OO_PS4_TOOLCHAIN)/include -isystem $(GOLDHEN_SDK)/include
CXXF   := -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -isystem $(OO_PS4_TOOLCHAIN)/include/c++/v1

$(OUT): $(OBJS)
	ld.lld $(GOLDHEN_SDK)/build/crtprx.o $(OBJS) -o $(BUILD)/kyas_mc.elf -m elf_x86_64 -pie \
	  --script $(OO_PS4_TOOLCHAIN)/link.x -e _init --eh-frame-hdr \
	  -L$(OO_PS4_TOOLCHAIN)/lib -L$(GOLDHEN_SDK) $(LIBS)
	$(FSELF) -in=$(BUILD)/kyas_mc.elf -out=$(BUILD)/kyas_mc.oelf --lib=$@ --paid 0x3800000000000011

$(BUILD)/%.c.o: src/%.c $(wildcard include/*.h) | $(BUILD)
	clang $(FLAGS) $(CINC) -c -o $@ $<

$(BUILD)/%.cpp.o: src/%.cpp $(wildcard include/*.h src/*.inc) | $(BUILD)
	clang++ $(FLAGS) $(CXXF) $(CINC) -c -o $@ $<

$(BUILD):
	mkdir -p $@

# The activation key is never committed: set KYAS_MC_KEY (64 hex digits) when building.
$(BUILD)/key.cpp.o: $(BUILD)/secret.h
$(BUILD)/secret.h: | $(BUILD)
	@test $$(printf %s "$(KYAS_MC_KEY)" | grep -cE '^[0-9a-f]{64}$$') = 1 || { echo "KYAS_MC_KEY is not set"; exit 1; }
	@printf '#define KYAS_KEY_HEX "%s"\n' "$(KYAS_MC_KEY)" > $@

# Runs on the PC: finds players and chests in a synthetic game, plus controller, view and code checks.
test:
	mkdir -p $(BUILD)/t
	printf '#define KYAS_KEY_HEX "%064d"\n' 7 > $(BUILD)/t/secret.h
	g++ -std=c++20 -g -O1 -fsanitize=address,undefined -Wall -Itests/stub -Iinclude -I$(BUILD)/t tests/test.cpp \
	  src/world.cpp src/pad.cpp src/key.cpp src/menu.cpp src/esp.cpp src/config.cpp -x c src/render.c src/font.c -o $(BUILD)/test
	$(BUILD)/test
	$(BUILD)/test plain
	$(BUILD)/test plain nosize

clean:
	rm -rf $(BUILD) $(OUT)

.PHONY: clean test
