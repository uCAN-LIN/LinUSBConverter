/*
 * open_lin_checksum_mode_tests.cpp
 *
 * Checksum modes (enhanced / classic / auto) and slave recovery after a cut frame.
 */

#include <string.h>
#include "catch.hpp"

extern "C"{
#include "open_lin_cfg.h"
#include "open_lin_types.h"
#include "open_lin_data_layer.h"
#include "open_lin_slave_data_layer.h"
#include "open_lin_master_data_layer.h"
#include "open_lin_network_layer.h"

extern open_lin_frame_slot_t slot_array[];
extern l_bool sim_break;
extern t_open_lin_error get_and_clear_sim_error();
extern open_lin_frame_slot_t* last_net_rx_slot;
extern open_lin_frame_slot_t* last_rx_slot;
extern uint8_t* get_last_tx();
extern uint8_t get_last_tx_index();
}

static unsigned classic_sum(const l_u8 *d, unsigned n)
{
	unsigned s = 0;
	for (unsigned i = 0; i < n; i++) { s += d[i]; if (s > 0xFFu) s -= 0xFFu; }
	return (~s) & 0xFFu;
}

/* every test leaves the default mode behind */
struct ModeGuard { ~ModeGuard() { open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED); } };

TEST_CASE("checksum mode is enhanced by default", "[open_lin_data_layer][checksum_mode]")
{
	CHECK(open_lin_data_layer_get_checksum_mode() == OPEN_LIN_CHECKSUM_ENHANCED);
}

TEST_CASE("checksum mode enhanced rejects classic", "[open_lin_data_layer][checksum_mode]")
{
	ModeGuard g;
	const l_u8 d[3] = {0x10, 0x20, 0x30};
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	const l_u8 enh = open_lin_data_layer_checksum(0x12, 3, d);
	CHECK(enh != (l_u8)classic_sum(d, 3));
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, enh) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)classic_sum(d, 3)) == l_false);
}

TEST_CASE("checksum mode classic sends and accepts only classic", "[open_lin_data_layer][checksum_mode]")
{
	ModeGuard g;
	const l_u8 d[3] = {0x10, 0x20, 0x30};
	const l_u8 enh = open_lin_data_layer_checksum(0x12, 3, d);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_CLASSIC);
	CHECK((unsigned)open_lin_data_layer_checksum(0x12, 3, d) == classic_sum(d, 3));
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)classic_sum(d, 3)) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, enh) == l_false);
}

TEST_CASE("checksum mode auto accepts both and sends enhanced", "[open_lin_data_layer][checksum_mode]")
{
	ModeGuard g;
	const l_u8 d[3] = {0x10, 0x20, 0x30};
	const l_u8 enh = open_lin_data_layer_checksum(0x12, 3, d);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_AUTO);
	CHECK(open_lin_data_layer_checksum(0x12, 3, d) == enh);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, enh) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)classic_sum(d, 3)) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)(enh ^ 0x01u)) == l_false);
}

TEST_CASE("diagnostic frames use classic checksum in every mode", "[open_lin_data_layer][checksum_mode]")
{
	ModeGuard g;
	const l_u8 d[8] = {0x7F, 0x06, 0xB0, 0x12, 0x34, 0x56, 0x78, 0x34};
	const l_u8 modes[3] = {OPEN_LIN_CHECKSUM_ENHANCED, OPEN_LIN_CHECKSUM_CLASSIC, OPEN_LIN_CHECKSUM_AUTO};
	for (int m = 0; m < 3; m++)
	{
		open_lin_data_layer_set_checksum_mode(modes[m]);
		CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_REQUEST, 8, d) == classic_sum(d, 8));
		CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_RESPONSE, 8, d) == classic_sum(d, 8));
	}
}

static void slave_header(l_u8 id)
{
	sim_break = true;
	open_lin_slave_rx_header(0);
#ifndef OPEN_LIN_HW_BREAK_IS_SYNCH_BYTE
	sim_break = false;
	open_lin_slave_rx_header(OPEN_LIN_SYNCH_BYTE);
#endif
	sim_break = false;
	open_lin_slave_rx_header(open_lin_data_layer_parity(id));
}

TEST_CASE("slave in auto mode receives classic checksum frames", "[open_lin_slave][checksum_mode]")
{
	ModeGuard g;
	extern l_u8 dataBuffer1[4];
	const l_u8 d[4] = {0x21, 0x22, 0x23, 0x24};
	open_lin_net_init(slot_array, 3u);
	open_lin_slave_reset();
	memset(dataBuffer1, 0, 4);
	get_and_clear_sim_error();

	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_AUTO);
	slave_header(0x12);
	for (int i = 0; i < 4; i++) open_lin_slave_rx_header(d[i]);
	open_lin_slave_rx_header((l_u8)classic_sum(d, 4));
	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(dataBuffer1, d, 4) == 0);
}

TEST_CASE("master in auto mode receives classic checksum responses", "[open_lin_master][checksum_mode]")
{
	ModeGuard g;
	static l_u8 rx[2];
	static t_master_frame_table_item table[1] = {{1, 20, {0x05, OPEN_LIN_FRAME_TYPE_RECEIVE, 2, rx}}};
	const l_u8 d[2] = {0x31, 0x32};

	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_AUTO);
	open_lin_master_dl_init(table, 1u);
	get_last_tx_index();
	get_and_clear_sim_error();
	open_lin_master_dl_handler(2);              /* header sent */
	open_lin_master_dl_rx(d[0]);
	open_lin_master_dl_rx(d[1]);
	open_lin_master_dl_rx((l_u8)classic_sum(d, 2));
	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(rx, d, 2) == 0);
}

TEST_CASE("slave: break after a cut frame, next frame counts its data from zero", "[open_lin_slave]")
{
	extern l_u8 dataBuffer1[4];
	const l_u8 d[4] = {0x01, 0x02, 0x03, 0x04};
	open_lin_net_init(slot_array, 3u);
	open_lin_slave_reset();
	memset(dataBuffer1, 0, 4);
	get_and_clear_sim_error();

	slave_header(0x12);
	open_lin_slave_rx_header(0x77);   /* 2 of 4 data bytes, then the next break */
	open_lin_slave_rx_header(0x78);
	slave_header(0x12);               /* no reset in between, as on the bus */
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_INVALID_BREAK);
	for (int i = 0; i < 4; i++) open_lin_slave_rx_header(d[i]);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, d));

	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(dataBuffer1, d, 4) == 0);
}
