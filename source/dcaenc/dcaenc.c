/* dcaenc.c - from dcaenc (gitlab.com/patrakov/dcaenc), LGPL 2.1 or later
 * (COPYING.LGPL). Changed for SurroundCube: the finest quantization step is
 * capped (DCAENC_MAX_ABITS), the LFE filter is lfe_fir_enc.h (bass no longer cut
 * twice), DCAENC_FAST selects a light masking model and single-instruction
 * multiplies for real-time use on the GameCube, and DCAENC_FLOAT_QMF does the
 * filter banks in floats (paired singles on the console). */
/* 
 * This file is part of dcaenc.
 *
 * Copyright (c) 2008-2012 Alexander E. Patrakov <patrakov@gmail.com>
 *
 * dcaenc is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * dcaenc is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with dcaenc; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <assert.h>
#include <string.h>
#include <math.h>
#include "config.h"
#include "dcaenc.h"
#include "dcaenc_private.h"

#include "int_data.h"
#include "math_tables.h"
#include "lfe_fir_enc.h"

#define max(a, b) (((a) > (b)) ? (a) : (b))
#define min(a, b) (((a) < (b)) ? (a) : (b))
#define div_round_up(a, b) (((a) + (b) - 1) / (b))
#define round_up(a, b) ((((a) + (b) - 1) / (b)) * (b))

int dcaenc_channel_config_to_count(int channel_config)
{
	if (channel_config > DCAENC_CHANNELS_3FRONT_2REAR)
		return -1;

	if (channel_config < 0)
		return -1;

	return channels_table[channel_config];
}

static int32_t get_cb(int32_t in);
static void snr_abits_init(dcaenc_context c);
static void scale_fit_init(dcaenc_context c);
#ifdef DCAENC_FLOAT_QMF
static void qmf_init(dcaenc_context c);
#endif

dcaenc_context dcaenc_create(int sample_rate, int channel_config,
                             int approx_bitrate, int flags)
{
	int i, frame_bits, bit_step, fir, useful_bitrate, min_frame_bits;
	dcaenc_context result;

	i = 0;
	while (i < 9 && sample_rate != sample_rates[i])
		i++;
	if (i == 9)
		return NULL;

	if (approx_bitrate < 32000)
		return NULL;
	if (approx_bitrate > 6144000)
		return NULL;

	if (channel_config < 0)
		return NULL;
	if (channel_config > DCAENC_CHANNELS_3FRONT_2REAR)
		return NULL;


	if (flags & DCAENC_FLAG_28BIT)
		useful_bitrate = div_round_up(approx_bitrate * 7, 8);
	else
		useful_bitrate = approx_bitrate;

	frame_bits = div_round_up(useful_bitrate * 512, sample_rate);

	bit_step = (flags & DCAENC_FLAG_28BIT) ? (7 * 32) : 32;
	fir = (flags & DCAENC_FLAG_PERFECT_QMF) ? 0 : 1;
	/* Round frame_bits up to the next permitted value */
	frame_bits = round_up(frame_bits, bit_step);
	
	min_frame_bits = 132 + (493 + 28 * 32) * channels_table[channel_config];
	if (flags & DCAENC_FLAG_LFE)
		min_frame_bits += 72;

	if (frame_bits < min_frame_bits)
		return NULL;

	if (frame_bits > 131072)
		return NULL;

	if ((flags & DCAENC_FLAG_IEC_WRAP) && frame_bits > 16320)
		return NULL;

	/* 32-byte aligned: the float planes and windows are read in pairs (paired singles) */
	result = (dcaenc_context)memalign(32, sizeof(struct dcaenc_context_s));
	if (!result)
		return NULL;
	memset(result, 0, sizeof(struct dcaenc_context_s));

	result->samplerate_index = i;
	result->frame_bits = frame_bits;
	result->channel_config = channel_config;
	result->flags = flags;
	result->channels = result->fullband_channels = channels_table[channel_config];
	if (flags & DCAENC_FLAG_LFE)
		result->channels++;

	
	for (i = 0; target_bitrate_table[i] < approx_bitrate; i++)
		;
	result->bitrate_index = i;
	result->band_interpolation = band_interpolation[fir];
	result->band_spectrum = band_spectrum[fir];
	snr_abits_init(result);
	scale_fit_init(result);
#ifdef DCAENC_FLOAT_QMF
	qmf_init(result);
#endif
	result->worst_quantization_noise = -2047;
	result->worst_noise_ever = -2047;
	return result;
}

int dcaenc_input_size(dcaenc_context c)
{
	return 512;
}

int dcaenc_output_size(dcaenc_context c)
{
	if (c->flags & DCAENC_FLAG_IEC_WRAP)
		return 2048;
	return c->frame_bits / ((c->flags & DCAENC_FLAG_28BIT) ? 7 : 8);
}

static inline const int32_t *pcm_sample(dcaenc_context c,
                                        const int32_t *container,
                                        int sample, int channel)
{
	return &container[sample * c->channels + channel];
}

static inline int32_t half32(int32_t a)
{
	return (a + 1) >> 1;
}

static inline int32_t mul32(int32_t a, int32_t b)
{
	int64_t r = (int64_t)a * b + 0x80000000ULL;
	return r >> 32;
}

#ifdef DCAENC_FAST
/* The high half of a 32x32 multiply without rounding: one PowerPC mulhw.
 * Used in the filter banks, where it differs from mul32 by at most one in
 * the 32nd bit. */
static inline int32_t mulhi32(int32_t a, int32_t b)
{
	return (int32_t)(((int64_t)a * b) >> 32);
}
#else
#define mulhi32 mul32
#endif

#ifdef DCAENC_FLOAT_QMF
/* The filter banks in single-precision floats, for the GameCube, where a fused multiply-add
 * issues every cycle and a 32x32-bit multiply does not. The input is float, +-1.0 full scale, written by the
 * caller straight into the context (dcaenc_input_f32), one plane per channel.
 *
 * Analysis: the same 512-tap prototype as the integer version below, and its 32x32 cosine matrix done as a
 * fast transform. That matrix is cos(pi (2b+1)(2n+65) / 128), which is a DST-IV of size 32 with a sign per band,
 * and a DST-IV is a DCT-IV of the reversed input with every other output negated; the DCT-IV is done with a
 * 16-point complex FFT and a twiddle before and after (about 450 operations instead of 1024 multiply-adds).
 * The samples come out in the integer version's scale, within rounding of it. */
#define qmf_win (c->qmf_win)
#define lfe_win (c->lfe_win)

static void qmf_init(dcaenc_context c)
{
	int i;
	/* (x * 2^31) * w / 2^32 = x * w / 2 */
	for (i = 0; i < 512; i++) {
		qmf_win[i] = (float)c->band_interpolation[i] * 0.5f;
		lfe_win[i] = (float)lfe_fir_enc[i] * 0.5f;
	}
}

/* generated by tools/dts_gen_dct.py: X[k] = band_scale[k] * sum x[n] cos(pi/32 (n + 1/2)(k + 1/2)) */
static void dct4_32(const float *x, float *X)
{
	float r0 = x[0] * 0.999698819f + x[31] * 0.0245412285f, i0 = x[31] * 0.999698819f - x[0] * 0.0245412285f;
	float r8 = x[2] * 0.992479535f + x[29] * 0.122410675f, i8 = x[29] * 0.992479535f - x[2] * 0.122410675f;
	float r4 = x[4] * 0.97570213f + x[27] * 0.21910124f, i4 = x[27] * 0.97570213f - x[4] * 0.21910124f;
	float r12 = x[6] * 0.949528181f + x[25] * 0.31368174f, i12 = x[25] * 0.949528181f - x[6] * 0.31368174f;
	float r2 = x[8] * 0.914209756f + x[23] * 0.405241314f, i2 = x[23] * 0.914209756f - x[8] * 0.405241314f;
	float r10 = x[10] * 0.870086991f + x[21] * 0.492898192f, i10 = x[21] * 0.870086991f - x[10] * 0.492898192f;
	float r6 = x[12] * 0.817584813f + x[19] * 0.575808191f, i6 = x[19] * 0.817584813f - x[12] * 0.575808191f;
	float r14 = x[14] * 0.757208847f + x[17] * 0.653172843f, i14 = x[17] * 0.757208847f - x[14] * 0.653172843f;
	float r1 = x[16] * 0.689540545f + x[15] * 0.724247083f, i1 = x[15] * 0.689540545f - x[16] * 0.724247083f;
	float r9 = x[18] * 0.615231591f + x[13] * 0.788346428f, i9 = x[13] * 0.615231591f - x[18] * 0.788346428f;
	float r5 = x[20] * 0.53499762f + x[11] * 0.844853565f, i5 = x[11] * 0.53499762f - x[20] * 0.844853565f;
	float r13 = x[22] * 0.44961133f + x[9] * 0.893224301f, i13 = x[9] * 0.44961133f - x[22] * 0.893224301f;
	float r3 = x[24] * 0.359895037f + x[7] * 0.932992799f, i3 = x[7] * 0.359895037f - x[24] * 0.932992799f;
	float r11 = x[26] * 0.266712757f + x[5] * 0.963776066f, i11 = x[5] * 0.266712757f - x[26] * 0.963776066f;
	float r7 = x[28] * 0.170961889f + x[3] * 0.985277642f, i7 = x[3] * 0.170961889f - x[28] * 0.985277642f;
	float r15 = x[30] * 0.0735645636f + x[1] * 0.997290457f, i15 = x[1] * 0.0735645636f - x[30] * 0.997290457f;
	float ar1 = r0 + r1, ai1 = i0 + i1, br1 = r0 - r1, bi1 = i0 - i1;
	float ar2 = r2 + r3, ai2 = i2 + i3, br2 = r2 - r3, bi2 = i2 - i3;
	float ar3 = r4 + r5, ai3 = i4 + i5, br3 = r4 - r5, bi3 = i4 - i5;
	float ar4 = r6 + r7, ai4 = i6 + i7, br4 = r6 - r7, bi4 = i6 - i7;
	float ar5 = r8 + r9, ai5 = i8 + i9, br5 = r8 - r9, bi5 = i8 - i9;
	float ar6 = r10 + r11, ai6 = i10 + i11, br6 = r10 - r11, bi6 = i10 - i11;
	float ar7 = r12 + r13, ai7 = i12 + i13, br7 = r12 - r13, bi7 = i12 - i13;
	float ar8 = r14 + r15, ai8 = i14 + i15, br8 = r14 - r15, bi8 = i14 - i15;
	float ar9 = ar1 + ar2, ai9 = ai1 + ai2, br9 = ar1 - ar2, bi9 = ai1 - ai2;
	float tr10 = bi2, ti10 = -br2;
	float ar11 = br1 + tr10, ai11 = bi1 + ti10, br11 = br1 - tr10, bi11 = bi1 - ti10;
	float ar12 = ar3 + ar4, ai12 = ai3 + ai4, br12 = ar3 - ar4, bi12 = ai3 - ai4;
	float tr13 = bi4, ti13 = -br4;
	float ar14 = br3 + tr13, ai14 = bi3 + ti13, br14 = br3 - tr13, bi14 = bi3 - ti13;
	float ar15 = ar5 + ar6, ai15 = ai5 + ai6, br15 = ar5 - ar6, bi15 = ai5 - ai6;
	float tr16 = bi6, ti16 = -br6;
	float ar17 = br5 + tr16, ai17 = bi5 + ti16, br17 = br5 - tr16, bi17 = bi5 - ti16;
	float ar18 = ar7 + ar8, ai18 = ai7 + ai8, br18 = ar7 - ar8, bi18 = ai7 - ai8;
	float tr19 = bi8, ti19 = -br8;
	float ar20 = br7 + tr19, ai20 = bi7 + ti19, br20 = br7 - tr19, bi20 = bi7 - ti19;
	float ar21 = ar9 + ar12, ai21 = ai9 + ai12, br21 = ar9 - ar12, bi21 = ai9 - ai12;
	float tr22 = ar14 * 0.707106781f - ai14 * -0.707106781f, ti22 = ar14 * -0.707106781f + ai14 * 0.707106781f;
	float ar23 = ar11 + tr22, ai23 = ai11 + ti22, br23 = ar11 - tr22, bi23 = ai11 - ti22;
	float tr24 = bi12, ti24 = -br12;
	float ar25 = br9 + tr24, ai25 = bi9 + ti24, br25 = br9 - tr24, bi25 = bi9 - ti24;
	float tr26 = br14 * -0.707106781f - bi14 * -0.707106781f, ti26 = br14 * -0.707106781f + bi14 * -0.707106781f;
	float ar27 = br11 + tr26, ai27 = bi11 + ti26, br27 = br11 - tr26, bi27 = bi11 - ti26;
	float ar28 = ar15 + ar18, ai28 = ai15 + ai18, br28 = ar15 - ar18, bi28 = ai15 - ai18;
	float tr29 = ar20 * 0.707106781f - ai20 * -0.707106781f, ti29 = ar20 * -0.707106781f + ai20 * 0.707106781f;
	float ar30 = ar17 + tr29, ai30 = ai17 + ti29, br30 = ar17 - tr29, bi30 = ai17 - ti29;
	float tr31 = bi18, ti31 = -br18;
	float ar32 = br15 + tr31, ai32 = bi15 + ti31, br32 = br15 - tr31, bi32 = bi15 - ti31;
	float tr33 = br20 * -0.707106781f - bi20 * -0.707106781f, ti33 = br20 * -0.707106781f + bi20 * -0.707106781f;
	float ar34 = br17 + tr33, ai34 = bi17 + ti33, br34 = br17 - tr33, bi34 = bi17 - ti33;
	float ar35 = ar21 + ar28, ai35 = ai21 + ai28, br35 = ar21 - ar28, bi35 = ai21 - ai28;
	float tr36 = ar30 * 0.923879533f - ai30 * -0.382683432f, ti36 = ar30 * -0.382683432f + ai30 * 0.923879533f;
	float ar37 = ar23 + tr36, ai37 = ai23 + ti36, br37 = ar23 - tr36, bi37 = ai23 - ti36;
	float tr38 = ar32 * 0.707106781f - ai32 * -0.707106781f, ti38 = ar32 * -0.707106781f + ai32 * 0.707106781f;
	float ar39 = ar25 + tr38, ai39 = ai25 + ti38, br39 = ar25 - tr38, bi39 = ai25 - ti38;
	float tr40 = ar34 * 0.382683432f - ai34 * -0.923879533f, ti40 = ar34 * -0.923879533f + ai34 * 0.382683432f;
	float ar41 = ar27 + tr40, ai41 = ai27 + ti40, br41 = ar27 - tr40, bi41 = ai27 - ti40;
	float tr42 = bi28, ti42 = -br28;
	float ar43 = br21 + tr42, ai43 = bi21 + ti42, br43 = br21 - tr42, bi43 = bi21 - ti42;
	float tr44 = br30 * -0.382683432f - bi30 * -0.923879533f, ti44 = br30 * -0.923879533f + bi30 * -0.382683432f;
	float ar45 = br23 + tr44, ai45 = bi23 + ti44, br45 = br23 - tr44, bi45 = bi23 - ti44;
	float tr46 = br32 * -0.707106781f - bi32 * -0.707106781f, ti46 = br32 * -0.707106781f + bi32 * -0.707106781f;
	float ar47 = br25 + tr46, ai47 = bi25 + ti46, br47 = br25 - tr46, bi47 = bi25 - ti46;
	float tr48 = br34 * -0.923879533f - bi34 * -0.382683432f, ti48 = br34 * -0.382683432f + bi34 * -0.923879533f;
	float ar49 = br27 + tr48, ai49 = bi27 + ti48, br49 = br27 - tr48, bi49 = bi27 - ti48;
	X[0] = ar35 * -0.0625f + ai35 * -0.0f;
	X[31] = ar35 * -0.0f - ai35 * -0.0625f;
	X[2] = ar37 * 0.0621990454f + ai37 * 0.00612607127f;
	X[29] = ar37 * 0.00612607127f - ai37 * 0.0621990454f;
	X[4] = ar39 * -0.06129908f + ai39 * -0.0121931451f;
	X[27] = ar39 * -0.0121931451f - ai39 * -0.06129908f;
	X[6] = ar41 * 0.059808771f + ai41 * 0.0181427923f;
	X[25] = ar41 * 0.0181427923f - ai41 * 0.059808771f;
	X[8] = ar43 * -0.0577424708f + ai43 * -0.0239177145f;
	X[23] = ar43 * -0.0239177145f - ai43 * -0.0577424708f;
	X[10] = ar45 * 0.055120079f + ai45 * 0.0294622961f;
	X[21] = ar45 * 0.0294622961f - ai45 * 0.055120079f;
	X[12] = ar47 * -0.0519668508f + ai47 * -0.0347231396f;
	X[19] = ar47 * -0.0347231396f - ai47 * -0.0519668508f;
	X[14] = ar49 * 0.0483131533f + ai49 * 0.0396495803f;
	X[17] = ar49 * 0.0396495803f - ai49 * 0.0483131533f;
	X[16] = br35 * -0.0441941738f + bi35 * -0.0441941738f;
	X[15] = br35 * -0.0441941738f - bi35 * -0.0441941738f;
	X[18] = br37 * 0.0396495803f + bi37 * 0.0483131533f;
	X[13] = br37 * 0.0483131533f - bi37 * 0.0396495803f;
	X[20] = br39 * -0.0347231396f + bi39 * -0.0519668508f;
	X[11] = br39 * -0.0519668508f - bi39 * -0.0347231396f;
	X[22] = br41 * 0.0294622961f + bi41 * 0.055120079f;
	X[9] = br41 * 0.055120079f - bi41 * 0.0294622961f;
	X[24] = br43 * -0.0239177145f + bi43 * -0.0577424708f;
	X[7] = br43 * -0.0577424708f - bi43 * -0.0239177145f;
	X[26] = br45 * 0.0181427923f + bi45 * 0.059808771f;
	X[5] = br45 * 0.059808771f - bi45 * 0.0181427923f;
	X[28] = br47 * -0.0121931451f + bi47 * -0.06129908f;
	X[3] = br47 * -0.06129908f - bi47 * -0.0121931451f;
	X[30] = br49 * 0.00612607127f + bi49 * 0.0621990454f;
	X[1] = br49 * 0.0621990454f - bi49 * 0.00612607127f;
}

#ifdef GEKKO
/* fctiw rounds to nearest and saturates at the int32 limits by itself */
static inline void qmf_store(int32_t *dst, float v)
{
	double t;
	__asm__ ("fctiw %0,%1" : "=f"(t) : "f"(v));
	__asm__ ("stfiwx %1,0,%2" : "=m"(*dst) : "f"(t), "b"(dst));
}

/* a[0..3] = the 8-tap sums for four neighbouring phases: two at a time in paired singles (GQR0 is plain
 * float), four running sums so the multiply-adds don't wait on each other; h, w and a 8-byte aligned */
#define PS_TAP(j, acc0, acc1) \
	"psq_l 4," #j "*256(%0),0,0\n\t" "psq_l 5," #j "*256(%1),0,0\n\t" \
	"psq_l 6," #j "*256+8(%0),0,0\n\t" "psq_l 7," #j "*256+8(%1),0,0\n\t" \
	"ps_madd " #acc0 ",4,5," #acc0 "\n\t" "ps_madd " #acc1 ",6,7," #acc1 "\n\t"
static inline void win4(const float *h, const float *w, float *a)
{
	__asm__ volatile (
		"psq_l 4,0(%0),0,0\n\t" "psq_l 5,0(%1),0,0\n\t"
		"psq_l 6,8(%0),0,0\n\t" "psq_l 7,8(%1),0,0\n\t"
		"ps_mul 0,4,5\n\t" "ps_mul 2,6,7\n\t"
		"psq_l 4,256(%0),0,0\n\t" "psq_l 5,256(%1),0,0\n\t"
		"psq_l 6,264(%0),0,0\n\t" "psq_l 7,264(%1),0,0\n\t"
		"ps_mul 1,4,5\n\t" "ps_mul 3,6,7\n\t"
		PS_TAP(2, 0, 2) PS_TAP(3, 1, 3) PS_TAP(4, 0, 2) PS_TAP(5, 1, 3) PS_TAP(6, 0, 2) PS_TAP(7, 1, 3)
		"ps_add 0,0,1\n\t" "ps_add 2,2,3\n\t"
		"psq_st 0,0(%2),0,0\n\t" "psq_st 2,8(%2),0,0"
		: : "b"(h), "b"(w), "b"(a) : "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6", "fr7", "memory");
}

/* sum h[i] w[i], i = 0..511: four running pair sums, started by the first products (an accumulator zeroed as
 * x - x would come out NaN if the register held an infinity or NaN) */
static inline float dot512(const float *h, const float *w)
{
	float r;
	int n = 63;
	__asm__ volatile (
		"psq_l 4,0(%1),0,0\n\t" "psq_l 5,0(%2),0,0\n\t" "psq_l 6,8(%1),0,0\n\t" "psq_l 7,8(%2),0,0\n\t"
		"ps_mul 0,4,5\n\t" "ps_mul 1,6,7\n\t"
		"psq_l 4,16(%1),0,0\n\t" "psq_l 5,16(%2),0,0\n\t" "psq_l 6,24(%1),0,0\n\t" "psq_l 7,24(%2),0,0\n\t"
		"ps_mul 2,4,5\n\t" "ps_mul 3,6,7\n\t"
		"addi %1,%1,32\n\t" "addi %2,%2,32\n\t"
		"mtctr %3\n"
		"1:\n\t"
		"psq_l 4,0(%1),0,0\n\t" "psq_l 5,0(%2),0,0\n\t" "psq_l 6,8(%1),0,0\n\t" "psq_l 7,8(%2),0,0\n\t"
		"ps_madd 0,4,5,0\n\t" "ps_madd 1,6,7,1\n\t"
		"psq_l 4,16(%1),0,0\n\t" "psq_l 5,16(%2),0,0\n\t" "psq_l 6,24(%1),0,0\n\t" "psq_l 7,24(%2),0,0\n\t"
		"addi %1,%1,32\n\t" "addi %2,%2,32\n\t"
		"ps_madd 2,4,5,2\n\t" "ps_madd 3,6,7,3\n\t"
		"bdnz 1b\n\t"
		"ps_add 0,0,1\n\t" "ps_add 2,2,3\n\t" "ps_add 0,0,2\n\t"
		"ps_sum0 %0,0,0,0"
		: "=f"(r), "+b"(h), "+b"(w) : "r"(n) : "fr0", "fr1", "fr2", "fr3", "fr4", "fr5", "fr6", "fr7", "ctr", "memory");
	return r;
}
/* the larger of a and b, b >= 0 */
static inline float fmax_pos(float a, float b)
{
	float r;
	__asm__ ("fsel %0,%1,%2,%3" : "=f"(r) : "f"(a - b), "f"(a), "f"(b));
	return r;
}
#else
static inline float fmax_pos(float a, float b)
{
	return a > b ? a : b;
}

static inline void qmf_store(int32_t *dst, float v)
{
	if (v >= 2147483520.0f) *dst = 2147483647;
	else if (v <= -2147483648.0f) *dst = -2147483647 - 1;
	else *dst = (int32_t)lrintf(v);
}

static inline void win4(const float *h, const float *w, float *a)
{
	int k;
	for (k = 0; k < 4; k++) {
		const float *hp = h + k, *wp = w + k;
		float s0 = hp[0] * wp[0] + hp[64] * wp[64];
		float s1 = hp[128] * wp[128] + hp[192] * wp[192];
		s0 += hp[256] * wp[256] + hp[320] * wp[320];
		s1 += hp[384] * wp[384] + hp[448] * wp[448];
		a[k] = s0 + s1;
	}
}

static inline float dot512(const float *h, const float *w)
{
	float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
	int i;
	for (i = 0; i < 512; i += 4) {
		s0 += h[i] * w[i]; s1 += h[i + 1] * w[i + 1];
		s2 += h[i + 2] * w[i + 2]; s3 += h[i + 3] * w[i + 3];
	}
	return (s0 + s1) + (s2 + s3);
}
#endif

static void dcaenc_subband_transform(dcaenc_context c, const int32_t *input)
{
	int ch, subs, i, k;
	(void)input;
	for (ch = 0; ch < c->fullband_channels; ch++) {
		const float *x = c->xf[ch];               /* the previous frame, then this one */
		float pk[32];
		for (k = 0; k < 32; k++)
			pk[k] = 0;
		for (subs = 0; subs < DCAENC_SUBBAND_SAMPLES; subs++) {
			const float *h = x + subs * 32;   /* the 512 samples this block sees, oldest first */
			float a[64] __attribute__((aligned(8))), r[32], X[32];
			for (k = 0; k < 64; k += 4)
				win4(h + k, qmf_win + k, a + k);
			/* m[n] = a[16+n] - a[15-n] (n < 16), a[n+16] + a[79-n] (n >= 16), taken reversed */
			for (i = 0; i < 16; i++) r[31 - i] = a[16 + i] - a[15 - i];
			for (i = 16; i < 32; i++) r[31 - i] = a[16 + i] + a[79 - i];
			dct4_32(r, X);
			for (k = 0; k < 32; k++) {
				qmf_store(&c->subband_samples[subs][k][ch], X[k]);
				pk[k] = fmax_pos(fabsf(X[k]), pk[k]);
			}
		}
		/* the peak of each band, as the integer samples' peak: rounding commutes with abs and max */
		for (k = 0; k < 32; k++) {
			int32_t m;
			qmf_store(&m, pk[k]);
			c->peak_cb[k][ch] = get_cb(m);
		}
	}
}

static void dcaenc_lfe_downsample(dcaenc_context c, const int32_t *input)
{
	int lfes;
	const float *x = c->xf[c->channels - 1];
	(void)input;
	for (lfes = 0; lfes < DCAENC_LFE_SAMPLES; lfes++)
		qmf_store(&c->downsampled_lfe[lfes], dot512(x + lfes * 64, lfe_win));
}

float *dcaenc_input_f32(dcaenc_context c, int ch)
{
	return &c->xf[ch][512];
}
#else
static void dcaenc_subband_transform(dcaenc_context c, const int32_t *input)
{
	int ch, subs, i, k, j;

	for (ch = 0; ch < c->fullband_channels; ch++) {
		/* History is copied because it is also needed for PSY */
		int32_t hist[512];
		int hist_start = 0;

		for (i = 0; i < 512; i++)
			hist[i] = c->pcm_history[i][ch];

		for (subs = 0; subs < DCAENC_SUBBAND_SAMPLES; subs++) {
			int32_t accum[64];
			int32_t resp;
			int band;

			/* Calculate the convolutions at once */
			for (i = 0; i < 64; i++)
				accum[i] = 0;

			for (k = 0, i = hist_start, j = 0;
			     i < 512; k = (k + 1) & 63, i++, j++)
				accum[k] += mulhi32(hist[i], c->band_interpolation[j]);
			for (i = 0; i < hist_start; k = (k + 1) & 63, i++, j++)
				accum[k] += mulhi32(hist[i], c->band_interpolation[j]);

			for (k = 16; k < 32; k++)
				accum[k] = accum[k] - accum[31 - k];
			for (k = 32; k < 48; k++)
				accum[k] = accum[k] + accum[95 - k];

			for (band = 0; band < 32; band++) {
				resp = 0;
				for (i = 16; i < 48; i++) {
					int s = (2 * band + 1) * (2 * (i + 16) + 1);
					resp += mulhi32(accum[i], cos_t(s << 3)) >> 3;
				}

				c->subband_samples[subs][band][ch] = ((band + 1) & 2) ?
					(-resp) : resp;
			}

			/* Copy in 32 new samples from input */
			for (i = 0; i < 32; i++)
				hist[i + hist_start] = *pcm_sample(c, input, subs * 32 + i, ch);

			hist_start = (hist_start + 32) & 511;
		}
	}
}

static void dcaenc_lfe_downsample(dcaenc_context c, const int32_t *input)
{
	/* FIXME: make 128x LFE downsampling possible */
	int i, j, lfes;

	int32_t hist[512];
	int32_t accum;
	int hist_start = 0;

	for (i = 0; i < 512; i++)
		hist[i] = c->pcm_history[i][c->channels - 1];

	for (lfes = 0; lfes < DCAENC_LFE_SAMPLES; lfes++) {
		/* Calculate the convolution */
		accum = 0;

		for (i = hist_start, j = 0; i < 512; i++, j++)
			accum += mulhi32(hist[i], lfe_fir_enc[j]);
		for (i = 0; i < hist_start; i++, j++)
			accum += mulhi32(hist[i], lfe_fir_enc[j]);

		c->downsampled_lfe[lfes] = accum;

		/* Copy in 64 new samples from input */
		for (i = 0; i < 64; i++)
			hist[i + hist_start] = *pcm_sample(c, input,
			                                   lfes * 64 + i, c->channels - 1);

		hist_start = (hist_start + 64) & 511;
	}
}
#endif

#ifndef DCAENC_FAST
typedef struct {
	int32_t re;
	int32_t im;
} cplx32;

static void fft(const int32_t in[2 * 256], cplx32 out[256])
{
	cplx32 buf[256], rin[256], rout[256];
	int i, j, k, l;

	/* do two transforms in parallel */
	for (i = 0; i < 256; i++) {
		/* Apply the Hann window */
		rin[i].re = mul32(in[2 * i], 0x3fffffff - (cos_t(8 * i + 2) >> 1));
		rin[i].im = mul32(in[2 * i + 1], 0x3fffffff - (cos_t(8 * i + 6) >> 1));
	}
	/* pre-rotation */
	for (i = 0; i < 256; i++) {
		buf[i].re = mul32(cos_t(4 * i + 2), rin[i].re)
			- mul32(sin_t(4 * i + 2), rin[i].im);
		buf[i].im = mul32(cos_t(4 * i + 2), rin[i].im)
			+ mul32(sin_t(4 * i + 2), rin[i].re);
	}

	for (j = 256, l = 1; j != 1; j >>= 1, l <<= 1)
		for (k = 0; k < 256; k += j)
			for (i = k; i < k + j / 2; i++) {
				cplx32 sum, diff;

				int t = 8 * l * i;

				sum.re = buf[i].re + buf[i + j / 2].re;
				sum.im = buf[i].im + buf[i + j / 2].im;

				diff.re = buf[i].re - buf[i + j / 2].re;
				diff.im = buf[i].im - buf[i + j / 2].im;

				buf[i].re = half32(sum.re);
				buf[i].im = half32(sum.im);

				buf[i + j / 2].re = mul32(diff.re, cos_t(t))
					- mul32(diff.im, sin_t(t));
				buf[i + j / 2].im = mul32(diff.im, cos_t(t))
					+ mul32(diff.re, sin_t(t));
			}
	/* post-rotation */
	for (i = 0; i < 256; i++) {
		int b = bitrev[i];
		rout[i].re = mul32(buf[b].re, cos_t(4 * i))
			- mul32(buf[b].im, sin_t(4 * i));
		rout[i].im = mul32(buf[b].im, cos_t(4 * i))
			+ mul32(buf[b].re, sin_t(4 * i));
	}

	for (i = 0; i < 256; i++) {
		/* separate the results of the two transforms */
		cplx32 o1, o2;

		o1.re = rout[i].re - rout[255 - i].re;
		o1.im = rout[i].im + rout[255 - i].im;

		o2.re = rout[i].im - rout[255 - i].im;
		o2.im = -rout[i].re - rout[255 - i].re;

		/* combine them into one long transform */
		out[i].re = mul32(o1.re + o2.re, cos_t(2 * i + 1))
			+ mul32(o1.im - o2.im, sin_t(2 * i + 1));
		out[i].im = mul32(o1.im + o2.im, cos_t(2 * i + 1))
			+ mul32(-o1.re + o2.re, sin_t(2 * i + 1));
	}
}

#endif

/* in: anything, result: between -2047 and 0 */
static int32_t get_cb(int32_t in)
{
	int i, res;
	res = 0;
	if (in < 0)
		in = -in;
	for (i = 1024; i > 0; i >>= 1) {
		if (cb_to_level[i + res] >= in)
			res += i;
	}
	return -res;
}

/* accepts any input, gives no guarantees about the range of the result,
   except that result >= a && result >= b */
static __attribute__((unused)) int32_t add_cb(int32_t a, int32_t b)
{
	if (a < b) {
		int32_t tmp = a;
		a = b;
		b = tmp;
	}
	if (a - b >= 256)
		return a;

	return a + cb_to_add[a - b];
}

#ifndef DCAENC_FAST
/* accepts anything, out_cb[i] can only grow */
static void adjust_jnd(int samplerate_index,
                       const int32_t in[512], int32_t out_cb[256])
{
	int i, j;
	int32_t power[256];
	cplx32 out[256];
	int32_t out_cb_unnorm[256];
	int32_t denom;
	const int32_t ca_cb = -1114;
	const int32_t cs_cb = 928;

	fft(in, out);

	for (j = 0; j < 256; j++) {
		power[j] = add_cb(get_cb(out[j].re), get_cb(out[j].im));
		out_cb_unnorm[j] = -2047;	/* and can only grow */
	}

	for (i = 0; i < AUBANDS; i++) {
		denom = ca_cb;	/* and can only grow */
		for (j = 0; j < 256; j++)
			denom = add_cb(denom, power[j] + auf[samplerate_index][i][j]);
		for (j = 0; j < 256; j++)
			out_cb_unnorm[j] = add_cb(out_cb_unnorm[j],
			                          -denom + auf[samplerate_index][i][j]);
	}

	for (j = 0; j < 256; j++)
		out_cb[j] = add_cb(out_cb[j], -out_cb_unnorm[j] - ca_cb - cs_cb);
}


typedef void (*walk_band_t)(dcaenc_context c, int band1, int band2, int f,
                            int32_t spectrum1, int32_t spectrum2, int channel,
                            int32_t * arg);

static void walk_band_low(dcaenc_context c, int band, int channel,
                          walk_band_t walk, int32_t * arg)
{
	int f;
	if (band == 0) {
		for (f = 0; f < 4; f++)
			walk(c, 0, 0, f, 0, -2047, channel, arg);
	} else {
		for (f = 0; f < 8; f++)
			walk(c, band, band - 1, 8 * band - 4 + f,
			     c->band_spectrum[7 - f], c->band_spectrum[f], channel, arg);
	}
}

static void walk_band_high(dcaenc_context c, int band, int channel,
                           walk_band_t walk, int32_t * arg)
{
	int f;
	if (band == 31) {
		for (f = 0; f < 4; f++)
			walk(c, 31, 31, 256 - 4 + f, 0, -2047, channel, arg);
	} else {
		for (f = 0; f < 8; f++)
			walk(c, band, band + 1, 8 * band + 4 + f,
			     c->band_spectrum[f], c->band_spectrum[7 - f], channel, arg);
	}
}

static void walk_whole_spectrum(dcaenc_context c, int channel,
                                walk_band_t walk, int32_t * arg)
{
	int band;
	for (band = 0; band < 32; band++)
		walk_band_low(c, band, channel, walk, arg);
	walk_band_high(c, 31, channel, walk, arg);
}

static void update_band_masking(dcaenc_context c, int band1, int band2,
							int f, int32_t spectrum1, int32_t spectrum2,
							int channel, int32_t * arg)
{
	int32_t value = c->eff_masking_curve_cb[f] - spectrum1;
	if (value < c->band_masking_cb[band1])
		c->band_masking_cb[band1] = value;
}

static void dcaenc_calc_masking(dcaenc_context c, const int32_t *input)
{
	int i, k, band, ch, ssf;
	int32_t data[512];

	for (i = 0; i < 256; i++)
		for (ssf = 0; ssf < DCAENC_SUBSUBFRAMES; ssf++)
			c->masking_curve_cb[ssf][i] = -2047;

	for (ssf = 0; ssf < DCAENC_SUBSUBFRAMES; ssf++)
		for (ch = 0; ch < c->fullband_channels; ch++) {
			for (i = 0, k = 128 + 256 * ssf; k < 512; i++, k++)
				data[i] = c->pcm_history[k][ch];
			for (k -= 512; i < 512; i++, k++)
				data[i] = *pcm_sample(c, input, k, ch);
			adjust_jnd(c->samplerate_index, data, c->masking_curve_cb[ssf]);
		}
	for (i = 0; i < 256; i++) {
		int32_t m = 2048;
		for (ssf = 0; ssf < DCAENC_SUBSUBFRAMES; ssf++)
			if (c->masking_curve_cb[ssf][i] < m)
				m = c->masking_curve_cb[ssf][i];
		c->eff_masking_curve_cb[i] = m;
	}
	
	for (band = 0; band < 32; band++) {
		c->band_masking_cb[band] = 2048;
		walk_band_low(c, band, 0, update_band_masking, NULL);
		walk_band_high(c, band, 0, update_band_masking, NULL);
	}
}

#endif

#ifdef DCAENC_FAST
#ifndef DCAENC_FAST_OFFSET
#define DCAENC_FAST_OFFSET 120
#endif
#ifndef DCAENC_FAST_SLOPE
#define DCAENC_FAST_SLOPE 150
#endif
/* The ear's threshold in each band at 48 kHz (dcaenc's full model on silence). */
static const int16_t ath_cb[32] = { -803, -840, -866, -903, -918, -904, -868, -836, -817, -805, -775, -769, -752, -750,
	-748, -729, -707, -686, -651, -601, -539, -473, -398, -307, -198, -68, 81, 250, 437, 643, 868, 1112 };

/* A light stand-in for the psychoacoustic model, for real-time use: each
 * band is masked by the threshold of hearing, or by the loudest band of any
 * channel nearby, a little below its peak and falling off steeply with
 * distance. A few hundred additions instead of ten 512-point FFTs. */
static void dcaenc_fast_masking(dcaenc_context c)
{
	/* each band is masked by the loudest band, less DCAENC_FAST_SLOPE per band of distance, less
	 * DCAENC_FAST_OFFSET (never below the threshold of hearing): the loudest neighbour is found with one
	 * pass up and one pass down instead of comparing every pair of bands */
	int32_t loud[32], up[32], run;
	int band, ch;
	for (band = 0; band < 32; band++) {
		int32_t m = -2047;
		for (ch = 0; ch < c->fullband_channels; ch++)
			if (c->peak_cb[band][ch] > m)
				m = c->peak_cb[band][ch];
		loud[band] = m;
	}
	run = -1000000;
	for (band = 0; band < 32; band++) {
		run -= DCAENC_FAST_SLOPE;
		if (loud[band] > run)
			run = loud[band];
		up[band] = run;
	}
	run = -1000000;
	for (band = 31; band >= 0; band--) {
		int32_t v;
		run -= DCAENC_FAST_SLOPE;
		if (loud[band] > run)
			run = loud[band];
		v = (run > up[band] ? run : up[band]) - DCAENC_FAST_OFFSET;
		c->band_masking_cb[band] = v > ath_cb[band] ? v : ath_cb[band];
	}
}
#endif

static void dcaenc_find_peaks(dcaenc_context c)
{
#ifndef DCAENC_FLOAT_QMF   /* there the full-band peaks come from the filter bank */
	int band, ch;

	for (band = 0; band < 32; band++)
		for (ch = 0; ch < c->fullband_channels; ch++) {
			int sample;
			int32_t m = 0;
			for (sample = 0; sample < DCAENC_SUBBAND_SAMPLES; sample++) {
				int32_t s = abs(c->subband_samples[sample][band][ch]);
				if (m < s)
					m = s;
			}
			c->peak_cb[band][ch] = get_cb(m);
		}
#endif

	if (c->flags & DCAENC_FLAG_LFE) {
		int sample;
		int32_t m = 0;
		for (sample = 0; sample < DCAENC_LFE_SAMPLES; sample++)
			if (m < abs(c->downsampled_lfe[sample]))
				m = abs(c->downsampled_lfe[sample]);
		c->lfe_peak_cb = get_cb(m);
	}
}

static const int snr_fudge = 128;
static const int USED_1ABITS = 1;
static const int USED_NABITS = 2;
static const int USED_26ABITS = 4;

/* the step for each signal-to-mask ratio from 0 to 1311 centibels (below: 1, above: 26), before the cap */
#define snr_abits (c->snr_abits)

static void snr_abits_init(dcaenc_context c)
{
	int snr;
	for (snr = 0; snr < 1312; snr++)
		snr_abits[snr] = snr >= 222 ? 8 + mul32(snr - 222, 69000000) : 2 + mul32(snr, 106000000);
}

static int init_quantization_noise(dcaenc_context c, int noise)
{
	int i, n = 32 * c->fullband_channels;
	int ret = 0;
	int bits = 132 + 493 * c->fullband_channels;
	if (c->flags & DCAENC_FLAG_LFE)
		bits += 72;

	if (c->flags & DCAENC_FLAG_IEC_WRAP)
		bits += (c->flags & DCAENC_FLAG_28BIT) ? 56 : 64;

	/* attempt to guess the bit distribution based on the prevoius frame; i = channel * 32 + band, the
	 * order the flags below depend on */
	for (i = 0; i < n; i++) {
		int snr_cb = c->snr_base[i] - noise, ab;
		if (snr_cb >= 1312) {
			ab = 26;
			ret |= USED_26ABITS;
		} else if (snr_cb >= 0) {
			ab = snr_abits[snr_cb];
			ret |= USED_NABITS;
		} else {
			ab = 1;
			ret |= USED_1ABITS;
		}
		/* cap the step (see DCAENC_MAX_ABITS); a capped band counts as full */
		if (ab >= DCAENC_MAX_ABITS) {
			ab = DCAENC_MAX_ABITS;
			ret = (ret & ~USED_NABITS) | USED_26ABITS;
		}
		c->abits[i & 31][i >> 5] = ab;
		bits += bit_consumption[ab];
	}
	c->consumed_bits = bits;
	return ret;
}

static void dcaenc_assign_bits(dcaenc_context c)
{
	/* Find the bounds where the binary search should work */
	int low, high, down;
	int used_abits = 0;
	int ch, band;
	for (ch = 0; ch < c->fullband_channels; ch++)
		for (band = 0; band < 32; band++)
			c->snr_base[ch * 32 + band] = c->peak_cb[band][ch] - c->band_masking_cb[band];
	init_quantization_noise(c, c->worst_quantization_noise);
	low = high = c->worst_quantization_noise;
	if (c->consumed_bits > c->frame_bits) {
		while (c->consumed_bits > c->frame_bits) {
			assert(("Too low bitrate should have been rejected in dcaenc_create", used_abits != USED_1ABITS));
			low = high;
			high += snr_fudge;
			used_abits = init_quantization_noise(c, high);
		}
	} else {
		int rounds = 0;
		while (c->consumed_bits <= c->frame_bits) {
			high = low;
			if (used_abits == USED_26ABITS || ++rounds > 400)
				goto out; /* The requested bitrate is too high, pad with zeros */
			low -= snr_fudge;
			used_abits = init_quantization_noise(c, low);
		}
	}

	/* Now do a binary search between low and high to see what fits */
	for (down = snr_fudge >> 1; down; down >>= 1) {
		init_quantization_noise(c, high - down);
		if (c->consumed_bits <= c->frame_bits)
			high -= down;
	}
	init_quantization_noise(c, high);
out:
	c->worst_quantization_noise = high;
	if (high > c->worst_noise_ever)
		c->worst_noise_ever = high;
}

#ifndef DCAENC_FLOAT_QMF
static void dcaenc_shift_history(dcaenc_context c, const int32_t *input)
{
	int k, ch;

	for (k = 0; k < 512; k++)
		for (ch = 0; ch < c->channels; ch++)
			c->pcm_history[k][ch] = *pcm_sample(c, input, k, ch);
}
#endif

static void bitstream_init(dcaenc_context c, uint8_t *output)
{
	c->word = 0;
	c->wbits = 0;
	c->output = output;
	c->wrote = 0;
}

static void bitstream_put_any(dcaenc_context c, uint32_t bits, int nbits);
/* the usual case (32-bit words) on its own: inlined where the samples are written, a call elsewhere */
static inline __attribute__((always_inline)) void bitstream_put_fast(dcaenc_context c, uint32_t bits, int nbits)
{
	int wb;
	if (c->flags & DCAENC_FLAG_28BIT) {
		bitstream_put_any(c, bits, nbits);
		return;
	}
	c->wrote += nbits;
	bits &= ~(0xffffffff << nbits);
	wb = c->wbits + nbits;
	if (wb >= 32) {
		uint32_t w = c->word | (bits >> (wb - 32));
		uint8_t *o = c->output;
		if (c->flags & DCAENC_FLAG_BIGENDIAN) {
			o[0] = w >> 24; o[1] = w >> 16; o[2] = w >> 8; o[3] = w;
		} else {
			o[0] = w >> 16; o[1] = w >> 24; o[2] = w; o[3] = w >> 8;
		}
		c->output = o + 4;
		c->wbits = wb - 32;
		c->word = c->wbits ? bits << (32 - c->wbits) : 0;
	} else {
		c->word |= bits << (32 - wb);
		c->wbits = wb;
	}
}

static __attribute__((noinline)) void bitstream_put(dcaenc_context c, uint32_t bits, int nbits)
{
	bitstream_put_fast(c, bits, nbits);
}

static void bitstream_put_any(dcaenc_context c, uint32_t bits, int nbits)
{
	int max_bits = (c->flags & DCAENC_FLAG_28BIT) ? 28 : 32;
	assert(bits < (1 << nbits));
	c->wrote += nbits;
	bits &= ~(0xffffffff << nbits);
	if (nbits + c->wbits >= max_bits) {
		uint8_t b1, b2, b3, b4;
		c->word |= bits >> (nbits + c->wbits - max_bits);
		if (c->flags & DCAENC_FLAG_28BIT) {
			b1 = (c->word >> 22) & 0x3f;
			if (b1 & 0x20)
				b1 |= 0xc0;
			b2 = (c->word >> 14) & 0xff;
			b3 = (c->word >> 8) & 0x3f;
			if (b3 & 0x20)
				b3 |= 0xc0;
			b4 = (c->word) & 0xff;
		} else {
			b1 = (c->word >> 24) & 0xff;
			b2 = (c->word >> 16) & 0xff;
			b3 = (c->word >> 8) & 0xff;
			b4 = (c->word) & 0xff;
		}
		if (c->flags & DCAENC_FLAG_BIGENDIAN) {
			*(c->output++) = b1;
			*(c->output++) = b2;
			*(c->output++) = b3;
			*(c->output++) = b4;
		} else {
			*(c->output++) = b2;
			*(c->output++) = b1;
			*(c->output++) = b4;
			*(c->output++) = b3;
		}
		c->wbits = nbits + c->wbits - max_bits;
		if (c->wbits)
			c->word = (bits << (32 - c->wbits)) >> (32 - max_bits);
		else
			c->word = 0;
	} else {
		c->word |= bits << (max_bits - nbits - c->wbits);
		c->wbits += nbits;
	}
}

static void bitstream_flush(dcaenc_context c)
{
	int max_bits = (c->flags & DCAENC_FLAG_28BIT) ? 28 : 32;
	bitstream_put(c, 0, max_bits - 1);
}

static int32_t dcaenc_quantize_value(int32_t value, softfloat quant)
{
	int32_t offset = 1 << (quant.e - 1);
	value = mul32(value, quant.m) + offset;
	value = value >> quant.e;
	return value;
}

#define SCALE_FIT_ABITS (DCAENC_MAX_ABITS > 11 ? DCAENC_MAX_ABITS : 11)
/* scale_fit[abits][n]: the loudest peak (in centibels, -2047..0) whose quantized value still fits the step
 * with scale factor n, or -32768 if n is never usable. Built once by testing as the search below used to
 * test each candidate (a 64-bit multiply each); the search then only compares. */
#define scale_fit (c->scale_fit)

static int scale_fits(int32_t peak_cb, int abits, int n)
{
	softfloat q;
	if (scalefactor_inv[n].e + stepsize_inv[abits].e <= 17)
		return 0;
	q.m = mul32(scalefactor_inv[n].m, stepsize_inv[abits].m);
	q.e = scalefactor_inv[n].e + stepsize_inv[abits].e - 17;
	return (quant_levels[abits] - 1) / 2 >= dcaenc_quantize_value(cb_to_level[-peak_cb], q);
}

static void scale_fit_init(dcaenc_context c)
{
	int abits, n;
	for (abits = 1; abits <= SCALE_FIT_ABITS; abits++)
		for (n = 0; n < 128; n++) {
			int lo = -2047, hi = 0;
			if (!scale_fits(lo, abits, n)) {
				scale_fit[abits][n] = -32768;
				continue;
			}
			while (lo < hi) {   /* the largest peak that fits: louder peaks quantize to larger values */
				int mid = (lo + hi + 1) >> 1;
				if (scale_fits(mid, abits, n))
					lo = mid;
				else
					hi = mid - 1;
			}
			scale_fit[abits][n] = lo;
		}
}

static int dcaenc_calc_one_scale(dcaenc_context c, int32_t peak_cb, int abits, softfloat *quant)
{
	int our_nscale, try_remove;
	const int16_t *fit = scale_fit[abits];

	assert(peak_cb <= 0);
	assert(peak_cb >= -2047);

	our_nscale = 127;
	for (try_remove = 64; try_remove > 0; try_remove >>= 1)
		if (peak_cb <= fit[our_nscale - try_remove])
			our_nscale -= try_remove;
	if (our_nscale >= 125)
		our_nscale = 124;
	quant->m = mul32(scalefactor_inv[our_nscale].m, stepsize_inv[abits].m);
	quant->e = scalefactor_inv[our_nscale].e + stepsize_inv[abits].e - 17;
	assert((quant_levels[abits] - 1) / 2 >= dcaenc_quantize_value(cb_to_level[-peak_cb], *quant));
	return our_nscale;
}

static void dcaenc_calc_scales(dcaenc_context c)
{
	int band, ch;

	for (band = 0; band < 32; band++)
		for (ch = 0; ch < c->fullband_channels; ch++)
			c->nscale[band][ch] = dcaenc_calc_one_scale(c, c->peak_cb[band][ch], c->abits[band][ch], &c->quant[band][ch]);

	if (c->flags & DCAENC_FLAG_LFE)
		c->lfe_nscale = dcaenc_calc_one_scale(c, c->lfe_peak_cb, 11, &c->lfe_quant);
}

static void dcaenc_quantize_all(dcaenc_context c)
{
	int sample, band, ch;
	for (band = 0; band < 32; band++)
		for (ch = 0; ch < c->fullband_channels; ch++) {
			softfloat q = c->quant[band][ch];
			int32_t offset = 1 << (q.e - 1);
			for (sample = 0; sample < DCAENC_SUBBAND_SAMPLES; sample++)
				c->quantized_samples[sample][band][ch] =
					(mul32(c->subband_samples[sample][band][ch], q.m) + offset) >> q.e;
		}
}

static void put_frame_header(dcaenc_context c, int normal)
{
	/* SYNC */
	bitstream_put(c, 0x7ffe, 16);	//16
	bitstream_put(c, 0x8001, 16);	//32

	/* Frame type */
	bitstream_put(c, normal, 1);	//33

	/* Deficit sample count: none */
	bitstream_put(c, 31, 5);	//38

	/* CRC is not present */
	bitstream_put(c, 0, 1);	//39

	/* Number of PCM sample blocks: 16 */
	bitstream_put(c, 15, 7);	//46

	/* Primary frame byte size */
	bitstream_put(c, c->frame_bits / 8 - 1, 14);	//60

	/* Audio channel arrangement */
	bitstream_put(c, c->channel_config, 6);	//66

	/* Core audio sampling frequency */
	bitstream_put(c, bitstream_sfreq[c->samplerate_index], 4);	//70

	/* Transmission bit rate */
	bitstream_put(c, c->bitrate_index, 5);	//75

	/* Embedded down mix: disabled */
	bitstream_put(c, 0, 1);	//76

	/* Embedded dynamic range flag: not present */
	bitstream_put(c, 0, 1);	//77

	/* Embedded time stamp flag: not present */
	bitstream_put(c, 0, 1);	//78

	/* Auxiliary data flag: not present */
	bitstream_put(c, 0, 1);	//79

	/* HDCD source: no */
	bitstream_put(c, 0, 1);	//80

	/* Extension audio ID: N/A */
	bitstream_put(c, 0, 3);	//83

	/* Extended audio data: not present */
	bitstream_put(c, 0, 1);	//84

	/* Audio sync word insertion flag: after each sub-frame */
	bitstream_put(c, 0, 1);	//85

	/* Low frequency effects flag: not present or 64x subsampling */
	bitstream_put(c, (c->flags & DCAENC_FLAG_LFE) ? 2 : 0, 2);	//87

	/* Predictor history switch flag: on */
	bitstream_put(c, 1, 1);	//88

	/* No CRC */
	/* Multirate interpolator switch */
	bitstream_put(c, (c->flags & DCAENC_FLAG_PERFECT_QMF) ? 1 : 0, 1);	//89

	/* Encoder software revision: 7 */
	bitstream_put(c, 7, 4);	//93

	/* Copy history: 0 */
	bitstream_put(c, 0, 2);	//95

	/* Source PCM resolution: 16 bits (even though the library accepts only 32-bit samples), not DTS ES */
	bitstream_put(c, 0, 3);	//98

	/* Front sum/difference coding: no */
	bitstream_put(c, 0, 1);	//99

	/* Surrounds sum/difference coding: no */
	bitstream_put(c, 0, 1);	//100

	/* Dialog normalization: 0 dB */
	bitstream_put(c, 0, 4);	//104
}

static void put_primary_audio_header(dcaenc_context c)
{
	int ch;
	/* Number of subframes: 1 */
	bitstream_put(c, 0, 4);	//108

	/* Number of primary audio channels */
	bitstream_put(c, c->fullband_channels - 1, 3);	//111

	/* Subband activity count: 32 in each channel */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 30, 5);	//111 + 5 * c

	/* High frequency VQ start subband: 32 (i.e., no VQ) */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 31, 5);	// 111 + 10 * c

	/* Joint intensity coding index: 0 */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 0, 3);	// 111 + 13 * c

	/* Transient mode codebook: A4 (arbitrary) */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 0, 2);	// 111 + 15 * c

	/* Scale factor code book: 7 bit linear, 7-bit sqrt table (for each channel) */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 6, 3);	// 111 + 18 * c

	/* Bit allocation quantizer select: linear 5-bit */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 6, 3);	// 111 + 21 * c

	/* Quantization index codebook select: dummy data
	   to avoid transmission of scale factor adjustment */
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 1, 1);	// 111 + 22 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 3, 2);	// 111 + 24 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 3, 2);	// 111 + 26 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 3, 2);	// 111 + 28 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 3, 2);	// 111 + 30 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 7, 3);	// 111 + 33 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 7, 3);	// 111 + 36 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 7, 3);	// 111 + 39 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 7, 3);	// 111 + 42 * c
	for (ch = 0; ch < c->fullband_channels; ch++)
		bitstream_put(c, 7, 3);	// 111 + 45 * c

	/* Scale factor adjustment index: not transmitted */
	/* Audio header CRC check word: not transmitted */
}

static void put_subframe_samples(dcaenc_context c, int ss, int band, int ch)
{
	if (c->abits[band][ch] <= 7) {
		int sum, i, j;
		for (i = 0; i < 8; i += 4) {
			sum = 0;
			for (j = 3; j >= 0; j--) {
				sum *= quant_levels[c->abits[band][ch]];
				sum += c->quantized_samples[ss * 8 + i + j][band][ch];
				sum += (quant_levels[c->abits[band][ch]] - 1) / 2;
			}
			bitstream_put_fast(c, sum, bit_consumption[c->abits[band][ch]] / 4);
		}
	} else {
		/* as many samples per write as fit in 31 bits: the same bits as one write each */
		int i = 0, j;
		int bits = bit_consumption[c->abits[band][ch]] / 16;
		int per = 31 / bits;
		int32_t mask = (1 << bits) - 1;
		while (i < 8) {
			int k = 8 - i < per ? 8 - i : per;
			uint32_t w = 0;
			for (j = 0; j < k; j++)
				w = (w << bits) | (c->quantized_samples[ss * 8 + i + j][band][ch] & mask);
			bitstream_put_fast(c, w, bits * k);
			i += k;
		}
	}
}

/* n zero bits, up to 31 at a time */
static void put_zeros(dcaenc_context c, int n)
{
	while (n > 0) {
		int k = n < 31 ? n : 31;
		bitstream_put(c, 0, k);
		n -= k;
	}
}

static void put_subframe(dcaenc_context c)
{
	int ch, band, ss;

	/* Subsubframe count: 2 */
	bitstream_put(c, 1, 2);	// 113 + 45 * c

	/* Partial subsubframe sample count: dummy */
	bitstream_put(c, 0, 3);	// 116 + 45 * c

	/* Prediction mode: no ADPCM, in each channel and subband */
	put_zeros(c, 32 * c->fullband_channels);	// 116 + 77 * c

	/* Prediction VQ addres: not transmitted */
	/* Bit allocation index for each channel and subband */
	for (ch = 0; ch < c->fullband_channels; ch++)
		for (band = 0; band < 32; band++)
			bitstream_put(c, c->abits[band][ch], 5);	// 116 + 237 * c

	/* Transition mode: none for each channel and subband */
	put_zeros(c, 32 * c->fullband_channels);	/* according to Huffman codebook A4 */// 116 + 269 * c

	/* Scale factors */
	for (ch = 0; ch < c->fullband_channels; ch++)
		for (band = 0; band < 32; band++)
			bitstream_put(c, c->nscale[band][ch], 7);	// 116 + 493 * c

	/* Joint subband scale factor codebook select: not transmitted */
	/* Scale factors for joint subband coding: not transmitted */
	/* Stereo down-mix coefficients: not transmitted */
	/* Dynamic range coefficient: not transmitted */
	/* Side information CRC check word: not transmitted */
	/* VQ encoded high frequency subbands: not transmitted */
	/* LFE data: 8 samples and scalefactor */
	if (c->flags & DCAENC_FLAG_LFE) {
		for (ss = 0; ss < DCAENC_LFE_SAMPLES; ss++)
			bitstream_put(c, dcaenc_quantize_value(c->downsampled_lfe[ss], c->lfe_quant) & 0xff, 8);
		bitstream_put(c, c->lfe_nscale, 8);
	}
	/* Audio data: 2 subsubframes */
	for (ss = 0; ss < 2; ss++)
		for (ch = 0; ch < c->fullband_channels; ch++)
			for (band = 0; band < 32; band++)
				put_subframe_samples(c, ss, band, ch);
	/* DSYNC */
	bitstream_put(c, 0xffff, 16);
}

static __attribute__((unused)) void dump_bits(dcaenc_context c)
{
	int band, ch;
	printf("bits:");
	for (band = 0; band < 32; band++) {
		printf("(");
		for (ch = 0; ch < c->fullband_channels; ch++) {
			printf("%02d", c->abits[band][ch]);
			if (ch < c->fullband_channels - 1)
				printf(" ");
		}
		printf(")");
	}
	printf("\n");
}

static __attribute__((unused)) void dump_masking_curve(dcaenc_context c)
{
	int f;
	
	printf("\nWorst noise: %d (%d)\n", c->worst_quantization_noise, c->worst_noise_ever);
	printf("masking curve: ");
	for (f = 0; f < 256; f++)
		printf(" %d", c->eff_masking_curve_cb[f]);
	printf("\n");
}

static int dcaenc_convert_frame(dcaenc_context c, const int32_t *input, uint8_t *output, int normal)
{
	int i;

	int l = dcaenc_output_size(c);
	for (i = 0; i < l; i++)
		output[i] = 0;

	if (c->flags & DCAENC_FLAG_IEC_WRAP) {
		if (c->flags & DCAENC_FLAG_BIGENDIAN) {
			*(output++) = 0xf8; *(output++) = 0x72;
			*(output++) = 0x4e; *(output++) = 0x1f;
			*(output++) = 0x00; *(output++) = 0x0b;
			*(output++) = c->frame_bits >> 8;
			*(output++) = c->frame_bits & 0xff;
		} else {
			*(output++) = 0x72; *(output++) = 0xf8;
			*(output++) = 0x1f; *(output++) = 0x4e;
			*(output++) = 0x0b; *(output++) = 0x00;
			*(output++) = c->frame_bits & 0xff;
			*(output++) = c->frame_bits >> 8;
		}
	}

	bitstream_init(c, output);
#ifdef DCAENC_FLOAT_QMF
	if (input) {   /* the integer interface: into the float planes */
		int ch, k;
		for (ch = 0; ch < c->channels; ch++)
			for (k = 0; k < 512; k++)
				c->xf[ch][512 + k] = (float)*pcm_sample(c, input, k, ch) * (1.0f / 2147483648.0f);
	}
#endif
	dcaenc_subband_transform(c, input);
	if (c->flags & DCAENC_FLAG_LFE)
		dcaenc_lfe_downsample(c, input);
#ifdef DCAENC_FAST
	dcaenc_find_peaks(c);
	dcaenc_fast_masking(c);
#else
	dcaenc_calc_masking(c, input);
	dcaenc_find_peaks(c);
#endif

	dcaenc_assign_bits(c);
	dcaenc_calc_scales(c);
	dcaenc_quantize_all(c);


#ifdef DCAENC_FLOAT_QMF
	{
		int ch;
		for (ch = 0; ch < c->channels; ch++)
			memcpy(c->xf[ch], c->xf[ch] + 512, 512 * sizeof(float));
	}
#else
	dcaenc_shift_history(c, input);
#endif
	put_frame_header(c, normal);
	put_primary_audio_header(c);
	put_subframe(c);
	bitstream_flush(c);

	/* FIXME: this will be invalid for VBR. We should return the actual
	 * number of bytes that we wrote.
	 */
	// dump_bits(c);
	return dcaenc_output_size(c);
}

int dcaenc_convert_s32(dcaenc_context c, const int32_t *input, uint8_t *output)
{
	return dcaenc_convert_frame(c, input, output, 1);
}

#ifdef DCAENC_FLOAT_QMF
int dcaenc_convert_f32(dcaenc_context c, uint8_t *output)
{
	return dcaenc_convert_frame(c, NULL, output, 1);
}
#endif

#ifdef DCAENC_FLOAT_QMF
int dcaenc_destroy(dcaenc_context c, uint8_t *output)
{
	int retval = 0, ch;
	if (output) {
		for (ch = 0; ch < c->channels; ch++)
			memset(c->xf[ch] + 512, 0, 512 * sizeof(float));
		retval = dcaenc_convert_frame(c, NULL, output, 0);
	}
#else
static int32_t zero[1024 * DCAENC_MAX_CHANNELS];

int dcaenc_destroy(dcaenc_context c, uint8_t *output)
{
	int retval = output ? dcaenc_convert_frame(c, zero, output, 0) : 0;
#endif
	free(c);
	return retval;
}
