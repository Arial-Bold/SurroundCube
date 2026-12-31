# PC test build (no devkitPPC needed): runs SurroundCube on a PC, drawing
# through gxemu.c, for screenshots, and checks the .wav detection.
SRC = ../source
CFLAGS = -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -Wno-missing-field-initializers -I inc -I $(SRC) -I $(SRC)/dcaenc -I $(SRC)/dcadec -DPC_TEST -DDCAENC_FAST -DDCAENC_FLOAT_QMF -DNDEBUG
APP = $(filter-out $(SRC)/dolload.c, $(wildcard $(SRC)/*.c)) $(wildcard $(SRC)/dcaenc/*.c) $(wildcard $(SRC)/dcadec/*.c)
all: shots wavtest dtstest livetest tctest
shots: shots.c gxemu.c dolstub.c $(APP)
	gcc $(CFLAGS) -o $@ $^ -lm -lpthread
wavtest: wavtest.c $(SRC)/wavinfo.c
	gcc $(CFLAGS) -o $@ $^
dtstest: dtstest.c $(SRC)/player.c $(SRC)/wavinfo.c
	gcc $(CFLAGS) -o $@ $^
livetest: livetest.c $(SRC)/live.c $(SRC)/player.c $(SRC)/wavinfo.c $(SRC)/dcaenc/dcaenc.c $(SRC)/dcaenc/math_tables.c
	gcc $(CFLAGS) -O2 -o $@ $^ -lm
tctest: tctest.c $(SRC)/transcode.c $(SRC)/wavinfo.c $(SRC)/dcaenc/dcaenc.c $(SRC)/dcaenc/math_tables.c $(wildcard $(SRC)/dcadec/*.c)
	gcc $(CFLAGS) -O2 -o $@ $^ -lm
