# Build a K66 USB MIDI fixture with Moth source while keeping outputs here.
LIBPLAY_DIR := ../../moth-sdk
LPB := .build/moth-usb/obj
include $(LIBPLAY_DIR)/libplay/app.mk

MOTH_ELF := .build/moth-usb/usb_echo.elf
MOTH_BIN := .build/firmware/moth-k66-usb-echo.bin

.PHONY: moth-usb-echo
moth-usb-echo: $(MOTH_BIN)

.build/moth-usb/main.o: moth_usb_echo.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(MOTH_ELF): $(LP_MIDI_OBJ) .build/moth-usb/main.o
	$(CC) $^ $(LP_LINK) $(LP_LD_PLAY) -o $@

$(MOTH_BIN): $(MOTH_ELF)
	@mkdir -p $(dir $@)
	$(OBJCOPY) -O binary --gap-fill 0xFF $< $@
