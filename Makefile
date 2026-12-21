TARGET := SwitchLauncher
APP_TITLE := Switch Launcher
APP_AUTHOR := Zumoly
APP_VERSION := 1.8.81
include $(DEVKITPRO)/libnx/switch_rules
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS := $(ARCH) -O2 -Wall -Wextra -I$(LIBNX)/include -I$(PORTLIBS)/include -D__SWITCH__
LDFLAGS := $(ARCH) -specs=$(LIBNX)/switch.specs
FFMPEG_DIR := third-party/ffmpeg
FFMPEG_SWITCH := $(FFMPEG_DIR)/switch
LIBPATHS := -L$(FFMPEG_SWITCH)/lib -L$(LIBNX)/lib -L$(PORTLIBS)/lib
LIBS := -lSDL2 -lEGL -lglapi -ldrm_nouveau -lcurl -ljansson -lminizip -lmpg123 -lvorbisfile -lvorbis -logg -lavformat -lavcodec -lswscale -lswresample -lavutil -lmupdf -lmupdf-third -Wl,--start-group -lfreetype -lharfbuzz -Wl,--end-group -ljpeg -lpng -lbz2 -lz -lpthread -lm -lnx
NROFLAGS := --icon=icon.jpg --nacp=$(TARGET).nacp --romfsdir=romfs
HAZE_DIR := third-party/libhaze
HAZE_SOURCES := $(wildcard $(HAZE_DIR)/source/*.cpp)
HAZE_OBJECTS := $(patsubst $(HAZE_DIR)/source/%.cpp,haze_%.o,$(HAZE_SOURCES))
HAZE_HEADERS := $(wildcard $(HAZE_DIR)/include/haze/*.hpp) $(wildcard $(HAZE_DIR)/include/*.h*)
OFILES := launcher_update.o mtp_mode.o $(HAZE_OBJECTS) main.o media.o audio.o video.o pdf_view.o forwarder.o online.o nro_icon.o sd_files.o lan_send.o sd_archive.o lan_receive.o
LD := $(CXX)
.PHONY: all
all: $(TARGET).nro
$(TARGET).nro: $(TARGET).elf $(TARGET).nacp icon.jpg $(wildcard romfs/forwarder/*) romfs/font.ttf romfs/OFL.txt romfs/music/Blue\ Hour.wav romfs/music/Cloud\ Circuit.wav romfs/music/Sundown\ Arcade.wav
$(TARGET).elf: $(OFILES)
main.o: source/main.c Makefile source/media.h source/audio.h source/video.h source/pdf_view.h source/forwarder.h source/online.h source/nro_icon.h source/sd_files.h source/lan_send.h source/lan_receive.h source/mtp_mode.h source/launcher_update.h
	$(CC) $(CFLAGS) -DSWITCH_LAUNCHER_VERSION='"$(APP_VERSION)"' -c $< -o $@
media.o: source/media.c source/media.h source/stb_image.h source/stb_image_write.h source/stb_truetype.h
	$(CC) $(CFLAGS) -c $< -o $@

pdf_view.o: source/pdf_view.c source/pdf_view.h source/media.h
	$(CC) $(CFLAGS) -c $< -o $@



audio.o: source/audio.c source/audio.h
	$(CC) $(CFLAGS) -c $< -o $@

$(FFMPEG_SWITCH)/.built: $(FFMPEG_DIR)/build-switch.sh $(FFMPEG_DIR)/ffmpeg-7.1.4.tar.xz
	bash $(FFMPEG_DIR)/build-switch.sh

video.o: source/video.c source/video.h $(FFMPEG_SWITCH)/.built
	$(CC) $(CFLAGS) -I$(FFMPEG_SWITCH)/include -c $< -o $@




forwarder.o: source/forwarder.cpp source/forwarder.h
	$(CXX) $(CFLAGS) -std=c++17 -Wno-missing-field-initializers -c $< -o $@

online.o: source/online.c source/online.h
	$(CC) $(CFLAGS) -c $< -o $@

nro_icon.o: source/nro_icon.c source/nro_icon.h
	$(CC) $(CFLAGS) -c $< -o $@

sd_files.o: source/sd_files.c source/sd_files.h source/sd_archive.h
	$(CC) $(CFLAGS) -c $< -o $@

lan_send.o: source/lan_send.c source/lan_send.h source/sd_files.h source/sd_archive.h
	$(CC) $(CFLAGS) -c $< -o $@

sd_archive.o: source/sd_archive.c source/sd_archive.h source/sd_files.h
	$(CC) $(CFLAGS) -c $< -o $@

lan_receive.o: source/lan_receive.c source/lan_receive.h source/lan_send.h source/sd_files.h
	$(CC) $(CFLAGS) -c $< -o $@

mtp_mode.o: source/mtp_mode.cpp source/mtp_mode.h $(HAZE_HEADERS)
	$(CXX) $(CFLAGS) -std=gnu++23 -Wno-missing-field-initializers -I$(HAZE_DIR)/include -c $< -o $@

haze_%.o: $(HAZE_DIR)/source/%.cpp $(HAZE_HEADERS)
	$(CXX) $(CFLAGS) -std=gnu++23 -Wno-missing-field-initializers -Wno-tautological-compare -I$(HAZE_DIR)/include -c $< -o $@

launcher_update.o: source/launcher_update.c source/launcher_update.h source/sd_files.h
	$(CC) $(CFLAGS) -c $< -o $@
