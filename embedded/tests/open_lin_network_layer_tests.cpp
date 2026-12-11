/*
 * open_lin_network_layer_tests.cpp
 *
 * Frame slot lookup in plain slot arrays and in master schedule tables.
 */

#include "catch.hpp"

extern "C"{

#include "open_lin_cfg.h"
#include "open_lin_types.h"
#include "open_lin_network_layer.h"
#include "open_lin_master_data_layer.h"

/* slave configuration used by the other tests (test_run.cpp), restored after each test here */
extern open_lin_frame_slot_t slot_array[];
}

/* IDs also present in the dynamic ID translation table of test_run.cpp (OPEN_LIN_DYNAMIC_IDS) */
static l_u8 net_buf_a[2];
static l_u8 net_buf_b[8];
static l_u8 net_buf_c[3];

static void restore_default_slots(void)
{
	open_lin_net_init(slot_array, 3u);
}

TEST_CASE("net lookup in plain slot array", "[open_lin_network_layer]")
{
	open_lin_frame_slot_t slots[] = {
		{0x12, OPEN_LIN_FRAME_TYPE_RECEIVE, sizeof(net_buf_a), net_buf_a},
		{0x01, OPEN_LIN_FRAME_TYPE_TRANSMIT, sizeof(net_buf_b), net_buf_b},
		{OPEN_LIN_DIAG_REQUEST, OPEN_LIN_FRAME_TYPE_RECEIVE, sizeof(net_buf_c), net_buf_c}
	};
	open_lin_net_init(slots, 3u);

	CHECK(open_lin_net_get_slot(0x12) == &slots[0]);
	CHECK(open_lin_net_get_slot(0x01) == &slots[1]);
	CHECK(open_lin_net_get_slot(OPEN_LIN_DIAG_REQUEST) == &slots[2]);
	CHECK(open_lin_net_get_slot(0x2A) == OPEN_LIN_NET_SLOT_EMPTY);

	restore_default_slots();
}

TEST_CASE("net lookup in master schedule table", "[open_lin_network_layer]")
{
	t_master_frame_table_item table[] = {
		{10, 5, {0x12, OPEN_LIN_FRAME_TYPE_RECEIVE, sizeof(net_buf_a), net_buf_a}},
		{20, 5, {0x01, OPEN_LIN_FRAME_TYPE_TRANSMIT, sizeof(net_buf_b), net_buf_b}},
		{30, 5, {OPEN_LIN_DIAG_REQUEST, OPEN_LIN_FRAME_TYPE_RECEIVE, sizeof(net_buf_c), net_buf_c}}
	};
	OPEN_LIN_NET_INIT_MASTER_TABLE(table, 3u);

	CHECK(open_lin_net_get_slot(0x12) == &table[0].slot);
	CHECK(open_lin_net_get_slot(0x01) == &table[1].slot);
	CHECK(open_lin_net_get_slot(OPEN_LIN_DIAG_REQUEST) == &table[2].slot);
	CHECK(open_lin_net_get_slot(0x01)->data_length == sizeof(net_buf_b));
	CHECK((void *)open_lin_net_get_slot(0x01)->data_ptr == (void *)net_buf_b);
	CHECK(open_lin_net_get_slot(0x2A) == OPEN_LIN_NET_SLOT_EMPTY);

	restore_default_slots();
}

TEST_CASE("net lookup ignores parity bits stored in the table", "[open_lin_network_layer]")
{
	open_lin_frame_slot_t slots[] = {
		{(open_lin_pid_t)(0x12 | 0x80), OPEN_LIN_FRAME_TYPE_RECEIVE, sizeof(net_buf_a), net_buf_a}, /* protected ID 0x92 */
		{0x01, OPEN_LIN_FRAME_TYPE_TRANSMIT, sizeof(net_buf_b), net_buf_b},
		{OPEN_LIN_DIAG_REQUEST, OPEN_LIN_FRAME_TYPE_RECEIVE, sizeof(net_buf_c), net_buf_c}
	};
	open_lin_net_init(slots, 3u);

	CHECK(open_lin_net_get_slot(0x12) == &slots[0]);

	restore_default_slots();
}

TEST_CASE("net lookup before init finds nothing", "[open_lin_network_layer]")
{
	open_lin_net_init_table((void *)0, 0u, sizeof(open_lin_frame_slot_t), 0u);
	CHECK(open_lin_net_get_slot(0x12) == OPEN_LIN_NET_SLOT_EMPTY);

	restore_default_slots();
}
