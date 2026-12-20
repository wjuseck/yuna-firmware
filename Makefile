# Yuna voice firmware — STM32H743ZIT6, bare HAL + TinyUSB + DaisySP. `make`, then flash build/yuna_voice.bin by DFU
# or sign it into YUNA.UPD (tools/yuna_sign.py). Headers are not tracked: `make clean` after changing a .h file.
TARGET ?= yuna_voice
EXT   ?= ../ext
HAL    = $(EXT)/hal
CMSIS  = $(EXT)/cmsis_dev
CORE   = $(EXT)/cmsis_core/CMSIS/Core/Include
TUSB   = $(EXT)/tinyusb/src

CC = arm-none-eabi-gcc
CXX = arm-none-eabi-g++
DSP   = $(EXT)/daisysp/Source
OBJCOPY = arm-none-eabi-objcopy
SIZE = arm-none-eabi-size

MCU = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard
DEFS = -DSTM32H743xx -DUSE_HAL_DRIVER -DCFG_TUSB_MCU=OPT_MCU_STM32H7 $(EXTRA_DEFS)
INC = -Isrc -I$(DSP) -I$(DSP)/Utility -I$(DSP)/Control -I$(DSP)/Filters -I$(DSP)/Synthesis -I$(HAL)/Inc -I$(CMSIS)/Include -I$(CORE) -I$(TUSB)
CFLAGS = $(MCU) $(DEFS) $(INC) -O2 -g3 -Wall -Wno-unused-parameter -ffunction-sections -fdata-sections -std=gnu11 -MMD -MP
CXXFLAGS = $(MCU) $(DEFS) $(INC) -O2 -g3 -Wall -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-misleading-indentation -ffunction-sections -fdata-sections -std=gnu++14 -fno-exceptions -fno-rtti -fno-threadsafe-statics -ffast-math -MMD -MP
LDFLAGS = $(MCU) -Tstm32h743zi.ld -Wl,--gc-sections -Wl,-Map=build/$(TARGET).map -Wl,--print-memory-usage \
          --specs=nano.specs --specs=nosys.specs -u _printf_float -lm

HAL_SRC = $(filter-out %template.c, $(wildcard $(HAL)/Src/stm32h7xx_hal*.c)) $(HAL)/Src/stm32h7xx_ll_sdmmc.c $(HAL)/Src/stm32h7xx_ll_delayblock.c
TUSB_SRC = $(TUSB)/tusb.c $(TUSB)/common/tusb_fifo.c $(TUSB)/device/usbd.c \
           $(TUSB)/class/cdc/cdc_device.c $(TUSB)/class/msc/msc_device.c $(TUSB)/portable/synopsys/dwc2/dcd_dwc2.c $(TUSB)/portable/synopsys/dwc2/dwc2_common.c
DSP_SRC = $(wildcard $(DSP)/*/*.cpp)
APP_CXX = $(wildcard src/*.cpp)
APP_SRC = $(wildcard src/*.c) $(CMSIS)/Source/Templates/system_stm32h7xx.c
ASM_SRC = $(CMSIS)/Source/Templates/gcc/startup_stm32h743xx.s

OBJ = $(addprefix build/obj/, $(notdir $(APP_SRC:.c=.o) $(HAL_SRC:.c=.o) $(TUSB_SRC:.c=.o) $(ASM_SRC:.s=.o) $(APP_CXX:.cpp=.o) $(DSP_SRC:.cpp=.o)))
vpath %.c $(sort $(dir $(APP_SRC) $(HAL_SRC) $(TUSB_SRC)))
vpath %.s $(dir $(ASM_SRC))
vpath %.cpp $(sort $(dir $(APP_CXX) $(DSP_SRC)))

all: build/$(TARGET).bin
# Rebuild everything when the build options change (e.g. a test build with EXTRA_DEFS=-DYUNA_FW_VERSION=907 must never
# leave objects behind in the next normal build), and rebuild a file when a header it includes changes.
DEFS_STAMP = build/defs.stamp
$(shell mkdir -p build/obj; echo '$(DEFS)' | cmp -s - $(DEFS_STAMP) || echo '$(DEFS)' > $(DEFS_STAMP))
$(OBJ): $(DEFS_STAMP)
-include $(OBJ:.o=.d)
build/obj/%.o: %.c | build/obj ; @$(CC) $(CFLAGS) -c $< -o $@
build/obj/%.o: %.cpp | build/obj ; @$(CXX) $(CXXFLAGS) -c $< -o $@
build/obj/%.o: %.s | build/obj ; @$(CC) $(MCU) -c $< -o $@
build/$(TARGET).elf: $(OBJ) ; $(CXX) $(OBJ) $(LDFLAGS) -o $@ && $(SIZE) $@
build/$(TARGET).bin: build/$(TARGET).elf ; $(OBJCOPY) -O binary $< $@
build/obj: ; mkdir -p $@
clean: ; rm -rf build
program-dfu: build/$(TARGET).bin ; dfu-util -a 0 -s 0x08000000:leave -D $<
.PHONY: all clean program-dfu
