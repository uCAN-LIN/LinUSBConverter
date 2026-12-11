/*
 * open_lin_data_layer_tests.cpp
 *
 * Protected ID (parity) and checksum against an independent implementation of the LIN 2.x rules.
 */

#include "catch.hpp"

extern "C"{
#include "open_lin_cfg.h"
#include "open_lin_types.h"
#include "open_lin_data_layer.h"
}

/* LIN 2.x: P0 = ID0 ^ ID1 ^ ID2 ^ ID4, P1 = !(ID1 ^ ID3 ^ ID4 ^ ID5) */
static unsigned ref_protected_id(unsigned id)
{
	unsigned b[6];
	for (unsigned i = 0; i < 6; i++) b[i] = (id >> i) & 1u;
	unsigned p0 = b[0] ^ b[1] ^ b[2] ^ b[4];
	unsigned p1 = (b[1] ^ b[3] ^ b[4] ^ b[5]) ^ 1u;
	return (id & 0x3Fu) | (p0 << 6) | (p1 << 7);
}

/* sum with carry (wrap at 0xFF), inverted; enhanced checksum starts with the protected ID */
static unsigned ref_checksum(unsigned start, const l_u8 *data, unsigned len)
{
	unsigned sum = start;
	for (unsigned i = 0; i < len; i++) { sum += data[i]; if (sum > 0xFFu) sum -= 0xFFu; }
	return (~sum) & 0xFFu;
}

TEST_CASE("protected ID for all 64 frame IDs", "[open_lin_data_layer]")
{
	for (unsigned id = 0; id < 64u; id++)
	{
		INFO("id " << id);
		CHECK((unsigned)open_lin_data_layer_parity((open_lin_pid_t)id) == ref_protected_id(id));
	}
}

TEST_CASE("protected ID known values", "[open_lin_data_layer]")
{
	CHECK(open_lin_data_layer_parity(0x01) == 0xC1);
	CHECK(open_lin_data_layer_parity(0x12) == 0x92);
	CHECK(open_lin_data_layer_parity(0x3C) == 0x3C); /* master request */
	CHECK(open_lin_data_layer_parity(0x3D) == 0x7D); /* slave response */
	CHECK(open_lin_data_layer_parity(0x3F) == 0xBF);
}

TEST_CASE("protected ID is the same when parity bits are already set", "[open_lin_data_layer]")
{
	for (unsigned id = 0; id < 64u; id++)
	{
		INFO("id " << id);
		CHECK(open_lin_data_layer_parity((open_lin_pid_t)ref_protected_id(id)) == ref_protected_id(id));
	}
}

TEST_CASE("enhanced checksum for normal frames", "[open_lin_data_layer]")
{
	const l_u8 data[8] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07};
	for (unsigned id = 0; id < 0x3Cu; id++)
	{
		for (unsigned len = 0; len <= 8u; len++)
		{
			INFO("id " << id << " len " << len);
			CHECK((unsigned)open_lin_data_layer_checksum((open_lin_pid_t)id, (l_u8)len, data) ==
				ref_checksum(ref_protected_id(id), data, len));
		}
	}
}

TEST_CASE("classic checksum for diagnostic frames", "[open_lin_data_layer]")
{
	const l_u8 data[8] = {0x7F, 0x06, 0xB0, 0x12, 0x34, 0x56, 0x78, 0x34};
	CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_REQUEST, 8, data) == ref_checksum(0, data, 8));
	CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_RESPONSE, 8, data) == ref_checksum(0, data, 8));
}

TEST_CASE("checksum carry wraps around", "[open_lin_data_layer]")
{
	const l_u8 data[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
	CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_REQUEST, 8, data) == 0x00u);
	CHECK((unsigned)open_lin_data_layer_checksum(0x2A, 8, data) == ref_checksum(ref_protected_id(0x2A), data, 8));
	const l_u8 data2[2] = {0x80, 0x80};
	CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_REQUEST, 2, data2) == 0xFEu);
}
