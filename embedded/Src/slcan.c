/*
 * slcan_interface.c
 *
 *  Created on: Apr 2, 2016
 *      Author: Vostro1440
 */

#include "slcan.h"

#include <stdbool.h>
#include <string.h>
#include <sys/_stdint.h>

#include "usbd_cdc_if.h"
#include "stm32f0xx_hal.h"
#include "lin_slcan.h"

#define SLCAN_BELL 7
#define SLCAN_CR 13
#define SLCAN_LR 10

extern int32_t serialNumber;

void RebootToBootloader();
uint8_t slcan_state = SLCAN_STATE_CONFIG;
LinType_t lin_type = LIN_MONITOR;
static uint8_t terminator = SLCAN_CR;

extern USBD_HandleTypeDef hUsbDeviceFS;

/* One output line. Command replies are built in the main loop, frame reports
 * in interrupts: each in its own line, so they cannot mix. */
typedef struct {
	uint8_t len;
	uint8_t buf[LINE_MAXLEN];
} sl_line_t;

static sl_line_t reply; /* main loop only */

static void lineChar(sl_line_t *l, uint8_t c)
{
	if (l->len < sizeof(l->buf))
	{
		l->buf[l->len] = c;
		l->len ++;
	}
}

static void lineNibble(sl_line_t *l, uint8_t ch)
{
	lineChar(l, ch > 9 ? ch - 10 + 'A' : ch + '0');
}

static void lineHex(sl_line_t *l, uint8_t ch)
{
	lineNibble(l, ch >> 4);
	lineNibble(l, ch & 0x0F);
}

static void slcanSetOutputChar(uint8_t c) { lineChar(&reply, c); }
static void slcanSetOutputAsHex(uint8_t ch) { lineHex(&reply, ch); }

/* Transmit queue: whole lines go in (any context), only the main loop takes
 * them out to USB. An interrupt never waits for USB: the USB interrupt has the
 * same priority, so it could not run and the wait would never end. */
static uint8_t tx_ring[256];          /* uint8_t indexes wrap at 256 */
static volatile uint8_t tx_head, tx_tail;
extern uint8_t UserTxBufferFS[];

static uint8_t slcanQueue(const sl_line_t *l)
{
	uint8_t i, ok;
	uint32_t primask = __get_PRIMASK();
	__disable_irq();
	ok = (l->len <= (uint8_t)(tx_tail - tx_head - 1));
	if (ok)
	{
		for (i = 0; i < l->len; i++)
		{
			tx_ring[tx_head++] = l->buf[i];
		}
	}
	__set_PRIMASK(primask);
	return ok;
}

/* Main loop: send queued output, at most 63 bytes per USB packet. A short
 * packet makes the host pass the data on at once. */
void slcanTxPump(void)
{
	USBD_CDC_HandleTypeDef *hcdc = (USBD_CDC_HandleTypeDef*)hUsbDeviceFS.pClassData;
	uint8_t n = 0;
	if (hcdc == 0) return; /* USB not configured yet */
	__disable_irq();
	if ((hcdc->TxState == 0) && (tx_tail != tx_head))
	{
		while ((tx_tail != tx_head) && (n < 63))
		{
			UserTxBufferFS[n++] = tx_ring[tx_tail++];
		}
		CDC_Transmit_FS(UserTxBufferFS, n);
	}
	__enable_irq();
}

void slCanHandler(uint8_t time_passed_ms)
{
    if (slcan_state == SLCAN_STATE_OPEN)
    {
        if (lin_type == LIN_MASTER)
        	open_lin_master_dl_handler(time_passed_ms);
    }
}

/* Received bytes wait here for the main loop, so several commands sent in one
 * USB packet (slcand sends "C\rS1\r" at once) are all executed. */
#define SLCAN_RX_RING_SIZE 64 /* power of two */
static uint8_t rx_ring[SLCAN_RX_RING_SIZE];
static volatile uint8_t rx_ring_head; /* written by the USB interrupt */
static volatile uint8_t rx_ring_tail; /* written by the main loop */

/**
  * @brief  Add to input buffer data from interfaces (USB interrupt)
  * @param  ch - data to add
  * @retval None
  */
int slCanProccesInput(uint8_t ch)
{
    uint8_t next = (uint8_t)((rx_ring_head + 1) & (SLCAN_RX_RING_SIZE - 1));
    if (next != rx_ring_tail) {
        rx_ring[rx_ring_head] = ch;
        rx_ring_head = next;
    }
    return 0;
}

/* Main loop: returns 1 when a complete CR-terminated line is in command[] */
static uint8_t command[LINE_MAXLEN];
static uint8_t slCanGetLine(void)
{
    static uint8_t linepos = 0;
    while (rx_ring_tail != rx_ring_head) {
        uint8_t ch = rx_ring[rx_ring_tail];
        rx_ring_tail = (uint8_t)((rx_ring_tail + 1) & (SLCAN_RX_RING_SIZE - 1));
        if (ch == SLCAN_CR) {
            command[linepos] = 0; // stale bytes of a longer previous line must not be parsed
            linepos = 0;
            return 1;
        } else if (ch != SLCAN_LR) {
            command[linepos] = ch;
            if (linepos < LINE_MAXLEN - 1) linepos++;
        }
    }
    return 0;
}


/**
  * @brief  Parse hex value of given string
  * @param  canmsg - line Input string
  * 		len    - of characters to interpret
  * 		value  - Pointer to variable for the resulting decoded value
  * @retval 0 on error, 1 on success
  */
uint8_t parseHex(uint8_t* line, uint8_t len, uint32_t* value) {
    *value = 0;
    while (len--) {
        if (*line == 0) return 0;
        *value <<= 4;
        if ((*line >= '0') && (*line <= '9')) {
           *value += *line - '0';
        } else if ((*line >= 'A') && (*line <= 'F')) {
           *value += *line - 'A' + 10;
        } else if ((*line >= 'a') && (*line <= 'f')) {
           *value += *line - 'a' + 10;
        } else return 0;
        line++;
    }
    return 1;
}


/**
 * @brief  Interprets given line and transmit can message
 * @param  line Line string which contains the transmit command
 * @retval HAL status
 */
static uint8_t transmitStd(uint8_t* line) {
    uint32_t temp;
    open_lin_frame_slot_t slot;
    uint8_t data_buff[8];
    uint8_t offset = 0;

    bool lin_data = ((line[0] == 't') || (line[0] == 'T'));

    slot.data_ptr = data_buff;
    if (line[0] < 'Z')
		offset = 5;
    // id
    if (!parseHex(&line[2 + offset], 2, &temp)) return 0;
    	slot.pid = open_lin_data_layer_parity((open_lin_pid_t)temp); // add parity
    // len
    if (!parseHex(&line[4 + offset], 1, &temp)) return 0;
    slot.data_length = temp;

    if (slot.data_length > 8) return 0;
    if (lin_data)
    {
        uint8_t i;
        for (i = 0; i < slot.data_length; i++) {
            if (!parseHex(&line[5 + offset + i*2], 2, &temp)) return 0;
            slot.data_ptr[i] = temp;
        }
    }

    if (offset == 0)
    {
    	open_lin_master_data_tx_header(&slot);
    }
    if (lin_data)
    {
    	open_lin_master_data_tx_data(&slot);
    }
    /* set data recepcion state machine */
	lin_slcan_skip_header_reception(slot.pid);

    return 1;
}


/**
 * @brief  Parse given command line
 * @param  line Line string to parse
 * @retval None
 */
extern void MX_USART1_UART_Init(void);
extern uint32_t lin_baund_rate;

static uint8_t timestamps = 0; /* 'Z1': append ms timestamp to reported frames */

void slCanCheckCommand()
{
	uint8_t result = SLCAN_BELL;
	uint8_t *line = command;

	if (slCanGetLine() == 0) return;

    switch (line[0]) {
    	case 0:
    		return;
    	case 'a':
    	{
    		if (terminator == SLCAN_CR)
    			terminator = SLCAN_LR;
    		else
    			terminator = SLCAN_CR;
    		result = terminator;
    		break;
    	}
        case 'S':
        case 'G':
        case 'W':
        case 's':
        	if (line[1] == '2')
        	{
        		lin_baund_rate = 9600;
        	} else
        	{
        		lin_baund_rate = 19200;

        	}
        	MX_USART1_UART_Init();
        	open_lin_hw_reset();
        	result = terminator;
        	break;
        case 'Z': // Z1 / Z0: timestamp on / off
            timestamps = (line[1] == '1');
            result = terminator;
            break;
        case 'F': // Read status flags
      		result = terminator;
            break;
        case 'V': // Get hardware version
            {
                slcanSetOutputChar('V');
//                slcanSetOutputAsHex(VERSION_HARDWARE_MAJOR);
                slcanSetOutputAsHex(VERSION_HARDWARE_MINOR);
                result = terminator;
            }
            break;
        case 'v': // Get firmware version
            {
                slcanSetOutputChar('v');
                slcanSetOutputAsHex(VERSION_FIRMWARE_MAJOR);
                slcanSetOutputAsHex(VERSION_FIRMWARE_MINOR);
                result = terminator;
            }
            break;
        case 'N': // Get serial number
            {

                slcanSetOutputChar('N');
                slcanSetOutputAsHex((uint8_t)(serialNumber));
                slcanSetOutputAsHex((uint8_t)(serialNumber>>8));
                slcanSetOutputAsHex((uint8_t)(serialNumber>>16));
                slcanSetOutputAsHex((uint8_t)(serialNumber>>24));
                result = terminator;
            }
            break;
        case 'o':  // master mode
        case 'O':
            if (slcan_state == SLCAN_STATE_CONFIG)
            {
                lin_type = LIN_MASTER;
                result = terminator;
            }
            break;
        case 'L': // slave mode
        	 if (slcan_state == SLCAN_STATE_CONFIG){
        		 result = terminator;
				 lin_type = LIN_SLAVE;
				 slcan_state = SLCAN_STATE_OPEN;
				 open_lin_hw_reset();
				 lin_slcan_reset();
        	 }
        	 break;
        case 'l':  // monitor
            if (slcan_state == SLCAN_STATE_CONFIG)
            {
				result = terminator;
                lin_type = LIN_MONITOR;
                slcan_state = SLCAN_STATE_OPEN;
            	open_lin_hw_reset();
            	lin_slcan_reset();
            }
            break;

        case 'C': // Close LIN channel
            slcan_state = SLCAN_STATE_CONFIG;
            result = terminator;
            lin_type = LIN_MASTER;
            break;

        case 'R':
        case 'r': // Transmit header
        case 'T':
        case 't': // Transmit full frame
            // shame on you that you put this code here ...
        	if (line[1] == '3')
			{
				if (line[2] == '1')
					open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_CLASSIC);
				else if (line[2] == '2')
					open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_AUTO);
				else
					open_lin_data_layer_set_checksum_mode(OPEN_LIN_CHECKSUM_ENHANCED);
				 slcanSetOutputChar('Z');
				result = terminator;
				break;
			}

            // baud rate selection
            if (line[2] == '4')
            {
        		uint32_t temp;
        		if (!parseHex(&line[3], 4, &temp) || (temp == 0)) break;
        		lin_baund_rate = temp;
        		MX_USART1_UART_Init();
        		open_lin_hw_reset();
        		 slcanSetOutputChar('Z');
        		result = terminator;
        		break;
            }


        	switch (lin_type)
        	{
				case LIN_MASTER:
				case LIN_SLAVE:
	                if (addLinMasterRow(line) == 1){
	                	if (line[0] < 'Z') slcanSetOutputChar('Z');
	                	else slcanSetOutputChar('z');
	                }
	                result = terminator;
					break;
				case LIN_MONITOR:
	                if (slcan_state == SLCAN_STATE_OPEN)
	                {
	                    if (transmitStd(line) == 1) {
	                        if (line[0] < 'Z') slcanSetOutputChar('Z');
	                        else slcanSetOutputChar('z');
	                        result = terminator;
	                    }
	                }
					break;
				default:
					break;
        	}
            break;
    }

    if ((line[0] == 'b') && (line[1] == 'o') && (line[2] == 'o') && (line[3] == 't'))
    {
    	RebootToBootloader();
    }

   line[0] = 0;
   slcanSetOutputChar(result);
   while (slcanQueue(&reply) == 0)
   {
	   slcanTxPump(); /* replies are not dropped: wait for room */
   }
   reply.len = 0;
}


/**
 * @brief  reciving CAN frame
 * @param  canmsg Pointer to can message
 * 			step Current step
 * @retval Next character to print out
 */
uint8_t slcanReciveCanFrame(open_lin_frame_slot_t *pRxMsg, uint32_t start_tick)
{
	uint8_t i;
	sl_line_t l;

	l.len = 0;
	lineChar(&l, 't');
	lineNibble(&l, 0); // for slcan compatibility
	lineHex(&l, pRxMsg->pid & 0x3F);
	lineNibble(&l, pRxMsg->data_length);
	for (i = 0; i < pRxMsg->data_length; i ++)
	{
		lineHex(&l, pRxMsg->data_ptr[i]);
	}
	if (timestamps)
	{
		/* frame start in ms, 0000-EA5F, wraps every 60 s like LAWICEL SLCAN */
		uint16_t ms = (uint16_t)(start_tick % 60000U);
		lineHex(&l, (uint8_t)(ms >> 8));
		lineHex(&l, (uint8_t)ms);
	}
	lineChar(&l, terminator);
	/* called from interrupts: if the PC does not read, the frame is dropped */
	return slcanQueue(&l);
}
