/*
 * ulc_tests.cpp
 *
 * Tests for what the uLC firmware adds to the open-LIN stack:
 * checksum modes, break handling, slave lookup in the SLCAN schedule table, master slot timing.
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

extern l_bool sim_break;
extern t_open_lin_error get_and_clear_sim_error();
extern open_lin_frame_slot_t* last_net_rx_slot;
extern uint8_t* get_last_tx();
extern uint8_t get_last_tx_index();
extern l_u8 dataBuffer2[8];
extern l_bool tx_invalid;
extern l_bool tx_done;
}

static unsigned classic_sum(const l_u8 *d, unsigned n)
{
	unsigned s = 0;
	for (unsigned i = 0; i < n; i++) { s += d[i]; if (s > 0xFFu) s -= 0xFFu; }
	return (~s) & 0xFFu;
}

/* ---------- checksum modes (slcan r30 / r31 / r32) ---------- */

TEST_CASE("uLC: checksum mode enhanced", "[ulc][checksum]")
{
	const l_u8 d[3] = {0x10, 0x20, 0x30};
	const l_u8 enh = open_lin_data_layer_checksum(0x12, 3, d);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	CHECK(enh != (l_u8)classic_sum(d, 3));
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, enh) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)classic_sum(d, 3)) == l_false);
}

TEST_CASE("uLC: checksum mode classic", "[ulc][checksum]")
{
	const l_u8 d[3] = {0x10, 0x20, 0x30};
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_CLASSIC);
	CHECK((unsigned)open_lin_data_layer_checksum(0x12, 3, d) == classic_sum(d, 3));
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)classic_sum(d, 3)) == l_true);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	const l_u8 enh = open_lin_data_layer_checksum(0x12, 3, d);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_CLASSIC);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, enh) == l_false);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
}

TEST_CASE("uLC: checksum mode auto accepts both, sends enhanced", "[ulc][checksum]")
{
	const l_u8 d[3] = {0x10, 0x20, 0x30};
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	const l_u8 enh = open_lin_data_layer_checksum(0x12, 3, d);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_AUTO);
	CHECK(open_lin_data_layer_checksum(0x12, 3, d) == enh);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, enh) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)classic_sum(d, 3)) == l_true);
	CHECK(open_lin_data_layer_checksum_ok(0x12, 3, d, (l_u8)(enh ^ 0x01u)) == l_false);
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
}

TEST_CASE("uLC: diagnostic frames always use classic checksum", "[ulc][checksum]")
{
	const l_u8 d[8] = {0x7F, 0x06, 0xB0, 0x12, 0x34, 0x56, 0x78, 0x34};
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_REQUEST, 8, d) == classic_sum(d, 8));
	CHECK((unsigned)open_lin_data_layer_checksum(OPEN_LIN_DIAG_RESPONSE, 8, d) == classic_sum(d, 8));
}

/* ---------- slave with the SLCAN schedule table (as lin_slcan.c does) ---------- */

static l_u8 rx_buf[4];
static t_master_frame_table_item slcan_table[3];

static void setup_slcan_table(void)
{
	/* rows as addLinMasterRow() fills them: receive 0x12 (4 bytes), transmit 0x01 (8 bytes) */
	memset(slcan_table, 0, sizeof(slcan_table));
	slcan_table[0].offset_ms = 15; slcan_table[0].response_wait_ms = 5;
	slcan_table[0].slot.pid = 0x12; slcan_table[0].slot.frame_type = OPEN_LIN_FRAME_TYPE_RECEIVE;
	slcan_table[0].slot.data_length = 4; slcan_table[0].slot.data_ptr = rx_buf;
	slcan_table[1].offset_ms = 15; slcan_table[1].response_wait_ms = 5;
	slcan_table[1].slot.pid = 0x01; slcan_table[1].slot.frame_type = OPEN_LIN_FRAME_TYPE_TRANSMIT;
	slcan_table[1].slot.data_length = 8; slcan_table[1].slot.data_ptr = dataBuffer2;
	OPEN_LIN_NET_INIT_MASTER_TABLE(slcan_table, 2u);
	open_lin_slave_reset();
}

static void header(l_u8 id)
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

TEST_CASE("uLC: slave receives into the schedule table row", "[ulc][slave]")
{
	const l_u8 d[4] = {0xA1, 0xB2, 0xC3, 0xD4};
	setup_slcan_table();
	memset(rx_buf, 0, sizeof(rx_buf));
	last_net_rx_slot = 0;
	get_and_clear_sim_error();

	header(0x12);
	for (unsigned i = 0; i < 4; i++) open_lin_slave_rx_header(d[i]);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, d));

	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(rx_buf, d, 4) == 0);
	CHECK(last_net_rx_slot == &slcan_table[0].slot);
}

TEST_CASE("uLC: slave answers a header from the schedule table row", "[ulc][slave]")
{
	setup_slcan_table();
	tx_invalid = false;
	tx_done = false;
	get_and_clear_sim_error();

	header(0x01);   /* test_run.cpp checks the response is dataBuffer2 + checksum 0x22 */

	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(tx_invalid == false);
	CHECK(tx_done == true);
}

TEST_CASE("uLC: break after a cut frame, next frame counts its data from zero", "[ulc][slave]")
{
	const l_u8 d[4] = {0x01, 0x02, 0x03, 0x04};
	setup_slcan_table();
	memset(rx_buf, 0, sizeof(rx_buf));
	get_and_clear_sim_error();

	header(0x12);
	open_lin_slave_rx_header(0x77);     /* only 2 of 4 data bytes, then a new break */
	open_lin_slave_rx_header(0x78);
	header(0x12);                       /* no slave reset in between, as on the bus */
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_INVALID_BREAK);
	for (unsigned i = 0; i < 4; i++) open_lin_slave_rx_header(d[i]);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, d));

	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(rx_buf, d, 4) == 0);
}

TEST_CASE("uLC: unknown ID in the schedule table is not answered", "[ulc][slave]")
{
	setup_slcan_table();
	get_last_tx_index();
	tx_done = false;
	get_and_clear_sim_error();
	header(0x2A);
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_ID_NOT_FOUND);
	CHECK(tx_done == false);
}

/* ---------- master slot timing ---------- */

static l_u8 tx8[8] = {1, 2, 3, 4, 5, 6, 7, 8};

/* ms between the two frames' headers; after the first one, lost_ms is passed in one
 * call, as uLC's SysTick does when the frame was sent inside the interrupt. */
static unsigned ms_between_frames(l_u8 lost_ms)
{
	static t_master_frame_table_item table[2];
	memset(table, 0, sizeof(table));
	for (int i = 0; i < 2; i++)
	{
		table[i].offset_ms = 20;
		table[i].slot.pid = (open_lin_pid_t)(0x20 + i);
		table[i].slot.frame_type = OPEN_LIN_FRAME_TYPE_TRANSMIT;
		table[i].slot.data_length = 8;
		table[i].slot.data_ptr = tx8;
	}
	open_lin_master_dl_init(table, 2u);
	get_last_tx_index();

	unsigned ticks = 0;
	while (get_last_tx_index() == 0 && ticks < 100) { open_lin_master_dl_handler(1); ticks++; }   /* first frame */
	unsigned ms = 0;
	if (lost_ms > 0u) { open_lin_master_dl_handler(lost_ms); ms += lost_ms; }
	while (get_last_tx_index() == 0 && ms < 100) { open_lin_master_dl_handler(1); ms++; }        /* second frame */
	return ms;
}

TEST_CASE("uLC: master slot timing, one ms per call", "[ulc][master]")
{
	CHECK(ms_between_frames(0u) == 20u);
}

TEST_CASE("uLC: master slot timing with the frame time passed in one call", "[ulc][master]")
{
	/* 8 data bytes take 6.46 ms at 19200 bit/s; SysTick then reports 6 or 7 ms at once.
	 * The slot is still 20 ms: 3.12 added an estimate of that time on top (slots 19 ms). */
	CHECK(ms_between_frames(6u) == 20u);
	CHECK(ms_between_frames(7u) == 20u);
}
