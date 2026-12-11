/*
 * open_lin_bus_tests.cpp
 *
 * Master and slave on one simulated bus: the bytes the master transmits are fed to the slave.
 * Also feeds random bytes to both sides; build with "make SANITIZE=1" to catch memory errors.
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

/* With OPEN_LIN_DYNAMIC_IDS the translation table of test_run.cpp ({0x12, 0x01, 0x3C}) is indexed
 * like the slot table, so the slave tables here keep that order. */
static const l_u8 bus_ids[2] = {0x12, OPEN_LIN_DIAG_REQUEST};
static const int bus_slot_index[2] = {0, 2};
static l_u8 unused_buf[8];

/* Feed the master's transmitted bytes to the slave as the bus would deliver them. */
static void bus_master_to_slave(const uint8_t *tx, unsigned n)
{
	REQUIRE(n >= 3u);
	sim_break = true;                          /* tx[0]: break */
	open_lin_slave_rx_header(tx[0]);
	sim_break = false;
#ifndef OPEN_LIN_HW_BREAK_IS_SYNCH_BYTE
	open_lin_slave_rx_header(tx[1]);           /* sync byte */
#endif
	for (unsigned i = 2; i < n; i++) open_lin_slave_rx_header(tx[i]);
}

TEST_CASE("bus: master frames of every length reach the slave in every checksum mode", "[open_lin_bus]")
{
	const l_u8 modes[3] = {OPEN_LIN_CHECKSUM_ENHANCED, OPEN_LIN_CHECKSUM_CLASSIC, OPEN_LIN_CHECKSUM_AUTO};
	static l_u8 master_data[8];
	static l_u8 slave_data[8];

	for (int m = 0; m < 3; m++)
	for (int k = 0; k < 2; k++)
	for (l_u8 len = 1; len <= 8; len++)
	{
		const l_u8 id = bus_ids[k];
		INFO("mode " << m << " id " << (int)id << " len " << (int)len);
		open_lin_data_layer_set_checksum_mode(modes[m]);
		for (l_u8 i = 0; i < len; i++) master_data[i] = (l_u8)(0xA0 + 7 * i + len + m);
		memset(slave_data, 0, sizeof(slave_data));

		t_master_frame_table_item master_table[1] = {{1, 0, {id, OPEN_LIN_FRAME_TYPE_TRANSMIT, len, master_data}}};
		open_lin_frame_slot_t slave_slots[3] = {
			{0x12, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, unused_buf},
			{0x01, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, unused_buf},
			{OPEN_LIN_DIAG_REQUEST, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, unused_buf}
		};
		open_lin_frame_slot_t *under_test = &slave_slots[bus_slot_index[k]];
		under_test->data_length = len;
		under_test->data_ptr = slave_data;

		open_lin_net_init(slave_slots, 3u);
		open_lin_slave_reset();
		open_lin_master_dl_init(master_table, 1u);
		get_last_tx_index();
		get_and_clear_sim_error();
		last_net_rx_slot = 0;

		open_lin_master_dl_handler(2);
		const unsigned n = get_last_tx_index();
		CHECK(n == 3u + len + 1u);             /* break, sync, PID, data, checksum */
		bus_master_to_slave(get_last_tx(), n);

		CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
		CHECK(memcmp(slave_data, master_data, len) == 0);
		CHECK(last_net_rx_slot == under_test);
	}
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	open_lin_net_init(slot_array, 3u);
}

TEST_CASE("bus: slave responses of every length reach the master in every checksum mode", "[open_lin_bus]")
{
	extern l_u8 slave_tx_log[64];
	extern l_u8 slave_tx_count;
	extern l_bool tx_invalid;
	const l_u8 modes[3] = {OPEN_LIN_CHECKSUM_ENHANCED, OPEN_LIN_CHECKSUM_CLASSIC, OPEN_LIN_CHECKSUM_AUTO};
	/* 0x12 and 0x01 are normal frames, 0x3C uses the classic checksum */
	const l_u8 ids[3] = {0x12, 0x01, OPEN_LIN_DIAG_REQUEST};
	static l_u8 slave_data[8];
	static l_u8 master_data[8];

	for (int m = 0; m < 3; m++)
	for (int k = 0; k < 3; k++)
	for (l_u8 len = 1; len <= 8; len++)
	{
		const l_u8 id = ids[k];
		INFO("mode " << m << " id " << (int)id << " len " << (int)len);
		open_lin_data_layer_set_checksum_mode(modes[m]);
		for (l_u8 i = 0; i < len; i++) slave_data[i] = (l_u8)(0x30 + 11 * i + len + m);
		memset(master_data, 0, sizeof(master_data));

		/* slave table in the order of the dynamic ID translation table, the frame under test transmits */
		open_lin_frame_slot_t slave_slots[3] = {
			{0x12, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, unused_buf},
			{0x01, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, unused_buf},
			{OPEN_LIN_DIAG_REQUEST, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, unused_buf}
		};
		slave_slots[k].frame_type = OPEN_LIN_FRAME_TYPE_TRANSMIT;
		slave_slots[k].data_length = len;
		slave_slots[k].data_ptr = slave_data;
		t_master_frame_table_item master_table[1] = {{1, 50, {id, OPEN_LIN_FRAME_TYPE_RECEIVE, len, master_data}}};

		open_lin_net_init(slave_slots, 3u);
		open_lin_slave_reset();
		open_lin_master_dl_init(master_table, 1u);
		get_last_tx_index();
		get_and_clear_sim_error();
		last_rx_slot = 0;
		slave_tx_count = 0;

		open_lin_master_dl_handler(2);                 /* master sends the header */
		const unsigned n = get_last_tx_index();
		REQUIRE(n == 3u);
		bus_master_to_slave(get_last_tx(), n);         /* slave answers */
		CHECK(slave_tx_count == len + 1u);              /* data + checksum */
		for (l_u8 i = 0; i < slave_tx_count; i++) open_lin_master_dl_rx(slave_tx_log[i]);

		CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
		CHECK(memcmp(master_data, slave_data, len) == 0);
		CHECK(last_rx_slot == &master_table[0].slot);
	}
	open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
	open_lin_net_init(slot_array, 3u);
	open_lin_slave_reset();
	tx_invalid = false;      /* the test_run.cpp TX check only knows frame 0x01 with dataBuffer2 */
}

TEST_CASE("bus: random bytes never write outside the frame buffers", "[open_lin_bus][robustness]")
{
	/* guard bytes around every buffer the stack writes into */
	static l_u8 slave_mem[3][8 + 2 * 4];
	static l_u8 master_mem[8 + 2 * 4];
	memset(slave_mem, 0xEE, sizeof(slave_mem));
	memset(master_mem, 0xEE, sizeof(master_mem));

	open_lin_frame_slot_t slots[3] = {
		{0x12, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, &slave_mem[0][4]},
		{0x01, OPEN_LIN_FRAME_TYPE_TRANSMIT, 8, &slave_mem[1][4]},
		{OPEN_LIN_DIAG_REQUEST, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, &slave_mem[2][4]}
	};
	t_master_frame_table_item mtable[1] = {{0, 50, {0x12, OPEN_LIN_FRAME_TYPE_RECEIVE, 8, &master_mem[4]}}};

	open_lin_net_init(slots, 3u);
	open_lin_slave_reset();
	open_lin_master_dl_init(mtable, 1u);

	uint32_t seed = 12345u;
	for (unsigned i = 0; i < 200000u; i++)
	{
		seed = seed * 1103515245u + 12345u;
		const l_u8 byte = (l_u8)(seed >> 16);
		sim_break = ((seed >> 8) & 0x0Fu) == 0u;   /* a break about every 16 bytes */
		open_lin_slave_rx_header(byte);
		if ((i % 11u) == 0u) open_lin_master_dl_handler(1);
		open_lin_master_dl_rx(byte);
		get_last_tx_index();
	}
	sim_break = false;
	get_and_clear_sim_error();
	/* random headers make the slave answer frame 0x01; reset the flag test_run.cpp checks */
	extern l_bool tx_invalid;
	tx_invalid = false;

	for (int s = 0; s < 3; s++)
		for (int g = 0; g < 4; g++)
		{
			CHECK(slave_mem[s][g] == 0xEE);
			CHECK(slave_mem[s][12 + g] == 0xEE);
		}
	for (int g = 0; g < 4; g++)
	{
		CHECK(master_mem[g] == 0xEE);
		CHECK(master_mem[12 + g] == 0xEE);
	}
	open_lin_slave_reset();
	open_lin_net_init(slot_array, 3u);
}
