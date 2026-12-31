#---------------------------------------------------------------------------------
# SurroundCube - plays DTS .wav files bit for bit on the Nintendo GameCube, to test
# the chain from the console through an HDMI adapter to a surround receiver.
# Builds surroundcube.dol. Requires devkitPPC + libogc2 + libfat (devkitPro).
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITPPC)),)
$(error "DEVKITPPC is not set. Use the GitHub build or the Docker command in README.md")
endif

# libogc2 (the Swiss developers' fork), as in Flashcube: SD2SP2 and SD Gecko.
include $(DEVKITPRO)/libogc2/gamecube_rules

TARGET		:=	surroundcube
BUILD		:=	build
SOURCES		:=	source source/dcaenc source/dcadec
DATA		:=
INCLUDES	:=	source source/dcaenc source/dcadec

# DCAENC_FAST, DCAENC_FLOAT_QMF: the live encoder's light build of dcaenc (see source/dcaenc)
CFLAGS	=	-g -O2 -Wall -std=gnu11 -ffunction-sections -fdata-sections $(MACHDEP) $(INCLUDE) \
		-DDCAENC_FAST -DDCAENC_FLOAT_QMF -DNDEBUG -ffp-contract=fast -fno-math-errno
CXXFLAGS	=	$(CFLAGS)
LDFLAGS	=	-g $(MACHDEP) -Wl,--gc-sections -Wl,-Map,$(notdir $@).map

# libfat must come before libogc. No sound library: playback goes straight
# to the audio interface (see source/player.c).
LIBS	:=	-lfat -logc -lm
LIBDIRS	:=	$(PORTLIBS)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(DATA),$(CURDIR)/$(dir))
export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

export LD	:=	$(CC)
export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SOURCES	:=	$(CFILES:.c=.o)
export OFILES	:=	$(OFILES_BIN) $(OFILES_SOURCES)
export HFILES	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES), -iquote $(CURDIR)/$(dir)) \
			-I$(CURDIR)/source \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD) \
			-I$(LIBOGC_INC)

export LIBPATHS	:=	-L$(LIBOGC_LIB) $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

.PHONY: $(BUILD) clean

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(OUTPUT).elf $(OUTPUT).dol

else

DEPENDS	:=	$(OFILES:.o=.d)

$(OUTPUT).dol: $(OUTPUT).elf
$(OUTPUT).elf: $(OFILES)

$(OFILES_SOURCES) : $(HFILES)

-include $(DEPENDS)

endif
