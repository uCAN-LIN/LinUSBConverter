/* Symbols the LIN library takes from the rest of the uLC firmware (slcan.c, open_lin_hw_st32.c). */
#include "open_lin_types.h"
#include "open_lin_data_layer.h"

l_u8 classicChecksum = OPEN_LIN_CHECKSUM_ENHANCED;   /* set by the 'r30'/'r31'/'r32' commands in slcan.c */

uint32_t sim_baud_rate = 0u;                          /* 0: no transmit time added by the master scheduler */
uint32_t open_lin_hw_baud_rate(void)
{
	return sim_baud_rate;
}
