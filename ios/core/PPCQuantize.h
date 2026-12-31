// Conversion between floats and scaled integers for paired single loads and stores (psq_l, psq_st).
// Replaces the version in PPCInterpreterHelper.h, whose scale tables are rounded to 6 decimals and which stores negative values as zero on ARM.
#pragma once

// powers of two, the scale is a signed 6 bit exponent
const static float LD_SCALE[] = {
0x1p0f, 0x1p-1f, 0x1p-2f, 0x1p-3f, 0x1p-4f, 0x1p-5f, 0x1p-6f, 0x1p-7f,
0x1p-8f, 0x1p-9f, 0x1p-10f, 0x1p-11f, 0x1p-12f, 0x1p-13f, 0x1p-14f, 0x1p-15f,
0x1p-16f, 0x1p-17f, 0x1p-18f, 0x1p-19f, 0x1p-20f, 0x1p-21f, 0x1p-22f, 0x1p-23f,
0x1p-24f, 0x1p-25f, 0x1p-26f, 0x1p-27f, 0x1p-28f, 0x1p-29f, 0x1p-30f, 0x1p-31f,
0x1p32f, 0x1p31f, 0x1p30f, 0x1p29f, 0x1p28f, 0x1p27f, 0x1p26f, 0x1p25f,
0x1p24f, 0x1p23f, 0x1p22f, 0x1p21f, 0x1p20f, 0x1p19f, 0x1p18f, 0x1p17f,
0x1p16f, 0x1p15f, 0x1p14f, 0x1p13f, 0x1p12f, 0x1p11f, 0x1p10f, 0x1p9f,
0x1p8f, 0x1p7f, 0x1p6f, 0x1p5f, 0x1p4f, 0x1p3f, 0x1p2f, 0x1p1f };

const static float ST_SCALE[] = {
0x1p0f, 0x1p1f, 0x1p2f, 0x1p3f, 0x1p4f, 0x1p5f, 0x1p6f, 0x1p7f,
0x1p8f, 0x1p9f, 0x1p10f, 0x1p11f, 0x1p12f, 0x1p13f, 0x1p14f, 0x1p15f,
0x1p16f, 0x1p17f, 0x1p18f, 0x1p19f, 0x1p20f, 0x1p21f, 0x1p22f, 0x1p23f,
0x1p24f, 0x1p25f, 0x1p26f, 0x1p27f, 0x1p28f, 0x1p29f, 0x1p30f, 0x1p31f,
0x1p-32f, 0x1p-31f, 0x1p-30f, 0x1p-29f, 0x1p-28f, 0x1p-27f, 0x1p-26f, 0x1p-25f,
0x1p-24f, 0x1p-23f, 0x1p-22f, 0x1p-21f, 0x1p-20f, 0x1p-19f, 0x1p-18f, 0x1p-17f,
0x1p-16f, 0x1p-15f, 0x1p-14f, 0x1p-13f, 0x1p-12f, 0x1p-11f, 0x1p-10f, 0x1p-9f,
0x1p-8f, 0x1p-7f, 0x1p-6f, 0x1p-5f, 0x1p-4f, 0x1p-3f, 0x1p-2f, 0x1p-1f };

static float dequantize(uint32 data, sint32 type, uint8 scale)
{
	float f;
	switch (type)
	{
	case 4: // u8
		f = (float)(uint8)data; 
		f *= LD_SCALE[scale];
		break;
	case 5: // u16
		f = (float)(uint16)data; 
		f *= LD_SCALE[scale];
		break;
	case 6: // s8
		f = (float)(sint8)data;
		f *= LD_SCALE[scale];
		break;
	case 7: // float
		f = (float)(sint16)data;
		f *= LD_SCALE[scale];
		break;
	case 0:
	default:
		f = *((float *)&data);
		// scale does not apply when loading floats
		break;
	}
	return f;
}

static uint32 quantize(float data, sint32 type, uint8 scale)
{
	uint32 val;

	switch (type)
	{
	case 4: // u8
		data *= ST_SCALE[scale];
		if (data < 0) data = 0;
		if (data > 255) data = 255;
		val = (uint8)(uint32)data; 
		break;
	case 5: // u16
		data *= ST_SCALE[scale];
		if (data < 0) data = 0;
		if (data > 65535) data = 65535;
		val = (uint16)(uint32)data; 
		break;
	case 6: // s8
		data *= ST_SCALE[scale];
		if (data < -128) data = -128;
		if (data > 127) data = 127;
		val = (sint8)(sint32)data; // converting negative floats to unsigned is undefined and gives zero on ARM
		break;
	case 7: // s16
		data *= ST_SCALE[scale];
		if (data < -32768) data = -32768;
		if (data > 32767) data = 32767;
		val = (sint16)(sint32)data;
		break;
	case 0: // float
	default: 
		// scale does not apply when storing floats
		*((float*)&val) = data; 
		break;
	}
	return val;
}
