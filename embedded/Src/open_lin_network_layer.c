/**
 * @file open_open_lin_network_layer.h
 * @author LJ
 * @date 06.07.2018
 * @brief Open LIN network layer
 */

#include "open_lin_network_layer.h"
#include "open_lin_hw.h"

/* The slots can sit inside bigger table items (e.g. t_master_frame_table_item),
 * so the table is walked with a stride instead of as an open_lin_frame_slot_t array. */
static l_u8 *slot_table = (l_u8 *)0;     /* first slot in the table */
static size_t slot_stride = sizeof(open_lin_frame_slot_t); /* bytes between two slots */
static l_u8 slot_array_len = 0u;

void open_lin_net_init_table(void *a_table, l_u8 a_table_len, size_t a_item_size, size_t a_slot_offset)
{
	slot_table = (l_u8 *)a_table + a_slot_offset;
	slot_stride = a_item_size;
	slot_array_len = a_table_len;
	open_lin_set_rx_enabled(true);
}

void open_lin_net_init(open_lin_frame_slot_t *a_slot_array, l_u8 a_slot_array_len)
{
	open_lin_net_init_table(a_slot_array, a_slot_array_len, sizeof(open_lin_frame_slot_t), 0u);
}

static open_lin_frame_slot_t* open_lin_net_slot_at(l_u8 index)
{
	/* always points at a real slot inside the caller's table, so it is correctly aligned */
	return (open_lin_frame_slot_t *)(void *)(slot_table + ((size_t)index * slot_stride));
}

#ifdef OPEN_LIN_DYNAMIC_IDS
	extern open_lin_id_translation_item_t open_lin_id_translation_tab[];
#endif

open_lin_frame_slot_t* open_lin_net_get_slot(open_lin_pid_t pid)
{
	open_lin_frame_slot_t *result = OPEN_LIN_NET_SLOT_EMPTY;
	uint8_t i = 0;
    
#ifdef OPEN_LIN_DYNAMIC_IDS
    uint8_t translate_found = 0; 
	for(i = 0; i < (slot_array_len); i++)
	{
		if (open_lin_id_translation_tab[i].input_id == pid)
		{
			pid = open_lin_id_translation_tab[i].id_in_lin_table;
            translate_found = 1;
			break;
		} else
		{
			/* do nothing */
		}
	}
    if (translate_found == 0)
    {
        return result; /* MISRA violation */
    } else {
        /* do nothing */
    }
#endif
	for(i = 0; i < (slot_array_len); i++)
	{
		open_lin_frame_slot_t *slot = open_lin_net_slot_at(i);
		/* compare without parity bits, so tables may hold either the ID or the protected ID */
		if ((slot->pid & OPEN_LIN_ID_MASK) == (pid & OPEN_LIN_ID_MASK)){
			result = slot;
			break;
		} else
		{
			/* do nothing */
		}
	}

	return result;
};

void open_lin_net_rx_handler(open_lin_pid_t pid) {
	open_lin_frame_slot_t* slot = open_lin_net_get_slot(pid);
	open_lin_on_rx_frame(slot);
};
