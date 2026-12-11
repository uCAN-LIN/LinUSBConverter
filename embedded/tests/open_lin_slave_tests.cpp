/*
 * open_lin_slave_tests.cpp
 *
 * Slave error paths and frame delivery. Uses the slave configuration of test_run.cpp:
 * 0x12 receive (4 bytes, dataBuffer1), 0x01 transmit (8 bytes), 0x3C receive (3 bytes).
 */

#include <string.h>
#include "catch.hpp"

extern "C"{
#include "open_lin_cfg.h"
#include "open_lin_types.h"
#include "open_lin_data_layer.h"
#include "open_lin_slave_data_layer.h"
#include "open_lin_network_layer.h"

extern open_lin_frame_slot_t slot_array[];
extern l_u8 dataBuffer1[4];
extern l_bool sim_break;
extern t_open_lin_error get_and_clear_sim_error();
extern open_lin_frame_slot_t* last_net_rx_slot;
}

static void start_frame(l_u8 protected_id)
{
	open_lin_net_init(slot_array, 3u);
	open_lin_slave_reset();
	sim_break = true;
	open_lin_slave_rx_header(0);
#ifndef OPEN_LIN_HW_BREAK_IS_SYNCH_BYTE
	sim_break = false;
	open_lin_slave_rx_header(OPEN_LIN_SYNCH_BYTE);
#endif
	sim_break = false;
	open_lin_slave_rx_header(protected_id);
}

static void send_bytes(const l_u8 *data, unsigned len)
{
	for (unsigned i = 0; i < len; i++) open_lin_slave_rx_header(data[i]);
}

TEST_CASE("slave: unknown frame ID is reported", "[open_lin_slave]")
{
	get_and_clear_sim_error();
	start_frame(open_lin_data_layer_parity(0x2A));
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_ID_NOT_FOUND);
}

TEST_CASE("slave: valid frame is copied and delivered", "[open_lin_slave]")
{
	const l_u8 data[4] = {0x10, 0x20, 0x30, 0x40};
	memset(dataBuffer1, 0, 4);
	last_net_rx_slot = 0;
	get_and_clear_sim_error();

	start_frame(open_lin_data_layer_parity(0x12));
	send_bytes(data, 4);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, data));

	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(dataBuffer1, data, 4) == 0);
	CHECK(last_net_rx_slot == &slot_array[0]);
}

TEST_CASE("slave: frame with wrong checksum is not copied", "[open_lin_slave]")
{
	const l_u8 data[4] = {0x11, 0x22, 0x33, 0x44};
	memset(dataBuffer1, 0, 4);
	last_net_rx_slot = 0;

	start_frame(open_lin_data_layer_parity(0x12));
	send_bytes(data, 4);
	open_lin_slave_rx_header((l_u8)(open_lin_data_layer_checksum(0x12, 4, data) ^ 0x01u));

	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_INVALID_CHECKSUM);
	const l_u8 zero[4] = {0, 0, 0, 0};
	CHECK(memcmp(dataBuffer1, zero, 4) == 0);
	CHECK(last_net_rx_slot == 0);
}

TEST_CASE("slave: break inside a frame restarts reception", "[open_lin_slave]")
{
	const l_u8 data[4] = {0x01, 0x02, 0x03, 0x04};
	memset(dataBuffer1, 0, 4);
	get_and_clear_sim_error();

	start_frame(open_lin_data_layer_parity(0x12));
	send_bytes(data, 2);                 /* frame cut short */
	sim_break = true;
	open_lin_slave_rx_header(0);         /* new break */
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_INVALID_BREAK);

	/* the next complete frame is received normally */
	start_frame(open_lin_data_layer_parity(0x12));
	send_bytes(data, 4);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, data));
	CHECK(get_and_clear_sim_error() == OPEN_LIN_NO_ERROR);
	CHECK(memcmp(dataBuffer1, data, 4) == 0);
}

TEST_CASE("slave: header with wrong parity does not start a frame", "[open_lin_slave]")
{
	const l_u8 data[4] = {0x55, 0x66, 0x77, 0x88};

	/* a valid frame first, so the slave has a previous frame ID */
	start_frame(open_lin_data_layer_parity(0x12));
	send_bytes(data, 4);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, data));
	get_and_clear_sim_error();

	memset(dataBuffer1, 0, 4);
	last_net_rx_slot = 0;
	start_frame((l_u8)(open_lin_data_layer_parity(0x12) ^ 0x40u)); /* P0 flipped */
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_PID_PARITY);

	/* bytes after the bad header must not be taken as data of the previous frame */
	send_bytes(data, 4);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, data));
	const l_u8 zero[4] = {0, 0, 0, 0};
	CHECK(memcmp(dataBuffer1, zero, 4) == 0);
	CHECK(last_net_rx_slot == 0);
	get_and_clear_sim_error();
}

#ifndef OPEN_LIN_HW_BREAK_IS_SYNCH_BYTE
TEST_CASE("slave: wrong sync byte does not start a frame", "[open_lin_slave]")
{
	const l_u8 data[4] = {0x99, 0x98, 0x97, 0x96};
	open_lin_net_init(slot_array, 3u);
	open_lin_slave_reset();
	memset(dataBuffer1, 0, 4);
	last_net_rx_slot = 0;
	get_and_clear_sim_error();

	sim_break = true;
	open_lin_slave_rx_header(0);
	sim_break = false;
	open_lin_slave_rx_header(open_lin_data_layer_parity(0x12)); /* sent where the sync byte belongs */
	CHECK(get_and_clear_sim_error() == OPEN_LIN_SLAVE_ERROR_INVALID_SYNCH);

	/* the wrong sync byte must not be taken as a frame ID */
	send_bytes(data, 4);
	open_lin_slave_rx_header(open_lin_data_layer_checksum(0x12, 4, data));
	const l_u8 zero[4] = {0, 0, 0, 0};
	CHECK(memcmp(dataBuffer1, zero, 4) == 0);
	CHECK(last_net_rx_slot == 0);
	get_and_clear_sim_error();
}
#endif
