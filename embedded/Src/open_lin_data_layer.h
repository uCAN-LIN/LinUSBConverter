/**
 * @file open_lin_frame.h
 * @author LJ
 * @date 25.01.2018
 * @brief LIN data layer definition
 *
 */

#ifndef OPEN_LIN_OPEN_LIN_DATA_LAYER_H_
#define OPEN_LIN_OPEN_LIN_DATA_LAYER_H_

#include "open_lin_types.h"

/**
 * @brief LIN frame structure definition
 */
typedef struct {
	open_lin_pid_t pid; /**< frame identifier field t_open_lin_frame#pid. */
	l_u8 lenght;
	l_u8* data_ptr;
	open_lin_checksum_t checksum;
} t_open_lin_data_layer_frame;

extern open_lin_pid_t open_lin_data_layer_parity(open_lin_pid_t pid);
extern open_lin_checksum_t open_lin_data_layer_checksum(open_lin_pid_t pid, l_u8 lenght,const l_u8* data_ptr);
extern l_bool open_lin_data_layer_checksum_ok(open_lin_pid_t pid, l_u8 lenght, const l_u8* data_ptr, open_lin_checksum_t rx);

#define OPEN_LIN_CHECKSUM_ENHANCED 0 /**< LIN 2.x, default */
#define OPEN_LIN_CHECKSUM_CLASSIC  1 /**< LIN 1.x, all frames */
#define OPEN_LIN_CHECKSUM_AUTO     2 /**< receive: accept classic or enhanced; transmit: enhanced */
extern l_u8 classicChecksum; /**< OPEN_LIN_CHECKSUM_*, set by slcan 'r30'/'r31'/'r32' ('t3x' too). Diagnostic frames 0x3C/0x3D are always classic. */

#endif /* OPEN_LIN_OPEN_LIN_DATA_LAYER_H_ */
