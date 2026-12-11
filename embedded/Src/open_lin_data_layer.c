/**
 * @file open_lin_frame.c
 * @brief LIN frame layer definition
 */

#include "open_lin_data_layer.h"
#include "open_lin_types.h"
#include "open_lin_hw.h"

open_lin_pid_t open_lin_data_layer_parity(open_lin_pid_t pid) {
	open_lin_pid_t result = 0;
	result = (open_lin_pid_t)(OPEN_LIN_GET_PID_BIT(pid,0) ^ OPEN_LIN_GET_PID_BIT(pid,1) ^
			 OPEN_LIN_GET_PID_BIT(pid,2) ^ OPEN_LIN_GET_PID_BIT(pid,4)) << OPEN_LIN_P0_FLAG;

    result |= (open_lin_pid_t)(~(OPEN_LIN_GET_PID_BIT(pid,1) ^ OPEN_LIN_GET_PID_BIT(pid,3) ^
    			  OPEN_LIN_GET_PID_BIT(pid,4) ^ OPEN_LIN_GET_PID_BIT(pid,5)) << OPEN_LIN_P1_FLAG);

    result |= (open_lin_pid_t)(OPEN_LIN_ID_MASK & pid);
    return result;
}

static l_u8 open_lin_checksum_mode = OPEN_LIN_CHECKSUM_ENHANCED;

void open_lin_data_layer_set_checksum_mode(l_u8 mode)
{
	open_lin_checksum_mode = mode;
}

l_u8 open_lin_data_layer_get_checksum_mode(void)
{
	return open_lin_checksum_mode;
}

static open_lin_checksum_t open_lin_data_layer_sum(open_lin_pid_t pid, l_u8 lenght, const l_u8* data_ptr, l_bool classic)
{
	l_u8 i = 0;
	l_u16 result;

	/* diagnostic frames always have classic checksum */
	if (classic || (pid == OPEN_LIN_DIAG_REQUEST) || (pid == OPEN_LIN_DIAG_RESPONSE))
	{
		result = 0;
	} else {
		result = open_lin_data_layer_parity(pid);
	}

	for (i = 0; i < lenght; i++)
	{
		result += data_ptr[i];
		if (result > 0xFFu)
		{
			result -= 0xFFu;
		} else
		{
			/* do nothing */
		}
	}
	return (open_lin_checksum_t)(~result);
}

/* Checksum to send: classic in classic mode, enhanced in enhanced and auto mode. */
open_lin_checksum_t open_lin_data_layer_checksum(open_lin_pid_t pid, l_u8 lenght, const l_u8* data_ptr)
{
	return open_lin_data_layer_sum(pid, lenght, data_ptr, (l_bool)(open_lin_checksum_mode == OPEN_LIN_CHECKSUM_CLASSIC));
}

/* Check a received checksum. In auto mode both classic and enhanced are accepted. */
l_bool open_lin_data_layer_checksum_ok(open_lin_pid_t pid, l_u8 lenght, const l_u8* data_ptr, open_lin_checksum_t rx)
{
	l_bool ok = (l_bool)(rx == open_lin_data_layer_checksum(pid, lenght, data_ptr));
	if ((!ok) && (open_lin_checksum_mode == OPEN_LIN_CHECKSUM_AUTO))
	{
		ok = (l_bool)(rx == open_lin_data_layer_sum(pid, lenght, data_ptr, l_true));
	}
	return ok;
}
